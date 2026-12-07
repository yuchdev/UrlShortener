import { VISITOR_PROFILE_RECORD } from '../api/visitorProfilesApi';
import { MetricCard } from '../components/analytics/MetricCard';
import { RiskSummary } from '../components/analytics/RiskReasonsList';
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
import type { VisitorProfileDetail } from '../model/visitorProfile';

interface BodyProps {
  record: VisitorProfileDetail;
  id: string;
  onDenied: () => void;
}

const OWNER = 'this visitor profile';

function VisitorProfileBody({ record, id, onDenied }: BodyProps) {
  const sections = useOpenSections('visitor');
  const fingerprints = useIdentityRelated(
    'visitor',
    id,
    'fingerprints',
    sections.isOpen('fingerprints'),
  );
  const ips = useIdentityRelated('visitor', id, 'ips', sections.isOpen('ips'));
  const events = useIdentityRelated(
    'visitor',
    id,
    'events',
    sections.isOpen('events'),
  );
  return (
    <>
      <DetailSection title="Summary">
        <div
          role="group"
          aria-label="Visitor profile metrics"
          className="grid grid-cols-2 gap-3 md:grid-cols-4"
        >
          <MetricCard label="Redirects" value={record.redirect_count} />
          <MetricCard
            label="Known fingerprints"
            value={record.known_fingerprint_count}
          />
          <MetricCard label="Known networks" value={record.known_ip_count} />
          <MetricCard
            label="Regeneration attempts"
            value={record.regeneration_attempt_count}
          />
        </div>
        <FactList label="Visitor profile details">
          <Fact label="First seen">
            <ServerTimestamp value={record.first_seen_at} />
          </Fact>
          <Fact label="Last seen">
            <ServerTimestamp value={record.last_seen_at} />
          </Fact>
          <Fact label="Primary fingerprint">
            <SurrogateId id={record.primary_fingerprint_id} kind="fingerprint" />
          </Fact>
          <Fact label="Risk">
            <RiskSummary
              level={record.current_risk_level}
              score={record.current_risk_score}
            />
          </Fact>
        </FactList>
      </DetailSection>
      <LoadedTimeline
        anyOpen={fingerprints.open || ips.open || events.open}
        entries={[
          ...loadedEntries(fingerprints),
          ...loadedEntries(ips),
          ...loadedEntries(events),
        ]}
      />
      <RelatedSection
        result={fingerprints}
        total={record.related.fingerprints_total}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('fingerprints');
        }}
      />
      <RelatedSection
        result={ips}
        total={record.related.ips_total}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('ips');
        }}
      />
      <RelatedSection
        result={events}
        total={record.related.events_total}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('events');
        }}
      />
    </>
  );
}

/**
 * One visitor profile (`/admin/visitor-profiles/{id}`), read through
 * `visitor.get`; its fingerprints, networks and events through
 * `visitor.related`, each only while its section is open.
 *
 * See `IdentityDetailFrame` for the gate, the id check and the page
 * states. Counts and the risk score are the stored values (`0` until the
 * tracking pipeline writes them); related records are reachable by their
 * surrogate id only.
 */
export function VisitorProfileDetailPage() {
  return (
    <IdentityDetailFrame kind="visitor" checks={VISITOR_PROFILE_RECORD}>
      {(record, id, onDenied) => (
        <VisitorProfileBody record={record} id={id} onDenied={onDenied} />
      )}
    </IdentityDetailFrame>
  );
}
