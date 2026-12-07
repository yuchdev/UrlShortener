import { useId } from 'react';

import type { IdentityRelatedResult } from '../../hooks/useIdentityExplorer';
import { formatCount } from '../../model/analyticsOverview';
import { toDisplayText } from '../../model/displayText';
import {
  RELATION_LABELS,
  RELATION_NOUNS,
  type IdentityEventItem,
  type IdentityRelation,
  type RegenerationItem,
  type RelatedFingerprintItem,
  type RelatedIpItem,
  type RelatedItemMap,
  type RelatedVisitorItem,
} from '../../model/identity';
import { isAccessDenied, useReportDenied } from '../admin/AdminOnlyPage';
import type { IdentityTimelineEntry } from '../analytics/IdentityTimeline';
import { ProviderLabel } from '../analytics/ProviderLabel';
import { RiskBadge } from '../analytics/RiskBadge';
import { ServerTimestamp } from '../analytics/ServerTimestamp';
import { SlugLink } from '../analytics/SlugLink';
import { MaskedIp } from '../privacy/MaskedIp';
import { SurrogateId } from '../privacy/SurrogateId';
import { PaginatedTable, type TableColumn } from '../tables/PaginatedTable';
import { UntrustedText } from '../ui/UntrustedText';

function riskCell(level: string) {
  return <RiskBadge level={toDisplayText(level)} />;
}

const EVENT_COLUMNS: readonly TableColumn<IdentityEventItem>[] = [
  {
    id: 'occurred_at',
    header: 'Time',
    hideable: false,
    cell: (row) => <ServerTimestamp value={row.occurred_at} emptyText="—" />,
  },
  {
    id: 'slug',
    header: 'Link',
    cell: (row) => <SlugLink slug={row.slug} />,
  },
  {
    id: 'risk_level',
    header: 'Risk',
    cell: (row) => riskCell(row.risk_level),
  },
  {
    id: 'referrer',
    header: 'Referring site',
    // The origin only, as the server reduced it; always text, never a link.
    cell: (row) =>
      row.referrer === '' ? (
        <span className="text-slate-500">
          <span aria-hidden="true">—</span>
          <span className="sr-only">No referrer</span>
        </span>
      ) : (
        <UntrustedText value={row.referrer} />
      ),
  },
];

const FINGERPRINT_COLUMNS: readonly TableColumn<RelatedFingerprintItem>[] = [
  {
    id: 'id',
    header: 'Fingerprint',
    hideable: false,
    cell: (row) => <SurrogateId id={row.id} kind="fingerprint" />,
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
    id: 'last_seen_at',
    header: 'Last seen',
    cell: (row) => <ServerTimestamp value={row.last_seen_at} />,
  },
  {
    id: 'current_risk_level',
    header: 'Risk',
    cell: (row) => riskCell(row.current_risk_level),
  },
];

const IP_COLUMNS: readonly TableColumn<RelatedIpItem>[] = [
  {
    id: 'ip_coarse',
    header: 'Network (coarse)',
    hideable: false,
    cell: (row) => <MaskedIp value={row.ip_coarse} />,
  },
  {
    id: 'id',
    header: 'Record',
    cell: (row) => <SurrogateId id={row.id} kind="ip" />,
  },
  {
    id: 'last_seen_at',
    header: 'Last seen',
    cell: (row) => <ServerTimestamp value={row.last_seen_at} />,
  },
  {
    id: 'current_risk_level',
    header: 'Risk',
    cell: (row) => riskCell(row.current_risk_level),
  },
];

const VISITOR_COLUMNS: readonly TableColumn<RelatedVisitorItem>[] = [
  {
    id: 'id',
    header: 'Visitor profile',
    hideable: false,
    cell: (row) => <SurrogateId id={row.id} kind="visitor" />,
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
    cell: (row) => riskCell(row.current_risk_level),
  },
];

const REGENERATION_COLUMNS: readonly TableColumn<RegenerationItem>[] = [
  {
    id: 'occurred_at',
    header: 'Time',
    hideable: false,
    cell: (row) => <ServerTimestamp value={row.occurred_at} emptyText="—" />,
  },
];

type RelatedColumns = {
  [R in IdentityRelation]: readonly TableColumn<RelatedItemMap[R]>[];
};

const RELATED_COLUMNS: RelatedColumns = {
  events: EVENT_COLUMNS,
  fingerprints: FINGERPRINT_COLUMNS,
  ips: IP_COLUMNS,
  visitors: VISITOR_COLUMNS,
  regenerations: REGENERATION_COLUMNS,
};

// Events and regenerations carry no id of their own: each row object gets
// a key the first time it is rendered and keeps it while its response is
// alive.
const rowKeys = new WeakMap<object, string>();
let nextRowKey = 0;

function objectRowId(row: object): string {
  let key = rowKeys.get(row);
  if (key === undefined) {
    nextRowKey += 1;
    key = `identity-row-${String(nextRowKey)}`;
    rowKeys.set(row, key);
  }
  return key;
}

const NO_SORT: readonly never[] = [];

/**
 * Turns the rows of a related list into timeline entries.
 *
 * @typeParam R The relation.
 * @param relation The relation the rows belong to.
 * @param items The rows of the page on screen.
 * @returns One entry per row, dated by `occurred_at` / `last_seen_at`.
 */
export function toTimelineEntries<R extends IdentityRelation>(
  relation: R,
  items: readonly RelatedItemMap[R][],
): IdentityTimelineEntry[] {
  // The relation names the row type; the switch re-establishes it.
  const rows: readonly unknown[] = items;
  switch (relation as IdentityRelation) {
    case 'events':
      return (rows as IdentityEventItem[]).map((row) => ({
        kind: 'event',
        at: row.occurred_at,
        slug: row.slug,
        risk_level: row.risk_level,
        referrer: row.referrer,
      }));
    case 'fingerprints':
      return (rows as RelatedFingerprintItem[]).map((row) => ({
        kind: 'fingerprint',
        at: row.last_seen_at,
        id: row.id,
        provider: row.provider,
      }));
    case 'ips':
      return (rows as RelatedIpItem[]).map((row) => ({
        kind: 'ip',
        at: row.last_seen_at,
        id: row.id,
        ip_coarse: row.ip_coarse,
      }));
    case 'visitors':
      return (rows as RelatedVisitorItem[]).map((row) => ({
        kind: 'visitor',
        at: row.last_seen_at,
        id: row.id,
      }));
    case 'regenerations':
      return (rows as RegenerationItem[]).map((row) => ({
        kind: 'regeneration',
        at: row.occurred_at,
      }));
  }
}

/** Props of {@link RelatedSection}. */
export interface RelatedSectionProps<R extends IdentityRelation> {
  /** The related list, from `useIdentityRelated`. */
  result: IdentityRelatedResult<R>;
  /** Opens or closes the section. */
  onToggle: () => void;
  /** Reports a `403 not_authorized`; see `AdminOnlyPage`. */
  onDenied: () => void;
  /** Size of the list, when the record's own response states it. */
  total?: number;
  /** The record the list belongs to, e.g. `this visitor profile`. */
  owner: string;
}

/**
 * One related list of an identity record, behind a disclosure button.
 *
 * Closed, it has requested nothing and says so. Opening it is the explicit
 * step that sends the request (the server audits and rate-limits each
 * one); nothing is loaded ahead of that, on hover or otherwise. Open, it
 * is a server-paginated table with its own loading, error and "Try again
 * in N s" states, so a refused or throttled section never affects the
 * rest of the page. Rows link to other records by surrogate id only.
 */
export function RelatedSection<R extends IdentityRelation>({
  result,
  onToggle,
  onDenied,
  total,
  owner,
}: RelatedSectionProps<R>) {
  const { relation, open, pagination, query } = result;
  const title = RELATION_LABELS[relation];
  const panelId = useId();
  const columns: readonly TableColumn<RelatedItemMap[R]>[] =
    RELATED_COLUMNS[relation];
  useReportDenied(query.error, onDenied);

  return (
    <div className="flex flex-col gap-3" data-section={relation}>
      <div className="flex flex-wrap items-center gap-3">
        <h2 className="text-lg font-semibold text-slate-900">
          <button
            type="button"
            aria-expanded={open}
            aria-controls={panelId}
            onClick={onToggle}
            className="inline-flex items-center gap-2 rounded focus-visible:outline-2 focus-visible:outline-offset-2 focus-visible:outline-sky-600"
          >
            <span aria-hidden="true">{open ? '▾' : '▸'}</span>
            {title}
          </button>
        </h2>
        {total !== undefined && (
          <span className="text-sm text-slate-600">
            {formatCount(total)} in total
          </span>
        )}
      </div>
      <div id={panelId}>
        {open ? (
          <PaginatedTable
            label={title}
            columns={columns}
            data={query.data}
            error={isAccessDenied(query.error) ? null : query.error}
            isFetching={query.isFetching}
            onRetry={() => {
              void query.refetch();
            }}
            getRowId={(row) =>
              'id' in row && typeof row.id === 'string'
                ? row.id
                : objectRowId(row)
            }
            pagination={pagination}
            sortFields={NO_SORT}
            emptyTitle={`No ${RELATION_NOUNS[relation]} to show`}
            emptyDescription={`Nothing is recorded for ${owner}, or it is no longer retained.`}
          />
        ) : (
          <p className="text-sm text-slate-600">
            Not loaded. Open this section to request the list; each request is
            recorded in the audit log.
          </p>
        )}
      </div>
    </div>
  );
}
