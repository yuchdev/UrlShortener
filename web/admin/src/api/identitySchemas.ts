import { FINGERPRINT_SIGNAL_NAMES } from '../model/fingerprint';
import type {
  FingerprintDetail,
  FingerprintView,
} from '../model/fingerprint';
import type {
  IdentityEventItem,
  RegenerationItem,
  RelatedFingerprintItem,
  RelatedIpItem,
  RelatedVisitorItem,
} from '../model/identity';
import { IDENTITY_ID_PATTERN } from '../model/identityId';
import type { IpView } from '../model/ipAddress';
import type {
  VisitorProfileDetail,
  VisitorProfileView,
} from '../model/visitorProfile';
import { z } from './schemas';

/**
 * Development/test-only schemas of the identity explorer's responses (see
 * `SchemaLoader` in `queryApi.ts`); loaded with a dynamic import, never
 * part of the release bundle.
 *
 * **Strict on purpose.** Each object is exactly the keys the spec lists:
 * any other key - a stored digest (`ip_hash`, `fingerprint_hash`,
 * `visitor_id_hash`) above all - fails loudly instead of being ignored.
 * Every identifier must follow the surrogate grammar, and no string may be
 * a 64-digit hex value (the shape of a keyed digest), under whatever key.
 * Absent optional members are absent, never `null`. The key sets and
 * types were reconciled against the real listener (Task 05.0/05):
 * timestamps are epoch seconds, `referrer` and `risk_reasons` are always
 * present, `signals` is absent when none are recorded, and a regeneration
 * row is `{occurred_at}` alone.
 */

/** A 64-hex-digit string: the shape of a stored keyed digest. */
export const DIGEST_SHAPED = /^[0-9a-fA-F]{64}$/;

const text = z.string().refine((value) => !DIGEST_SHAPED.test(value), {
  message: 'digest-shaped value',
});
const id = z.string().regex(IDENTITY_ID_PATTERN);
const count = z.number().int().min(0);
/** Identity timestamps are epoch seconds on the wire, never text. */
const serverTime = count;
/** The stored risk score: an unsigned integer. */
const score = count;

const visitorProfileShape = {
  id,
  primary_fingerprint_id: id.optional(),
  first_seen_at: serverTime,
  last_seen_at: serverTime,
  redirect_count: count,
  known_fingerprint_count: count,
  known_ip_count: count,
  regeneration_attempt_count: count,
  current_risk_score: score,
  current_risk_level: text,
};

/** A row of `GET /visitor-profiles`. */
export const visitorProfileSchema: z.ZodType<VisitorProfileView> =
  z.strictObject(visitorProfileShape);

/** `GET /visitor-profiles/{id}`. */
export const visitorProfileDetailSchema: z.ZodType<VisitorProfileDetail> =
  z.strictObject({
    ...visitorProfileShape,
    related: z.strictObject({
      fingerprints_total: count,
      ips_total: count,
      events_total: count,
    }),
  });

const fingerprintShape = {
  id,
  visitor_profile_id: id.optional(),
  provider: text,
  confidence: z.number().min(0),
  first_seen_at: serverTime,
  last_seen_at: serverTime,
  redirect_count: count,
  current_risk_score: score,
  current_risk_level: text,
};

/** A row of `GET /fingerprints`. */
export const fingerprintSchema: z.ZodType<FingerprintView> =
  z.strictObject(fingerprintShape);

/** `GET /fingerprints/{id}`: signal names come from the fixed allowlist. */
export const fingerprintDetailSchema: z.ZodType<FingerprintDetail> =
  z.strictObject({
    ...fingerprintShape,
    signals: z
      .array(
        z.strictObject({ name: z.enum(FINGERPRINT_SIGNAL_NAMES), value: text }),
      )
      .optional(),
    // Always sent; empty until the scoring pipeline writes reasons.
    risk_reasons: z.array(text),
  });

/** A row of `GET /ips`, and `GET /ips/{id}`. */
export const ipSchema: z.ZodType<IpView> = z.strictObject({
  id,
  ip_coarse: text,
  first_seen_at: serverTime,
  last_seen_at: serverTime,
  redirect_count: count,
  current_risk_score: score,
  current_risk_level: text,
});

/** A row of a related `events` list. */
export const identityEventSchema: z.ZodType<IdentityEventItem> =
  z.strictObject({
    occurred_at: serverTime,
    slug: text,
    risk_level: text,
    // Always sent; the empty string is direct traffic.
    referrer: text,
  });

/** A row of a related `fingerprints` list. */
export const relatedFingerprintSchema: z.ZodType<RelatedFingerprintItem> =
  z.strictObject({
    id,
    provider: text,
    confidence: z.number().min(0),
    last_seen_at: serverTime,
    current_risk_level: text,
  });

/** A row of a related `ips` list. */
export const relatedIpSchema: z.ZodType<RelatedIpItem> = z.strictObject({
  id,
  ip_coarse: text,
  last_seen_at: serverTime,
  current_risk_level: text,
});

/** A row of a related `visitors` list. */
export const relatedVisitorSchema: z.ZodType<RelatedVisitorItem> =
  z.strictObject({
    id,
    last_seen_at: serverTime,
    redirect_count: count,
    current_risk_level: text,
  });

/** A row of a related `regenerations` list. */
export const regenerationSchema: z.ZodType<RegenerationItem> = z.strictObject({
  occurred_at: serverTime,
});
