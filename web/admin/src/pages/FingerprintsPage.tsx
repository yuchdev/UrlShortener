import { FINGERPRINT_LIST } from '../api/fingerprintsApi';
import { AdminOnlyPage } from '../components/admin/AdminOnlyPage';
import { ProviderLabel } from '../components/analytics/ProviderLabel';
import { RiskBadge } from '../components/analytics/RiskBadge';
import { ServerTimestamp } from '../components/analytics/ServerTimestamp';
import { IDENTITY_AREA } from '../components/identity/IdentityDetailFrame';
import { IdentityListView } from '../components/identity/IdentityListView';
import { SurrogateId } from '../components/privacy/SurrogateId';
import type { TableColumn } from '../components/tables/PaginatedTable';
import { formatCount } from '../model/analyticsOverview';
import { toDisplayText } from '../model/displayText';
import type { FingerprintView } from '../model/fingerprint';

const COLUMNS: readonly TableColumn<FingerprintView>[] = [
  {
    id: 'id',
    header: 'Fingerprint',
    hideable: false,
    cell: (row) => <SurrogateId id={row.id} kind="fingerprint" />,
  },
  {
    id: 'visitor_profile_id',
    header: 'Visitor profile',
    cell: (row) => (
      <SurrogateId
        id={row.visitor_profile_id}
        kind="visitor"
        copyable={false}
      />
    ),
  },
  {
    id: 'provider',
    header: 'Provider',
    cell: (row) => <ProviderLabel provider={row.provider} />,
  },
  {
    id: 'confidence',
    header: 'Confidence',
    align: 'right',
    // The stored number, unformatted.
    cell: (row) => String(row.confidence),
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
    id: 'current_risk_level',
    header: 'Risk',
    cell: (row) => <RiskBadge level={toDisplayText(row.current_risk_level)} />,
  },
  {
    id: 'current_risk_score',
    header: 'Risk score',
    align: 'right',
    cell: (row) => String(row.current_risk_score),
  },
];

/**
 * Fingerprints (`/admin/fingerprints`), read through `fingerprint.list`.
 *
 * Admin-only (`AdminOnlyPage`). Server-paginated and server-sorted
 * (`last_seen_at`, `first_seen_at`, `redirect_count`,
 * `current_risk_score`, `confidence`), filterable by `provider` and
 * `risk_level` only; all of it URL state. A fingerprint is named by its
 * surrogate id: no fingerprint value, component or digest is ever shown.
 */
export function FingerprintsPage() {
  return (
    <AdminOnlyPage area={IDENTITY_AREA}>
      {(onDenied) => (
        <IdentityListView
          title="Fingerprints"
          tableLabel="Fingerprints"
          plural="fingerprints"
          intro="Fingerprints the tracking pipeline has recorded, newest activity first."
          config={FINGERPRINT_LIST}
          columns={COLUMNS}
          onDenied={onDenied}
        />
      )}
    </AdminOnlyPage>
  );
}
