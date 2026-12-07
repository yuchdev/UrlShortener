import {
  isVisitorProfileDetail,
  VISITOR_PROFILE_PAGINATION,
  type VisitorProfileDetail,
  type VisitorProfileSortField,
  type VisitorProfileView,
} from '../model/visitorProfile';
import type {
  IdentityListConfig,
  IdentityRecordChecks,
} from './identityApi';

/**
 * Visitor profiles (`GET /admin/api/v1/visitor-profiles[/{id}[/{events|
 * fingerprints|ips}]]` -> `visitor.list` / `.get` / `.related`;
 * Admin-only). The list declares `page`, `page_size`, `sort_by`
 * (`last_seen_at|first_seen_at|redirect_count|current_risk_score`),
 * `sort_direction` and the enumerated filter `risk_level`. The requests
 * themselves are built in `identityApi.ts`.
 */

const schemas = () => import('./identitySchemas');

/** The visitor-profile list. */
export const VISITOR_PROFILE_LIST: IdentityListConfig<
  VisitorProfileView,
  VisitorProfileSortField
> = {
  kind: 'visitor',
  pagination: VISITOR_PROFILE_PAGINATION,
  schema: import.meta.env.DEV
    ? () => schemas().then((module) => module.visitorProfileSchema)
    : undefined,
};

/** Checks of `GET /visitor-profiles/{id}`. */
export const VISITOR_PROFILE_RECORD: IdentityRecordChecks<VisitorProfileDetail> =
  {
    guard: isVisitorProfileDetail,
    schema: import.meta.env.DEV
      ? () => schemas().then((module) => module.visitorProfileDetailSchema)
      : undefined,
  };
