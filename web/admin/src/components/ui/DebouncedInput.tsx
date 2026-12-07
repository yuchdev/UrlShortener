import {
  useCallback,
  useEffect,
  useRef,
  useState,
  type ChangeEvent,
  type CompositionEvent,
  type FocusEvent,
} from 'react';

import { Input, type InputProps } from './Input';

/** Default debounce interval for free-text filter input. */
export const DEFAULT_DEBOUNCE_MS = 300;

/** Outcome of checking a draft; see {@link DebouncedInputProps.parse}. */
export type DraftResult =
  | {
      /** The draft may be committed. */
      ok: true;
      /** Its committed form (trimmed, normalised); `''` means "no value". */
      value: string;
    }
  | {
      /** The draft must not be committed. */
      ok: false;
      /** What is wrong with it; shown under the field. */
      message: string;
    };

/** Props of {@link DebouncedInput}. */
export interface DebouncedInputProps
  extends Omit<InputProps, 'value' | 'defaultValue' | 'onChange' | 'error'> {
  /**
   * The committed value (e.g. a filter read back from the URL), in the
   * form `parse` produces; `''` for none.
   */
  value: string;
  /**
   * Validates and normalises a draft. It is the owner's whole acceptance
   * rule: the owner must apply every value this returns as `ok` (so that
   * `value` becomes exactly that string) and is never offered anything
   * else. Must be pure.
   *
   * @param text The draft exactly as typed.
   * @returns `ok` with the committed form, or not `ok` with a message.
   */
  parse: (text: string) => DraftResult;
  /**
   * Called with the committed form of the draft (`parse(text).value`) once
   * the operator has stopped typing for `delayMs`, or at once when the
   * field loses focus. Never called for an invalid draft, nor when the
   * value is already the one applied or on its way.
   */
  onCommit: (value: string) => void;
  /** Quiet period in milliseconds. Defaults to 300. */
  delayMs?: number;
}

/** What handlers and timers need, as of the latest render or event. */
interface Live {
  value: string;
  text: string;
  dirty: boolean;
  emitted: readonly string[];
  parse: (text: string) => DraftResult;
  onCommit: (value: string) => void;
}

/**
 * Labelled text field that commits its text only after a pause in typing,
 * so a filter bound to it issues one request per edit, not one per key.
 *
 * State model:
 *
 * 1. The draft (`text`) belongs to the operator. Only an edit schedules a
 *    commit; a commit is sent after `delayMs` of quiet, at once on blur,
 *    and never in the middle of an IME composition.
 * 2. An invalid draft (`parse` refuses it) is never committed and never
 *    discarded: it stays in the field, marked `aria-invalid` with the
 *    message, until it is edited into something valid. `value` (what is
 *    applied) is untouched meanwhile.
 * 3. Every committed value is remembered until `value` shows it. A change
 *    of `value` to one of those is the echo of this field's own commit and
 *    never rewrites the draft while the field has focus - not even when the
 *    echo is late or normalised differently from what was typed.
 * 4. A change of `value` to anything else was made for another reason
 *    ("Clear all", Back/Forward, another control): it replaces the draft,
 *    focused or not, and cancels the pending commit, so stale text is not
 *    sent afterwards.
 * 5. Without focus the field shows the committed value: on blur a valid
 *    draft is replaced by its committed form (once applied); an invalid
 *    draft is kept visible and flagged rather than silently dropped, until
 *    the next outside change of `value` replaces it.
 */
export function DebouncedInput({
  value,
  parse,
  onCommit,
  delayMs = DEFAULT_DEBOUNCE_MS,
  onFocus,
  onBlur,
  onCompositionStart,
  onCompositionEnd,
  ...rest
}: DebouncedInputProps) {
  const [text, setText] = useState(value);
  const [seenValue, setSeenValue] = useState(value);
  const [focused, setFocused] = useState(false);
  // An edit has not been committed (or refused) yet.
  const [dirty, setDirty] = useState(false);
  const [composing, setComposing] = useState(false);
  // The invalid draft has been reported; cleared once the draft is valid.
  const [flagged, setFlagged] = useState(false);
  // Committed values `value` has not shown yet, oldest first.
  const [emitted, setEmitted] = useState<readonly string[]>([]);

  const parsed = parse(text);

  // Derived state: classify a change of `value` (rules 3-5 above).
  if (value !== seenValue) {
    setSeenValue(value);
    const index = emitted.lastIndexOf(value);
    if (index >= 0) {
      // The echo of a commit made here; earlier ones were superseded.
      const outstanding = emitted.slice(index + 1);
      setEmitted(outstanding);
      if (!focused && outstanding.length === 0 && parsed.ok) {
        setText(value);
      }
    } else {
      // Changed for another reason: the outside value wins.
      setEmitted([]);
      setText(value);
      setDirty(false);
      setFlagged(false);
    }
  }

  const live = useRef<Live>({ value, text, dirty, emitted, parse, onCommit });
  useEffect(() => {
    live.current = { value, text, dirty, emitted, parse, onCommit };
  });

  // Commits the pending edit, if there is one. Stable: it reads `live`,
  // which handlers keep current between renders.
  const commit = useCallback(() => {
    const now = live.current;
    if (!now.dirty) {
      return;
    }
    now.dirty = false;
    setDirty(false);
    const result = now.parse(now.text);
    if (!result.ok) {
      setFlagged(true);
      return;
    }
    // What `value` is, or is about to become.
    const target =
      now.emitted.length > 0 ? now.emitted[now.emitted.length - 1] : now.value;
    if (result.value !== target) {
      now.emitted = [...now.emitted, result.value];
      setEmitted(now.emitted);
      now.onCommit(result.value);
    }
  }, []);

  useEffect(() => {
    if (!dirty || composing) {
      return undefined;
    }
    const timer = setTimeout(commit, Math.max(0, delayMs));
    return () => {
      clearTimeout(timer);
    };
    // `text` restarts the wait on every edit.
  }, [text, dirty, composing, delayMs, commit]);

  const edit = (next: string) => {
    live.current.text = next;
    live.current.dirty = true;
    setText(next);
    setDirty(true);
    if (parse(next).ok) {
      setFlagged(false);
    }
  };

  return (
    <Input
      {...rest}
      value={text}
      error={flagged && !parsed.ok ? parsed.message : undefined}
      onChange={(event: ChangeEvent<HTMLInputElement>) => {
        edit(event.target.value);
      }}
      onCompositionStart={(event: CompositionEvent<HTMLInputElement>) => {
        setComposing(true);
        onCompositionStart?.(event);
      }}
      onCompositionEnd={(event: CompositionEvent<HTMLInputElement>) => {
        setComposing(false);
        // Browsers disagree on whether the last `change` comes before or
        // after this event; take the composed text from the element.
        edit(event.currentTarget.value);
        onCompositionEnd?.(event);
      }}
      onFocus={(event: FocusEvent<HTMLInputElement>) => {
        setFocused(true);
        onFocus?.(event);
      }}
      onBlur={(event: FocusEvent<HTMLInputElement>) => {
        setFocused(false);
        setComposing(false);
        commit();
        const now = live.current;
        const result = now.parse(now.text);
        if (!result.ok) {
          setFlagged(true);
        } else if (now.emitted.length === 0 && result.value === now.value) {
          // Applied already: show the committed form.
          setText(now.value);
        }
        onBlur?.(event);
      }}
    />
  );
}
