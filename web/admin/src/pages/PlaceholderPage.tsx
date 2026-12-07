import { Card } from '../components/ui/Card';

export interface PlaceholderPageProps {
  /** Page heading. */
  title: string;
}

/** Shell for pages whose real content lands in a later task. */
export function PlaceholderPage({ title }: PlaceholderPageProps) {
  return (
    <div className="flex flex-col gap-4">
      <h1 className="text-xl font-semibold text-slate-900">{title}</h1>
      <Card>
        <p className="text-sm text-slate-600">Coming soon.</p>
      </Card>
    </div>
  );
}
