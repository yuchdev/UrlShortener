import { screen, within } from '@testing-library/react';

import { mockBackend } from './msw/mockBackend';

/** Helpers shared by the identity explorer page tests. */

/** Base path of the admin API. */
export const API = '/admin/api/v1';

const IDENTITY_COLLECTIONS = ['/visitor-profiles', '/fingerprints', '/ips'];

/**
 * Every request the mock backend saw, except the session reads, as
 * `path?query` strings relative to the API base, oldest first.
 */
export function apiRequests(): string[] {
  return mockBackend.requests
    .map((entry) => entry.path.slice(API.length))
    .filter((path) => !path.startsWith('/auth/'));
}

/** The requests to identity routes only, as {@link apiRequests}. */
export function identityRequests(): string[] {
  return apiRequests().filter((path) =>
    IDENTITY_COLLECTIONS.some(
      (base) =>
        path === base ||
        path.startsWith(`${base}?`) ||
        path.startsWith(`${base}/`),
    ),
  );
}

/**
 * The query parameters of a request path.
 *
 * @param path A `path?query` string.
 * @returns The parameters as an object.
 */
export function queryOf(path: string | undefined): Record<string, string> {
  if (path === undefined) {
    throw new Error('no such request');
  }
  return Object.fromEntries(new URLSearchParams(path.split('?')[1] ?? ''));
}

/** Labels of the main navigation, in order. */
export function navLabels(): (string | null)[] {
  const nav = screen.getByRole('navigation', { name: 'Main navigation' });
  return within(nav)
    .getAllByRole('link')
    .map((link) => link.textContent);
}

/** The body rows of a table. */
export function bodyRows(name: string): HTMLElement[] {
  const table = screen.getByRole('table', { name });
  return within(table).getAllByRole('row').slice(1);
}

/** Header texts of the columns of a table that can be sorted. */
export function sortableHeaders(name: string): string[] {
  const table = screen.getByRole('table', { name });
  return within(table)
    .getAllByRole('columnheader')
    .filter((header) => header.hasAttribute('aria-sort'))
    .map((header) => within(header).getByRole('button').textContent ?? '')
    // The sort indicator is decoration.
    .map((text) => text.replace(/[↕▲▼]/g, '').trim());
}

/** The disclosure button of a related section of a detail page. */
export function sectionToggle(title: string): HTMLElement {
  return screen.getByRole('button', { name: title });
}
