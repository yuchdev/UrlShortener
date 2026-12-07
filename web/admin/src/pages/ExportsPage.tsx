import { PermissionGate } from '../auth/PermissionGate';
import {
  ExportFields,
  ExportProgress,
  useExportForm,
} from '../components/admin/ExportForm';
import { DateRangePicker } from '../components/analytics/DateRangePicker';
import { PrivacyNotice } from '../components/privacy/PrivacyNotice';
import { Button } from '../components/ui/Button';
import { Card } from '../components/ui/Card';
import { EmptyState } from '../components/ui/EmptyState';
import { EXPORT_KINDS, EXPORT_LIMITS } from '../model/exportJob';

function ExportsBody() {
  const form = useExportForm({ kinds: EXPORT_KINDS });
  const { controller } = form;
  const ended =
    controller.phase === 'succeeded' || controller.phase === 'failed';

  return (
    <>
      <Card title="Date range">
        <div className="flex flex-col gap-2">
          <DateRangePicker showTimezone={false} />
          <p className="text-xs text-slate-600">
            Used by analytics and redirect-event exports. A URL-pair export
            is not limited by date.
          </p>
        </div>
      </Card>
      <Card title="New export">
        <div className="flex max-w-xl flex-col gap-3">
          <ExportFields form={form} />
          <div>
            <Button
              aria-disabled={controller.busy}
              onClick={() => {
                if (!controller.busy) {
                  form.submit();
                }
              }}
            >
              {ended ? 'Export again' : 'Start export'}
            </Button>
          </div>
          <ExportProgress form={form} />
        </div>
      </Card>
      <Card title="How exports work">
        <ul className="list-disc space-y-1 pl-5 text-sm text-slate-700">
          <li>
            The server prepares the file as a job; this page follows it and
            the browser saves the result to your download folder. Stay on
            the page until it has finished.
          </li>
          <li>
            Nothing is written on the server. A result is kept in the
            server&apos;s memory for the {EXPORT_LIMITS.retainedJobs} most
            recent jobs and is lost when the server restarts; only the
            session that started an export can read it.
          </li>
          <li>
            Exports run one after the other. When too many are waiting the
            server answers &quot;busy&quot;; at most 30 exports and other
            changes can be started per minute and session.
          </li>
          <li>
            Text cells of an analytics or redirect-event CSV file that
            begin with <code>=</code>,{' '}
            <code>+</code>, <code>-</code> or <code>@</code> are prefixed
            with an apostrophe, so a spreadsheet does not run them as
            formulas.
          </li>
          <li>
            Every export request, its completion and the reading of its
            result are recorded in the audit log, without the values.
          </li>
        </ul>
      </Card>
      <PrivacyNotice open />
    </>
  );
}

/**
 * Exports (`/admin/exports`): choose what to export - aggregate
 * analytics, URL pairs or, for an Admin, raw (masked) redirect events -
 * the date range, the format and optionally one link; start the job;
 * follow it; the browser saves the finished file.
 *
 * Needs `exports:create_aggregate` (both roles have it). Without it the
 * body is not mounted and nothing is requested.
 */
export function ExportsPage() {
  return (
    <div className="flex flex-col gap-4">
      <h1 className="text-xl font-semibold text-slate-900">Exports</h1>
      <PermissionGate
        permission="exports:create_aggregate"
        fallback={
          <EmptyState
            title="Not available"
            description="Your role does not include exports."
          />
        }
      >
        <ExportsBody />
      </PermissionGate>
    </div>
  );
}
