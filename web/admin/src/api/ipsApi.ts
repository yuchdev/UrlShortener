import {
  IP_PAGINATION,
  isIpView,
  type IpSortField,
  type IpView,
} from '../model/ipAddress';
import type {
  IdentityListConfig,
  IdentityRecordChecks,
} from './identityApi';

/**
 * Coarse IP networks (`GET /admin/api/v1/ips[/{id}[/{events|fingerprints|
 * visitors}]]` -> `ip.list` / `.get` / `.related`; Admin-only). The list
 * declares `page`, `page_size`, `sort_by`
 * (`last_seen_at|first_seen_at|redirect_count|current_risk_score`),
 * `sort_direction` and the enumerated filter `risk_level`. The requests
 * themselves are built in `identityApi.ts`.
 */

const schemas = () => import('./identitySchemas');

/** The IP list. */
export const IP_LIST: IdentityListConfig<IpView, IpSortField> = {
  kind: 'ip',
  pagination: IP_PAGINATION,
  schema: import.meta.env.DEV
    ? () => schemas().then((module) => module.ipSchema)
    : undefined,
};

/** Checks of `GET /ips/{id}`. */
export const IP_RECORD: IdentityRecordChecks<IpView> = {
  guard: isIpView,
  schema: import.meta.env.DEV
    ? () => schemas().then((module) => module.ipSchema)
    : undefined,
};
