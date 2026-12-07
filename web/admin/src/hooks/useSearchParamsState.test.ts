import { act, waitFor } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import {
  parseIntegerParam,
  type SearchParamsCodec,
} from '../model/searchParams';
import { renderHookInRouter } from '../test/renderHookInRouter';
import { useSearchParamsState } from './useSearchParamsState';

interface Sample {
  count: number;
  text: string;
}

/** Minimal codec: `count` defaults to 1 (max 9), `text` defaults to ''. */
const sampleCodec: SearchParamsCodec<Sample> = {
  keys: ['count', 'text'],
  parse: (raw) => ({
    count: Math.min(9, Math.max(1, parseIntegerParam(raw.count) ?? 1)),
    text: raw.text ?? '',
  }),
  serialize: (state) => ({
    count: state.count === 1 ? undefined : state.count,
    text: state.text === '' ? undefined : state.text,
  }),
};

async function run(action: () => void): Promise<void> {
  await act(async () => {
    action();
    await Promise.resolve();
  });
}

describe('useSearchParamsState', () => {
  it('returns codec defaults for a URL without params', async () => {
    const hook = await renderHookInRouter(() =>
      useSearchParamsState(sampleCodec),
    );
    expect(hook.result.current[0]).toEqual({ count: 1, text: '' });
  });

  it('reads typed state from the initial URL', async () => {
    const hook = await renderHookInRouter(
      () => useSearchParamsState(sampleCodec),
      { path: '/list?count=4&text=abc' },
    );
    expect(hook.result.current[0]).toEqual({ count: 4, text: 'abc' });
  });

  it('repairs invalid URL values instead of throwing', async () => {
    const hook = await renderHookInRouter(
      () => useSearchParamsState(sampleCodec),
      { path: '/list?count=-3&count=7&text=' },
    );
    expect(hook.result.current[0]).toEqual({ count: 1, text: '' });
  });

  it('round-trips a patch through the URL and omits defaults', async () => {
    const hook = await renderHookInRouter(() =>
      useSearchParamsState(sampleCodec),
    );

    await run(() => {
      hook.result.current[1]({ count: 5, text: 'hello world' });
    });
    await waitFor(() => {
      expect(hook.result.current[0]).toEqual({ count: 5, text: 'hello world' });
    });
    expect(hook.params().get('count')).toBe('5');
    expect(hook.params().get('text')).toBe('hello world');

    await run(() => {
      hook.result.current[1]({ count: 1 });
    });
    await waitFor(() => {
      expect(hook.result.current[0]).toEqual({ count: 1, text: 'hello world' });
    });
    expect(hook.params().has('count')).toBe(false);
  });

  it.each(['123', 'true', 'null', '1e5', '{"a":1}', '"quoted"', ' a&b=c '])(
    'round-trips the text %j exactly',
    async (text) => {
      const hook = await renderHookInRouter(() =>
        useSearchParamsState(sampleCodec),
      );
      await run(() => {
        hook.result.current[1]({ text });
      });
      await waitFor(() => {
        expect(hook.result.current[0].text).toBe(text);
      });
    },
  );

  it('keeps hand-typed numeric-looking text as text', async () => {
    const hook = await renderHookInRouter(
      () => useSearchParamsState(sampleCodec),
      { path: '/list?text=1e5' },
    );
    expect(hook.result.current[0].text).toBe('1e5');

    // An unrelated change must not rewrite it either.
    await run(() => {
      hook.result.current[1]({ count: 2 });
    });
    await waitFor(() => {
      expect(hook.result.current[0]).toEqual({ count: 2, text: '1e5' });
    });
  });

  it('applies an updater to the latest state, even within one tick', async () => {
    const hook = await renderHookInRouter(() =>
      useSearchParamsState(sampleCodec),
    );
    await run(() => {
      const setState = hook.result.current[1];
      setState((previous) => ({ ...previous, count: previous.count + 1 }));
      setState((previous) => ({ ...previous, count: previous.count + 1 }));
    });
    await waitFor(() => {
      expect(hook.result.current[0].count).toBe(3);
    });
  });

  it('leaves search params it does not own untouched', async () => {
    const hook = await renderHookInRouter(
      () => useSearchParamsState(sampleCodec),
      { path: '/list?other=keep&count=2' },
    );
    await run(() => {
      hook.result.current[1]({ count: 3 });
    });
    await waitFor(() => {
      expect(hook.params().get('count')).toBe('3');
    });
    expect(hook.params().get('other')).toBe('keep');
  });

  it('clears resetKeys together with the change', async () => {
    const hook = await renderHookInRouter(
      () => useSearchParamsState(sampleCodec, { resetKeys: ['page'] }),
      { path: '/list?page=7&other=keep' },
    );
    await run(() => {
      hook.result.current[1]({ text: 'x' });
    });
    await waitFor(() => {
      expect(hook.params().get('text')).toBe('x');
    });
    expect(hook.params().has('page')).toBe(false);
    expect(hook.params().get('other')).toBe('keep');
  });

  it('pushes by default and replaces on request', async () => {
    const hook = await renderHookInRouter(() =>
      useSearchParamsState(sampleCodec),
    );
    const initial = hook.historyLength();

    await run(() => {
      hook.result.current[1]({ count: 2 });
    });
    await waitFor(() => {
      expect(hook.result.current[0].count).toBe(2);
    });
    expect(hook.historyLength()).toBe(initial + 1);

    await run(() => {
      hook.result.current[1]({ count: 3 }, { replace: true });
    });
    await waitFor(() => {
      expect(hook.result.current[0].count).toBe(3);
    });
    expect(hook.historyLength()).toBe(initial + 1);
  });

  it('restores the previous state on Back', async () => {
    const hook = await renderHookInRouter(() =>
      useSearchParamsState(sampleCodec),
    );
    await run(() => {
      hook.result.current[1]({ count: 2 });
    });
    await waitFor(() => {
      expect(hook.result.current[0].count).toBe(2);
    });
    await run(() => {
      hook.result.current[1]({ count: 6 });
    });
    await waitFor(() => {
      expect(hook.result.current[0].count).toBe(6);
    });

    await hook.back();
    await waitFor(() => {
      expect(hook.result.current[0].count).toBe(2);
    });
  });

  it('follows the URL when it changes from outside', async () => {
    const hook = await renderHookInRouter(() =>
      useSearchParamsState(sampleCodec),
    );
    await hook.go('/list?count=8&text=shared');
    await waitFor(() => {
      expect(hook.result.current[0]).toEqual({ count: 8, text: 'shared' });
    });
  });

  it('keeps the state identity while only foreign params change', async () => {
    const hook = await renderHookInRouter(
      () => useSearchParamsState(sampleCodec),
      { path: '/list?count=2' },
    );
    const before = hook.result.current[0];
    const setBefore = hook.result.current[1];
    await hook.go('/list?count=2&other=1');
    expect(hook.search()).toContain('other=1');
    expect(hook.result.current[0]).toBe(before);
    expect(hook.result.current[1]).toBe(setBefore);
  });
});
