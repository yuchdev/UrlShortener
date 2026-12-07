import { act, waitFor } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { DEFAULT_DATE_RANGE, SECONDS_PER_DAY } from '../model/analytics';
import { LINK_SORT_FIELDS } from '../model/pagination';
import { renderHookInRouter } from '../test/renderHookInRouter';
import { useDateRange } from './useDateRange';
import { useFilters } from './useFilters';
import { usePagination } from './usePagination';

const PAGINATION = {
  sortFields: LINK_SORT_FIELDS,
  defaultSortBy: 'created_at',
} as const;

async function run(action: () => void): Promise<void> {
  await act(async () => {
    action();
    await Promise.resolve();
  });
}

describe('useFilters', () => {
  const FIELDS = ['status', 'q', 'tag'] as const;

  it('reads valid filters and drops invalid ones', async () => {
    const hook = await renderHookInRouter(() => useFilters(FIELDS), {
      path: '/list?status=disabled&q=promo&tag=%0A&risk_level=high',
    });
    expect(hook.result.current.filters).toEqual({
      status: 'disabled',
      q: 'promo',
    });
  });

  it('writes filters and returns the list to page 1 in one navigation', async () => {
    const hook = await renderHookInRouter(
      () => ({
        filters: useFilters(FIELDS),
        pagination: usePagination(PAGINATION),
      }),
      { path: '/list?page=6&page_size=25' },
    );
    const entries = hook.historyLength();

    await run(() => {
      hook.result.current.filters.setFilters({ status: 'expired', q: ' x ' });
    });
    await waitFor(() => {
      expect(hook.result.current.filters.filters).toEqual({
        status: 'expired',
        q: 'x',
      });
    });
    expect(hook.result.current.pagination.pageRequest).toMatchObject({
      page: 1,
      page_size: 25,
    });
    expect(hook.historyLength()).toBe(entries + 1);
  });

  it('never reads or writes a filter outside its allowlist', async () => {
    const hook = await renderHookInRouter(() => useFilters(FIELDS), {
      path: '/list?risk_level=high&referrer_domain=news.example',
    });
    expect(hook.result.current.filters).toEqual({});

    // A caller that defeats the types still cannot add an undeclared filter.
    const hostile = {
      q: 'kept',
      target_domain: 'example.com',
      ip_id: '42',
      evil: '1',
    } as unknown as Parameters<typeof hook.result.current.setFilters>[0];
    await run(() => {
      hook.result.current.setFilters(hostile);
    });
    await waitFor(() => {
      expect(hook.result.current.filters).toEqual({ q: 'kept' });
    });
    expect(Object.keys(hook.result.current.filters)).toEqual(['q']);
    // The undeclared keys were not written; foreign URL keys are untouched.
    expect(Object.fromEntries(hook.params())).toEqual({
      risk_level: 'high',
      referrer_domain: 'news.example',
      q: 'kept',
    });
  });

  it('clears one filter with undefined or blank text, and all with clearFilters', async () => {
    const hook = await renderHookInRouter(() => useFilters(FIELDS), {
      path: '/list?status=active&q=abc&tag=t',
    });
    await run(() => {
      hook.result.current.setFilters({ q: '' });
    });
    await waitFor(() => {
      expect(hook.result.current.filters).toEqual({ status: 'active', tag: 't' });
    });
    await run(() => {
      hook.result.current.setFilters({ status: undefined });
    });
    await waitFor(() => {
      expect(hook.result.current.filters).toEqual({ tag: 't' });
    });
    await run(() => {
      hook.result.current.clearFilters();
    });
    await waitFor(() => {
      expect(hook.result.current.filters).toEqual({});
    });
    expect(hook.search()).toBe('');
  });

  it('ignores a malformed value instead of clearing the applied filter', async () => {
    const hook = await renderHookInRouter(() => useFilters(FIELDS), {
      path: '/list?status=active&q=abc&tag=t&page=3',
    });
    const entries = hook.historyLength();
    const hostile = { status: 'bogus' } as unknown as Parameters<
      typeof hook.result.current.setFilters
    >[0];
    await run(() => {
      // A control character, an over-long value, an unknown status.
      hook.result.current.setFilters({ q: 'a\nb' });
      hook.result.current.setFilters({ tag: 'x'.repeat(200) });
      hook.result.current.setFilters(hostile);
    });
    // Nothing was navigated: same URL (page included), same history.
    expect(hook.search()).toBe('?status=active&q=abc&tag=t&page=3');
    expect(hook.historyLength()).toBe(entries);

    // A patch mixing a valid and a malformed value applies the valid one.
    await run(() => {
      hook.result.current.setFilters({ q: ' abcd ', tag: 'bad\ttag' });
    });
    await waitFor(() => {
      expect(hook.result.current.filters).toEqual({
        status: 'active',
        q: 'abcd',
        tag: 't',
      });
    });
  });

  it('replaces the history entry while typing', async () => {
    const hook = await renderHookInRouter(() => useFilters(FIELDS));
    const entries = hook.historyLength();
    for (const q of ['a', 'ab', 'abc']) {
      await run(() => {
        hook.result.current.setFilters({ q }, { replace: true });
      });
    }
    await waitFor(() => {
      expect(hook.result.current.filters.q).toBe('abc');
    });
    expect(hook.historyLength()).toBe(entries);
  });

  it('persists across a simulated navigation', async () => {
    const hook = await renderHookInRouter(() => useFilters(FIELDS));
    await run(() => {
      hook.result.current.setFilters({ status: 'deleted', tag: 'a&b' });
    });
    await waitFor(() => {
      expect(hook.result.current.filters.tag).toBe('a&b');
    });
    const url = `/list${hook.search()}`;
    hook.unmount();

    const reopened = await renderHookInRouter(() => useFilters(FIELDS), {
      path: url,
    });
    expect(reopened.result.current.filters).toEqual({
      status: 'deleted',
      tag: 'a&b',
    });
  });
});

describe('useDateRange', () => {
  it('defaults to the last 24 hours in local time', async () => {
    const hook = await renderHookInRouter(() => useDateRange());
    expect(hook.result.current.dateRange).toEqual(DEFAULT_DATE_RANGE);
  });

  it('falls back to defaults for an invalid URL', async () => {
    const hook = await renderHookInRouter(() => useDateRange(), {
      path: '/list?range=custom&from=2026-09-09&to=2026-01-01&bucket=minute&tz=moon',
    });
    expect(hook.result.current.dateRange).toEqual(DEFAULT_DATE_RANGE);
  });

  it('selects a preset and derives its bucket', async () => {
    const hook = await renderHookInRouter(() => useDateRange(), {
      path: '/list?bucket=week&tz=utc',
    });
    await run(() => {
      hook.result.current.setPreset('30d');
    });
    await waitFor(() => {
      expect(hook.result.current.dateRange).toEqual({
        kind: 'preset',
        preset: '30d',
        bucket: 'day',
        timezone: 'utc',
      });
    });
    expect(hook.search()).toBe('?tz=utc&range=30d');
  });

  it('changes bucket and timezone independently', async () => {
    const hook = await renderHookInRouter(() => useDateRange());
    await run(() => {
      hook.result.current.setBucket('day');
    });
    await run(() => {
      hook.result.current.setTimezone('utc');
    });
    await waitFor(() => {
      expect(hook.result.current.dateRange).toEqual({
        kind: 'preset',
        preset: '24h',
        bucket: 'day',
        timezone: 'utc',
      });
    });
    expect(hook.params().get('bucket')).toBe('day');
    expect(hook.params().get('tz')).toBe('utc');
  });

  it('accepts a custom range and refuses a reversed or malformed one', async () => {
    const hook = await renderHookInRouter(() => useDateRange());
    let accepted = true;
    await run(() => {
      accepted = hook.result.current.setCustomRange('2026-03-10', '2026-03-01');
    });
    expect(accepted).toBe(false);
    await run(() => {
      accepted = hook.result.current.setCustomRange('03/01/2026', '2026-03-10');
    });
    expect(accepted).toBe(false);
    expect(hook.search()).toBe('');

    await run(() => {
      accepted = hook.result.current.setCustomRange('2026-03-01', '2026-03-10');
    });
    expect(accepted).toBe(true);
    await waitFor(() => {
      expect(hook.result.current.dateRange).toEqual({
        kind: 'custom',
        from: '2026-03-01',
        to: '2026-03-10',
        bucket: 'day',
        timezone: 'local',
      });
    });
  });

  it('caps a custom range at 366 days', async () => {
    const hook = await renderHookInRouter(() => useDateRange());
    await run(() => {
      hook.result.current.setCustomRange('2020-01-01', '2026-06-30');
    });
    await waitFor(() => {
      expect(hook.result.current.dateRange).toMatchObject({
        from: '2025-06-30',
        to: '2026-06-30',
      });
    });
    const range = hook.result.current.resolve();
    expect(range.to - range.from).toBeLessThanOrEqual(366 * SECONDS_PER_DAY);
  });

  it('resolves wire parameters in UTC epoch seconds', async () => {
    const hook = await renderHookInRouter(() => useDateRange(), {
      path: '/list?range=custom&from=2026-11-01&to=2026-11-02&tz=utc',
    });
    expect(hook.result.current.resolve()).toEqual({
      from: Date.UTC(2026, 10, 1) / 1000,
      to: Date.UTC(2026, 10, 3) / 1000 - 1,
      bucket: 'hour',
      timezone: 'UTC',
    });

    const now = Date.UTC(2026, 11, 2, 12, 0, 0);
    await run(() => {
      hook.result.current.setPreset('7d');
    });
    await waitFor(() => {
      expect(hook.result.current.dateRange.kind).toBe('preset');
    });
    expect(hook.result.current.resolve(now)).toEqual({
      from: now / 1000 - 7 * SECONDS_PER_DAY,
      to: now / 1000,
      bucket: 'day',
      timezone: 'UTC',
    });
  });

  it('formats timestamps in the selected mode', async () => {
    const hook = await renderHookInRouter(() => useDateRange(), {
      path: '/list?tz=utc',
    });
    const text = hook.result.current.format(Date.UTC(2026, 0, 5, 23, 59) / 1000);
    expect(text).toContain('23:59');
    expect(text).toContain('UTC');
  });

  it('persists across a simulated navigation', async () => {
    const hook = await renderHookInRouter(() => useDateRange());
    await run(() => {
      hook.result.current.setPreset('90d');
    });
    await run(() => {
      hook.result.current.setTimezone('utc');
    });
    await waitFor(() => {
      expect(hook.result.current.dateRange.timezone).toBe('utc');
    });
    const expected = hook.result.current.dateRange;
    const url = `/list${hook.search()}`;

    await hook.go('/other');
    await hook.back();
    await waitFor(() => {
      expect(hook.result.current.dateRange).toEqual(expected);
    });
    hook.unmount();

    const reopened = await renderHookInRouter(() => useDateRange(), {
      path: url,
    });
    expect(reopened.result.current.dateRange).toEqual(expected);
  });
});
