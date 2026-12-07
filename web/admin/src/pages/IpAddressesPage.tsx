import { IP_LIST } from '../api/ipsApi';
import { AdminOnlyPage } from '../components/admin/AdminOnlyPage';
import { RiskBadge } from '../components/analytics/RiskBadge';
import { ServerTimestamp } from '../components/analytics/ServerTimestamp';
import { IDENTITY_AREA } from '../components/identity/IdentityDetailFrame';
import { IdentityListView } from '../components/identity/IdentityListView';
import { MaskedIp } from '../components/privacy/MaskedIp';
import { SurrogateId } from '../components/privacy/SurrogateId';
import type { TableColumn } from '../components/tables/PaginatedTable';
import { formatCount } from '../model/analyticsOverview';
import { toDisplayText } from '../model/displayText';
import type { IpView } from '../model/ipAddress';

const COLUMNS: readonly TableColumn<IpView>[] = [
  {
    id: 'ip_coarse',
    header: 'Network (coarse)',
    hideable: false,
    cell: (row) => <MaskedIp value={row.ip_coarse} />,
  },
  {
    id: 'id',
    header: 'Record',
    hideable: false,
    cell: (row) => <SurrogateId id={row.id} kind="ip" />,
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
    // The stored number, unformatted.
    cell: (row) => String(row.current_risk_score),
  },
];

/**
 * IP addresses (`/admin/ips`), read through `ip.list`.
 *
 * What is listed are coarse **networks** (IPv4 `/24`, IPv6 `/48`), exactly
 * as the server sent them: no full address exists for any role, and
 * nothing here completes or widens one. Admin-only (`AdminOnlyPage`).
 * Server-paginated and server-sorted (`last_seen_at`, `first_seen_at`,
 * `redirect_count`, `current_risk_score`), filterable by `risk_level`
 * only; all of it URL state.
 */
export function IpAddressesPage() {
  return (
    <AdminOnlyPage area={IDENTITY_AREA}>
      {(onDenied) => (
        <IdentityListView
          title="IP Addresses"
          tableLabel="IP networks"
          plural="IP networks"
          intro="Coarse networks (IPv4 /24, IPv6 /48) the tracking pipeline has recorded. No full address is stored or shown."
          config={IP_LIST}
          columns={COLUMNS}
          onDenied={onDenied}
        />
      )}
    </AdminOnlyPage>
  );
}
