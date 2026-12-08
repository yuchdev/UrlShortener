/**
 * The links the global setup seeds into the e2e backend, and what the specs
 * may assume about them.
 *
 * Seeding goes through the binary's own `serve-stdio` command transport
 * (`link.create` / `link.update` / `link.disable` / `link.delete`) against
 * the same temporary SQLite store the server is started with; nothing is
 * written to storage files directly.
 *
 * The links are created in two batches whose timestamps are at least one
 * whole second apart (the API reports second precision), so sorting by
 * `created_at` and `updated_at` has an observable, deterministic effect:
 *
 *  - batch 1 creates `e2e-01` .. `e2e-06`;
 *  - batch 2 creates `e2e-07` .. `e2e-12` and the three non-active links,
 *    and updates `e2e-03`, which moves its `updated_at` (only) into the
 *    later second.
 */

/** One seeded link. */
export interface SeedLink {
  /** Short code. */
  slug: string;
  /** Redirect target. */
  url: string;
  /** Tags. */
  tags: string[];
  /** Campaign name, when the link has one. */
  campaign?: string;
  /** Creation batch (1 = older, 2 = newer). */
  batch: 1 | 2;
  /** Lifecycle state the link ends up in. */
  status: 'active' | 'disabled' | 'expired' | 'deleted';
}

/** Host of the odd-numbered active links. */
export const ALPHA_HOST = 'alpha.example.com';
/** Host of the even-numbered active links. */
export const BETA_HOST = 'beta.example.com';
/** Campaign carried by every fourth active link. */
export const SEED_CAMPAIGN = 'spring';
/** Number of active links. */
export const ACTIVE_COUNT = 12;

function activeLink(index: number): SeedLink {
  const number = String(index).padStart(2, '0');
  const odd = index % 2 === 1;
  return {
    slug: `e2e-${number}`,
    url: `https://${odd ? ALPHA_HOST : BETA_HOST}/landing/${number}`,
    tags: [odd ? 'odd' : 'even'],
    ...(index % 4 === 0 ? { campaign: SEED_CAMPAIGN } : {}),
    batch: index <= ACTIVE_COUNT / 2 ? 1 : 2,
    status: 'active',
  };
}

/** The twelve active links, `e2e-01` .. `e2e-12`, in slug order. */
export const ACTIVE_LINKS: readonly SeedLink[] = Array.from(
  { length: ACTIVE_COUNT },
  (_, offset) => activeLink(offset + 1),
);

/** The disabled link. */
export const DISABLED_LINK: SeedLink = {
  slug: 'e2e-off',
  url: 'https://gamma.example.com/disabled',
  tags: ['misc'],
  batch: 2,
  status: 'disabled',
};

/** The expired link (created with an expiry in the past). */
export const EXPIRED_LINK: SeedLink = {
  slug: 'e2e-old',
  url: 'https://gamma.example.com/expired',
  tags: ['misc'],
  batch: 2,
  status: 'expired',
};

/** The soft-deleted link. */
export const DELETED_LINK: SeedLink = {
  slug: 'e2e-gone',
  url: 'https://gamma.example.com/deleted',
  tags: ['misc'],
  batch: 2,
  status: 'deleted',
};

/** Every seeded link. */
export const ALL_LINKS: readonly SeedLink[] = [
  ...ACTIVE_LINKS,
  DISABLED_LINK,
  EXPIRED_LINK,
  DELETED_LINK,
];

/** Batch-1 link that batch 2 updates (newer `updated_at`, old `created_at`). */
export const TOUCHED_SLUG = 'e2e-03';

/** Expiry given to {@link EXPIRED_LINK}. */
export const PAST_EXPIRY = '2020-01-01T00:00:00Z';

/** Slugs of the active links, ascending. */
export const ACTIVE_SLUGS: readonly string[] = ACTIVE_LINKS.map(
  (link) => link.slug,
);

/**
 * Slugs of the active links that match a predicate, ascending.
 *
 * @param keep The predicate.
 * @returns The matching slugs.
 */
export function activeSlugs(keep: (link: SeedLink) => boolean): string[] {
  return ACTIVE_LINKS.filter(keep).map((link) => link.slug);
}

function linkPageLink(
  name: string,
  extra: Partial<SeedLink> = {},
): SeedLink {
  return {
    slug: `lnk-${name}`,
    url: `https://${ALPHA_HOST}/link-page/${name}`,
    tags: ['linkpage'],
    batch: 1,
    status: 'active',
    ...extra,
  };
}

/**
 * Links of the analytics backend that belong to the link specs
 * (`link-*.spec.ts`), one per purpose so a spec that changes a link (or
 * fails half-way) cannot disturb another:
 *
 *  - `lnk-view`: read only; the link specs send it real redirects;
 *  - `lnk-quiet`: read only and never requested (the zero state);
 *  - `lnk-toggle`: disabled and enabled again through the dialog;
 *  - `lnk-keys`: the keyboard-only disable flow;
 *  - `lnk-edit`: tags / campaign / expiry are edited;
 *  - `lnk-csrf`: the refused (403) mutation - never changes;
 *  - `lnk-patch`: the PATCH contract cases;
 *  - `lnk-budget`: spends one session's mutation budget;
 *  - `lnk-stats`: receives real redirects and is then edited, disabled and
 *    enabled - its lifetime statistics must not move.
 *
 * All mutations of the suite happen here, on the analytics backend: its
 * public listener is what proves that a disabled link stops redirecting,
 * and the URL-pairs specs (which pin counts, statuses and statistics)
 * run against the other backend, which no spec ever changes. Every link
 * is active at start and the link specs run after the analytics-overview
 * specs, which pin the number of active links.
 */
export const LINK_PAGE_LINKS: readonly SeedLink[] = [
  linkPageLink('view', { tags: ['linkpage', 'detail'], campaign: SEED_CAMPAIGN }),
  linkPageLink('quiet'),
  linkPageLink('toggle'),
  linkPageLink('keys'),
  linkPageLink('edit', { tags: ['before'] }),
  linkPageLink('csrf'),
  linkPageLink('patch'),
  linkPageLink('budget'),
  linkPageLink('stats', { tags: ['counted'] }),
];

/**
 * Links of the second, analytics backend. They live in their own store so
 * that redirecting through them cannot change the per-link statistics the
 * URL-pairs specs pin. The targets are reserved example hosts and are never
 * fetched: the redirects are requested without following them.
 */
export const ANALYTICS_LINKS: readonly SeedLink[] = [
  ...LINK_PAGE_LINKS,
  {
    slug: 'ovw-a',
    url: `https://${ALPHA_HOST}/overview/a`,
    tags: ['overview'],
    batch: 1,
    status: 'active',
  },
  {
    slug: 'ovw-b',
    url: `https://${BETA_HOST}/overview/b`,
    tags: ['overview'],
    batch: 1,
    status: 'active',
  },
  {
    slug: 'ovw-off',
    url: 'https://gamma.example.com/overview/off',
    tags: ['overview'],
    batch: 1,
    status: 'disabled',
  },
];

/**
 * Paths requested on the public listener of the analytics backend, in
 * order: five redirects through active links (both the canonical and the
 * `/r/` form) and two attempts that cannot succeed.
 */
export const ANALYTICS_HITS: readonly string[] = [
  '/ovw-a',
  '/ovw-a',
  '/ovw-a',
  '/r/ovw-b',
  '/ovw-b',
  '/ovw-unknown',
  '/ovw-off',
];

/**
 * Links of the SIXTH backend, which exists for `exports.spec.ts` alone:
 * the spec sends them real redirects (thousands, for the over-cap case)
 * and reads them back as exported files, so nothing another spec pins -
 * link counts, statistics, audit rows - can be disturbed by it.
 *
 *  - `exp-a`, `exp-b`: receive the redirects the analytics and
 *    redirect-event exports are compared against;
 *  - `exp-formula`: receives redirects whose user agent begins with
 *    `=`, `+`, `-` or `@` (the CSV neutralisation case);
 *  - `exp-big`: receives enough redirects to exceed the 1 MiB result cap;
 *  - `exp-edge`: two redirects one after the other, for the range-edge
 *    case;
 *  - `exp-off`: disabled - in an export only when asked for.
 */
export const EXPORT_LINKS: readonly SeedLink[] = [
  {
    slug: 'exp-a',
    url: 'https://exports.example/a?x=1,2',
    tags: ['export', 'first'],
    campaign: SEED_CAMPAIGN,
    batch: 1,
    status: 'active',
  },
  {
    slug: 'exp-b',
    url: 'https://exports.example/b',
    tags: ['export'],
    batch: 1,
    status: 'active',
  },
  {
    slug: 'exp-formula',
    url: 'https://exports.example/formula',
    tags: [],
    batch: 1,
    status: 'active',
  },
  {
    slug: 'exp-big',
    url: 'https://exports.example/big',
    tags: [],
    batch: 1,
    status: 'active',
  },
  {
    slug: 'exp-edge',
    url: 'https://exports.example/edge',
    tags: [],
    batch: 1,
    status: 'active',
  },
  {
    slug: 'exp-off',
    url: 'https://exports.example/off',
    tags: ['export'],
    batch: 1,
    status: 'disabled',
  },
];
