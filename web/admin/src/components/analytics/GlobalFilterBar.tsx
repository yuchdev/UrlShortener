import { useId, useRef } from 'react';

import type { FilterControls } from '../../hooks/useFilters';
import {
  FILTER_FIELDS,
  LINK_STATUS_FILTERS,
  MAX_FILTER_TEXT_LENGTH,
  RISK_LEVELS,
  parseFilterDraft,
  type AdminFilters,
  type FilterField,
  type LinkStatusFilter,
  type RiskLevel,
} from '../../model/filters';
import { Button } from '../ui/Button';
import { DebouncedInput } from '../ui/DebouncedInput';
import { DateRangePicker } from './DateRangePicker';

/**
 * Props of {@link GlobalFilterBar}.
 *
 * @typeParam F The filters the list supports.
 */
export interface GlobalFilterBarProps<F extends FilterField> {
  /**
   * The filters to render a control for, in display order. May be a subset
   * of the list's filters (e.g. without `q` when the table toolbar hosts the
   * search); chips and "Clear all" always cover every active filter.
   */
  fields: readonly F[];
  /** State and transitions from `useFilters` (URL-backed). */
  controls: FilterControls<F>;
  /**
   * Values offered by the `status` select. Defaults to the whole
   * vocabulary; narrow it to what the viewer's role may request.
   */
  statusOptions?: readonly LinkStatusFilter[];
  /** Text of the "no status filter" option. Defaults to "Default". */
  statusDefaultLabel?: string;
  /** Also renders the {@link DateRangePicker}. Defaults to `false`. */
  showDateRange?: boolean;
  /** Debounce of the text fields in milliseconds. Defaults to 300. */
  delayMs?: number;
}

/** Display names of the shared filters. */
export const FILTER_LABELS: Readonly<Record<FilterField, string>> = {
  short_code: 'Short code',
  target_domain: 'Target domain',
  status: 'Status',
  tag: 'Tag',
  campaign: 'Campaign',
  q: 'Search',
  visitor_profile_id: 'Visitor profile ID',
  fingerprint_id: 'Fingerprint ID',
  ip_id: 'IP record ID',
  referrer_domain: 'Referrer domain',
  risk_level: 'Risk level',
};

const STATUS_LABELS: Readonly<Record<LinkStatusFilter, string>> = {
  all: 'All',
  active: 'Active',
  disabled: 'Disabled',
  expired: 'Expired',
  deleted: 'Deleted',
};

const RISK_LABELS: Readonly<Record<RiskLevel, string>> = {
  low: 'Low',
  medium: 'Medium',
  high: 'High',
  critical: 'Critical',
};

const SELECT_CLASS =
  'rounded-md border border-slate-300 bg-white px-3 py-2 text-sm ' +
  'text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600';

function displayValue(field: FilterField, value: string): string {
  if (field === 'status') {
    return (STATUS_LABELS as Record<string, string | undefined>)[value] ?? value;
  }
  if (field === 'risk_level') {
    return (RISK_LABELS as Record<string, string | undefined>)[value] ?? value;
  }
  return value;
}

/**
 * The shared filter bar of list and analytics pages.
 *
 * Renders one labelled control per requested filter (a select for the
 * closed vocabularies `status` and `risk_level`, a debounced text field for
 * the rest), a chip per active filter and a "Clear all" button. All state
 * lives in the URL through `useFilters`: every change is validated by the
 * filter model before it can reach a request, and returns the list to its
 * first page. Text the model refuses is not applied and does not clear the
 * filter that is: it stays in its field with a message saying what is wrong
 * until it is corrected. The vocabulary is the reconciled one: there is no full-IP and
 * no bot-status filter.
 *
 * @typeParam F The filters the list supports.
 */
export function GlobalFilterBar<F extends FilterField>({
  fields,
  controls,
  statusOptions = LINK_STATUS_FILTERS,
  statusDefaultLabel = 'Default',
  showDateRange = false,
  delayMs,
}: GlobalFilterBarProps<F>) {
  const { filters, setFilters, clearFilters } = controls;
  const baseId = useId();
  const rootRef = useRef<HTMLDivElement>(null);

  // `filters` only ever holds this list's fields; view it by wire name.
  const values: Partial<Record<FilterField, string>> = filters;
  const active = FILTER_FIELDS.flatMap((field) => {
    const value = values[field];
    return value === undefined ? [] : [{ field, value }];
  });

  const change = (
    field: FilterField,
    value: string | undefined,
    replace = false,
  ) => {
    // `field` is one of this list's filters and the value is untrusted
    // text: `setFilters` runs it through the model's validation and
    // ignores what that refuses.
    const patch = { [field]: value } as Partial<Pick<AdminFilters, F>>;
    setFilters(patch, { replace });
  };

  const selectOptions = (field: FilterField): [string, string][] => {
    const current = values[field];
    let options: [string, string][] = [];
    if (field === 'status') {
      options = statusOptions.map((value) => [value, STATUS_LABELS[value]]);
    } else if (field === 'risk_level') {
      options = RISK_LEVELS.map((value) => [value, RISK_LABELS[value]]);
    }
    // A value already in the URL stays selectable even when it is not
    // offered, so the control never misreports the request.
    if (current !== undefined && !options.some(([value]) => value === current)) {
      options.push([current, displayValue(field, current)]);
    }
    return options;
  };

  return (
    <div
      ref={rootRef}
      tabIndex={-1}
      role="search"
      aria-label="Filters"
      className="flex flex-col gap-3 focus-visible:outline-none"
    >
      {showDateRange && <DateRangePicker />}
      <div className="flex flex-wrap items-end gap-3">
        {fields.map((field) => {
          const id = `${baseId}-${field}`;
          if (field === 'status' || field === 'risk_level') {
            return (
              <div key={field} className="flex flex-col gap-1">
                <label
                  htmlFor={id}
                  className="text-sm font-medium text-slate-700"
                >
                  {FILTER_LABELS[field]}
                </label>
                <select
                  id={id}
                  className={SELECT_CLASS}
                  value={values[field] ?? ''}
                  onChange={(event) => {
                    change(
                      field,
                      event.target.value === '' ? undefined : event.target.value,
                    );
                  }}
                >
                  <option value="">
                    {field === 'status' ? statusDefaultLabel : 'Any'}
                  </option>
                  {selectOptions(field).map(([value, label]) => (
                    <option key={value} value={value}>
                      {label}
                    </option>
                  ))}
                </select>
              </div>
            );
          }
          return (
            <div key={field} className="w-44">
              <DebouncedInput
                id={id}
                type={field === 'q' ? 'search' : 'text'}
                label={FILTER_LABELS[field]}
                maxLength={MAX_FILTER_TEXT_LENGTH}
                autoComplete="off"
                spellCheck={false}
                value={values[field] ?? ''}
                delayMs={delayMs}
                parse={(text) => parseFilterDraft(field, text)}
                onCommit={(value) => {
                  change(field, value, true);
                }}
              />
            </div>
          );
        })}
        {active.length > 0 && (
          <Button variant="ghost" onClick={clearFilters}>
            Clear all filters
          </Button>
        )}
      </div>
      {active.length > 0 && (
        <ul aria-label="Active filters" className="flex flex-wrap gap-2">
          {active.map(({ field, value }) => {
            const text = `${FILTER_LABELS[field]}: ${displayValue(field, value)}`;
            return (
              <li
                key={field}
                className="inline-flex max-w-full items-center gap-1 rounded-full bg-slate-200 py-0.5 pr-1 pl-3 text-xs font-medium text-slate-800"
              >
                <span className="max-w-60 truncate" title={text}>
                  {text}
                </span>
                <button
                  type="button"
                  aria-label={`Remove filter ${text}`}
                  className="rounded-full px-1.5 py-0.5 hover:bg-slate-300 focus-visible:outline-2 focus-visible:outline-offset-1 focus-visible:outline-sky-600"
                  onClick={() => {
                    change(field, undefined);
                    // The chip is about to unmount: keep focus in the bar.
                    rootRef.current?.focus();
                  }}
                >
                  <span aria-hidden="true">×</span>
                </button>
              </li>
            );
          })}
        </ul>
      )}
    </div>
  );
}
