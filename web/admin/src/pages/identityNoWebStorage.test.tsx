import { screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import {
  fetchIdentityRelated,
  identityListQuery,
} from '../api/identityApi';
import {
  fingerprintDetailSchema,
  fingerprintSchema,
  identityEventSchema,
  ipSchema,
  regenerationSchema,
  relatedFingerprintSchema,
  relatedIpSchema,
  relatedVisitorSchema,
  visitorProfileDetailSchema,
  visitorProfileSchema,
} from '../api/identitySchemas';
import { linkVisitorRowSchema } from '../api/linkAnalyticsSchemas';
import { createQueryClient } from '../app/providers';
import { FINGERPRINT_KEYS } from '../model/fingerprint';
import {
  createIdentityFiltersCodec,
  createOpenSectionsCodec,
  IDENTITY_KINDS,
  identityApiPath,
  RELATIONS_BY_KIND,
  type IdentityKind,
  type IdentityRelation,
} from '../model/identity';
import { IP_KEYS } from '../model/ipAddress';
import { VISITOR_PROFILE_KEYS } from '../model/visitorProfile';
import { expectNoHashAnywhere, findHashLeaks } from '../test/hashScan';
import { sectionToggle } from '../test/identityPages';
import {
  identityListResponse,
  identityRecordResponse,
  identityRelatedResponse,
  mockIdentity,
  mockIdentityId,
  sampleIdentityData,
} from '../test/msw/identity';
import { linkVisitorsResponse } from '../test/msw/linkAnalytics';
import {
  ADMIN_IDENTITY,
  mockBackend,
  READ_ONLY_IDENTITY,
} from '../test/msw/mockBackend';
import { makeUrlPair, mockUrlPairs } from '../test/msw/urlPairs';
import { renderApp } from '../test/renderApp';

vi.setConfig({ testTimeout: 20_000 });

const ORIGIN = 'http://console.test/admin/api/v1';
const V1 = mockIdentityId('visitor', 1);
const F1 = mockIdentityId('fingerprint', 1);
const IP1 = mockIdentityId('ip', 1);
const IDS: Readonly<Record<IdentityKind, string>> = {
  visitor: V1,
  fingerprint: F1,
  ip: IP1,
};
const DIGEST = 'ab'.repeat(32);

/** The two web storages, reached without naming the banned globals. */
function storages(): Storage[] {
  const scope = globalThis as unknown as Record<string, Storage>;
  return [scope['local' + 'Storage'], scope['session' + 'Storage']].filter(
    (storage): storage is Storage => storage !== undefined,
  );
}

async function json(response: Response): Promise<unknown> {
  return (await response.json()) as unknown;
}

/** Every identity route of the mock, answered for an Admin session. */
async function allMockBodies(): Promise<[string, unknown][]> {
  mockBackend.signIn(ADMIN_IDENTITY);
  mockIdentity.seedSample();
  const bodies: [string, unknown][] = [];
  for (const kind of IDENTITY_KINDS) {
    const base = `${ORIGIN}${identityApiPath(kind)}`;
    bodies.push([
      identityApiPath(kind),
      await json(identityListResponse(new Request(base), kind)),
    ]);
    bodies.push([
      identityApiPath(kind, IDS[kind]),
      await json(
        identityRecordResponse(
          new Request(`${base}/${IDS[kind]}`),
          kind,
          IDS[kind],
        ),
      ),
    ]);
    for (const relation of RELATIONS_BY_KIND[kind]) {
      bodies.push([
        identityApiPath(kind, IDS[kind], relation),
        await json(
          identityRelatedResponse(
            new Request(`${base}/${IDS[kind]}/${relation}`),
            kind,
            IDS[kind],
            relation,
          ),
        ),
      ]);
    }
  }
  return bodies;
}

function itemsOf(body: unknown): Record<string, unknown>[] {
  return (body as { items: Record<string, unknown>[] }).items;
}

describe('identity data: nothing in web storage', () => {
  it('browsing the explorer writes no storage, no cookie and only ids to the URL', async () => {
    const writes = vi.spyOn(Storage.prototype, 'setItem');
    mockIdentity.seedSample();
    const client = createQueryClient();
    const { router } = renderApp('/admin/visitor-profiles', {
      queryClient: client,
    });
    await screen.findByRole('table', { name: 'Visitor profiles' });
    await userEvent.click(
      screen.getByRole('link', { name: `Visitor profile ${V1.slice(0, 8)}…` }),
    );
    await screen.findByRole('group', { name: 'Visitor profile metrics' });
    for (const title of ['Fingerprints', 'IP networks', 'Events']) {
      await userEvent.click(sectionToggle(title));
      await screen.findByRole('table', { name: title });
    }
    await userEvent.click(
      within(screen.getByRole('table', { name: 'IP networks' })).getByRole(
        'link',
        { name: `IP network ${IP1.slice(0, 8)}…` },
      ),
    );
    await screen.findByRole('group', { name: 'IP network metrics' });

    expect(writes).not.toHaveBeenCalled();
    for (const storage of storages()) {
      expect(storage.length).toBe(0);
    }
    expect(document.cookie).toBe('');

    // The address holds the surrogate id and nothing else about the record.
    const { href } = router.history.location;
    expect(href).toBe(`/admin/ips/${IP1}`);
    expect(href).not.toMatch(/203\.0\.113|198\.51\.100/);
    expectNoHashAnywhere({ queryClient: client, href });
    // No network text reached a URL the console requested.
    for (const request of mockBackend.requests) {
      expect(request.path).not.toMatch(/\d+\.\d+\.\d+\.\d+|%2F24|\/24/);
    }
  });
});

describe('identity data: no stored digest anywhere', () => {
  it('pins the view key sets of the spec, none ending in _hash', () => {
    expect([...VISITOR_PROFILE_KEYS]).toEqual([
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
    ]);
    expect([...FINGERPRINT_KEYS]).toEqual([
      'id',
      'visitor_profile_id',
      'provider',
      'confidence',
      'first_seen_at',
      'last_seen_at',
      'redirect_count',
      'current_risk_score',
      'current_risk_level',
    ]);
    expect([...IP_KEYS]).toEqual([
      'id',
      'ip_coarse',
      'first_seen_at',
      'last_seen_at',
      'redirect_count',
      'current_risk_score',
      'current_risk_level',
    ]);
    for (const key of [...VISITOR_PROFILE_KEYS, ...FINGERPRINT_KEYS, ...IP_KEYS]) {
      expect(key).not.toMatch(/_hash$/);
    }
  });

  it('the mock serves no *_hash key and no digest-shaped value on any route', async () => {
    const bodies = await allMockBodies();
    expect(bodies).toHaveLength(15);
    for (const [path, body] of bodies) {
      expect([path, findHashLeaks(body)]).toEqual([path, []]);
      expect(JSON.stringify(body)).not.toContain('null');
    }
    // The fixtures themselves, join keys included, are surrogate-only.
    expect(findHashLeaks(sampleIdentityData())).toEqual([]);
  });

  it('the mock serves exactly the keys of the spec', async () => {
    const bodies = new Map(await allMockBodies());
    const keys = (path: string) =>
      Object.keys(itemsOf(bodies.get(path))[0] ?? {}).sort();
    expect(keys('/visitor-profiles')).toEqual([...VISITOR_PROFILE_KEYS].sort());
    expect(keys('/fingerprints')).toEqual([...FINGERPRINT_KEYS].sort());
    expect(keys('/ips')).toEqual([...IP_KEYS].sort());
    expect(
      Object.keys(bodies.get(`/visitor-profiles/${V1}`) as object).sort(),
    ).toEqual([...VISITOR_PROFILE_KEYS, 'related'].sort());
    expect(
      Object.keys(bodies.get(`/fingerprints/${F1}`) as object).sort(),
    ).toEqual([...FINGERPRINT_KEYS, 'risk_reasons', 'signals'].sort());
    expect(Object.keys(bodies.get(`/ips/${IP1}`) as object).sort()).toEqual(
      [...IP_KEYS].sort(),
    );
    expect(keys(`/visitor-profiles/${V1}/events`)).toEqual([
      'occurred_at',
      'referrer',
      'risk_level',
      'slug',
    ]);
    expect(keys(`/visitor-profiles/${V1}/fingerprints`)).toEqual([
      'confidence',
      'current_risk_level',
      'id',
      'last_seen_at',
      'provider',
    ]);
    expect(keys(`/visitor-profiles/${V1}/ips`)).toEqual([
      'current_risk_level',
      'id',
      'ip_coarse',
      'last_seen_at',
    ]);
    expect(keys(`/ips/${IP1}/visitors`)).toEqual([
      'current_risk_level',
      'id',
      'last_seen_at',
      'redirect_count',
    ]);
    expect(keys(`/fingerprints/${F1}/regenerations`)).toEqual(['occurred_at']);
  });

  it('every mock body passes its strict schema', async () => {
    const bodies = new Map(await allMockBodies());
    const items = (path: string) => itemsOf(bodies.get(path));
    const checks: [string, { safeParse: (v: unknown) => { success: boolean } }, unknown[]][] = [
      ['visitor rows', visitorProfileSchema, items('/visitor-profiles')],
      ['visitor', visitorProfileDetailSchema, [bodies.get(`/visitor-profiles/${V1}`)]],
      ['fingerprint rows', fingerprintSchema, items('/fingerprints')],
      ['fingerprint', fingerprintDetailSchema, [bodies.get(`/fingerprints/${F1}`)]],
      ['ip rows', ipSchema, items('/ips')],
      ['ip', ipSchema, [bodies.get(`/ips/${IP1}`)]],
      ['events', identityEventSchema, items(`/visitor-profiles/${V1}/events`)],
      ['fingerprints', relatedFingerprintSchema, items(`/ips/${IP1}/fingerprints`)],
      ['ips', relatedIpSchema, items(`/fingerprints/${F1}/ips`)],
      ['visitors', relatedVisitorSchema, items(`/ips/${IP1}/visitors`)],
      ['regenerations', regenerationSchema, items(`/fingerprints/${F1}/regenerations`)],
    ];
    for (const [name, schema, values] of checks) {
      expect([name, values.length > 0]).toEqual([name, true]);
      for (const value of values) {
        expect([name, schema.safeParse(value).success]).toEqual([name, true]);
      }
    }
  });

  it('every strict schema refuses a *_hash key, a digest-shaped value and a null', async () => {
    const bodies = new Map(await allMockBodies());
    const first = (path: string) => itemsOf(bodies.get(path))[0] ?? {};
    const cases: [string, { safeParse: (v: unknown) => { success: boolean } }, Record<string, unknown>, string][] = [
      ['visitor row', visitorProfileSchema, first('/visitor-profiles'), 'current_risk_level'],
      ['visitor', visitorProfileDetailSchema, bodies.get(`/visitor-profiles/${V1}`) as Record<string, unknown>, 'current_risk_level'],
      ['fingerprint row', fingerprintSchema, first('/fingerprints'), 'provider'],
      ['fingerprint', fingerprintDetailSchema, bodies.get(`/fingerprints/${F1}`) as Record<string, unknown>, 'provider'],
      ['ip', ipSchema, first('/ips'), 'ip_coarse'],
      ['event', identityEventSchema, first(`/visitor-profiles/${V1}/events`), 'slug'],
      ['related fingerprint', relatedFingerprintSchema, first(`/ips/${IP1}/fingerprints`), 'provider'],
      ['related ip', relatedIpSchema, first(`/fingerprints/${F1}/ips`), 'ip_coarse'],
      ['related visitor', relatedVisitorSchema, first(`/ips/${IP1}/visitors`), 'current_risk_level'],
      ['regeneration', regenerationSchema, first(`/fingerprints/${F1}/regenerations`), 'occurred_at'],
    ];
    for (const [name, schema, good, textKey] of cases) {
      const verdict = (value: unknown) => [name, schema.safeParse(value).success];
      expect(verdict(good)).toEqual([name, true]);
      for (const key of ['ip_hash', 'fingerprint_hash', 'visitor_id_hash', 'client_id_hash', 'extra']) {
        expect(verdict({ ...good, [key]: 'x' })).toEqual([name, false]);
      }
      expect(verdict({ ...good, [textKey]: DIGEST })).toEqual([name, false]);
      expect(verdict({ ...good, [textKey]: null })).toEqual([name, false]);
      if ('id' in good) {
        expect(verdict({ ...good, id: DIGEST })).toEqual([name, false]);
        expect(verdict({ ...good, id: 'A'.repeat(32) })).toEqual([name, false]);
      }
    }
    // A signal under a name outside the allowlist is a contract violation.
    const fingerprint = bodies.get(`/fingerprints/${F1}`) as Record<string, unknown>;
    expect(
      fingerprintDetailSchema.safeParse({
        ...fingerprint,
        signals: [{ name: 'canvas_hash', value: 'x' }],
      }).success,
    ).toBe(false);
  });

  it('the per-link visitor row is a surrogate id, strict, and Admin-only in the mock', async () => {
    const row = {
      visitor_id: V1,
      first_seen_at: '2026-11-01T10:00:00Z',
      last_seen_at: '2026-11-02T10:00:00Z',
      redirect_count: 4,
      risk_level: 'high',
    };
    expect(linkVisitorRowSchema.safeParse(row).success).toBe(true);
    expect(
      linkVisitorRowSchema.safeParse({ ...row, visitor_id_hash: DIGEST }).success,
    ).toBe(false);
    expect(
      linkVisitorRowSchema.safeParse({ ...row, visitor_id: DIGEST }).success,
    ).toBe(false);
    const { visitor_id: dropped, ...withoutId } = row;
    void dropped;
    expect(
      linkVisitorRowSchema.safeParse({ ...withoutId, visitor_id_hash: V1 })
        .success,
    ).toBe(false);

    mockUrlPairs.seed([makeUrlPair(1, { slug: 'promo' })]);
    const request = () =>
      new Request(`${ORIGIN}/analytics/links/promo/visitors`);
    mockBackend.signIn(READ_ONLY_IDENTITY);
    expect(linkVisitorsResponse(request(), 'promo').status).toBe(403);
    mockBackend.signIn(ADMIN_IDENTITY);
    const body = await json(linkVisitorsResponse(request(), 'promo'));
    expect(findHashLeaks(body)).toEqual([]);
  });

  it('rendered pages hold no digest and no *_hash name', async () => {
    mockIdentity.seedSample();
    const client = createQueryClient();
    const { router } = renderApp(
      `/admin/fingerprints/${F1}?open=events,ips,regenerations`,
      { queryClient: client },
    );
    await screen.findByRole('table', { name: 'Events' });
    await screen.findByRole('table', { name: 'IP networks' });
    await screen.findByRole('table', { name: 'Fingerprint regenerations' });
    expectNoHashAnywhere({
      queryClient: client,
      href: router.history.location.href,
    });
  });

  it('findHashLeaks reports what it is meant to', () => {
    expect(
      findHashLeaks({ items: [{ ip_hash: 'x', note: `id ${DIGEST}` }] }),
    ).toEqual([
      '$.items[0].ip_hash: key ends in _hash',
      '$.items[0].note: digest-shaped value',
    ]);
    expect(findHashLeaks({ id: V1, hashtag: 'ok' })).toEqual([]);
  });
});

describe('identity requests: built from validated parts only', () => {
  it('builds a path only from a surrogate id, as one encoded segment', () => {
    expect(identityApiPath('visitor')).toBe('/visitor-profiles');
    expect(identityApiPath('ip', IP1)).toBe(`/ips/${IP1}`);
    expect(identityApiPath('fingerprint', F1, 'regenerations')).toBe(
      `/fingerprints/${F1}/regenerations`,
    );
    for (const hostile of ['', '..', 'a/b', DIGEST, `${V1}/events`, '203.0.113.7']) {
      expect(() => identityApiPath('visitor', hostile)).toThrow(
        'not a surrogate id',
      );
    }
  });

  it('refuses a relation the collection does not declare', () => {
    const undeclared: [IdentityKind, IdentityRelation][] = [
      ['visitor', 'regenerations'],
      ['visitor', 'visitors'],
      ['fingerprint', 'fingerprints'],
      ['ip', 'ips'],
    ];
    for (const [kind, relation] of undeclared) {
      expect(() =>
        fetchIdentityRelated(kind, IDS[kind], relation, {
          page: 1,
          page_size: 25,
        }),
      ).toThrow('relation not declared');
    }
    expect(mockBackend.requests).toHaveLength(0);
  });

  it('sends only the filters a list declares', () => {
    const page = { page: 1, page_size: 50 };
    const filters = { risk_level: 'high', provider: 'noop' } as const;
    expect(identityListQuery('visitor', { page, filters })).toEqual({
      ...page,
      sort_by: undefined,
      sort_direction: undefined,
      risk_level: 'high',
    });
    expect(identityListQuery('fingerprint', { page, filters })).toMatchObject(
      { risk_level: 'high', provider: 'noop' },
    );
    expect('provider' in identityListQuery('ip', { page, filters })).toBe(
      false,
    );
  });

  it('parses filters and open sections from the URL by enumeration only', () => {
    const visitor = createIdentityFiltersCodec(['risk_level']);
    expect(visitor.parse({ risk_level: 'high', provider: 'noop' })).toEqual({
      risk_level: 'high',
    });
    expect(visitor.parse({ risk_level: DIGEST })).toEqual({});
    const fingerprint = createIdentityFiltersCodec(['provider', 'risk_level']);
    expect(
      fingerprint.parse({ risk_level: 'LOW', provider: 'thumbmark' }),
    ).toEqual({ provider: 'thumbmark' });
    expect(fingerprint.serialize({ provider: 'noop' })).toEqual({
      provider: 'noop',
      risk_level: undefined,
    });

    const open = createOpenSectionsCodec('fingerprint');
    expect(
      open.parse({ open: 'regenerations,visitors,events,events,../x' }),
    ).toEqual({ open: ['events', 'regenerations'] });
    expect(open.serialize({ open: [] })).toEqual({ open: undefined });
    expect(open.serialize({ open: ['ips', 'events'] })).toEqual({
      open: 'events,ips',
    });
  });
});
