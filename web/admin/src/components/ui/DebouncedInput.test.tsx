import { act, fireEvent, render, screen } from '@testing-library/react';
import { useEffect, useState } from 'react';
import { describe, expect, it } from 'vitest';

import { parseFilterDraft } from '../../model/filters';
import { installFakeTime } from '../../test/fakeTime';
import { DebouncedInput, type DraftResult } from './DebouncedInput';

const DELAY = 300;

function parseCode(text: string): DraftResult {
  return parseFilterDraft('short_code', text);
}

function parseDomain(text: string): DraftResult {
  return parseFilterDraft('target_domain', text);
}

function parseText(text: string): DraftResult {
  return parseFilterDraft('q', text);
}

interface RigOptions {
  /** The value applied at mount. */
  initial?: string;
  /** The owner's acceptance rule. Defaults to the short-code rule. */
  parse?: (text: string) => DraftResult;
  /**
   * `false` models an owner that applies commits later (a URL round trip):
   * the test applies them with `rig.apply`.
   */
  applyAtOnce?: boolean;
}

interface Rig {
  /** Every committed value, oldest first. */
  commits: string[];
  /** The text field. */
  input: HTMLInputElement;
  /** The value the owner has applied. */
  applied: () => string;
  /** Changes the applied value from outside (clear-all, Back/Forward). */
  apply: (value: string) => void;
  unmount: () => void;
}

/** Mounts the field under an owner that holds the applied value. */
function mount(options: RigOptions = {}): Rig {
  const { initial = '', parse = parseCode, applyAtOnce = true } = options;
  const commits: string[] = [];
  let setApplied: (value: string) => void = () => undefined;

  function Owner() {
    const [value, setValue] = useState(initial);
    useEffect(() => {
      setApplied = setValue;
    }, []);
    return (
      <>
        <DebouncedInput
          label="Field"
          value={value}
          parse={parse}
          delayMs={DELAY}
          onCommit={(next) => {
            commits.push(next);
            if (applyAtOnce) {
              setValue(next);
            }
          }}
        />
        <output data-testid="applied">{value}</output>
        <button
          type="button"
          onClick={() => {
            setValue('');
          }}
        >
          Clear all
        </button>
      </>
    );
  }

  const view = render(<Owner />);
  return {
    commits,
    input: screen.getByRole('textbox', { name: 'Field' }),
    applied: () => screen.getByTestId('applied').textContent,
    apply: (value) => {
      act(() => {
        setApplied(value);
      });
    },
    unmount: view.unmount,
  };
}

describe('DebouncedInput: committing', () => {
  it('commits once after the quiet period, not once per key', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();

    await user.type(rig.input, 'abc');
    expect(rig.input).toHaveValue('abc');
    expect(rig.commits).toEqual([]);

    await advance(DELAY - 1);
    expect(rig.commits).toEqual([]);
    await advance(1);
    expect(rig.commits).toEqual(['abc']);
    expect(rig.applied()).toBe('abc');

    // Nothing further is sent however long the field then sits idle.
    await advance(10 * DELAY);
    expect(rig.commits).toEqual(['abc']);
  });

  it('restarts the wait on every edit', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();

    await user.type(rig.input, 'ab');
    await advance(DELAY - 1);
    await user.type(rig.input, 'c');
    await advance(DELAY - 1);
    expect(rig.commits).toEqual([]);
    await advance(1);
    expect(rig.commits).toEqual(['abc']);
  });

  it('commits the normalised form and does not re-commit what is applied', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount({ initial: 'abc' });

    // Trailing blanks: the committed form is unchanged, so nothing is sent.
    await user.type(rig.input, '  ');
    await advance(DELAY);
    expect(rig.commits).toEqual([]);

    await user.clear(rig.input);
    await advance(DELAY);
    expect(rig.commits).toEqual(['']);
    expect(rig.applied()).toBe('');
  });

  it('drops a pending commit on unmount', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();
    await user.type(rig.input, 'abc');
    rig.unmount();
    await advance(10 * DELAY);
    expect(rig.commits).toEqual([]);
  });
});

describe('DebouncedInput: an invalid draft', () => {
  it('keeps the text, keeps the applied value and says what is wrong', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();

    // The reported sequence: "abc" is committed, then "!" makes it invalid.
    await user.type(rig.input, 'abc');
    await advance(DELAY);
    expect(rig.commits).toEqual(['abc']);
    expect(rig.input).not.toHaveAttribute('aria-invalid');

    await user.type(rig.input, '!');
    // Not flagged while the operator is still typing.
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    await advance(DELAY);

    // The field was not emptied and the invalid text was never offered.
    expect(rig.input).toHaveValue('abc!');
    expect(rig.input).toHaveFocus();
    expect(rig.commits).toEqual(['abc']);
    expect(rig.applied()).toBe('abc');

    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent(
      'Use 1-64 letters, digits, "_" or "-" only.',
    );
    expect(rig.input).toHaveAttribute('aria-invalid', 'true');
    expect(rig.input.getAttribute('aria-describedby')).toContain(alert.id);

    // Still invalid: the message stays up while typing continues.
    await user.type(rig.input, '?');
    expect(screen.getByRole('alert')).toBeInTheDocument();
    await advance(10 * DELAY);
    expect(rig.input).toHaveValue('abc!?');
    expect(rig.commits).toEqual(['abc']);
    expect(rig.applied()).toBe('abc');
  });

  it('commits again as soon as the draft is valid', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();
    await user.type(rig.input, 'abc');
    await advance(DELAY);
    await user.type(rig.input, '!');
    await advance(DELAY);
    expect(screen.getByRole('alert')).toBeInTheDocument();

    // Back to the applied value: the flag goes at once, nothing is re-sent.
    await user.type(rig.input, '{Backspace}');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(rig.input).not.toHaveAttribute('aria-invalid');
    await advance(DELAY);
    expect(rig.commits).toEqual(['abc']);

    await user.type(rig.input, 'd');
    await advance(DELAY);
    expect(rig.commits).toEqual(['abc', 'abcd']);
    expect(rig.applied()).toBe('abcd');
    expect(rig.input).toHaveValue('abcd');
  });

  it('reports what is wrong per kind of field', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount({ parse: parseDomain });
    await user.type(rig.input, 'https://example.com/');
    await advance(DELAY);
    expect(screen.getByRole('alert')).toHaveTextContent(
      'Enter a hostname such as example.com',
    );
    expect(rig.commits).toEqual([]);
    rig.unmount();

    const text = mount({ parse: parseText });
    await user.click(text.input);
    // 70 two-byte characters: within the 128-character field, over the
    // 128-byte limit the server applies.
    await user.paste('é'.repeat(70));
    await advance(DELAY);
    expect(screen.getByRole('alert')).toHaveTextContent(
      'Too long: 140 bytes, the limit is 128.',
    );
    expect(text.commits).toEqual([]);
    text.unmount();

    const control = mount({ parse: parseText });
    fireEvent.change(control.input, { target: { value: 'a\tb' } });
    await advance(DELAY);
    expect(screen.getByRole('alert')).toHaveTextContent(
      'Remove the control characters',
    );
    expect(control.commits).toEqual([]);
  });
});

describe('DebouncedInput: a change of the applied value', () => {
  it('follows an outside change while it does not have focus', () => {
    const rig = mount({ initial: 'abc' });
    expect(rig.input).toHaveValue('abc');
    rig.apply('xyz');
    expect(rig.input).toHaveValue('xyz');
    rig.apply('');
    expect(rig.input).toHaveValue('');
    expect(rig.commits).toEqual([]);
  });

  it('is emptied by "Clear all" while focused, and sends no stale text', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();
    await user.type(rig.input, 'abc');
    await advance(DELAY);
    // An edit is pending when the outside reset arrives.
    await user.type(rig.input, 'd');
    expect(rig.input).toHaveValue('abcd');

    // Dispatched directly: the pointer does not take focus from the field
    // (as with a keyboard shortcut, or a browser whose buttons do not
    // focus on click).
    fireEvent.click(screen.getByRole('button', { name: 'Clear all' }));
    expect(rig.input).toHaveFocus();
    expect(rig.input).toHaveValue('');
    expect(rig.applied()).toBe('');

    // The pending "abcd" went with it.
    await advance(10 * DELAY);
    expect(rig.commits).toEqual(['abc']);
    expect(rig.applied()).toBe('');
    expect(rig.input).toHaveValue('');
  });

  it('replaces even an invalid, flagged draft on an outside change while focused', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();
    await user.type(rig.input, 'abc');
    await advance(DELAY);
    await user.type(rig.input, '!');
    await advance(DELAY);
    expect(screen.getByRole('alert')).toBeInTheDocument();

    // E.g. Back/Forward moved the URL to another value.
    rig.apply('other');
    expect(rig.input).toHaveFocus();
    expect(rig.input).toHaveValue('other');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(rig.input).not.toHaveAttribute('aria-invalid');
    await advance(10 * DELAY);
    expect(rig.commits).toEqual(['abc']);
  });

  it('does not let the echo of its own commit rewrite the draft', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount({ parse: parseDomain });
    // Committed lower-cased: the echo differs from what was typed.
    await user.type(rig.input, 'Example.COM');
    await advance(DELAY);
    expect(rig.commits).toEqual(['example.com']);
    expect(rig.applied()).toBe('example.com');
    expect(rig.input).toHaveValue('Example.COM');
  });

  it('ignores a late echo of an earlier commit while typing goes on', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount({ applyAtOnce: false });

    await user.type(rig.input, 'abc');
    await advance(DELAY);
    await user.type(rig.input, 'd');
    await advance(DELAY);
    await user.type(rig.input, 'e');
    expect(rig.commits).toEqual(['abc', 'abcd']);

    // The owner catches up one step at a time.
    rig.apply('abc');
    expect(rig.input).toHaveValue('abcde');
    rig.apply('abcd');
    expect(rig.input).toHaveValue('abcde');

    await advance(DELAY);
    expect(rig.commits).toEqual(['abc', 'abcd', 'abcde']);
    rig.apply('abcde');
    expect(rig.input).toHaveValue('abcde');

    // No echo is outstanding now: this one comes from elsewhere.
    rig.apply('abc');
    expect(rig.input).toHaveValue('abc');
  });

  it('commits a value typed back while an earlier commit is still on its way', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount({ applyAtOnce: false });
    await user.type(rig.input, 'abc');
    await advance(DELAY);
    await user.clear(rig.input);
    await advance(DELAY);
    // "" equals what is applied right now, but "abc" is about to land.
    expect(rig.commits).toEqual(['abc', '']);
  });
});

describe('DebouncedInput: losing focus', () => {
  it('commits a valid pending draft at once and shows its committed form', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount({ parse: parseDomain });
    await user.type(rig.input, ' Example.COM ');
    expect(rig.commits).toEqual([]);

    await user.tab();
    expect(rig.input).not.toHaveFocus();
    expect(rig.commits).toEqual(['example.com']);
    expect(rig.input).toHaveValue('example.com');

    // The debounce that was running does not send it a second time.
    await advance(10 * DELAY);
    expect(rig.commits).toEqual(['example.com']);
  });

  it('shows the committed form of a draft that was already applied', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount();
    await user.type(rig.input, 'abc  ');
    await advance(DELAY);
    expect(rig.input).toHaveValue('abc  ');
    await user.tab();
    expect(rig.input).toHaveValue('abc');
    expect(rig.commits).toEqual(['abc']);
  });

  it('keeps an invalid draft visible and flagged instead of dropping it', async () => {
    const { user, advance } = installFakeTime();
    const rig = mount({ initial: 'abc' });
    await user.type(rig.input, '!');
    // Blur before the debounce: flagged at once, nothing committed.
    await user.tab();
    expect(rig.input).toHaveValue('abc!');
    expect(rig.input).toHaveAttribute('aria-invalid', 'true');
    expect(screen.getByRole('alert')).toBeInTheDocument();
    await advance(10 * DELAY);
    expect(rig.commits).toEqual([]);
    expect(rig.applied()).toBe('abc');

    // Returning to the field and fixing it clears the flag.
    await user.click(rig.input);
    await user.type(rig.input, '{Backspace}x');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    await user.tab();
    expect(rig.commits).toEqual(['abcx']);
    expect(rig.input).toHaveValue('abcx');
  });

  it('gives up a blurred invalid draft when the applied value changes', async () => {
    const { user } = installFakeTime();
    const rig = mount({ initial: 'abc' });
    await user.type(rig.input, '!');
    await user.tab();
    expect(rig.input).toHaveValue('abc!');

    rig.apply('');
    expect(rig.input).toHaveValue('');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });
});

describe('DebouncedInput: IME composition', () => {
  it('does not commit in the middle of a composition', async () => {
    const { advance } = installFakeTime();
    const rig = mount({ parse: parseText });
    act(() => {
      rig.input.focus();
    });

    fireEvent.compositionStart(rig.input);
    fireEvent.change(rig.input, { target: { value: 'k' } });
    await advance(10 * DELAY);
    fireEvent.change(rig.input, { target: { value: 'か' } });
    await advance(10 * DELAY);
    // Unfinished text was never offered, however long the candidate
    // window stayed open.
    expect(rig.commits).toEqual([]);

    fireEvent.change(rig.input, { target: { value: '漢' } });
    fireEvent.compositionEnd(rig.input);
    expect(rig.commits).toEqual([]);
    await advance(DELAY - 1);
    expect(rig.commits).toEqual([]);
    await advance(1);
    expect(rig.commits).toEqual(['漢']);
    expect(rig.input).toHaveValue('漢');
  });
});
