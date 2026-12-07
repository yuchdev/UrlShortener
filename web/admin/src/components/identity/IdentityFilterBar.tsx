import { useId } from 'react';

import type { IdentityFilterControls } from '../../hooks/useIdentityExplorer';
import { RISK_LEVELS } from '../../model/filters';
import { FINGERPRINT_PROVIDERS } from '../../model/fingerprint';
import type { IdentityFilterField } from '../../model/identity';
import { Button } from '../ui/Button';

/** Props of {@link IdentityFilterBar}. */
export interface IdentityFilterBarProps {
  /** Accessible name, e.g. `Visitor profile filters`. */
  label: string;
  /** State and transitions from `useIdentityList` (URL-backed). */
  controls: IdentityFilterControls;
}

const SELECT_CLASS =
  'rounded-md border border-slate-300 bg-white px-2 py-1.5 text-sm ' +
  'text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600';

const FIELD_LABELS: Readonly<Record<IdentityFilterField, string>> = {
  risk_level: 'Risk level',
  provider: 'Provider',
};

const FIELD_OPTIONS: Readonly<Record<IdentityFilterField, readonly string[]>> =
  {
    risk_level: RISK_LEVELS,
    provider: FINGERPRINT_PROVIDERS,
  };

const OPTION_LABELS: Readonly<Record<string, string>> = {
  low: 'Low',
  medium: 'Medium',
  high: 'High',
  critical: 'Critical',
  noop: 'noop',
  thumbmark: 'thumbmark',
  fingerprint_pro: 'fingerprint_pro',
};

/**
 * Filters of an identity list: one select per filter the list declares,
 * each over a fixed enumeration (`risk_level`; `provider` on the
 * fingerprint list). There is deliberately no text field: identity data
 * cannot be searched by free text, by prefix or by any stored value. The
 * selection is URL state and returns the list to its first page.
 */
export function IdentityFilterBar({ label, controls }: IdentityFilterBarProps) {
  const { fields, filters, setFilter, clearFilters } = controls;
  const baseId = useId();
  const active = fields.some((field) => filters[field] !== undefined);
  return (
    <div
      role="search"
      aria-label={label}
      className="flex flex-wrap items-end gap-3"
    >
      {fields.map((field) => (
        <div key={field} className="flex flex-col gap-1">
          <label
            htmlFor={`${baseId}-${field}`}
            className="text-sm font-medium text-slate-700"
          >
            {FIELD_LABELS[field]}
          </label>
          <select
            id={`${baseId}-${field}`}
            className={SELECT_CLASS}
            value={filters[field] ?? ''}
            onChange={(event) => {
              setFilter(field, event.target.value);
            }}
          >
            <option value="">Any</option>
            {FIELD_OPTIONS[field].map((option) => (
              <option key={option} value={option}>
                {OPTION_LABELS[option] ?? option}
              </option>
            ))}
          </select>
        </div>
      ))}
      {active && (
        <Button variant="ghost" onClick={clearFilters}>
          Clear filters
        </Button>
      )}
    </div>
  );
}
