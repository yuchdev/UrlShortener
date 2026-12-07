import { useRef, useState, type RefObject } from 'react';

import type { ApiError } from '../../api/apiClient';
import { PermissionGate } from '../../auth/PermissionGate';
import { useUrlPairMutation } from '../../hooks/useUrlPair';
import { enabledActionFor } from '../../model/urlPairs';
import { ActionError } from '../ui/ActionError';
import { Button } from '../ui/Button';
import { DisableUrlPairDialog } from './DisableUrlPairDialog';

interface Failure {
  slug: string;
  enabled: boolean;
  error: ApiError;
}

/** State and transitions of the enable / disable action of one page. */
export interface LinkEnabledController {
  /** Slug whose request is in flight, if any. */
  pendingSlug: string | undefined;
  /** Whether that request is an enable (`true`) or a disable. */
  pendingEnabled: boolean;
  /**
   * Starts the action a link's status offers: enable at once, disable
   * through the confirmation dialog. Ignored while a request is in flight.
   *
   * @param slug The link.
   * @param status Its current `status`.
   * @param trigger The activated control (focus returns to it).
   */
  request: (slug: string, status: string, trigger: HTMLElement) => void;
  /** Internal: read by {@link LinkEnabledFeedback}. */
  view: {
    confirm: { slug: string; trigger: HTMLElement } | null;
    failure: Failure | null;
    announcement: string;
    statusRef: RefObject<HTMLParagraphElement | null>;
    run: (slug: string, enabled: boolean) => void;
    cancel: () => void;
  };
}

/**
 * Drives enabling and disabling links on a page (T-165).
 *
 * One request at a time, guarded twice (the pending mutation and a
 * synchronous flag), so a double click sends one request. Nothing is shown
 * as changed until the server has confirmed and the affected queries have
 * been refetched; a failure leaves everything as it was and is reported
 * with its request id.
 *
 * @returns The controller for {@link LinkEnabledButton} and
 *   {@link LinkEnabledFeedback}.
 */
export function useLinkEnabledController(): LinkEnabledController {
  const mutation = useUrlPairMutation();
  const [confirm, setConfirm] =
    useState<LinkEnabledController['view']['confirm']>(null);
  const [failure, setFailure] = useState<Failure | null>(null);
  const [announcement, setAnnouncement] = useState('');
  const inFlight = useRef(false);
  const statusRef = useRef<HTMLParagraphElement>(null);

  const run = (slug: string, enabled: boolean) => {
    if (inFlight.current) {
      return;
    }
    inFlight.current = true;
    setFailure(null);
    setAnnouncement('');
    mutation.mutate(
      { kind: 'enabled', slug, enabled },
      {
        onSuccess: () => {
          setConfirm(null);
          setAnnouncement(
            `Link ${slug} ${enabled ? 'enabled' : 'disabled'}.`,
          );
        },
        onError: (error) => {
          if (error.code === 'slug_conflict') {
            // Deleted elsewhere: the row / card has been refetched and
            // offers no control any more, so there is nothing to confirm.
            setConfirm(null);
          }
          setFailure({ slug, enabled, error });
        },
        onSettled: () => {
          inFlight.current = false;
        },
      },
    );
  };

  const pending = mutation.isPending ? mutation.variables : undefined;
  return {
    pendingSlug: pending?.slug,
    pendingEnabled: pending?.kind === 'enabled' && pending.enabled,
    request: (slug, status, trigger) => {
      if (inFlight.current) {
        return;
      }
      const action = enabledActionFor(status);
      if (action === 'disable') {
        setFailure(null);
        setConfirm({ slug, trigger });
      } else if (action === 'enable') {
        run(slug, true);
      }
    },
    view: {
      confirm,
      failure,
      announcement,
      statusRef,
      run,
      cancel: () => {
        setConfirm(null);
        setFailure(null);
      },
    },
  };
}

/** Props of {@link LinkEnabledButton}. */
export interface LinkEnabledButtonProps {
  /** The page's controller. */
  controller: LinkEnabledController;
  /** The link. */
  slug: string;
  /** Its current `status`, as the server sent it. */
  status: string;
}

/**
 * "Disable" / "Enable" for one link. Rendered only for a user holding
 * `url_pairs:write` (a UI hint; the server authorizes), and only for a
 * status that offers the action. While any request is in flight it stays
 * focusable but inert and, for its own link, shows progress.
 */
export function LinkEnabledButton({
  controller,
  slug,
  status,
}: LinkEnabledButtonProps) {
  const action = enabledActionFor(status);
  if (action === undefined) {
    return null;
  }
  const busy = controller.pendingSlug !== undefined;
  const own = controller.pendingSlug === slug;
  let text = action === 'disable' ? 'Disable' : 'Enable';
  if (own) {
    text = controller.pendingEnabled ? 'Enabling…' : 'Disabling…';
  }
  return (
    <PermissionGate permission="url_pairs:write">
      <Button
        variant={action === 'disable' ? 'danger' : 'secondary'}
        size="sm"
        aria-label={`${text} ${slug}`}
        aria-disabled={busy}
        aria-haspopup={action === 'disable' ? 'dialog' : undefined}
        onClick={(event) => {
          if (!busy) {
            controller.request(slug, status, event.currentTarget);
          }
        }}
      >
        {text}
      </Button>
    </PermissionGate>
  );
}

/**
 * The page-level half of the action: the confirmation dialog, the failure
 * of an enable, and the live region that announces a confirmed change
 * (it also takes focus when the row that opened the dialog is gone).
 * Render it once per page.
 */
export function LinkEnabledFeedback({
  controller,
}: Pick<LinkEnabledButtonProps, 'controller'>) {
  const { confirm, failure, announcement, statusRef, run, cancel } =
    controller.view;
  const pending = controller.pendingSlug !== undefined;
  const errorFor = (current: Failure, onRetry?: () => void) => (
    <ActionError
      summary={`${current.enabled ? 'Enabling' : 'Disabling'} link ${current.slug} failed`}
      error={current.error}
      onRetry={onRetry}
      retrying={pending}
    />
  );
  return (
    <>
      <p
        ref={statusRef}
        tabIndex={-1}
        role="status"
        aria-live="polite"
        data-testid="link-action-status"
        className={
          announcement === ''
            ? 'sr-only'
            : 'rounded-lg border border-emerald-200 bg-emerald-50 px-4 py-2 text-sm text-emerald-900 focus-visible:outline-2 focus-visible:outline-sky-600'
        }
      >
        {announcement}
      </p>
      {failure !== null &&
        confirm === null &&
        errorFor(failure, () => {
          run(failure.slug, failure.enabled);
        })}
      {confirm !== null && (
        <DisableUrlPairDialog
          slug={confirm.slug}
          pending={pending}
          error={
            failure !== null && failure.slug === confirm.slug
              ? errorFor(failure)
              : undefined
          }
          onConfirm={() => {
            run(confirm.slug, false);
          }}
          onCancel={cancel}
          returnFocus={confirm.trigger}
          fallbackFocus={statusRef}
        />
      )}
    </>
  );
}
