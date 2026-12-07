import { useId } from 'react';

import type { AuditFilterControls } from '../../hooks/useAuditLog';
import {
  AUDIT_FILTER_FIELDS,
  AUDIT_FILTER_LABELS,
  MAX_AUDIT_FILTER_BYTES,
  parseAuditFilterDraft,
} from '../../model/auditLog';
import { DateRangePicker } from '../analytics/DateRangePicker';
import { Button } from '../ui/Button';
import { DebouncedInput } from '../ui/DebouncedInput';

/** Props of {@link AuditFilterBar}. */
export interface AuditFilterBarProps {
  /** State and transitions from `useAuditLog` (URL-backed). */
  controls: AuditFilterControls;
  /** Debounce of the text fields in milliseconds. Defaults to 300. */
  delayMs?: number;
}

/**
 * Filters of the audit log: the global time range (its two ends are the
 * `from` / `to` of the request) and one debounced text field per
 * exact-match filter - console user, action, result, target type, target
 * ID. All of it is URL state. Text the filter model refuses is not
 * applied and does not clear the filter that is: it stays in its field
 * with a message until it is corrected.
 */
export function AuditFilterBar({ controls, delayMs }: AuditFilterBarProps) {
  const { filters, setFilter, clearFilters } = controls;
  const baseId = useId();
  const hintId = `${baseId}-hint`;
  const active = AUDIT_FILTER_FIELDS.some(
    (field) => filters[field] !== undefined,
  );
  return (
    <div
      role="search"
      aria-label="Audit log filters"
      aria-describedby={hintId}
      className="flex flex-col gap-3"
    >
      <DateRangePicker showBucket={false} showTimezone={false} />
      <div className="flex flex-wrap items-end gap-3">
        {AUDIT_FILTER_FIELDS.map((field) => (
          <div key={field} className="w-44">
            <DebouncedInput
              id={`${baseId}-${field}`}
              type="text"
              label={AUDIT_FILTER_LABELS[field]}
              maxLength={MAX_AUDIT_FILTER_BYTES}
              autoComplete="off"
              autoCapitalize="none"
              spellCheck={false}
              value={filters[field] ?? ''}
              delayMs={delayMs}
              parse={parseAuditFilterDraft}
              onCommit={(value) => {
                setFilter(field, value, true);
              }}
            />
          </div>
        ))}
        {active && (
          <Button variant="ghost" onClick={clearFilters}>
            Clear all filters
          </Button>
        )}
      </div>
      <p id={hintId} className="text-xs text-slate-500">
        Filters match the whole value exactly, including letter case.
      </p>
    </div>
  );
}
