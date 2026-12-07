import {
  expect,
  type APIRequestContext,
  type APIResponse,
} from '@playwright/test';

import { analyticsPublicUrl, analyticsUrl, API, backend } from './env';

/**
 * Shared by the link specs (`link-*.spec.ts`): a signed-in API session on
 * the analytics backend, real redirects through its PUBLIC listener, and
 * the traffic of the one link the specs only read (`lnk-view`).
 *
 * Redirects are plain HTTP requests from the test process. They are never
 * followed (`redirect: 'manual'`), so the reserved example targets are
 * never contacted, and there are no fixed waits: the analytics worker
 * stores click events asynchronously, so callers poll the API until it
 * reflects what was sent.
 *
 * Referrers: the server keeps the ORIGIN of a `Referer` only -
 * `scheme://host[:port]`, scheme and host lower-cased - and drops
 * credentials, path, query string and fragment; a referrer that is not an
 * `http` / `https` URL (`android-app://...`, `about:blank`, a scheme-less
 * token) is kept as `''`, the same as no referrer. That is what
 * `.../referrers` groups by and what `.../events` returns. Each
 * {@link Hit} therefore states what is sent (`referer`) and what must come
 * back (`stored`); the console shows the value as served and reduces
 * nothing itself.
 */

/** The link that receives {@link VIEW_HITS} and is never changed. */
export const VIEW_SLUG = 'lnk-view';
/** A link that is never requested: the zero state. */
export const QUIET_SLUG = 'lnk-quiet';

/**
 * A user agent no browser sends: quotes around markup with an event
 * handler. It must reach the screen as these exact characters.
 */
export const HOSTILE_AGENT = `"><img src=x onerror=alert(1)>'"`;

/** One request to the public listener. */
export interface Hit {
  /** Path on the public listener (`/{slug}` or `/r/{slug}`). */
  path: string;
  /** `Referer` header as sent; omitted for direct traffic. */
  referer?: string;
  /**
   * The referrer the server keeps of it: its origin, or `''` when it is
   * not an `http(s)` URL. Omitted for direct traffic (no `referer`).
   */
  stored?: string;
  /** `User-Agent` header. */
  agent: string;
}

/**
 * The referrer the API must report for a hit.
 *
 * @param hit The request.
 * @returns `stored`, or `''` for direct traffic.
 */
export function storedReferrer(hit: Hit): string {
  return hit.stored ?? '';
}

const NEWS = 'https://news.example/story';
/** All that remains of {@link NEWS}. */
export const NEWS_REFERRER_STORED = 'https://news.example';
const SOCIAL = 'https://social.example/post';
/** All that remains of {@link SOCIAL}. */
export const SOCIAL_REFERRER_STORED = 'https://social.example';

/**
 * A referrer with everything the server must drop: credentials, a path, a
 * query string holding a secret, and a fragment.
 */
export const CREDENTIAL_REFERER = 'https://user:pw@cred.example/p?token=abc#frag';
/** All that may remain of {@link CREDENTIAL_REFERER}. */
export const CREDENTIAL_REFERRER_STORED = 'https://cred.example';
/**
 * Parts of {@link CREDENTIAL_REFERER} that must appear nowhere: not in an
 * API answer, not on the page. `/p` is its path.
 */
export const REFERRER_SECRETS: readonly string[] = [
  'pw',
  'token',
  'frag',
  'user:',
  '/p',
];

/** Two referrers of one site that differ by path (and query string) ... */
const SITE_ONE = 'https://site.example/a';
const SITE_TWO = 'https://site.example/b?x=1';
/** ... and are therefore ONE referrer to the server. */
export const SITE_REFERRER_STORED = 'https://site.example';

/**
 * A referrer that is not an `http(s)` URL: the server keeps `''`, so the
 * redirect counts as direct traffic.
 */
export const APP_REFERER = 'android-app://com.example.app';

/**
 * Text of the sent referrers that no API answer and no page may contain:
 * the paths, the query string, and every part of {@link APP_REFERER}.
 */
export const REFERRER_DROPPED: readonly string[] = [
  'site.example/',
  'cred.example/',
  'news.example/',
  'social.example/',
  '/story',
  '/post',
  'x=1',
  'android-app',
  'com.example.app',
];

/** Hosts of the referrers sent to `lnk-view`. */
const REFERRER_HOSTS: readonly string[] = [
  'news.example',
  'social.example',
  'cred.example',
  'site.example',
];

/** The redirects `lnk-view` receives, in the order they are sent. */
export const VIEW_HITS: readonly Hit[] = [
  {
    path: `/${VIEW_SLUG}`,
    referer: NEWS,
    stored: NEWS_REFERRER_STORED,
    agent: 'E2E-Agent-One/1.0',
  },
  {
    path: `/${VIEW_SLUG}`,
    referer: NEWS,
    stored: NEWS_REFERRER_STORED,
    agent: 'E2E-Agent-One/1.0',
  },
  {
    path: `/r/${VIEW_SLUG}`,
    referer: SOCIAL,
    stored: SOCIAL_REFERRER_STORED,
    agent: 'E2E-Agent-Two/2.0',
  },
  { path: `/${VIEW_SLUG}`, agent: HOSTILE_AGENT },
  { path: `/${VIEW_SLUG}`, agent: 'E2E-Agent-Three/3.0' },
  {
    path: `/${VIEW_SLUG}`,
    referer: CREDENTIAL_REFERER,
    stored: CREDENTIAL_REFERRER_STORED,
    agent: 'E2E-Agent-Four/4.0',
  },
  {
    path: `/${VIEW_SLUG}`,
    referer: SITE_ONE,
    stored: SITE_REFERRER_STORED,
    agent: 'E2E-Agent-Four/4.0',
  },
  {
    path: `/r/${VIEW_SLUG}`,
    referer: SITE_TWO,
    stored: SITE_REFERRER_STORED,
    agent: 'E2E-Agent-Four/4.0',
  },
  {
    path: `/${VIEW_SLUG}`,
    referer: APP_REFERER,
    stored: '',
    agent: 'E2E-Agent-Five/5.0',
  },
];

/** Redirects of {@link VIEW_HITS} the server counts as direct traffic. */
export const VIEW_DIRECT_COUNT = VIEW_HITS.filter(
  (hit) => storedReferrer(hit) === '',
).length;

/**
 * The referrers {@link VIEW_HITS} produce, in the server's order: most
 * frequent first, then by referrer (the empty one sorts first). Grouping
 * is by the stored origin, so the two `site.example` pages are ONE row and
 * the `android-app://` redirect is in the direct row (2 + 1).
 */
export const VIEW_REFERRERS: readonly { referrer: string; count: number }[] = [
  { referrer: '', count: 3 },
  { referrer: NEWS_REFERRER_STORED, count: 2 },
  { referrer: SITE_REFERRER_STORED, count: 2 },
  { referrer: CREDENTIAL_REFERRER_STORED, count: 1 },
  { referrer: SOCIAL_REFERRER_STORED, count: 1 },
];

/**
 * Asserts that a text (an API body or the text of a page) holds nothing of
 * the sent referrers but their origins: none of {@link REFERRER_SECRETS},
 * none of {@link REFERRER_DROPPED}, and every `http(s)` URL on one of the
 * referrer hosts is exactly `scheme://host`. Event ids are random and are
 * left out of the comparison.
 *
 * @param text The text to search.
 * @param where What the text is, for the failure message.
 */
export function expectNoReferrerSecrets(text: string, where: string): void {
  const searched = text.replace(/"event_id":"[^"]*"/g, '');
  for (const secret of [...REFERRER_SECRETS, ...REFERRER_DROPPED]) {
    expect(searched, `"${secret}" in ${where}`).not.toContain(secret);
  }
  // No credentials, path, query string or fragment on any referrer.
  expect(
    [...searched.matchAll(/https?:\/\/[^\s"<]*/gi)]
      .map((match) => match[0])
      .filter(
        (url) =>
          REFERRER_HOSTS.some((host) => url.toLowerCase().includes(host)) &&
          !/^https?:\/\/[a-z0-9.-]+$/.test(url),
      ),
    `a referrer with more than its origin in ${where}`,
  ).toEqual([]);
}

/** How the public listener answered one request. */
export interface ShortLinkAnswer {
  /** HTTP status: `302` for a redirect, `410` for a disabled link, ... */
  status: number;
  /** The `Location` header, or `null`. */
  location: string | null;
}

/**
 * Requests a short link on the public listener without following it.
 *
 * @param hit The path and the identifying headers.
 * @returns Status and `Location`.
 */
export async function requestShortLink(
  hit: Pick<Hit, 'path'> & Partial<Hit>,
): Promise<ShortLinkAnswer> {
  const response = await fetch(analyticsPublicUrl(hit.path), {
    redirect: 'manual',
    headers: {
      'User-Agent': hit.agent ?? 'E2E-Probe/1.0',
      ...(hit.referer === undefined ? {} : { Referer: hit.referer }),
    },
    signal: AbortSignal.timeout(5_000),
  });
  await response.arrayBuffer();
  return {
    status: response.status,
    location: response.headers.get('location'),
  };
}

/** A signed-in request context on the analytics backend. */
export interface ApiSession {
  /** The context; it holds the session cookie. Dispose it after use. */
  api: APIRequestContext;
  /** The session's CSRF token, for mutating requests. */
  csrf: string;
}

/**
 * Signs the seeded admin in over plain HTTP: a session of its own, with
 * its own read and mutation budgets.
 *
 * @param newContext `playwright.request.newContext` of the test.
 * @param url Which backend: `analyticsUrl` (the default) or `appUrl` (the
 *   first backend, whose links no spec changes).
 * @returns The session.
 */
export async function signInApi(
  newContext: () => Promise<APIRequestContext>,
  url: (path: string) => string = analyticsUrl,
): Promise<ApiSession> {
  const { username, passphrase } = backend();
  const api = await newContext();
  const login = await api.post(url(`${API}/auth/login`), {
    headers: { 'Content-Type': 'application/json' },
    data: { username, password: passphrase },
  });
  expect(login.status(), `login on ${url('')}`).toBe(200);
  const { csrf_token: csrf } = (await login.json()) as { csrf_token: string };
  return { api, csrf };
}

/**
 * `PATCH`es a URL pair the way the console does.
 *
 * @param session The signed-in session.
 * @param slug The link.
 * @param body The JSON body.
 * @param url The backend the session belongs to (default: analytics).
 * @returns The response.
 */
export function patchUrlPair(
  session: ApiSession,
  slug: string,
  body: unknown,
  url: (path: string) => string = analyticsUrl,
): Promise<APIResponse> {
  return session.api.patch(url(`${API}/url-pairs/${slug}`), {
    headers: {
      'Content-Type': 'application/json',
      'X-CSRF-Token': session.csrf,
    },
    data: JSON.stringify(body),
  });
}

async function eventTotal(
  api: APIRequestContext,
  slug: string,
): Promise<number> {
  const response = await api.get(
    analyticsUrl(`${API}/analytics/links/${slug}/events`),
  );
  expect(response.status(), `events of ${slug}`).toBe(200);
  return ((await response.json()) as { total: number }).total;
}

/**
 * Makes sure `lnk-view` has received exactly {@link VIEW_HITS}, and that
 * the API reflects all of them. Idempotent: the redirects are sent once
 * per backend, whichever spec file (or restarted worker) asks first.
 *
 * @param api A signed-in request context on the analytics backend.
 * @throws When a redirect is not answered `302` to the seeded target.
 */
export async function ensureViewTraffic(api: APIRequestContext): Promise<void> {
  if ((await eventTotal(api, VIEW_SLUG)) === 0) {
    for (const hit of VIEW_HITS) {
      const answer = await requestShortLink(hit);
      expect(answer.status, `GET ${hit.path} on the public listener`).toBe(302);
      expect(answer.location).toBe('https://alpha.example.com/link-page/view');
    }
  }
  await expect
    .poll(() => eventTotal(api, VIEW_SLUG), { timeout: 20_000 })
    .toBe(VIEW_HITS.length);
}

/** The link of the lifetime-statistics spec (see `seed.ts`). */
export const STATS_SLUG = 'lnk-stats';
/** Redirects {@link ensureStatsTraffic} sends to it. */
export const STATS_HITS = 4;

/**
 * Makes sure `lnk-stats` has served exactly {@link STATS_HITS} redirects
 * and that the click events are stored. Idempotent, like
 * {@link ensureViewTraffic}.
 *
 * @param api A signed-in request context on the analytics backend.
 * @throws When a redirect is not answered `302`.
 */
export async function ensureStatsTraffic(api: APIRequestContext): Promise<void> {
  if ((await eventTotal(api, STATS_SLUG)) === 0) {
    for (let sent = 0; sent < STATS_HITS; sent += 1) {
      const answer = await requestShortLink({
        // Both public forms count.
        path: sent % 2 === 0 ? `/${STATS_SLUG}` : `/r/${STATS_SLUG}`,
        agent: 'E2E-Stats/1.0',
      });
      expect(answer.status, 'redirect through lnk-stats').toBe(302);
    }
  }
  await expect
    .poll(() => eventTotal(api, STATS_SLUG), { timeout: 20_000 })
    .toBe(STATS_HITS);
}

/** The lifetime figures of one link, read from the three routes. */
export interface LifetimeFigures {
  /** `stats.total_redirects` / `last_accessed_at` of `GET /url-pairs/{slug}`. */
  detail: [number, string | null];
  /** The same two of the link's item in `GET /url-pairs`. */
  urlPairList: [number, string | null];
  /** `redirects` / `last_redirect` of its row in `GET /analytics/links`. */
  analyticsList: [number, string | null];
}

/**
 * Reads a link's lifetime redirect figures from the detail, the URL-pair
 * list and the link-analytics list, one after the other.
 *
 * @param api A signed-in request context on the analytics backend.
 * @param slug The link (active, disabled or expired).
 * @returns The three readings.
 */
export async function lifetimeFigures(
  api: APIRequestContext,
  slug: string,
): Promise<LifetimeFigures> {
  interface Stats {
    total_redirects: number;
    last_accessed_at: string | null;
  }
  const read = async <T>(path: string): Promise<T> => {
    const response = await api.get(analyticsUrl(path));
    expect(response.status(), `GET ${path}`).toBe(200);
    return (await response.json()) as T;
  };
  const detail = await read<{ stats: Stats }>(`${API}/url-pairs/${slug}`);
  // `status=all`: the link is found whether enabled or not.
  const pairs = await read<{ items: { slug: string; stats: Stats }[] }>(
    `${API}/url-pairs?status=all&short_code=${slug}`,
  );
  const rows = await read<{
    items: { slug: string; redirects: number; last_redirect: string | null }[];
  }>(`${API}/analytics/links?status=all&short_code=${slug}`);
  const pair = pairs.items.find((item) => item.slug === slug);
  const row = rows.items.find((item) => item.slug === slug);
  expect(pair, `${slug} in the URL-pair list`).toBeDefined();
  expect(row, `${slug} in the link-analytics list`).toBeDefined();
  return {
    detail: [detail.stats.total_redirects, detail.stats.last_accessed_at],
    urlPairList: [
      pair?.stats.total_redirects ?? -1,
      pair?.stats.last_accessed_at ?? null,
    ],
    analyticsList: [row?.redirects ?? -1, row?.last_redirect ?? null],
  };
}
