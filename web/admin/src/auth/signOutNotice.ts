import { useSyncExternalStore } from 'react';

/**
 * Why the console is about to lose its own session, told to the login page.
 *
 * Some console-user actions end the acting session by design: resetting
 * one's own password, disabling one's own account or changing one's own
 * role revoke every session of that user. The next request then answers
 * `401`, the session is dropped and the route guard shows the login page -
 * which, without this, would give no reason.
 *
 * The notice is a module-level value: in memory only, never in web storage
 * or the URL, and it names a reason only (no username, no secret). It is
 * set right before the request that is expected to answer `401`, cleared
 * when that request did not end the session after all, and cleared on the
 * next successful sign-in.
 */
export type SignOutNotice =
  | 'password_changed'
  | 'account_disabled'
  | 'role_changed';

/** Login-page text of each {@link SignOutNotice}. */
export const SIGN_OUT_NOTICE_TEXT: Readonly<Record<SignOutNotice, string>> = {
  password_changed:
    'Your password was changed. Sign in again with the new password.',
  account_disabled: 'Your account was disabled, so you have been signed out.',
  role_changed: 'Your role was changed. Sign in again to continue.',
};

let current: SignOutNotice | null = null;
const listeners = new Set<() => void>();

function publish(next: SignOutNotice | null): void {
  if (current === next) {
    return;
  }
  current = next;
  for (const listener of listeners) {
    listener();
  }
}

/**
 * Records why the session is about to end.
 *
 * @param notice The reason.
 */
export function setSignOutNotice(notice: SignOutNotice): void {
  publish(notice);
}

/** Forgets the notice (the session survived, or a new one was started). */
export function clearSignOutNotice(): void {
  publish(null);
}

function subscribe(listener: () => void): () => void {
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
}

function snapshot(): SignOutNotice | null {
  return current;
}

/**
 * The pending notice, re-rendering the caller when it changes.
 *
 * @returns The reason the session ended, or `null`.
 */
export function useSignOutNotice(): SignOutNotice | null {
  return useSyncExternalStore(subscribe, snapshot, snapshot);
}
