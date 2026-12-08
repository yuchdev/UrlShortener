import { describe, expect, it } from 'vitest';

import {
  linkAnalyticsListResponse,
  linkEventsResponse,
  linkReferrersResponse,
  linkSummaryResponse,
  linkTimeseriesResponse,
  linkVisitorsResponse,
  mockLinkAnalytics,
  referrerOrigin,
} from './linkAnalytics';
import {
  ADMIN_IDENTITY,
  mockBackend,
  READ_ONLY_IDENTITY,
} from './mockBackend';
import { makeUrlPair, mockUrlPairs } from './urlPairs';

/**
 * Keeps the per-link analytics mock equal to what the real admin listener
 * answered when its responses were captured (2026-12-02): the role rule of
 * the list's `status` filter, the messages of its refusals, and how a
 * soft-deleted link is served. The list and route contracts themselves run
 * against the real binary in `e2e/link-analytics-contract.spec.ts`.
 */

const LINKS = 'http://localhost/admin/api/v1/analytics/links';

function list(query = ''): Response {
  return linkAnalyticsListResponse(new Request(`${LINKS}${query}`));
}

async function slugsOf(response: Response): Promise<string[]> {
  expect(response.status).toBe(200);
  const body = (await response.json()) as { items: { slug: string }[] };
  return body.items.map((item) => item.slug).sort();
}

async function errorOf(
  response: Response,
): Promise<[number, string, string]> {
  const body = (await response.json()) as {
    error: { code: string; message: string };
  };
  return [response.status, body.error.code, body.error.message];
}

function seed(): void {
  mockUrlPairs.seed([
    makeUrlPair(1, { slug: 'live' }),
    makeUrlPair(2, { slug: 'off', status: 'disabled' }),
    makeUrlPair(3, { slug: 'gone', status: 'deleted' }),
  ]);
}

describe('link analytics mock: list status filter', () => {
  it('serves every status to a session with the write permission', async () => {
    seed();
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(await slugsOf(list())).toEqual(['live']);
    expect(await slugsOf(list('?status=active'))).toEqual(['live']);
    expect(await slugsOf(list('?status=disabled'))).toEqual(['off']);
    expect(await slugsOf(list('?status=deleted'))).toEqual(['gone']);
    expect(await slugsOf(list('?status=all'))).toEqual(['gone', 'live', 'off']);
  });

  it('answers 403 not_authorized for all / deleted without it, as GET /url-pairs does', async () => {
    seed();
    mockBackend.signIn(READ_ONLY_IDENTITY);
    expect(await slugsOf(list())).toEqual(['live']);
    expect(await slugsOf(list('?status=disabled'))).toEqual(['off']);
    for (const status of ['all', 'deleted']) {
      expect(await errorOf(list(`?status=${status}`))).toEqual([
        403,
        'not_authorized',
        'permission denied',
      ]);
    }
  });

  it('refuses a status outside the enum before looking at the role', async () => {
    seed();
    for (const identity of [ADMIN_IDENTITY, READ_ONLY_IDENTITY]) {
      mockBackend.signIn(identity);
      for (const bad of ['bogus', 'ACTIVE', '']) {
        expect(await errorOf(list(`?status=${bad}`))).toEqual([
          400,
          'invalid_request',
          'status: not_in_enum',
        ]);
      }
    }
    // An undeclared parameter is refused first, whatever the status.
    expect(await errorOf(list('?status=deleted&bogus=1'))).toEqual([
      400,
      'invalid_request',
      'unknown query parameter: bogus',
    ]);
  });

  it('words its range refusals as the listener does', async () => {
    seed();
    mockBackend.signIn(ADMIN_IDENTITY);
    const cases: [string, string][] = [
      ['?from=5', 'from and to must be supplied together'],
      ['?from=9&to=5', 'from must not be after to'],
      ['?from=0&to=40000000', 'range must not exceed 366 days'],
      ['?page=0', 'page must be an integer >= 1'],
      ['?page_size=0', 'page_size must be an integer >= 1'],
      ['?sort_by=bogus&sort_direction=asc', 'invalid sort_by'],
      ['?q=a&short_code=b', 'q has mutually exclusive filter sources'],
    ];
    for (const [query, message] of cases) {
      expect(await errorOf(list(query))).toEqual([
        400,
        'invalid_request',
        message,
      ]);
    }
  });

  it('reports the lifetime figures of the link itself', async () => {
    const pair = makeUrlPair(7, { slug: 'live' });
    mockUrlPairs.seed([pair]);
    mockBackend.signIn(ADMIN_IDENTITY);
    const body = (await list().json()) as {
      items: { redirects: number; last_redirect: string | null }[];
    };
    expect(body.items).toHaveLength(1);
    expect([body.items[0]?.redirects, body.items[0]?.last_redirect]).toEqual([
      pair.stats.total_redirects,
      pair.stats.last_accessed_at,
    ]);
  });
});

describe('link analytics mock: a soft-deleted link', () => {
  it('is served by every {slug} route, to a read-only session too - except the Admin-only visitor list', async () => {
    seed();
    const routes: [string, (request: Request, slug: string) => Response][] = [
      ['', linkSummaryResponse],
      ['/timeseries', linkTimeseriesResponse],
      ['/referrers', linkReferrersResponse],
      ['/visitors', linkVisitorsResponse],
      ['/events', linkEventsResponse],
    ];
    for (const identity of [ADMIN_IDENTITY, READ_ONLY_IDENTITY]) {
      mockBackend.signIn(identity);
      for (const [part, respond] of routes) {
        const response = respond(new Request(`${LINKS}/gone${part}`), 'gone');
        // The visitor list is a visitor traversal: Admin-only (Task 05.0).
        const refused = part === '/visitors' && identity.role !== 'admin';
        expect([identity.role, part, response.status]).toEqual([
          identity.role,
          part,
          refused ? 403 : 200,
        ]);
        if (refused) {
          expect(await errorOf(response)).toEqual([
            403,
            'not_authorized',
            'permission denied',
          ]);
        }
      }
      const summary = (await linkSummaryResponse(
        new Request(`${LINKS}/gone`),
        'gone',
      ).json()) as { status: string };
      expect(summary.status).toBe('deleted');
    }
    // An unknown link is the listener's lower-case "link not found".
    expect(
      await errorOf(
        linkEventsResponse(new Request(`${LINKS}/nobody/events`), 'nobody'),
      ),
    ).toEqual([404, 'not_found', 'link not found']);
    expect(
      await errorOf(
        linkEventsResponse(
          new Request(`${LINKS}/gone/events?status_code=99`),
          'gone',
        ),
      ),
    ).toEqual([400, 'invalid_request', 'range']);
  });
});

describe('link analytics mock: referrers are origins only', () => {
  it.each([
    ['https://news.example/story', 'https://news.example'],
    ['https://news.example', 'https://news.example'],
    ['https://news.example/', 'https://news.example'],
    ['http://site.example/b?x=1', 'http://site.example'],
    ['https://site.example?x=1', 'https://site.example'],
    ['https://site.example#frag', 'https://site.example'],
    [
      'https://user:pw@cred.example/p?token=abc#frag',
      'https://cred.example',
    ],
    ['HTTPS://Loud.Example:8443/Path', 'https://loud.example:8443'],
    // Not an http(s) URL: the same as no referrer.
    ['android-app://com.example.app', ''],
    ['about:blank', ''],
    ['javascript:alert(1)', ''],
    ['ftp://files.example/x', ''],
    ['news.example/story', ''],
    ['//news.example/story', ''],
    ['https://', ''],
    ['https://user:pw@/p', ''],
    ['', ''],
  ])('reduces %j to %j', (raw, origin) => {
    expect(referrerOrigin(raw)).toBe(origin);
  });

  it('merges referrers that differ by path only and serves the server order', async () => {
    seed();
    mockBackend.signIn(READ_ONLY_IDENTITY);
    mockLinkAnalytics.seedReferrers([
      { referrer: 'https://site.example/a', count: 1 },
      { referrer: 'https://user:pw@cred.example/p?token=abc#frag', count: 1 },
      { referrer: 'https://site.example/b?x=1', count: 1 },
      { referrer: 'android-app://com.example.app', count: 1 },
      { referrer: '', count: 1 },
      { referrer: 'https://news.example/story', count: 2 },
    ]);
    const response = linkReferrersResponse(
      new Request(`${LINKS}/live/referrers`),
      'live',
    );
    const text = await response.text();
    expect(JSON.parse(text)).toEqual({
      items: [
        // Most frequent first, then by referrer; '' sorts first.
        { referrer: '', count: 2 },
        { referrer: 'https://news.example', count: 2 },
        { referrer: 'https://site.example', count: 2 },
        { referrer: 'https://cred.example', count: 1 },
      ],
      total: 4,
      page: 1,
      page_size: 50,
      truncated: false,
    });
    for (const dropped of ['pw', 'token', 'frag', '/p', 'android-app', '?']) {
      expect(text).not.toContain(dropped);
    }
  });

  it('serves the events and the default fixtures with origin-only referrers', async () => {
    seed();
    mockBackend.signIn(READ_ONLY_IDENTITY);
    const origins = async (path: string, respond: typeof linkEventsResponse) => {
      const body = (await respond(
        new Request(`${LINKS}/live${path}`),
        'live',
      ).json()) as { items: { referrer: string }[] };
      return [...new Set(body.items.map((item) => item.referrer))].sort();
    };
    // The defaults.
    expect(await origins('/events?page_size=500', linkEventsResponse)).toEqual(
      ['', 'https://news.example'],
    );
    expect(await origins('/referrers', linkReferrersResponse)).toEqual([
      '',
      'https://news.example',
      'https://social.example',
    ]);
    mockLinkAnalytics.seedEvents([
      {
        event_id: 'evt_1',
        occurred_at: 1_796_203_012,
        status_code: 302,
        domain: 'sho.rt',
        referrer: 'https://user:pw@cred.example/p?token=abc#frag',
        user_agent: 'TestAgent/1',
      },
      {
        event_id: 'evt_2',
        occurred_at: 1_796_203_011,
        status_code: 302,
        domain: 'sho.rt',
        referrer: 'android-app://com.example.app',
        user_agent: 'TestAgent/1',
      },
    ]);
    expect(await origins('/events', linkEventsResponse)).toEqual([
      '',
      'https://cred.example',
    ]);
  });
});
