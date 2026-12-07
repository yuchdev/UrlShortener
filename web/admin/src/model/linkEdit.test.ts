import { describe, expect, it } from 'vitest';

import { makeUrlPair } from '../test/msw/urlPairs';
import {
  buildLinkPatch,
  draftFromUrlPair,
  type LinkEditDraft,
  type LinkEditResult,
} from './linkEdit';
import type { UrlPair } from './urlPairs';

/**
 * The only-changed-fields diff of the edit form (`buildLinkPatch`): what
 * counts as a change for each field, and what is then sent. The server
 * REPLACES every field that is present, so a changed field is always sent
 * whole and an unchanged one is never sent.
 */

const NOW = Date.UTC(2026, 11, 2);
const EXPIRY = '2027-01-31T00:00:00Z';

const pair = makeUrlPair(1, {
  tags: ['alpha', 'beta', 'gamma'],
  metadata: { owner: 'ops', tier: 'gold' },
  campaign: { name: 'spring', source: 'mail' },
  expires_at: EXPIRY,
});

const UNCHANGED: LinkEditResult = { errors: {}, patch: {}, submittable: false };

function diff(
  change: Partial<LinkEditDraft> | ((draft: LinkEditDraft) => LinkEditDraft),
  of: UrlPair = pair,
): LinkEditResult {
  const draft = draftFromUrlPair(of);
  return buildLinkPatch(
    of,
    typeof change === 'function' ? change(draft) : { ...draft, ...change },
    NOW,
  );
}

function campaignOf(
  fields: Partial<LinkEditDraft['campaign']>,
  of: UrlPair = pair,
): Partial<LinkEditDraft> {
  return { campaign: { ...draftFromUrlPair(of).campaign, ...fields } };
}

describe('buildLinkPatch: tags', () => {
  it('treats the same tags in a different order as no change', () => {
    // Tags are a set: order is not significant.
    expect(diff({ tags: 'gamma, alpha, beta' })).toStrictEqual(UNCHANGED);
    expect(diff({ tags: 'beta,gamma,alpha' })).toStrictEqual(UNCHANGED);
  });

  it('sends the whole list, in the order typed, when the set changes', () => {
    const added = diff({ tags: 'gamma, alpha, delta, beta' });
    expect(added.patch).toStrictEqual({
      tags: ['gamma', 'alpha', 'delta', 'beta'],
    });
    expect(added.submittable).toBe(true);
    expect(diff({ tags: 'alpha, gamma' }).patch).toStrictEqual({
      tags: ['alpha', 'gamma'],
    });
    expect(diff({ tags: 'alpha, beta, delta' }).patch).toStrictEqual({
      tags: ['alpha', 'beta', 'delta'],
    });
  });

  it('sends an empty list when every tag is removed', () => {
    for (const text of ['', '   ', ' , ,']) {
      expect(diff({ tags: text }).patch).toStrictEqual({ tags: [] });
    }
    // Nothing to remove on a link without tags.
    const bare = { ...pair, tags: [] };
    expect(diff({ tags: ' , ' }, bare)).toStrictEqual(UNCHANGED);
  });

  it('keeps a repeated tag once: repeating is not a change', () => {
    expect(diff({ tags: 'alpha, beta, alpha, gamma, beta' })).toStrictEqual(
      UNCHANGED,
    );
    expect(diff({ tags: 'alpha, alpha, delta, delta' }).patch).toStrictEqual({
      tags: ['alpha', 'delta'],
    });
  });

  it('ignores blanks around tags and empty segments', () => {
    expect(diff({ tags: '  alpha ,beta,, gamma , ' })).toStrictEqual(UNCHANGED);
    expect(diff({ tags: ' alpha ,  delta ' }).patch).toStrictEqual({
      tags: ['alpha', 'delta'],
    });
  });

  it('compares tags exactly: another case is another tag', () => {
    expect(diff({ tags: 'Alpha, beta, gamma' }).patch).toStrictEqual({
      tags: ['Alpha', 'beta', 'gamma'],
    });
  });

  it('does not report a link whose stored tags repeat as changed', () => {
    // Defect found by this test: an untouched form used to offer a save.
    const repeated = { ...pair, tags: ['alpha', 'beta', 'alpha'] };
    expect(diff({}, repeated)).toStrictEqual(UNCHANGED);
    expect(diff({ tags: 'beta, alpha' }, repeated)).toStrictEqual(UNCHANGED);
    expect(diff({ tags: 'beta' }, repeated).patch).toStrictEqual({
      tags: ['beta'],
    });
  });
});

describe('buildLinkPatch: metadata', () => {
  it('sends the whole map when a key is added', () => {
    const result = diff({ metadata: 'owner=ops\ntier=gold\nregion=eu' });
    expect(result.patch).toStrictEqual({
      metadata: { owner: 'ops', tier: 'gold', region: 'eu' },
    });
    expect(result.submittable).toBe(true);
  });

  it('sends the whole map when a key is removed', () => {
    expect(diff({ metadata: 'owner=ops' }).patch).toStrictEqual({
      metadata: { owner: 'ops' },
    });
    expect(diff({ metadata: '' }).patch).toStrictEqual({ metadata: {} });
  });

  it('sends the whole map when a value changes', () => {
    expect(diff({ metadata: 'owner=ops\ntier=silver' }).patch).toStrictEqual({
      metadata: { owner: 'ops', tier: 'silver' },
    });
    // To an empty value: still the key, with ''.
    expect(diff({ metadata: 'owner=ops\ntier=' }).patch).toStrictEqual({
      metadata: { owner: 'ops', tier: '' },
    });
  });

  it('sends the whole map when a key is renamed (same number of entries)', () => {
    expect(diff({ metadata: 'owner=ops\nlevel=gold' }).patch).toStrictEqual({
      metadata: { owner: 'ops', level: 'gold' },
    });
  });

  it('treats the same content in another line order as no change', () => {
    expect(diff({ metadata: 'tier=gold\nowner=ops' })).toStrictEqual(UNCHANGED);
    // The link's own key order does not matter either.
    const reversed = { ...pair, metadata: { tier: 'gold', owner: 'ops' } };
    expect(diff({ metadata: 'owner=ops\ntier=gold' }, reversed)).toStrictEqual(
      UNCHANGED,
    );
  });

  it('ignores blank lines and blanks around keys and values', () => {
    expect(
      diff({ metadata: '\n  owner = ops  \n\n tier=gold \n' }),
    ).toStrictEqual(UNCHANGED);
  });

  it('handles keys named like object built-ins as ordinary keys', () => {
    const result = diff({
      metadata: 'owner=ops\ntier=gold\nconstructor=x\ntoString=y',
    });
    expect(Object.keys(result.patch.metadata ?? {}).sort()).toEqual([
      'constructor',
      'owner',
      'tier',
      'toString',
    ]);
    // Swapping one key for a built-in name of equal count is a change.
    expect(
      Object.keys(
        diff({ metadata: 'owner=ops\nconstructor=gold' }).patch.metadata ?? {},
      ).sort(),
    ).toEqual(['constructor', 'owner']);
    const odd = { ...pair, metadata: { constructor: 'x', valueOf: 'y' } };
    expect(diff({}, odd)).toStrictEqual(UNCHANGED);
    expect(diff({ metadata: 'valueOf=y\nconstructor=x' }, odd)).toStrictEqual(
      UNCHANGED,
    );
  });
});

describe('buildLinkPatch: campaign', () => {
  it('clears with null when every field of an existing campaign is blanked', () => {
    const result = diff(campaignOf({ name: '', source: '  ' }));
    expect(result.patch).toStrictEqual({ campaign: null });
    expect(result.submittable).toBe(true);
  });

  it('sends an object for a link that had no campaign', () => {
    const bare = { ...pair, campaign: null };
    expect(diff({}, bare)).toStrictEqual(UNCHANGED);
    expect(diff(campaignOf({ medium: 'email' }, bare), bare).patch).toStrictEqual(
      { campaign: { medium: 'email' } },
    );
  });

  it('sends the WHOLE campaign when a single sub-field changes', () => {
    // "Present replaces": the changed field alone would erase the rest.
    expect(diff(campaignOf({ source: 'ads' })).patch).toStrictEqual({
      campaign: { name: 'spring', source: 'ads' },
    });
    expect(diff(campaignOf({ term: 'shoes' })).patch).toStrictEqual({
      campaign: { name: 'spring', source: 'mail', term: 'shoes' },
    });
  });

  it('sends the whole campaign without a sub-field that was blanked', () => {
    const result = diff(campaignOf({ source: '' }));
    expect(result.patch).toStrictEqual({ campaign: { name: 'spring' } });
    expect(Object.keys(result.patch.campaign ?? {})).toEqual(['name']);
  });

  it('sends every field, trimmed, when all six are set', () => {
    expect(
      diff(
        campaignOf({
          medium: ' email ',
          term: 't',
          content: 'c',
          id: ' 42',
        }),
      ).patch,
    ).toStrictEqual({
      campaign: {
        name: 'spring',
        source: 'mail',
        medium: 'email',
        term: 't',
        content: 'c',
        id: '42',
      },
    });
  });

  it('treats blanks typed around a value as no change', () => {
    expect(
      diff(campaignOf({ name: '  spring ', medium: '   ' })),
    ).toStrictEqual(UNCHANGED);
  });

  it('does not report a stored value with blanks around it as changed', () => {
    // Defect found by this test: the server does not trim campaign
    // fields, and an untouched form on such a link used to offer a save.
    const padded = { ...pair, campaign: { name: ' spring ', source: 'mail' } };
    expect(diff({}, padded)).toStrictEqual(UNCHANGED);
    // Another field changes: the whole campaign goes, values trimmed.
    expect(
      diff(campaignOf({ source: 'ads' }, padded), padded).patch,
    ).toStrictEqual({ campaign: { name: 'spring', source: 'ads' } });
  });

  it('treats an empty stored campaign and an all-blank draft as no change', () => {
    for (const campaign of [{}, { name: '' }]) {
      expect(diff({}, { ...pair, campaign })).toStrictEqual(UNCHANGED);
    }
  });
});

describe('buildLinkPatch: expiry', () => {
  const never = { ...pair, expires_at: null };

  it('keep sends nothing, whatever the text field holds', () => {
    expect(diff({ expiryMode: 'keep' })).toStrictEqual(UNCHANGED);
    expect(
      diff({ expiryMode: 'keep', expiresAt: '2030-01-01T00:00:00Z' }),
    ).toStrictEqual(UNCHANGED);
    expect(diff({ expiryMode: 'keep', expiresAt: 'not a date' })).toStrictEqual(
      UNCHANGED,
    );
    expect(diff({ expiryMode: 'keep' }, never)).toStrictEqual(UNCHANGED);
  });

  it('set sends a new moment, and nothing for the moment the link has', () => {
    expect(
      diff({ expiryMode: 'set', expiresAt: '2028-06-01T12:00:00Z' }).patch,
    ).toStrictEqual({ expires_at: '2028-06-01T12:00:00Z' });
    expect(
      diff({ expiryMode: 'set', expiresAt: ' 2028-06-01T12:00:00Z ' }, never)
        .patch,
    ).toStrictEqual({ expires_at: '2028-06-01T12:00:00Z' });
    // The prefilled value, and the same moment written with a fraction.
    expect(diff({ expiryMode: 'set' })).toStrictEqual(UNCHANGED);
    expect(
      diff({ expiryMode: 'set', expiresAt: '2027-01-31T00:00:00.000Z' }),
    ).toStrictEqual(UNCHANGED);
  });

  it('set with an invalid or past moment is an error and sends no expiry', () => {
    for (const expiresAt of [
      '',
      '2027-01-31',
      '2027-02-30T00:00:00Z',
      '2020-01-01T00:00:00Z',
    ]) {
      const result = diff({ expiryMode: 'set', expiresAt, tags: 'alpha' });
      expect(result.errors.expiresAt).toBeDefined();
      expect('expires_at' in result.patch).toBe(false);
      expect(result.submittable).toBe(false);
    }
  });

  it('clear sends null for a link with an expiry and nothing without one', () => {
    const result = diff({ expiryMode: 'clear' });
    expect(result.patch).toStrictEqual({ expires_at: null });
    expect(result.submittable).toBe(true);
    // The text field is not consulted.
    expect(
      diff({ expiryMode: 'clear', expiresAt: 'not a date' }).patch,
    ).toStrictEqual({ expires_at: null });
    expect(diff({ expiryMode: 'clear' }, never)).toStrictEqual(UNCHANGED);
  });
});

describe('buildLinkPatch: combined', () => {
  it('is not submittable when every field is rewritten to the same content', () => {
    const result = diff({
      tags: ' gamma, beta ,alpha, beta',
      metadata: 'tier = gold\n\nowner=ops',
      campaign: {
        ...draftFromUrlPair(pair).campaign,
        name: ' spring',
        source: 'mail ',
      },
      expiryMode: 'set',
      expiresAt: '2027-01-31T00:00:00.0Z',
    });
    expect(result).toStrictEqual(UNCHANGED);
    expect(JSON.stringify(result.patch)).toBe('{}');
  });

  it('holds exactly the fields that changed', () => {
    const one = diff({ tags: 'gamma, beta ,alpha', metadata: 'owner=dev' });
    expect(Object.keys(one.patch)).toEqual(['metadata']);

    const all = diff({
      tags: 'alpha',
      metadata: 'owner=dev',
      ...campaignOf({ name: 'summer' }),
      expiryMode: 'clear',
    });
    expect(all.patch).toStrictEqual({
      tags: ['alpha'],
      metadata: { owner: 'dev' },
      campaign: { name: 'summer', source: 'mail' },
      expires_at: null,
    });
    expect(all.submittable).toBe(true);
    // Exactly as it goes on the wire: no key with an undefined value.
    expect(JSON.parse(JSON.stringify(all.patch))).toStrictEqual(all.patch);
  });

  it('is not submittable when one field changed and another is invalid', () => {
    const result = diff({ tags: 'alpha', metadata: 'no separator' });
    expect(result.patch).toStrictEqual({ tags: ['alpha'] });
    expect(Object.keys(result.errors)).toEqual(['metadata']);
    expect(result.submittable).toBe(false);
  });

  it('does not mutate the link or the draft', () => {
    const frozen = structuredClone(pair);
    const draft = draftFromUrlPair(pair);
    const before = structuredClone(draft);
    buildLinkPatch(pair, { ...draft, tags: 'x', metadata: 'a=b' }, NOW);
    expect(pair).toStrictEqual(frozen);
    expect(draft).toStrictEqual(before);
  });
});
