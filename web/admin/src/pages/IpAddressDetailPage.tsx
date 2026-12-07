import { IP_RECORD } from '../api/ipsApi';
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
import { MaskedIp } from '../components/privacy/MaskedIp';
import {
  useIdentityRelated,
  useOpenSections,
} from '../hooks/useIdentityExplorer';
import type { IpView } from '../model/ipAddress';

interface BodyProps {
  record: IpView;
  id: string;
  onDenied: () => void;
}

const OWNER = 'this network';

function IpAddressBody({ record, id, onDenied }: BodyProps) {
  const sections = useOpenSections('ip');
  const events = useIdentityRelated(
    'ip',
    id,
    'events',
    sections.isOpen('events'),
  );
  const fingerprints = useIdentityRelated(
    'ip',
    id,
    'fingerprints',
    sections.isOpen('fingerprints'),
  );
  const visitors = useIdentityRelated(
    'ip',
    id,
    'visitors',
    sections.isOpen('visitors'),
  );
  return (
    <>
      <DetailSection title="Summary">
        <div
          role="group"
          aria-label="IP network metrics"
          className="grid grid-cols-2 gap-3 md:grid-cols-4"
        >
          <MetricCard label="Redirects" value={record.redirect_count} />
        </div>
        <FactList label="IP network details">
          <Fact label="Network (coarse)">
            <MaskedIp value={record.ip_coarse} copyable />
          </Fact>
          <Fact label="First seen">
            <ServerTimestamp value={record.first_seen_at} />
          </Fact>
          <Fact label="Last seen">
            <ServerTimestamp value={record.last_seen_at} />
          </Fact>
          <Fact label="Risk">
            <RiskSummary
              level={record.current_risk_level}
              score={record.current_risk_score}
            />
          </Fact>
        </FactList>
        <p className="text-sm text-slate-600">
          This is a network, not one visitor&apos;s address: the server stores
          and sends the coarse form only, for every role.
        </p>
      </DetailSection>
      <LoadedTimeline
        anyOpen={events.open || fingerprints.open || visitors.open}
        entries={[
          ...loadedEntries(events),
          ...loadedEntries(fingerprints),
          ...loadedEntries(visitors),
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
        result={fingerprints}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('fingerprints');
        }}
      />
      <RelatedSection
        result={visitors}
        owner={OWNER}
        onDenied={onDenied}
        onToggle={() => {
          sections.toggle('visitors');
        }}
      />
    </>
  );
}

/**
 * One coarse IP network (`/admin/ips/{id}`), read through `ip.get`; its
 * events, fingerprints and visitor profiles through `ip.related`, each
 * only while its section is open.
 *
 * See `IdentityDetailFrame` for the gate, the id check and the page
 * states. The network is shown exactly as received (`MaskedIp`): there is
 * no full address and no digest of one, for any role.
 */
export function IpAddressDetailPage() {
  return (
    <IdentityDetailFrame kind="ip" checks={IP_RECORD}>
      {(record, id, onDenied) => (
        <IpAddressBody record={record} id={id} onDenied={onDenied} />
      )}
    </IdentityDetailFrame>
  );
}
