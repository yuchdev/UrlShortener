import { render, screen, within } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { MetricCard } from './MetricCard';
import { RiskBadge } from './RiskBadge';
import { StatusBadge } from './StatusBadge';

function card(name: string): HTMLElement {
  return screen.getByRole('group', { name });
}

describe('MetricCard', () => {
  it('shows a value with thousands separators', () => {
    render(<MetricCard label="Total redirects" value={1234} />);
    const value = within(card('Total redirects')).getByTestId('metric-value');
    expect(value).toHaveTextContent('1,234');
    expect(value).toHaveAttribute('title', '1,234');
  });

  it('shows a measured zero as 0', () => {
    render(<MetricCard label="Failed redirects" value={0} />);
    expect(card('Failed redirects')).toHaveAttribute('data-state', 'value');
    expect(
      within(card('Failed redirects')).getByTestId('metric-value'),
    ).toHaveTextContent('0');
    expect(screen.queryByText('Not collected yet')).not.toBeInTheDocument();
  });

  it('shortens a large value and keeps the exact figure', () => {
    render(<MetricCard label="Total redirects" value={1_234_567} />);
    const value = within(card('Total redirects')).getByTestId('metric-value');
    expect(value).toHaveAttribute('title', '1,234,567');
    expect(value.querySelector('[aria-hidden="true"]')).toHaveTextContent(
      '1.2M',
    );
    expect(value.querySelector('.sr-only')).toHaveTextContent('1,234,567');
  });

  it('says "Not collected yet" instead of a number', () => {
    render(<MetricCard label="Unique IPs" value={0} notCollected />);
    const group = card('Unique IPs');
    expect(group).toHaveAttribute('data-state', 'not-collected');
    expect(within(group).getByText('Not collected yet')).toBeInTheDocument();
    expect(within(group).queryByTestId('metric-value')).not.toBeInTheDocument();
    expect(group).not.toHaveTextContent(/\d/);
  });

  it('shows a detail line and a delta in words', () => {
    render(
      <MetricCard
        label="Successful redirects"
        value={985}
        detail="98.5% of redirects"
        delta={{ direction: 'down', text: '2.1% vs. previous 7 days' }}
      />,
    );
    const group = card('Successful redirects');
    expect(within(group).getByText('98.5% of redirects')).toBeInTheDocument();
    expect(group).toHaveTextContent('Down: 2.1% vs. previous 7 days');
  });
});

describe('badges', () => {
  it('names a status in words', () => {
    render(<StatusBadge tone="warning">Earlier data</StatusBadge>);
    expect(screen.getByText('Earlier data')).toHaveAttribute(
      'data-tone',
      'warning',
    );
  });

  it('writes a known risk level out', () => {
    render(<RiskBadge level="high" />);
    expect(screen.getByText('High risk')).toHaveAttribute(
      'data-tone',
      'danger',
    );
  });

  it('shows an unknown risk level verbatim, as text', () => {
    const { container } = render(<RiskBadge level="<b>odd</b>" />);
    expect(screen.getByText('<b>odd</b>')).toHaveAttribute(
      'data-tone',
      'neutral',
    );
    expect(container.querySelector('b')).toBeNull();
  });
});
