import { act, fireEvent, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';

import { useFilters } from '../../hooks/useFilters';
import { usePagination } from '../../hooks/usePagination';
import { FILTER_FIELDS, type FilterField } from '../../model/filters';
import { LINK_SORT_FIELDS } from '../../model/pagination';
import { FAKE_TIME_TEST_TIMEOUT_MS, installFakeTime } from '../../test/fakeTime';
import { renderInRouter } from '../../test/renderInRouter';
import { DateRangePicker } from './DateRangePicker';
import { FILTER_LABELS, GlobalFilterBar } from './GlobalFilterBar';

/**
 * Debounce of the filter bars below. The tests that type into a text
 * filter run on the fake clock (`installFakeTime`) and move it by this
 * much themselves, so no result depends on how fast keys arrive.
 */
const FILTER_DELAY_MS = 30;

function optionValues(select: HTMLElement): string[] {
  return within(select)
    .getAllByRole('option')
    .map((option) => (option as HTMLOptionElement).value);
}

describe('DateRangePicker', () => {
  it('offers exactly the hour, day and week buckets', async () => {
    await renderInRouter(DateRangePicker);
    const bucket = screen.getByRole('combobox', { name: 'Bucket' });
    expect(optionValues(bucket)).toEqual(['hour', 'day', 'week']);
    expect(
      within(bucket).queryByRole('option', { name: /minute/i }),
    ).not.toBeInTheDocument();
    // Default range is 24 hours, bucketed by hour.
    expect(bucket).toHaveValue('hour');
    expect(screen.getByRole('combobox', { name: 'Range' })).toHaveValue('24h');
  });

  it('writes preset, bucket and timezone to the URL', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(DateRangePicker);

    await user.selectOptions(screen.getByRole('combobox', { name: 'Range' }), '30d');
    await waitFor(() => {
      expect(view.search()).toBe('?range=30d');
    });
    expect(screen.getByRole('combobox', { name: 'Bucket' })).toHaveValue('day');

    await user.selectOptions(screen.getByRole('combobox', { name: 'Bucket' }), 'week');
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Display timezone' }),
      'utc',
    );
    await waitFor(() => {
      expect(Object.fromEntries(view.params())).toEqual({
        range: '30d',
        bucket: 'week',
        tz: 'utc',
      });
    });
  });

  it('restores its state from the URL and ignores a minute bucket', async () => {
    await renderInRouter(DateRangePicker, {
      path: '/list?range=custom&from=2026-11-01&to=2026-11-30&bucket=minute&tz=utc',
    });
    expect(screen.getByRole('combobox', { name: 'Range' })).toHaveValue('custom');
    expect(screen.getByLabelText('From')).toHaveValue('2026-11-01');
    expect(screen.getByLabelText('To')).toHaveValue('2026-11-30');
    expect(screen.getByRole('combobox', { name: 'Bucket' })).toHaveValue('day');
    expect(
      screen.getByRole('combobox', { name: 'Display timezone' }),
    ).toHaveValue('utc');
  });

  it('applies a custom range and refuses an inverted one', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(DateRangePicker);
    expect(screen.queryByLabelText('From')).not.toBeInTheDocument();

    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Range' }),
      'custom',
    );
    // Nothing is written until a valid range is applied.
    expect(view.search()).toBe('');
    const from = screen.getByLabelText('From');
    const to = screen.getByLabelText('To');

    await user.type(from, '2026-11-30');
    await user.type(to, '2026-11-01');
    await user.click(screen.getByRole('button', { name: 'Apply range' }));
    expect(await screen.findByRole('alert')).toHaveTextContent(
      'From not after To',
    );
    expect(from).toHaveAttribute('aria-invalid', 'true');
    expect(view.search()).toBe('');

    await user.clear(from);
    await user.type(from, '2026-10-01');
    await user.click(screen.getByRole('button', { name: 'Apply range' }));
    await waitFor(() => {
      expect(Object.fromEntries(view.params())).toEqual({
        range: 'custom',
        from: '2026-10-01',
        to: '2026-11-01',
      });
    });
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();

    await user.selectOptions(screen.getByRole('combobox', { name: 'Range' }), '7d');
    await waitFor(() => {
      expect(view.search()).toBe('?range=7d');
    });
    expect(screen.queryByLabelText('From')).not.toBeInTheDocument();
  });

  it('can hide the bucket and timezone selectors', async () => {
    await renderInRouter(() => (
      <DateRangePicker showBucket={false} showTimezone={false} />
    ));
    expect(screen.getAllByRole('combobox')).toHaveLength(1);
  });
});

const ANALYTICS_FIELDS = [
  'short_code',
  'target_domain',
  'referrer_domain',
  'risk_level',
  'visitor_profile_id',
] as const;

const PAGINATION = { sortFields: LINK_SORT_FIELDS } as const;

function AnalyticsBar() {
  const controls = useFilters(ANALYTICS_FIELDS);
  const { pageRequest } = usePagination(PAGINATION);
  return (
    <>
      <GlobalFilterBar fields={ANALYTICS_FIELDS} controls={controls} delayMs={FILTER_DELAY_MS} />
      <output data-testid="page">{pageRequest.page}</output>
      <output data-testid="filters">{JSON.stringify(controls.filters)}</output>
    </>
  );
}

// A bar asked (against its types) to render a control the list's
// `useFilters` allowlist does not contain.
function MismatchedBar() {
  const controls = useFilters(['tag'] as const);
  const fields = ['tag', 'risk_level', 'target_domain'] as unknown as readonly [
    'tag',
  ];
  return (
    <>
      <GlobalFilterBar fields={fields} controls={controls} delayMs={FILTER_DELAY_MS} />
      <output data-testid="filters">{JSON.stringify(controls.filters)}</output>
    </>
  );
}

describe('GlobalFilterBar', () => {
  it('cannot put a filter into the URL that the list did not declare', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const view = await renderInRouter(MismatchedBar, {
      path: '/list?target_domain=old.example',
    });
    const { user, advance, until } = installFakeTime();
    // The undeclared value in the URL is neither shown nor reported.
    expect(screen.getByRole('textbox', { name: 'Target domain' })).toHaveValue(
      '',
    );
    expect(screen.getByTestId('filters')).toHaveTextContent('{}');

    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Risk level' }),
      'high',
    );
    await user.type(
      screen.getByRole('textbox', { name: 'Target domain' }),
      'example.com',
    );
    await advance(FILTER_DELAY_MS);
    await user.type(screen.getByRole('textbox', { name: 'Tag' }), 'spring');
    await advance(FILTER_DELAY_MS);
    await until(() => {
      expect(screen.getByTestId('filters')).toHaveTextContent(
        '{"tag":"spring"}',
      );
    });
    expect(Object.fromEntries(view.params())).toEqual({
      target_domain: 'old.example',
      tag: 'spring',
    });
    expect(view.params().has('risk_level')).toBe(false);
  });

  it('has a label for every filter of the shared vocabulary, and no more', () => {
    expect(Object.keys(FILTER_LABELS).sort()).toEqual([...FILTER_FIELDS].sort());
    const names: readonly FilterField[] = FILTER_FIELDS;
    // The reconciled vocabulary: no address filter, no bot filter.
    expect(names).not.toContain('ip');
    expect(names).not.toContain('ip_address');
    expect(names).not.toContain('bot_status');
    for (const label of Object.values(FILTER_LABELS)) {
      expect(label).not.toMatch(/bot|full ip|ip address/i);
    }
  });

  it('renders only the requested fields, each with a visible label', async () => {
    await renderInRouter(AnalyticsBar);
    const bar = screen.getByRole('search', { name: 'Filters' });
    expect(
      within(bar)
        .getAllByText(/./, { selector: 'label' })
        .map((label) => label.textContent),
    ).toEqual([
      'Short code',
      'Target domain',
      'Referrer domain',
      'Risk level',
      'Visitor profile ID',
    ]);
    expect(
      optionValues(within(bar).getByRole('combobox', { name: 'Risk level' })),
    ).toEqual(['', 'low', 'medium', 'high', 'critical']);
    expect(within(bar).queryByLabelText('Status')).not.toBeInTheDocument();
    expect(within(bar).queryByLabelText(/bot/i)).not.toBeInTheDocument();
    expect(
      within(bar).queryByRole('button', { name: 'Clear all filters' }),
    ).not.toBeInTheDocument();
  });

  it('normalises typed values on their way into the URL and resets the page', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const view = await renderInRouter(AnalyticsBar, { path: '/list?page=4' });
    expect(screen.getByTestId('page')).toHaveTextContent('4');
    const { user, advance, until } = installFakeTime();

    await user.type(
      screen.getByRole('textbox', { name: 'Target domain' }),
      'Example.COM',
    );
    // Nothing is applied while the keys arrive ...
    expect(view.search()).toBe('?page=4');
    await advance(FILTER_DELAY_MS);
    // ... and the whole value is, once, after the pause.
    await until(() => {
      expect(view.search()).toBe('?target_domain=example.com');
    });
    expect(screen.getByTestId('page')).toHaveTextContent('1');

    // A value that is not a valid short code never becomes a filter, even
    // though a prefix of it ("no") is one: on the fake clock the debounce
    // cannot fire between two keys.
    const shortCode = screen.getByRole('textbox', { name: 'Short code' });
    await user.type(shortCode, 'no spaces allowed');
    await advance(10 * FILTER_DELAY_MS);
    expect(shortCode).toHaveValue('no spaces allowed');
    expect(shortCode).toHaveAttribute('aria-invalid', 'true');
    expect(view.search()).toBe('?target_domain=example.com');
    expect(screen.getByTestId('filters')).toHaveTextContent(
      '{"target_domain":"example.com"}',
    );

    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Risk level' }),
      'high',
    );
    await until(() => {
      expect(Object.fromEntries(view.params())).toEqual({
        target_domain: 'example.com',
        risk_level: 'high',
      });
    });
  });

  it('restores from the URL, shows chips, and clears', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(AnalyticsBar, {
      path: '/list?risk_level=critical&referrer_domain=news.example&bot_status=bot&risk_level_x=1',
    });
    expect(screen.getByRole('combobox', { name: 'Risk level' })).toHaveValue(
      'critical',
    );
    expect(screen.getByRole('textbox', { name: 'Referrer domain' })).toHaveValue(
      'news.example',
    );
    const chips = screen.getByRole('list', { name: 'Active filters' });
    expect(
      within(chips)
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['Referrer domain: news.example×', 'Risk level: Critical×']);

    await user.click(screen.getByRole('button', { name: 'Clear all filters' }));
    await waitFor(() => {
      expect(view.params().has('risk_level')).toBe(false);
    });
    expect(view.params().has('referrer_domain')).toBe(false);
    expect(screen.getByRole('combobox', { name: 'Risk level' })).toHaveValue('');
    expect(screen.getByRole('textbox', { name: 'Referrer domain' })).toHaveValue(
      '',
    );
    expect(
      screen.queryByRole('list', { name: 'Active filters' }),
    ).not.toBeInTheDocument();
    // Keys this bar does not own are left alone.
    expect(view.params().get('bot_status')).toBe('bot');
  });

  it('keeps an invalid draft in its field and the applied filter in the URL', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const view = await renderInRouter(AnalyticsBar);
    const { user, advance, until } = installFakeTime();
    const shortCode = screen.getByRole('textbox', { name: 'Short code' });

    // "abc" is applied ...
    await user.type(shortCode, 'abc');
    await advance(FILTER_DELAY_MS);
    await until(() => {
      expect(view.search()).toBe('?short_code=abc');
    });
    // ... then one more key makes the text an invalid short code.
    await user.type(shortCode, '!');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    await advance(FILTER_DELAY_MS);
    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent('Use 1-64 letters, digits, "_" or "-" only.');
    expect(shortCode).toHaveAttribute('aria-invalid', 'true');
    expect(shortCode.getAttribute('aria-describedby')).toContain(alert.id);

    // The field was not emptied, and the filter that was applied still is.
    expect(shortCode).toHaveValue('abc!');
    expect(shortCode).toHaveFocus();
    expect(view.search()).toBe('?short_code=abc');
    expect(screen.getByTestId('filters')).toHaveTextContent(
      '{"short_code":"abc"}',
    );
    expect(
      screen.getByRole('button', { name: 'Remove filter Short code: abc' }),
    ).toBeInTheDocument();

    // Corrected to a valid value: it is committed and the message goes.
    await user.type(shortCode, '{Backspace}');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    await user.type(shortCode, 'd');
    await advance(FILTER_DELAY_MS);
    await until(() => {
      expect(view.search()).toBe('?short_code=abcd');
    });
    expect(shortCode).toHaveValue('abcd');
    expect(shortCode).not.toHaveAttribute('aria-invalid');
  });

  it('empties a focused field on "Clear all"', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const view = await renderInRouter(AnalyticsBar, {
      path: '/list?short_code=abc&risk_level=high',
    });
    const { user, advance, until } = installFakeTime();
    const shortCode = screen.getByRole('textbox', { name: 'Short code' });
    await user.click(shortCode);
    await user.type(shortCode, '!');
    await advance(FILTER_DELAY_MS);
    expect(screen.getByRole('alert')).toBeInTheDocument();

    // Dispatched directly, so the field keeps focus (a keyboard shortcut,
    // or a browser whose buttons do not take focus on click).
    fireEvent.click(screen.getByRole('button', { name: 'Clear all filters' }));
    await until(() => {
      expect(view.search()).toBe('');
    });
    await until(() => {
      expect(shortCode).toHaveValue('');
    });
    expect(shortCode).toHaveFocus();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.getByTestId('filters')).toHaveTextContent('{}');
    // The discarded draft is not committed later either.
    await advance(10 * FILTER_DELAY_MS);
    expect(view.search()).toBe('');
  });

  it('restores a focused field from the URL on Back and Forward', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const view = await renderInRouter(AnalyticsBar, {
      path: '/list?short_code=abc',
    });
    const { user, advance, until } = installFakeTime();
    // A deliberate step, so there is a history entry to go back to.
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Risk level' }),
      'high',
    );
    await until(() => {
      expect(view.params().get('risk_level')).toBe('high');
    });
    const shortCode = screen.getByRole('textbox', { name: 'Short code' });
    await user.type(shortCode, 'd');
    await advance(FILTER_DELAY_MS);
    await until(() => {
      expect(Object.fromEntries(view.params())).toEqual({
        short_code: 'abcd',
        risk_level: 'high',
      });
    });
    // Leave an invalid draft in the focused field as well.
    await user.type(shortCode, '!');
    await advance(FILTER_DELAY_MS);
    expect(screen.getByRole('alert')).toBeInTheDocument();
    expect(shortCode).toHaveFocus();

    act(() => {
      view.back();
    });
    await until(() => {
      expect(view.search()).toBe('?short_code=abc');
    });
    await until(() => {
      expect(shortCode).toHaveValue('abc');
    });
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.getByRole('combobox', { name: 'Risk level' })).toHaveValue('');

    act(() => {
      view.forward();
    });
    await until(() => {
      expect(shortCode).toHaveValue('abcd');
    });
    expect(screen.getByRole('combobox', { name: 'Risk level' })).toHaveValue(
      'high',
    );
    expect(shortCode).toHaveFocus();
    // Restoring the field did not write anything back.
    await advance(10 * FILTER_DELAY_MS);
    expect(Object.fromEntries(view.params())).toEqual({
      short_code: 'abcd',
      risk_level: 'high',
    });
  });

  it('can host the date range picker', async () => {
    await renderInRouter(() => {
      const controls = useFilters(['status'] as const);
      return (
        <GlobalFilterBar
          fields={['status'] as const}
          controls={controls}
          showDateRange
        />
      );
    });
    expect(screen.getByRole('form', { name: 'Date range' })).toBeInTheDocument();
    expect(
      optionValues(screen.getByRole('combobox', { name: 'Status' })),
    ).toEqual(['', 'all', 'active', 'disabled', 'expired', 'deleted']);
  });
});
