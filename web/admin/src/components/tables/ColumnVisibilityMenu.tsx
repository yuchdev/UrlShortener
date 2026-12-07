import { useEffect, useId, useRef, useState } from 'react';

import { Button } from '../ui/Button';

/** One column as the menu shows it. */
export interface ColumnVisibilityItem {
  /** Column id. */
  id: string;
  /** Column header text. */
  label: string;
  /** Whether the column is currently shown. */
  visible: boolean;
  /** `false` for a column that can never be hidden. */
  canHide: boolean;
}

/** Props of {@link ColumnVisibilityMenu}. */
export interface ColumnVisibilityMenuProps {
  /** The table's columns, in display order (from `PaginatedTable`). */
  columns: readonly ColumnVisibilityItem[];
  /**
   * Shows or hides one column.
   *
   * @param id Column id.
   * @param visible The new visibility.
   */
  onToggle: (id: string, visible: boolean) => void;
}

/**
 * "Columns" disclosure listing one checkbox per column.
 *
 * Visibility is component state of the owning `PaginatedTable` (web storage
 * is not used in the console), so it lasts while the page stays mounted. The
 * last visible column cannot be hidden. Escape or a click outside closes the
 * panel; Escape returns focus to the trigger.
 */
export function ColumnVisibilityMenu({
  columns,
  onToggle,
}: ColumnVisibilityMenuProps) {
  const [open, setOpen] = useState(false);
  const panelId = useId();
  const rootRef = useRef<HTMLDivElement>(null);
  const triggerRef = useRef<HTMLButtonElement>(null);
  const visibleCount = columns.filter((column) => column.visible).length;

  useEffect(() => {
    if (!open) {
      return;
    }
    const onPointerDown = (event: PointerEvent) => {
      if (
        event.target instanceof Node &&
        rootRef.current?.contains(event.target) !== true
      ) {
        setOpen(false);
      }
    };
    document.addEventListener('pointerdown', onPointerDown);
    return () => {
      document.removeEventListener('pointerdown', onPointerDown);
    };
  }, [open]);

  return (
    <div
      ref={rootRef}
      className="relative"
      onKeyDown={(event) => {
        if (event.key === 'Escape' && open) {
          event.stopPropagation();
          setOpen(false);
          triggerRef.current?.focus();
        }
      }}
    >
      <Button
        ref={triggerRef}
        variant="secondary"
        size="sm"
        aria-expanded={open}
        aria-controls={panelId}
        onClick={() => {
          setOpen((previous) => !previous);
        }}
      >
        Columns
      </Button>
      <div
        id={panelId}
        hidden={!open}
        className="absolute right-0 z-10 mt-1 min-w-48 rounded-md border border-slate-200 bg-white p-2 shadow-lg"
      >
        <fieldset className="flex flex-col gap-1">
          <legend className="mb-1 text-xs font-semibold text-slate-600">
            Visible columns
          </legend>
          {columns.map((column) => (
            <label
              key={column.id}
              className="flex items-center gap-2 rounded px-1 py-0.5 text-sm text-slate-800"
            >
              <input
                type="checkbox"
                checked={column.visible}
                disabled={
                  !column.canHide || (column.visible && visibleCount <= 1)
                }
                onChange={(event) => {
                  onToggle(column.id, event.target.checked);
                }}
              />
              {column.label}
            </label>
          ))}
        </fieldset>
      </div>
    </div>
  );
}
