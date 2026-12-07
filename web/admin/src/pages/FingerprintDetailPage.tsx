import { FINGERPRINT_RECORD } from '../api/fingerprintsApi';
import { FingerprintSignalsPanel } from '../components/analytics/FingerprintSignalsPanel';
import { MetricCard } from '../components/analytics/MetricCard';
import {
  ClientReportedNote,
  ProviderLabel,
} from '../components/analytics/ProviderLabel';
import {
  RiskReasonsList,
  RiskSummary,
} from '../components/analytics/RiskReasonsList';
import { ServerTimestamp } from '../components/analytics/ServerTimestamp';
import {
  DetailSection,
  Fact,
  FactList,
  IdentityDetailFrame,
  loadedEntries,
  LoadedTimeline,
} from '../components/identity/IdentityDetailFrame';
import { RelatedSection } from '../components/identity/RelatedSection';
import { SurrogateId } from '../components/privacy/SurrogateId';
import {
  useIdentityRelated,
  useOpenSections,
} from '../hooks/useIdentityExplorer';
import type { FingerprintDetail } from '../model/fingerprint';

interface BodyProps {
  record: FingerprintDetail;
  id: string;
  onDenied: () => void;
}

const OWNER = 'this fingerprint';

function FingerprintBody({ record, id, onDenied }: BodyProps) {
  const sections = useOpenSections('fingerprint');
  const events = useIdentityRelated(
    'fingerprint',
    id,
    'events',
    sections.isOpen('events'),
  );
  const ips = useIdentityRelated(
    'fingerprint',
    id,
    'ips',
    sections.isOpen('ips'),
  );
  const regenerations = useIdentityRelated(
    'fingerprint',
    id,
    'regenerations',
    sections.isOpen('regenerations'),
  );
  return (
    <>
      <DetailSection title="Summary">
        <div
          role="group"
          aria-label="Fingerprint metrics"
          className="grid grid-cols-2 gap-3 md:grid-cols-4"
        >
          <MetricCard label="Redirects" value={record.redirect_count} />
        </div>
        <FactList label="Fingerprint details">
          <Fact label="Provider">
            <ProviderLabel provider={record.provider} truncate={false} />
          </Fact>
          <Fact label="Confidence">
            {/* The stored number, unformatted. */}
            <span className="tabular-nums">{String(record.confidence)}</span>
          </Fact>
          <Fact label="Visitor profile">
            <SurrogateId id={record.visitor_profile_id} kind="visitor" />
          </Fact>
          <Fact label="First seen">
            <ServerTimestamp value={record.first_seen_at} />
          </Fact>
          <Fact label="Last seen">
            <ServerTimestamp value={record.last_seen_at} />
          </Fact>
        </FactList>
      </DetailSection>
      <DetailSection title="Risk">
        <RiskSummary
          level={record.current_risk_level}
          score={record.current_risk_score}
        />
        <RiskReasonsList reasons={record.risk_reasons} />
        <ClientReportedNote provider={record.provider} />
      </DetailSection>
      <DetailSection title="Signals">
        <FingerprintSignalsPanel signals={record.signals} />
      </DetailSection>
      <LoadedTimeline
        anyOpen={events.open || ips.open || regenerations.open}
        entries={[
          ...loadedEntries(events),
          ...loadedEntries(ips),
          ...loadedEntries(regenerations),
        ]}
      />
      <RelatedSection
        result={events}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('events');
        }}
      />
      <RelatedSection
        result={ips}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('ips');
        }}
      />
      <RelatedSection
        result={regenerations}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('regenerations');
        }}
      />
    </>
  );
}

/**
 * One fingerprint (`/admin/fingerprints/{id}`), read through
 * `fingerprint.get`: provider, confidence, risk (the level first, then the
 * score and the reasons), and the normalized allowlisted signals. A
 * client-reported fingerprint (`thumbmark`, `noop`) is labelled as such
 * and its risk carries a note that it is a hint, not proof. Its events, networks and regeneration
 * history come from `fingerprint.related`, each only while its section is
 * open.
 *
 * See `IdentityDetailFrame` for the gate, the id check and the page
 * states. No raw fingerprint component, fingerprint value or digest is
 * shown: the server sends none, and a signal under a name outside the
 * allowlist is not rendered.
 */
export function FingerprintDetailPage() {
  return (
    <IdentityDetailFrame kind="fingerprint" checks={FINGERPRINT_RECORD}>
      {(record, id, onDenied) => (
        <FingerprintBody record={record} id={id} onDenied={onDenied} />
      )}
    </IdentityDetailFrame>
  );
}
