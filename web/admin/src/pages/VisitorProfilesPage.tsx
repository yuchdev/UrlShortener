import { VISITOR_PROFILE_LIST } from '../api/visitorProfilesApi';
import { AdminOnlyPage } from '../components/admin/AdminOnlyPage';
import { RiskBadge } from '../components/analytics/RiskBadge';
import { ServerTimestamp } from '../components/analytics/ServerTimestamp';
import { IDENTITY_AREA } from '../components/identity/IdentityDetailFrame';
import { IdentityListView } from '../components/identity/IdentityListView';
import { SurrogateId } from '../components/privacy/SurrogateId';
import type { TableColumn } from '../components/tables/PaginatedTable';
import { formatCount } from '../model/analyticsOverview';
import { toDisplayText } from '../model/displayText';
import type { VisitorProfileView } from '../model/visitorProfile';

const COLUMNS: readonly TableColumn<VisitorProfileView>[] = [
  {
    id: 'id',
    header: 'Visitor profile',
    hideable: false,
    cell: (row) => <SurrogateId id={row.id} kind="visitor" />,
  },
  {
    id: 'primary_fingerprint_id',
    header: 'Primary fingerprint',
    cell: (row) => (
      <SurrogateId
        id={row.primary_fingerprint_id}
        kind="fingerprint"
        copyable={false}
      />
    ),
  },
  {
    id: 'first_seen_at',
    header: 'First seen',
    cell: (row) => <ServerTimestamp value={row.first_seen_at} />,
  },
  {
    id: 'last_seen_at',
    header: 'Last seen',
    cell: (row) => <ServerTimestamp value={row.last_seen_at} />,
  },
  {
    id: 'redirect_count',
    header: 'Redirects',
    align: 'right',
    cell: (row) => formatCount(row.redirect_count),
  },
  {
    id: 'known_fingerprint_count',
    header: 'Fingerprints',
    align: 'right',
    cell: (row) => formatCount(row.known_fingerprint_count),
  },
  {
    id: 'known_ip_count',
    header: 'Networks',
    align: 'right',
    cell: (row) => formatCount(row.known_ip_count),
  },
  {
    id: 'regeneration_attempt_count',
    header: 'Regenerations',
    align: 'right',
    cell: (row) => formatCount(row.regeneration_attempt_count),
  },
  {
    id: 'current_risk_level',
    header: 'Risk',
    cell: (row) => <RiskBadge level={toDisplayText(row.current_risk_level)} />,
  },
  {
    id: 'current_risk_score',
    header: 'Risk score',
    align: 'right',
    // The stored number, unformatted.
    cell: (row) => String(row.current_risk_score),
  },
];

/**
 * Visitor profiles (`/admin/visitor-profiles`), read through
 * `visitor.list`.
 *
 * Admin-only (`AdminOnlyPage`): a read-only user gets the not-available
 * panel and no request is sent. Server-paginated and server-sorted
 * (`last_seen_at`, `first_seen_at`, `redirect_count`,
 * `current_risk_score`), filterable by `risk_level` only; all of it URL
 * state. Profiles are named by their surrogate id, which links to the
 * profile's page - nothing about a profile is requested until that link
 * is followed.
 */
export function VisitorProfilesPage() {
  return (
    <AdminOnlyPage area={IDENTITY_AREA}>
      {(onDenied) => (
        <IdentityListView
          title="Visitor Profiles"
          tableLabel="Visitor profiles"
          plural="visitor profiles"
          intro="Profiles the tracking pipeline has recorded, newest activity first."
          config={VISITOR_PROFILE_LIST}
          columns={COLUMNS}
          onDenied={onDenied}
        />
      )}
    </AdminOnlyPage>
  );
}
