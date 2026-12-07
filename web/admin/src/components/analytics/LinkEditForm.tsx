import { useId, useRef, useState, type FormEvent } from 'react';

import type { ApiError } from '../../api/apiClient';
import { useUrlPairMutation } from '../../hooks/useUrlPair';
import {
  buildLinkPatch,
  CAMPAIGN_FIELDS,
  draftFromUrlPair,
  isMetadataEditable,
  LINK_EDIT_LIMITS,
  type CampaignField,
  type ExpiryMode,
  type LinkEditDraft,
} from '../../model/linkEdit';
import type { UrlPair } from '../../model/urlPairs';
import { ActionError } from '../ui/ActionError';
import { Button } from '../ui/Button';
import { Card } from '../ui/Card';
import { cn } from '../ui/cn';
import { Input } from '../ui/Input';
import { Spinner } from '../ui/Spinner';
import { ServerTimestamp } from './ServerTimestamp';

/** Props of {@link LinkEditForm}. */
export interface LinkEditFormProps {
  /**
   * The link as read from the server immediately before the form opened
   * (T-166). The form edits this snapshot; it is not replaced while open.
   */
  pair: UrlPair;
  /**
   * The fresh read differed from what was on screen when "Edit" was
   * pressed: say so, the form shows the current values.
   */
  changedSinceShown: boolean;
  /** Closes the form without saving. */
  onClose: () => void;
  /** Called once the server has confirmed the save. */
  onSaved: () => void;
  /**
   * Called when the save is refused with `409 slug_conflict`: the link was
   * deleted elsewhere after the form opened. The page closes the form and
   * says so; by then the link has been read again and shows as deleted.
   */
  onDeleted: (error: ApiError) => void;
}

const CAMPAIGN_LABELS: Readonly<Record<CampaignField, string>> = {
  name: 'Campaign name',
  source: 'Campaign source',
  medium: 'Campaign medium',
  term: 'Campaign term',
  content: 'Campaign content',
  id: 'Campaign ID',
};

const CONTROL_CLASS =
  'rounded-md border bg-white px-3 py-2 text-sm text-slate-900 ' +
  'focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600 disabled:cursor-not-allowed ' +
  'disabled:bg-slate-100';

/**
 * Edit form of a link's mutable fields: tags, metadata, campaign and
 * expiry. (Enabling and disabling are separate actions; slug, target URL
 * and redirect type are immutable and have no control here.)
 *
 * Validation mirrors the server limits (`model/linkEdit.ts`) and is
 * attached to each field. Only changed fields are sent, an unchanged or
 * invalid form cannot be submitted, and a submit cannot be repeated while
 * one is in flight. Nothing is shown as saved before the server confirms;
 * a refusal is reported at form level with its request id and leaves the
 * draft in place - except `409 slug_conflict` (the link was deleted in the
 * meantime), which is handed to the page: a deleted link has no form.
 *
 * The expiry control starts from the link's real expiry: it names the
 * current value, "Set" is prefilled with it, and "Remove" is offered only
 * when there is one. A new expiry must lie in the future: the server
 * would accept a past moment (the link then reads `expired` at once), but
 * here that is far more likely a typo, and disabling is the control for
 * taking a link out of service.
 */
export function LinkEditForm({
  pair,
  changedSinceShown,
  onClose,
  onSaved,
  onDeleted,
}: LinkEditFormProps) {
  const mutation = useUrlPairMutation();
  const [draft, setDraft] = useState<LinkEditDraft>(() =>
    draftFromUrlPair(pair),
  );
  const [openedAt] = useState(() => Date.now());
  const [failure, setFailure] = useState<ApiError | null>(null);
  const inFlight = useRef(false);
  const baseId = useId();
  const metadataId = `${baseId}-metadata`;
  const expiryId = `${baseId}-expiry`;
  const submitHintId = `${baseId}-submit-hint`;

  const metadataEditable = isMetadataEditable(pair.metadata);
  const hasExpiry = pair.expires_at !== null;
  const expired =
    pair.expires_at !== null && Date.parse(pair.expires_at) <= openedAt;
  const result = buildLinkPatch(pair, draft, openedAt);
  const pending = mutation.isPending;
  const hasErrors = Object.keys(result.errors).length > 0;

  const submit = (event: FormEvent<HTMLFormElement>) => {
    event.preventDefault();
    // Re-checked against the clock at submit time (the expiry rule).
    const current = buildLinkPatch(pair, draft, Date.now());
    if (!current.submittable || inFlight.current) {
      return;
    }
    inFlight.current = true;
    setFailure(null);
    mutation.mutate(
      { kind: 'update', slug: pair.slug, patch: current.patch },
      {
        onSuccess: onSaved,
        onError: (error) => {
          if (error.code === 'slug_conflict') {
            onDeleted(error);
          } else {
            setFailure(error);
          }
        },
        onSettled: () => {
          inFlight.current = false;
        },
      },
    );
  };

  let submitHint = '';
  if (hasErrors) {
    submitHint = 'Correct the marked fields to save.';
  } else if (!result.submittable) {
    submitHint = 'No changes to save.';
  }

  return (
    <Card title={`Edit link ${pair.slug}`}>
      <form
        aria-label={`Edit link ${pair.slug}`}
        noValidate
        onSubmit={submit}
        className="flex flex-col gap-4"
      >
        {changedSinceShown && (
          <p
            role="status"
            className="rounded-md border border-amber-300 bg-amber-50 px-3 py-2 text-sm text-amber-950"
          >
            This link was changed after the page loaded. The form shows its
            current values.
          </p>
        )}
        <p className="text-sm text-slate-700">
          Last updated <ServerTimestamp value={pair.updated_at} />. Saving
          overwrites the fields you change, even if someone else edited them
          in the meantime. Short code, target URL and redirect type cannot be
          changed.
        </p>
        <Input
          label="Tags"
          value={draft.tags}
          autoComplete="off"
          spellCheck={false}
          disabled={pending}
          error={result.errors.tags}
          hint={`Comma-separated; at most ${String(LINK_EDIT_LIMITS.maxTags)} tags of up to ${String(LINK_EDIT_LIMITS.maxTagBytes)} letters, digits, ":", "-" or "_".`}
          onChange={(event) => {
            setDraft({ ...draft, tags: event.target.value });
          }}
        />
        <div className="flex flex-col gap-1">
          <label
            htmlFor={metadataId}
            className="text-sm font-medium text-slate-700"
          >
            Metadata
          </label>
          <textarea
            id={metadataId}
            rows={4}
            value={draft.metadata}
            spellCheck={false}
            disabled={pending || !metadataEditable}
            aria-invalid={result.errors.metadata !== undefined ? true : undefined}
            aria-describedby={cn(
              `${metadataId}-hint`,
              result.errors.metadata !== undefined && `${metadataId}-error`,
            )}
            className={cn(
              CONTROL_CLASS,
              'font-mono',
              result.errors.metadata !== undefined
                ? 'border-red-600'
                : 'border-slate-300',
            )}
            onChange={(event) => {
              setDraft({ ...draft, metadata: event.target.value });
            }}
          />
          <p id={`${metadataId}-hint`} className="text-xs text-slate-500">
            {metadataEditable
              ? `One key=value per line; at most ${String(LINK_EDIT_LIMITS.maxMetadataEntries)} entries, keys up to ${String(LINK_EDIT_LIMITS.maxMetadataKeyBytes)} bytes, values up to ${String(LINK_EDIT_LIMITS.maxMetadataValueBytes)} bytes.`
              : 'This metadata holds characters the form cannot represent, so it is left untouched.'}
          </p>
          {result.errors.metadata !== undefined && (
            <p
              id={`${metadataId}-error`}
              role="alert"
              className="text-xs text-red-700"
            >
              {result.errors.metadata}
            </p>
          )}
        </div>
        <fieldset className="grid gap-3 md:grid-cols-3">
          <legend className="mb-1 text-sm font-medium text-slate-700">
            Campaign (leave every field empty for none)
          </legend>
          {CAMPAIGN_FIELDS.map((field) => (
            <Input
              key={field}
              label={CAMPAIGN_LABELS[field]}
              value={draft.campaign[field]}
              autoComplete="off"
              spellCheck={false}
              disabled={pending}
              error={result.errors[`campaign.${field}`]}
              onChange={(event) => {
                setDraft({
                  ...draft,
                  campaign: { ...draft.campaign, [field]: event.target.value },
                });
              }}
            />
          ))}
        </fieldset>
        <div className="grid gap-3 md:grid-cols-2">
          <div className="flex flex-col gap-1">
            <label
              htmlFor={expiryId}
              className="text-sm font-medium text-slate-700"
            >
              Expiry
            </label>
            <select
              id={expiryId}
              value={draft.expiryMode}
              disabled={pending}
              aria-describedby={`${expiryId}-hint`}
              className={cn(CONTROL_CLASS, 'border-slate-300')}
              onChange={(event) => {
                setDraft({
                  ...draft,
                  expiryMode: event.target.value as ExpiryMode,
                });
              }}
            >
              <option value="keep">
                {hasExpiry ? 'Keep the current expiry' : 'Keep: never expires'}
              </option>
              <option value="set">
                {hasExpiry ? 'Change the expiry' : 'Set an expiry'}
              </option>
              {hasExpiry && <option value="clear">Remove the expiry</option>}
            </select>
            <p id={`${expiryId}-hint`} className="text-xs text-slate-500">
              Current expiry:{' '}
              <ServerTimestamp value={pair.expires_at} emptyText="none" />
              {expired && ' (in the past: the link has expired)'}
            </p>
          </div>
          {draft.expiryMode === 'set' && (
            <Input
              label="New expiry (UTC)"
              value={draft.expiresAt}
              placeholder="2027-01-31T00:00:00Z"
              autoComplete="off"
              spellCheck={false}
              disabled={pending}
              error={result.errors.expiresAt}
              hint="A future moment, e.g. 2027-01-31T00:00:00Z."
              onChange={(event) => {
                setDraft({ ...draft, expiresAt: event.target.value });
              }}
            />
          )}
        </div>
        {failure !== null && (
          <ActionError
            summary={`Saving link ${pair.slug} failed`}
            error={failure}
          />
        )}
        <div className="flex flex-wrap items-center gap-3">
          <Button
            type="submit"
            aria-disabled={!result.submittable || pending}
            aria-describedby={submitHintId}
          >
            {pending ? 'Saving…' : 'Save changes'}
          </Button>
          <Button
            variant="secondary"
            aria-disabled={pending}
            onClick={() => {
              if (!pending) {
                onClose();
              }
            }}
          >
            Cancel
          </Button>
          {pending && <Spinner label="Saving" />}
          <p id={submitHintId} className="text-sm text-slate-600">
            {submitHint}
          </p>
        </div>
      </form>
    </Card>
  );
}
