import { useCallback, useMemo } from 'react';

import {
  createFiltersCodec,
  parseFilterDraft,
  type AdminFilters,
  type FilterField,
} from '../model/filters';
import {
  useSearchParamsState,
  type SearchParamsStateOptions,
} from './useSearchParamsState';

/** Options of {@link useFilters}. */
export interface UseFiltersOptions {
  /**
   * URL keys cleared whenever a filter changes, so the list returns to its
   * first page in the same navigation. Defaults to `['page']`; pass the
   * prefixed key for a table that uses a pagination prefix.
   */
  resetKeys?: readonly string[];
}

/**
 * The filters of one list plus their transitions.
 *
 * @typeParam F The filters the list supports.
 */
export interface FilterControls<F extends FilterField> {
  /** The validated filters, ready for a query key and for the wire. */
  filters: Pick<AdminFilters, F>;
  /**
   * Changes some filters.
   *
   * `undefined` or blank text clears a filter. A malformed value (one the
   * filter model refuses, see `parseFilterDraft`) is ignored: that filter
   * keeps the value it has, so a half-typed or mistyped entry can never
   * silently drop a filter that is applied. A patch made only of ignored
   * values does not touch the URL at all.
   *
   * @param patch Filters to change; `undefined` clears one.
   * @param options `{ replace: true }` for changes made while typing.
   */
  setFilters: (
    patch: Partial<Pick<AdminFilters, F>>,
    options?: Pick<SearchParamsStateOptions, 'replace'>,
  ) => void;
  /** Clears every filter of this list. */
  clearFilters: () => void;
}

const DEFAULT_RESET_KEYS: readonly string[] = ['page'];

/**
 * Shared filters of one list, held in the URL under their wire names and
 * built on {@link useSearchParamsState}.
 *
 * @typeParam F The filters the list supports.
 * @param fields The filters the list supports (an allowlist; other filter
 *   keys in the URL are ignored). Compared by value.
 * @param options See {@link UseFiltersOptions}.
 * @returns The current filters and their transitions.
 */
export function useFilters<F extends FilterField>(
  fields: readonly F[],
  options: UseFiltersOptions = {},
): FilterControls<F> {
  const fieldsText = JSON.stringify(fields);
  const ownFields = useMemo(() => JSON.parse(fieldsText) as F[], [fieldsText]);
  const codec = useMemo(() => createFiltersCodec(ownFields), [ownFields]);
  const resetKeysText = JSON.stringify(options.resetKeys ?? DEFAULT_RESET_KEYS);
  const stateOptions = useMemo(
    () => ({ resetKeys: JSON.parse(resetKeysText) as string[] }),
    [resetKeysText],
  );
  const [filters, setState] = useSearchParamsState(codec, stateOptions);

  const setFilters = useCallback<FilterControls<F>['setFilters']>(
    (patch, callOptions) => {
      // Untrusted text, possibly under a key the types would not allow.
      const entries = Object.entries(patch) as [string, unknown][];
      const accepted: Partial<Record<FilterField, string | undefined>> = {};
      for (const field of ownFields) {
        const entry = entries.find(([key]) => key === field);
        if (entry === undefined) {
          continue;
        }
        const value = entry[1];
        if (value === undefined) {
          accepted[field] = undefined;
        } else if (typeof value === 'string') {
          const result = parseFilterDraft(field, value);
          if (result.ok) {
            accepted[field] = result.value === '' ? undefined : result.value;
          }
        }
      }
      if (Object.keys(accepted).length === 0) {
        return;
      }
      // Every value was validated against its own field's vocabulary.
      setState(accepted as Partial<Pick<AdminFilters, F>>, callOptions);
    },
    [ownFields, setState],
  );

  const clearFilters = useCallback(() => {
    setState(() => codec.parse({}));
  }, [codec, setState]);

  return { filters, setFilters, clearFilters };
}
