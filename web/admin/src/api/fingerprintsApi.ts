import {
  FINGERPRINT_PAGINATION,
  isFingerprintDetail,
  type FingerprintDetail,
  type FingerprintSortField,
  type FingerprintView,
} from '../model/fingerprint';
import type {
  IdentityListConfig,
  IdentityRecordChecks,
} from './identityApi';

/**
 * Fingerprints (`GET /admin/api/v1/fingerprints[/{id}[/{events|ips|
 * regenerations}]]` -> `fingerprint.list` / `.get` / `.related`;
 * Admin-only). The list declares `page`, `page_size`, `sort_by`
 * (`last_seen_at|first_seen_at|redirect_count|current_risk_score|
 * confidence`), `sort_direction` and the enumerated filters `provider` and
 * `risk_level`. The requests themselves are built in `identityApi.ts`.
 */

const schemas = () => import('./identitySchemas');

/** The fingerprint list. */
export const FINGERPRINT_LIST: IdentityListConfig<
  FingerprintView,
  FingerprintSortField
> = {
  kind: 'fingerprint',
  pagination: FINGERPRINT_PAGINATION,
  schema: import.meta.env.DEV
    ? () => schemas().then((module) => module.fingerprintSchema)
    : undefined,
};

/** Checks of `GET /fingerprints/{id}`. */
export const FINGERPRINT_RECORD: IdentityRecordChecks<FingerprintDetail> = {
  guard: isFingerprintDetail,
  schema: import.meta.env.DEV
    ? () => schemas().then((module) => module.fingerprintDetailSchema)
    : undefined,
};
