import { hasHiddenCharacters } from './displayText';
import type { UrlPair, UrlPairCampaign } from './urlPairs';

/**
 * Edit model of a URL pair: the limits `link.update` enforces, the form
 * draft, its validation, and the PATCH body holding only what changed.
 *
 * The limits mirror the server (`validateTags` / `validateMetadata` /
 * `validateCampaign` in `src/core/utils.cpp`, duplicated in
 * `src/app/link_record_codec.cpp`); lengths are UTF-8 bytes. The server
 * stays the authority: this only spares a round trip.
 */
export const LINK_EDIT_LIMITS = {
  /** Most tags on one link. */
  maxTags: 20,
  /** Longest tag, in bytes. */
  maxTagBytes: 32,
  /** Most metadata entries. */
  maxMetadataEntries: 50,
  /** Longest metadata key, in bytes (at least one). */
  maxMetadataKeyBytes: 64,
  /** Longest metadata value, in bytes. */
  maxMetadataValueBytes: 512,
  /** Longest campaign field, in bytes. */
  maxCampaignFieldBytes: 128,
} as const;

/** Characters of a tag: ASCII letters, digits, `:`, `-`, `_`. */
export const TAG_PATTERN = /^[A-Za-z0-9:_-]+$/;

/** The campaign fields, in form order. */
export const CAMPAIGN_FIELDS = [
  'name',
  'source',
  'medium',
  'term',
  'content',
  'id',
] as const satisfies readonly (keyof UrlPairCampaign)[];

/** A campaign field. */
export type CampaignField = (typeof CAMPAIGN_FIELDS)[number];

/**
 * What to do with the expiry: leave it, set a new moment, or remove it
 * (`clear` is only offered for a link that has one).
 */
export type ExpiryMode = 'keep' | 'set' | 'clear';

/** The edit form's state: text exactly as typed. */
export interface LinkEditDraft {
  /** Comma-separated tags. */
  tags: string;
  /** One `key=value` per line. */
  metadata: string;
  /** Campaign fields; all blank means "no campaign". */
  campaign: Record<CampaignField, string>;
  /** Expiry action. */
  expiryMode: ExpiryMode;
  /** New expiry, RFC 3339 UTC (`2027-01-31T00:00:00Z`); used by `set`. */
  expiresAt: string;
}

/** The fields `PATCH /url-pairs/{slug}` accepts (`link.update`). */
export interface LinkUpdatePatch {
  /** Enable or disable. */
  enabled?: boolean;
  /** New expiry, or `null` to clear it. */
  expires_at?: string | null;
  /** Replaces the whole tag list. */
  tags?: string[];
  /** Replaces the whole metadata map. */
  metadata?: Record<string, string>;
  /** Replaces the campaign, or `null` to clear it. */
  campaign?: UrlPairCampaign | null;
}

/** A form field that can carry an error. */
export type LinkEditField =
  | 'tags'
  | 'metadata'
  | 'expiresAt'
  | `campaign.${CampaignField}`;

/** Outcome of checking a draft against the link it edits. */
export interface LinkEditResult {
  /** Message per invalid field; empty when the draft is valid. */
  errors: Partial<Record<LinkEditField, string>>;
  /**
   * The PATCH body: only fields whose value differs from the link. Empty
   * when nothing changed. Meaningful only without errors.
   */
  patch: LinkUpdatePatch;
  /** `true` when there is no error and at least one change. */
  submittable: boolean;
}

const encoder = new TextEncoder();

function byteLength(text: string): number {
  return encoder.encode(text).length;
}

/**
 * Parses and checks a tag list.
 *
 * @param text Comma-separated tags; blanks around a tag and empty segments
 *   are ignored, repeated tags are kept once (as the server does).
 * @returns The tags, or the first rule broken: more than 20 tags, a tag
 *   over 32 bytes, or a character outside `A-Z a-z 0-9 : - _`.
 */
export function parseTags(
  text: string,
): { ok: true; value: string[] } | { ok: false; message: string } {
  const tags = [
    ...new Set(
      text
        .split(',')
        .map((tag) => tag.trim())
        .filter((tag) => tag !== ''),
    ),
  ];
  if (tags.length > LINK_EDIT_LIMITS.maxTags) {
    return {
      ok: false,
      message: `At most ${String(LINK_EDIT_LIMITS.maxTags)} tags.`,
    };
  }
  for (const tag of tags) {
    if (!TAG_PATTERN.test(tag)) {
      return {
        ok: false,
        message: 'Tags may hold letters, digits, ":", "-" and "_" only.',
      };
    }
    if (byteLength(tag) > LINK_EDIT_LIMITS.maxTagBytes) {
      return {
        ok: false,
        message: `A tag is at most ${String(LINK_EDIT_LIMITS.maxTagBytes)} characters.`,
      };
    }
  }
  return { ok: true, value: tags };
}

/**
 * Parses and checks metadata.
 *
 * @param text One `key=value` per line; blank lines are ignored, blanks
 *   around key and value are dropped, the value may contain `=`.
 * @returns The map, or the first rule broken: a line without `=`, an empty
 *   or repeated key, a key over 64 bytes, a value over 512 bytes, a control
 *   or invisible character, or more than 50 entries.
 */
export function parseMetadata(
  text: string,
):
  | { ok: true; value: Record<string, string> }
  | { ok: false; message: string } {
  const entries = new Map<string, string>();
  const lines = text.split('\n').filter((line) => line.trim() !== '');
  for (const [index, line] of lines.entries()) {
    const where = `Line ${String(index + 1)}`;
    const separator = line.indexOf('=');
    if (separator < 0) {
      return { ok: false, message: `${where}: write key=value.` };
    }
    const key = line.slice(0, separator).trim();
    const value = line.slice(separator + 1).trim();
    if (key === '') {
      return { ok: false, message: `${where}: the key is empty.` };
    }
    if (hasHiddenCharacters(key) || hasHiddenCharacters(value)) {
      return {
        ok: false,
        message: `${where}: control characters are not allowed.`,
      };
    }
    if (byteLength(key) > LINK_EDIT_LIMITS.maxMetadataKeyBytes) {
      return {
        ok: false,
        message: `${where}: a key is at most ${String(LINK_EDIT_LIMITS.maxMetadataKeyBytes)} bytes.`,
      };
    }
    if (byteLength(value) > LINK_EDIT_LIMITS.maxMetadataValueBytes) {
      return {
        ok: false,
        message: `${where}: a value is at most ${String(LINK_EDIT_LIMITS.maxMetadataValueBytes)} bytes.`,
      };
    }
    if (entries.has(key)) {
      return { ok: false, message: `${where}: the key "${key}" is repeated.` };
    }
    entries.set(key, value);
  }
  if (entries.size > LINK_EDIT_LIMITS.maxMetadataEntries) {
    return {
      ok: false,
      message: `At most ${String(LINK_EDIT_LIMITS.maxMetadataEntries)} entries.`,
    };
  }
  return { ok: true, value: Object.fromEntries(entries) };
}

/**
 * Checks one campaign field.
 *
 * @param text The field as typed.
 * @returns A message when it is over 128 bytes or holds a control or
 *   invisible character; otherwise `undefined`.
 */
export function validateCampaignField(text: string): string | undefined {
  const value = text.trim();
  if (hasHiddenCharacters(value)) {
    return 'Control characters are not allowed.';
  }
  if (byteLength(value) > LINK_EDIT_LIMITS.maxCampaignFieldBytes) {
    return `At most ${String(LINK_EDIT_LIMITS.maxCampaignFieldBytes)} bytes.`;
  }
  return undefined;
}

const TIMESTAMP_PATTERN =
  /^(\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2}):(\d{2})(\.\d{1,9})?Z$/;

/**
 * Parses and checks a new expiry.
 *
 * @param text The timestamp as typed (blanks around it are dropped).
 * @param nowMs Current time, epoch milliseconds.
 * @returns The timestamp as it is sent, or what is wrong: not strict
 *   RFC 3339 UTC (`YYYY-MM-DDTHH:MM:SSZ`, uppercase `T` and `Z`, optional
 *   fraction), an impossible date or time, or a moment that is not in the
 *   future.
 */
export function parseExpiresAt(
  text: string,
  nowMs: number,
): { ok: true; value: string } | { ok: false; message: string } {
  const value = text.trim();
  const match = TIMESTAMP_PATTERN.exec(value);
  const millis = match === null ? Number.NaN : Date.parse(value);
  if (match === null || Number.isNaN(millis)) {
    return {
      ok: false,
      message: 'Use UTC in the form 2027-01-31T00:00:00Z.',
    };
  }
  // `Date.parse` rolls an impossible day over (Feb 30 -> Mar 2): compare.
  const date = new Date(millis);
  if (
    date.getUTCFullYear() !== Number(match[1]) ||
    date.getUTCMonth() + 1 !== Number(match[2]) ||
    date.getUTCDate() !== Number(match[3]) ||
    date.getUTCHours() !== Number(match[4])
  ) {
    return { ok: false, message: 'That date does not exist.' };
  }
  if (millis <= nowMs) {
    return { ok: false, message: 'The expiry must be in the future.' };
  }
  return { ok: true, value };
}

function sameTime(left: string, right: string): boolean {
  const a = Date.parse(left);
  return !Number.isNaN(a) && a === Date.parse(right);
}

/**
 * Tells whether a link's metadata survives the form's `key=value` text
 * unchanged. When it does not (a key holding `=`, a line break, blanks at
 * an end, a hidden character), the form keeps metadata read-only rather
 * than rewrite it by accident.
 *
 * @param metadata The link's metadata.
 * @returns `true` when {@link metadataToText} round-trips.
 */
export function isMetadataEditable(metadata: Record<string, string>): boolean {
  const parsed = parseMetadata(metadataToText(metadata));
  if (!parsed.ok) {
    return false;
  }
  return sameMap(metadata, parsed.value);
}

/**
 * Writes metadata as form text.
 *
 * @param metadata The link's metadata.
 * @returns One `key=value` per line, in the order received.
 */
export function metadataToText(metadata: Record<string, string>): string {
  return Object.entries(metadata)
    .map(([key, value]) => `${key}=${value}`)
    .join('\n');
}

/**
 * The draft that represents a link unchanged.
 *
 * @param pair The link, freshly read.
 * @returns The initial form state.
 */
export function draftFromUrlPair(pair: UrlPair): LinkEditDraft {
  const campaign = Object.fromEntries(
    CAMPAIGN_FIELDS.map((field) => [field, pair.campaign?.[field] ?? '']),
  ) as Record<CampaignField, string>;
  return {
    tags: pair.tags.join(', '),
    metadata: metadataToText(pair.metadata),
    campaign,
    expiryMode: 'keep',
    // The current expiry: choosing "set" starts from it, not from an
    // empty field.
    expiresAt: pair.expires_at ?? '',
  };
}

/**
 * Tells whether two tag lists name the same tags. Tags are a set: the
 * order and repetitions do not count (the server drops repeated tags and
 * filters by membership; it has no ordering rule), so retyping the same
 * tags in another order is not a change. Comparison is exact, per byte:
 * `News` and `news` are two tags, as on the server.
 */
function sameTags(left: readonly string[], right: readonly string[]): boolean {
  const a = new Set(left);
  const b = new Set(right);
  return a.size === b.size && [...a].every((tag) => b.has(tag));
}

/** Own-key lookup: `constructor` or `toString` are ordinary keys here. */
function sameMap(
  left: Record<string, string>,
  right: Record<string, string>,
): boolean {
  const keys = Object.keys(left);
  return (
    keys.length === Object.keys(right).length &&
    keys.every((key) => Object.hasOwn(right, key) && left[key] === right[key])
  );
}

/**
 * Validates a draft and derives the PATCH body.
 *
 * Only fields that differ from `pair` are put in the body, so saving never
 * rewrites a field the operator did not touch (the server applies last
 * write wins per field it is sent). A field that is present REPLACES the
 * stored value as a whole - there is no merge on the server - so:
 *
 *  - `tags`: compared as a set (order and repetitions are not a change,
 *    see `sameTags`); when the set differs, the whole list is sent, in
 *    the order typed, each tag once;
 *  - `metadata`: compared by content (the order of the lines is not a
 *    change); when it differs, the whole map is sent;
 *  - `campaign`: compared field by field on trimmed text, so blanks typed
 *    around a value - or stored around one by another client - are not a
 *    change. When any one field differs the WHOLE campaign is sent (all
 *    non-blank fields, trimmed): sending the changed field alone would
 *    erase the others. All fields blank on a link that has a campaign
 *    sends `null`;
 *  - `expires_at`: sent by `set` with a different moment, sent as `null`
 *    by `clear` on a link that has an expiry, never sent by `keep`.
 *
 * @param pair The link the form was opened with.
 * @param draft The form state.
 * @param nowMs Current time, epoch milliseconds (for the expiry rule).
 * @returns Errors, the body and whether it may be submitted.
 */
export function buildLinkPatch(
  pair: UrlPair,
  draft: LinkEditDraft,
  nowMs: number,
): LinkEditResult {
  const errors: LinkEditResult['errors'] = {};
  const patch: LinkUpdatePatch = {};

  const tags = parseTags(draft.tags);
  if (!tags.ok) {
    errors.tags = tags.message;
  } else if (!sameTags(tags.value, pair.tags)) {
    patch.tags = tags.value;
  }

  if (isMetadataEditable(pair.metadata)) {
    const metadata = parseMetadata(draft.metadata);
    if (!metadata.ok) {
      errors.metadata = metadata.message;
    } else {
      if (!sameMap(metadata.value, pair.metadata)) {
        patch.metadata = metadata.value;
      }
    }
  }

  const campaign: UrlPairCampaign = {};
  let campaignChanged = false;
  for (const field of CAMPAIGN_FIELDS) {
    const message = validateCampaignField(draft.campaign[field]);
    if (message !== undefined) {
      errors[`campaign.${field}`] = message;
    }
    const value = draft.campaign[field].trim();
    if (value !== '') {
      campaign[field] = value;
    }
    if (value !== (pair.campaign?.[field] ?? '').trim()) {
      campaignChanged = true;
    }
  }
  if (campaignChanged) {
    patch.campaign = Object.keys(campaign).length === 0 ? null : campaign;
  }

  if (draft.expiryMode === 'clear') {
    // A link without an expiry has nothing to remove.
    if (pair.expires_at !== null) {
      patch.expires_at = null;
    }
  } else if (draft.expiryMode === 'set') {
    const expiry = parseExpiresAt(draft.expiresAt, nowMs);
    if (!expiry.ok) {
      errors.expiresAt = expiry.message;
    } else if (
      pair.expires_at === null ||
      !sameTime(pair.expires_at, expiry.value)
    ) {
      patch.expires_at = expiry.value;
    }
  }

  const valid = Object.keys(errors).length === 0;
  return {
    errors,
    patch,
    submittable: valid && Object.keys(patch).length > 0,
  };
}
