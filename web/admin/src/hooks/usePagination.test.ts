import { act, waitFor } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { LINK_SORT_FIELDS } from '../model/pagination';
import { renderHookInRouter } from '../test/renderHookInRouter';
import { usePagination } from './usePagination';

const PAGINATION = {
  sortFields: LINK_SORT_FIELDS,
  defaultSortBy: 'created_at',
} as const;

const DEFAULT_PAGE_REQUEST = {
  page: 1,
  page_size: 50,
  sort_by: 'created_at',
  sort_direction: 'desc',
};

async function run(action: () => void): Promise<void> {
  await act(async () => {
    action();
    await Promise.resolve();
  });
}

describe('usePagination', () => {
  it('starts from the list defaults', async () => {
    const hook = await renderHookInRouter(() => usePagination(PAGINATION));
    expect(hook.result.current.pageRequest).toEqual(DEFAULT_PAGE_REQUEST);
    expect(hook.search()).toBe('');
  });

  it('clamps and repairs values taken from the URL', async () => {
    const hook = await renderHookInRouter(() => usePagination(PAGINATION), {
      path: '/list?page=-4&page_size=100000&sort_by=secret&sort_direction=up',
    });
    expect(hook.result.current.pageRequest).toEqual({
      ...DEFAULT_PAGE_REQUEST,
      page_size: 500,
    });
  });

  it('writes page changes to the URL and reads them back', async () => {
    const hook = await renderHookInRouter(() => usePagination(PAGINATION));
    await run(() => {
      hook.result.current.setPage(3);
    });
    await waitFor(() => {
      expect(hook.result.current.pageRequest.page).toBe(3);
    });
    expect(hook.search()).toBe('?page=3');
  });

  it('returns to page 1 when the page size or sort changes', async () => {
    const hook = await renderHookInRouter(() => usePagination(PAGINATION), {
      path: '/list?page=5',
    });
    await run(() => {
      hook.result.current.setPageSize(9999);
    });
    await waitFor(() => {
      expect(hook.result.current.pageRequest).toEqual({
        ...DEFAULT_PAGE_REQUEST,
        page_size: 500,
      });
    });

    await run(() => {
      hook.result.current.setPage(4);
    });
    await run(() => {
      hook.result.current.setSort('slug', 'asc');
    });
    await waitFor(() => {
      expect(hook.result.current.pageRequest).toEqual({
        page: 1,
        page_size: 500,
        sort_by: 'slug',
        sort_direction: 'asc',
      });
    });
    expect(hook.params().get('sort_by')).toBe('slug');
    expect(hook.params().get('sort_direction')).toBe('asc');
    expect(hook.params().has('page')).toBe(false);
  });

  it('toggles the direction of the current sort field', async () => {
    const hook = await renderHookInRouter(() => usePagination(PAGINATION));
    await run(() => {
      hook.result.current.toggleSort('created_at');
    });
    await waitFor(() => {
      expect(hook.result.current.pageRequest.sort_direction).toBe('asc');
    });
    await run(() => {
      hook.result.current.toggleSort('slug');
    });
    await waitFor(() => {
      expect(hook.result.current.pageRequest).toMatchObject({
        sort_by: 'slug',
        sort_direction: 'desc',
      });
    });
  });

  it('ignores a sort field outside the allowlist', async () => {
    const hook = await renderHookInRouter(() => usePagination(PAGINATION));
    await run(() => {
      hook.result.current.setSort('password' as 'slug');
    });
    expect(hook.result.current.pageRequest).toEqual(DEFAULT_PAGE_REQUEST);
    expect(hook.search()).toBe('');
  });

  it('resets to defaults', async () => {
    const hook = await renderHookInRouter(() => usePagination(PAGINATION), {
      path: '/list?page=5&page_size=25&sort_by=slug&keep=1',
    });
    await run(() => {
      hook.result.current.reset();
    });
    await waitFor(() => {
      expect(hook.result.current.pageRequest).toEqual(DEFAULT_PAGE_REQUEST);
    });
    expect(hook.search()).toBe('?keep=1');
  });

  it('persists across a simulated navigation (reload of the same URL, Back)', async () => {
    const first = await renderHookInRouter(() => usePagination(PAGINATION));
    await run(() => {
      first.result.current.setPageSize(100);
    });
    await run(() => {
      first.result.current.setPage(2);
    });
    await waitFor(() => {
      expect(first.result.current.pageRequest.page).toBe(2);
    });
    const url = `/list${first.search()}`;
    const expected = first.result.current.pageRequest;

    // Leaving the list and coming back with Back restores the state.
    await first.go('/other');
    expect(first.result.current.pageRequest).toEqual(DEFAULT_PAGE_REQUEST);
    await first.back();
    await waitFor(() => {
      expect(first.result.current.pageRequest).toEqual(expected);
    });
    first.unmount();

    // A fresh app opened on the shared URL shows the same state.
    const second = await renderHookInRouter(() => usePagination(PAGINATION), {
      path: url,
    });
    expect(second.result.current.pageRequest).toEqual(expected);
  });

  it('keeps two prefixed tables apart', async () => {
    const hook = await renderHookInRouter(() => ({
      main: usePagination(PAGINATION),
      events: usePagination({ ...PAGINATION, prefix: 'ev_' }),
    }));
    await run(() => {
      hook.result.current.events.setPage(4);
    });
    await waitFor(() => {
      expect(hook.result.current.events.pageRequest.page).toBe(4);
    });
    expect(hook.result.current.main.pageRequest.page).toBe(1);
    expect(hook.search()).toBe('?ev_page=4');
  });

  it('keeps the request identity stable across unrelated renders', async () => {
    const hook = await renderHookInRouter(() =>
      usePagination({ sortFields: ['slug'] }),
    );
    const before = hook.result.current.pageRequest;
    await hook.go('/list?unrelated=1');
    expect(hook.result.current.pageRequest).toBe(before);
  });
});
