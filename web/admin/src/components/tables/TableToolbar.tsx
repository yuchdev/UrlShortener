import type { ReactNode } from 'react';

import { MAX_FILTER_TEXT_LENGTH, parseFilterDraft } from '../../model/filters';
import { Button } from '../ui/Button';
import { DebouncedInput, type DraftResult } from '../ui/DebouncedInput';
import {
  ColumnVisibilityMenu,
  type ColumnVisibilityItem,
} from './ColumnVisibilityMenu';

/** Row density of a table. */
export type TableDensity = 'comfortable' | 'compact';

/** The free-text search of a table, bound to a filter by the page. */
export interface TableSearch {
  /** Visible label of the field, e.g. "Search URL pairs". */
  label: string;
  /** The committed search text (`''` for none), e.g. `filters.q ?? ''`. */
  value: string;
  /**
   * Called with the validated, trimmed text once typing pauses (`''` when
   * the field was emptied); pass it to
   * `setFilters({ q: text }, { replace: true })`. Never called for text
   * that `parse` refuses: the applied search stays as it was and the field
   * shows the message.
   */
  onChange: (text: string) => void;
  /**
   * Validation of the typed text. Defaults to the rules of the `q` filter
   * (no control characters, at most 128 UTF-8 bytes).
   */
  parse?: (text: string) => DraftResult;
  /** Placeholder text. */
  placeholder?: string;
  /** Debounce interval in milliseconds. Defaults to 300. */
  delayMs?: number;
}

/** Props of {@link TableToolbar}. */
export interface TableToolbarProps {
  /** Search field; omitted for a table without free-text search. */
  search?: TableSearch;
  /** Columns for the visibility menu. */
  columns: readonly ColumnVisibilityItem[];
  /** Shows or hides one column. */
  onToggleColumn: (id: string, visible: boolean) => void;
  /** Current row density. */
  density: TableDensity;
  /** Changes the row density. */
  onDensityChange: (density: TableDensity) => void;
  /** Extra controls placed between the search field and the menus. */
  children?: ReactNode;
}

function parseSearchText(text: string): DraftResult {
  return parseFilterDraft('q', text);
}

/**
 * Control strip above a `PaginatedTable`: debounced search, the column
 * visibility menu and the row-density toggle. Rendered by `PaginatedTable`
 * itself; pages configure it through the table's props.
 */
export function TableToolbar({
  search,
  columns,
  onToggleColumn,
  density,
  onDensityChange,
  children,
}: TableToolbarProps) {
  return (
    <div className="flex flex-wrap items-end gap-3">
      {search !== undefined && (
        <div className="min-w-56 flex-1 sm:max-w-sm">
          <DebouncedInput
            type="search"
            label={search.label}
            placeholder={search.placeholder}
            maxLength={MAX_FILTER_TEXT_LENGTH}
            autoComplete="off"
            spellCheck={false}
            value={search.value}
            parse={search.parse ?? parseSearchText}
            onCommit={search.onChange}
            delayMs={search.delayMs}
          />
        </div>
      )}
      {children}
      <div className="ml-auto flex items-center gap-2">
        <Button
          variant="secondary"
          size="sm"
          aria-pressed={density === 'compact'}
          onClick={() => {
            onDensityChange(density === 'compact' ? 'comfortable' : 'compact');
          }}
        >
          Compact rows
        </Button>
        <ColumnVisibilityMenu columns={columns} onToggle={onToggleColumn} />
      </div>
    </div>
  );
}
