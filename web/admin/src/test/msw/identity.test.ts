import { describe, expect, it } from 'vitest';

import {
  IDENTITY_API_PATHS,
  IDENTITY_KINDS,
  RELATIONS_BY_KIND,
} from '../../model/identity';
import type { PageResponse } from '../../model/pagination';
import {
  identityListResponse,
  identityRecordResponse,
  identityRelatedResponse,
  makeVisitorProfiles,
  MOCK_IDENTITY_RETRY_AFTER_SECONDS,
  mockIdentity,
  mockIdentityId,
} from './identity';
import {
  ADMIN_IDENTITY,
  mockBackend,
  READ_ONLY_IDENTITY,
} from './mockBackend';

const ORIGIN = 'http://console.test/admin/api/v1';
const V1 = mockIdentityId('visitor', 1);

function list(kind: (typeof IDENTITY_KINDS)[number], query = ''): Response {
  return identityListResponse(
    new Request(`${ORIGIN}${IDENTITY_API_PATHS[kind]}${query}`),
    kind,
  );
}

async function errorOf(response: Response): Promise<[number, string]> {
  const body = (await response.json()) as { error: { code: string } };
  return [response.status, body.error.code];
}

describe('identity mock: who may read', () => {
  it('answers 401 without a session on every route', async () => {
    for (const kind of IDENTITY_KINDS) {
      expect(await errorOf(list(kind))).toEqual([401, 'not_authenticated']);
    }
  });

  it('answers 403 not_authorized to a read-only session on every route', async () => {
    mockBackend.signIn(READ_ONLY_IDENTITY);
    mockIdentity.seedSample();
    for (const kind of IDENTITY_KINDS) {
      const id = mockIdentityId(kind, 1);
      const base = `${ORIGIN}${IDENTITY_API_PATHS[kind]}`;
      expect(await errorOf(list(kind))).toEqual([403, 'not_authorized']);
      expect(
        await errorOf(
          identityRecordResponse(new Request(`${base}/${id}`), kind, id),
        ),
      ).toEqual([403, 'not_authorized']);
      for (const relation of RELATIONS_BY_KIND[kind]) {
        expect(
          await errorOf(
            identityRelatedResponse(
              new Request(`${base}/${id}/${relation}`),
              kind,
              id,
              relation,
            ),
          ),
        ).toEqual([403, 'not_authorized']);
      }
    }
  });

  it('does not tell a read-only session whether a record exists', async () => {
    mockBackend.signIn(READ_ONLY_IDENTITY);
    const unknown = mockIdentityId('visitor', 99);
    expect(
      await errorOf(
        identityRecordResponse(
          new Request(`${ORIGIN}/visitor-profiles/${unknown}`),
          'visitor',
          unknown,
        ),
      ),
    ).toEqual([403, 'not_authorized']);
  });
});

describe('identity mock: the strict contract', () => {
  it('serves an empty list by default, in the ruled envelope with no extra member', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    for (const kind of IDENTITY_KINDS) {
      expect(await list(kind).json()).toEqual({
        items: [],
        total: 0,
        page: 1,
        page_size: 50,
      });
    }
  });

  it.each([
    ['an undeclared filter', '?q=alice'],
    ['a shared-vocabulary filter', `?visitor_profile_id=${V1}`],
    ['a time range', '?from=1&to=2'],
    ['a filter of another list', '?provider=noop'],
    ['a sort field outside the allowlist', '?sort_by=id&sort_direction=asc'],
    ['a bad direction', '?sort_by=last_seen_at&sort_direction=up'],
    ['a sort field without a direction', '?sort_by=last_seen_at'],
    ['a direction without a sort field', '?sort_direction=asc'],
    ['a hash filter', `?visitor_hash=${'a'.repeat(64)}`],
    ['a risk level outside the enumeration', '?risk_level=severe'],
    ['a repeated parameter', '?page=1&page=2'],
    ['a zero page', '?page=0'],
  ])('refuses %s with 400 invalid_request', async (_name, query) => {
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(await errorOf(list('visitor', query))).toEqual([
      400,
      'invalid_request',
    ]);
  });

  it('accepts provider on the fingerprint list only, as an exact-match string', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockIdentity.seedSample();
    const providers = async (query: string) =>
      (
        (await list('fingerprint', query).json()) as PageResponse<{
          provider: string;
        }>
      ).items.map((item) => item.provider);
    expect(await providers('?provider=thumbmark')).toEqual(['thumbmark']);
    // Not an enumeration on the server: an unknown name matches nothing,
    // a prefix matches nothing, and the empty value is no filter.
    expect(await providers('?provider=acme')).toEqual([]);
    expect(await providers('?provider=thumb')).toEqual([]);
    expect(await providers('?provider=')).toHaveLength(3);
    expect(await errorOf(list('ip', '?provider=noop'))).toEqual([
      400,
      'invalid_request',
    ]);
  });

  it('words its refusals like the listener', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const message = async (response: Response) =>
      ((await response.json()) as { error: { message: string } }).error.message;
    expect(await message(list('visitor', '?sort_by=id&sort_direction=asc'))).toBe(
      'invalid sort_by',
    );
    expect(await message(list('visitor', '?sort_by=last_seen_at'))).toBe(
      'sort_by and sort_direction must be supplied together',
    );
    expect(await message(list('visitor', '?q=a'))).toBe(
      'unknown query parameter: q',
    );
    expect(await message(list('ip', '?risk_level=LOW'))).toBe(
      'risk_level: not_in_enum',
    );
    for (const [kind, text] of [
      ['visitor', 'visitor not found'],
      ['fingerprint', 'fingerprint not found'],
      ['ip', 'ip not found'],
    ] as const) {
      const unknown = mockIdentityId(kind, 99);
      expect(
        await message(
          identityRecordResponse(
            new Request(`${ORIGIN}${IDENTITY_API_PATHS[kind]}/${unknown}`),
            kind,
            unknown,
          ),
        ),
      ).toBe(text);
    }
    expect(
      await message(
        identityRecordResponse(
          new Request(`${ORIGIN}/ips/nope`),
          'ip',
          'nope',
        ),
      ),
    ).toBe('invalid id');
  });

  it('serves the related lists of an id nobody has as empty pages, not as 404', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockIdentity.seedSample();
    for (const kind of IDENTITY_KINDS) {
      const unknown = mockIdentityId(kind, 99);
      for (const relation of RELATIONS_BY_KIND[kind]) {
        const response = identityRelatedResponse(
          new Request(
            `${ORIGIN}${IDENTITY_API_PATHS[kind]}/${unknown}/${relation}?page=2&page_size=5`,
          ),
          kind,
          unknown,
          relation,
        );
        expect(response.status).toBe(200);
        expect(await response.json()).toEqual({
          items: [],
          total: 0,
          page: 2,
          page_size: 5,
        });
      }
    }
  });

  it('sends exactly the key sets of the listener, with epoch-second times', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockIdentity.seedSample();
    const F1 = mockIdentityId('fingerprint', 1);
    const I1 = mockIdentityId('ip', 1);
    const first = async (response: Response) => {
      const body = (await response.json()) as PageResponse<
        Record<string, unknown>
      >;
      expect(Object.keys(body)).toEqual(['items', 'total', 'page', 'page_size']);
      return body.items[0] ?? {};
    };
    const related = (
      kind: (typeof IDENTITY_KINDS)[number],
      id: string,
      relation: 'events' | 'fingerprints' | 'ips' | 'visitors' | 'regenerations',
    ) =>
      identityRelatedResponse(
        new Request(`${ORIGIN}${IDENTITY_API_PATHS[kind]}/${id}/${relation}`),
        kind,
        id,
        relation,
      );
    const record = async (kind: (typeof IDENTITY_KINDS)[number], id: string) =>
      (await identityRecordResponse(
        new Request(`${ORIGIN}${IDENTITY_API_PATHS[kind]}/${id}`),
        kind,
        id,
      ).json()) as Record<string, unknown>;

    const visitorKeys = [
      'id',
      'primary_fingerprint_id',
      'first_seen_at',
      'last_seen_at',
      'redirect_count',
      'known_fingerprint_count',
      'known_ip_count',
      'regeneration_attempt_count',
      'current_risk_score',
      'current_risk_level',
    ];
    const fingerprintKeys = [
      'id',
      'visitor_profile_id',
      'provider',
      'confidence',
      'first_seen_at',
      'last_seen_at',
      'redirect_count',
      'current_risk_score',
      'current_risk_level',
    ];
    const ipKeys = [
      'id',
      'ip_coarse',
      'first_seen_at',
      'last_seen_at',
      'redirect_count',
      'current_risk_score',
      'current_risk_level',
    ];
    const visitor = await first(list('visitor'));
    expect(Object.keys(visitor)).toEqual(visitorKeys);
    expect(Object.keys(await first(list('fingerprint')))).toEqual(
      fingerprintKeys,
    );
    expect(Object.keys(await first(list('ip')))).toEqual(ipKeys);
    for (const key of ['first_seen_at', 'last_seen_at']) {
      expect(Number.isInteger(visitor[key])).toBe(true);
    }

    expect(Object.keys(await record('visitor', V1))).toEqual([
      ...visitorKeys,
      'related',
    ]);
    expect((await record('visitor', V1)).related).toEqual({
      fingerprints_total: 1,
      ips_total: 2,
      events_total: 30,
    });
    // Signals only when recorded; risk_reasons always.
    expect(Object.keys(await record('fingerprint', F1))).toEqual([
      ...fingerprintKeys,
      'signals',
      'risk_reasons',
    ]);
    const bare = await record('fingerprint', mockIdentityId('fingerprint', 2));
    expect(Object.keys(bare)).toEqual([...fingerprintKeys, 'risk_reasons']);
    expect(bare.risk_reasons).toEqual([]);
    expect(Object.keys(await record('ip', I1))).toEqual(ipKeys);

    const events = (await related('visitor', V1, 'events').json()) as PageResponse<
      Record<string, unknown>
    >;
    for (const event of events.items) {
      // `referrer` is always there; direct traffic is the empty string.
      expect(Object.keys(event)).toEqual([
        'occurred_at',
        'slug',
        'risk_level',
        'referrer',
      ]);
      expect(Number.isInteger(event.occurred_at)).toBe(true);
    }
    expect(events.items.some((event) => event.referrer === '')).toBe(true);
    expect(Object.keys(await first(related('visitor', V1, 'fingerprints')))).toEqual(
      ['id', 'provider', 'confidence', 'last_seen_at', 'current_risk_level'],
    );
    expect(Object.keys(await first(related('visitor', V1, 'ips')))).toEqual([
      'id',
      'ip_coarse',
      'last_seen_at',
      'current_risk_level',
    ]);
    expect(Object.keys(await first(related('ip', I1, 'visitors')))).toEqual([
      'id',
      'last_seen_at',
      'redirect_count',
      'current_risk_level',
    ]);
    // A regeneration row is the time alone.
    expect(await first(related('fingerprint', F1, 'regenerations'))).toEqual({
      occurred_at: expect.any(Number) as number,
    });
  });

  it('sorts by last_seen_at desc by default and by any allowlisted field', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockIdentity.seed({ visitors: makeVisitorProfiles(4) });
    const ids = async (query: string) =>
      ((await list('visitor', query).json()) as PageResponse<{ id: string }>)
        .items.map((item) => item.id);
    const all = [1, 2, 3, 4].map((index) => mockIdentityId('visitor', index));
    expect(await ids('')).toEqual(all);
    expect(await ids('?sort_by=redirect_count&sort_direction=asc')).toEqual(
      [...all].reverse(),
    );
    expect(await ids('?page=2&page_size=3')).toEqual([all[3]]);
  });

  it.each(['..', 'a/b', 'A'.repeat(32), 'a'.repeat(31), 'ab'.repeat(32)])(
    'refuses the id %s with 400 before anything else is decided',
    async (id) => {
      mockBackend.signIn(READ_ONLY_IDENTITY);
      expect(
        await errorOf(
          identityRecordResponse(
            new Request(`${ORIGIN}/visitor-profiles/x`),
            'visitor',
            id,
          ),
        ),
      ).toEqual([400, 'invalid_request']);
    },
  );

  it('answers 404 for a well-formed unknown id and for an undeclared relation', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockIdentity.seedSample();
    const unknown = mockIdentityId('ip', 99);
    expect(
      await errorOf(
        identityRecordResponse(
          new Request(`${ORIGIN}/ips/${unknown}`),
          'ip',
          unknown,
        ),
      ),
    ).toEqual([404, 'not_found']);
    expect(
      await errorOf(
        identityRelatedResponse(
          new Request(`${ORIGIN}/visitor-profiles/${V1}/regenerations`),
          'visitor',
          V1,
          'regenerations',
        ),
      ),
    ).toEqual([404, 'not_found']);
    // The object and related routes declare no filter and no sort.
    expect(
      await errorOf(
        identityRecordResponse(
          new Request(`${ORIGIN}/visitor-profiles/${V1}?expand=1`),
          'visitor',
          V1,
        ),
      ),
    ).toEqual([400, 'invalid_request']);
    expect(
      await errorOf(
        identityRelatedResponse(
          new Request(`${ORIGIN}/visitor-profiles/${V1}/events?sort_by=slug`),
          'visitor',
          V1,
          'events',
        ),
      ),
    ).toEqual([400, 'invalid_request']);
  });

  it('has its own rate budget, with Retry-After, separate from the read budget', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockBackend.rateLimitReads();
    expect(list('visitor').status).toBe(200);

    mockIdentity.rateLimit(1);
    const refused = list('visitor');
    expect(refused.headers.get('Retry-After')).toBe(
      String(MOCK_IDENTITY_RETRY_AFTER_SECONDS),
    );
    expect(await errorOf(refused)).toEqual([429, 'rate_limited']);
    expect(list('visitor').status).toBe(200);
  });
});
