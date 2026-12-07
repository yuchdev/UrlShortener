import { toDisplayText } from '../../model/displayText';
import { riskReasonLabel } from '../../model/riskReasons';
import { RiskBadge } from './RiskBadge';
import { StatusBadge } from './StatusBadge';

/** Props of {@link RiskSummary}. */
export interface RiskSummaryProps {
  /** `current_risk_level`, as sent. */
  level: string;
  /** `current_risk_score`, as sent. */
  score: number;
}

/**
 * Risk level and score of a record. The level is the headline, in words
 * (`RiskBadge`; the colour only reinforces it); the score follows as the
 * plain number the server stored - not rounded, scaled or turned into a
 * percentage - and in a quieter type, since the level is what the server
 * decided (it may cap the level below what the score alone would give).
 */
export function RiskSummary({ level, score }: RiskSummaryProps) {
  return (
    <span
      role="group"
      aria-label="Risk"
      className="inline-flex flex-wrap items-center gap-2"
    >
      <RiskBadge level={toDisplayText(level)} />
      <span className="text-sm text-slate-600">
        Score <span className="tabular-nums">{String(score)}</span>
      </span>
    </span>
  );
}

/** Props of {@link RiskReasonsList}. */
export interface RiskReasonsListProps {
  /**
   * `risk_reasons` as the server sent them; `undefined` when the response
   * has no such member.
   */
  reasons: readonly string[] | undefined;
}

/**
 * The reasons behind a risk score, one badge each, in the server's order.
 * A reason the console knows (`model/riskReasons.ts`) is worded as a short
 * sentence; any other is server-chosen text shown as it is (hidden
 * characters made visible), never markup. An empty or absent list is an
 * ordinary state - it is stated in words, not shown as an error.
 */
export function RiskReasonsList({ reasons }: RiskReasonsListProps) {
  if (reasons === undefined || reasons.length === 0) {
    return (
      <p data-state="empty" className="text-sm text-slate-600">
        No risk reasons recorded.
      </p>
    );
  }
  return (
    <ul aria-label="Risk reasons" className="flex flex-wrap gap-2">
      {reasons.map((reason, index) => (
        // Reasons may repeat; the position tells them apart.
        <li key={`${String(index)}:${reason}`}>
          <StatusBadge tone="warning" className="whitespace-normal">
            {riskReasonLabel(reason) ?? toDisplayText(reason)}
          </StatusBadge>
        </li>
      ))}
    </ul>
  );
}
