import { useRef, useState } from 'react';

import { useAuth } from '../../auth/useAuth';
import { EXPORT_KIND_INFO } from '../../model/exportJob';
import { Button } from '../ui/Button';
import { ExportDialog } from './ExportDialog';
import type { ExportOptions } from './ExportForm';

/** Props of {@link ExportButton}. */
export interface ExportButtonProps extends ExportOptions {
  /** Text of the button. Defaults to `Export…`. */
  label?: string;
}

/**
 * Opens the export dialog for the page it is mounted on (dashboard and
 * analytics overview, URL pairs, a link's detail).
 *
 * Renders nothing when the viewer's role includes none of the given
 * export types - a read-only user therefore sees no control at all where
 * only raw redirect events could be exported, and no request is sent. A
 * UI hint only: the server authorizes every export.
 */
export function ExportButton({ label = 'Export…', ...options }: ExportButtonProps) {
  const { hasPermission } = useAuth();
  // The element that opened the dialog; focus returns to it on close.
  const [opener, setOpener] = useState<HTMLElement | null>(null);
  const button = useRef<HTMLButtonElement>(null);
  const offered = options.kinds.some((kind) =>
    hasPermission(EXPORT_KIND_INFO[kind].permission),
  );
  if (!offered) {
    return null;
  }
  return (
    <>
      <Button
        ref={button}
        variant="secondary"
        aria-haspopup="dialog"
        onClick={(event) => {
          setOpener(event.currentTarget);
        }}
      >
        {label}
      </Button>
      {opener !== null && (
        <ExportDialog
          {...options}
          onClose={() => {
            setOpener(null);
          }}
          returnFocus={opener}
          fallbackFocus={button}
        />
      )}
    </>
  );
}
