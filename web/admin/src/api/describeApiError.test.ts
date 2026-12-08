import { describe, expect, it } from 'vitest';

import {
  ApiError,
  isKnownApiErrorCode,
  KNOWN_API_ERROR_CODES,
  type KnownApiErrorCode,
} from './apiClient';
import {
  describeApiError,
  LINK_DELETED_MESSAGE,
  STORAGE_FAILURE_MESSAGE,
} from './queryApi';
import { SERVER_ERROR_CODES } from './schemas';

/**
 * The error-code mapping behind every failed read and refused mutation
 * (`describeApiError`, shown by `ActionError`). That it is exhaustive over
 * the known codes is checked by the compiler (the `never` in its
 * `default`); this pins what each code says and what an unknown one gets.
 */

/** What a mutation of the console can be refused with, and its heading. */
const MUTATION_CODES = {
  invalid_request: [400, 'Invalid request', false],
  invalid_field: [400, 'Invalid field', false],
  not_authenticated: [401, 'Signed out', false],
  csrf_failed: [403, 'Request not accepted', false],
  not_authorized: [403, 'Not allowed', false],
  not_found: [404, 'Not found', false],
  slug_conflict: [409, 'Link deleted', false],
  unsupported_media_type: [415, 'Request not accepted', false],
  rate_limited: [429, 'Too many requests', true],
  busy: [503, 'Server busy', true],
  repository: [500, 'Storage unavailable', true],
  storage_failure: [500, 'Storage unavailable', true],
  internal_error: [500, 'Something went wrong', true],
  network_error: [0, 'Server unreachable', true],
  invalid_response: [200, 'Unexpected response', false],
} as const satisfies Partial<
  Record<KnownApiErrorCode, readonly [number, string, boolean]>
>;

const UNEXPLAINED = /this console cannot explain/;
const SERVER_TEXT = 'pq: connection to 10.0.0.5 refused';

describe('describeApiError: the codes a mutation can fail with', () => {
  it.each(
    Object.entries(MUTATION_CODES).map(
      ([code, [status, title, retryable]]) =>
        [code, status, title, retryable] as const,
    ),
  )('%s (%i) has its own explanation', (code, status, title, retryable) => {
    const described = describeApiError(
      new ApiError(status, code, SERVER_TEXT, 'req_7'),
    );
    expect(described.title).toBe(title);
    expect(described.retryable).toBe(retryable);
    expect(described.requestId).toBe('req_7');
    expect(described.message).not.toBe('');
    expect(described.message).not.toMatch(UNEXPLAINED);
    // Only the two refused-input codes repeat the server's words (a
    // value-free field name or rule); a server failure never does.
    expect(described.message.includes(SERVER_TEXT)).toBe(
      code === 'invalid_request' || code === 'invalid_field',
    );
  });

  it('gives invalid_field its own words around the field the server named', () => {
    expect(
      describeApiError(new ApiError(400, 'invalid_field', 'role: not_in_enum')),
    ).toEqual({
      title: 'Invalid field',
      message:
        'The server did not accept a field of this request, so nothing ' +
        'was changed (role: not_in_enum).',
      retryable: false,
      requestId: undefined,
    });
  });

  it.each(['repository', 'storage_failure'])(
    'explains %s as a storage failure, apart from an internal fault',
    (code) => {
      const described = describeApiError(new ApiError(500, code, SERVER_TEXT));
      expect(described.title).toBe('Storage unavailable');
      expect(described.message).toBe(STORAGE_FAILURE_MESSAGE);
      expect(described.message).toMatch(/nothing was changed/);
      expect(described.retryable).toBe(true);
      const fault = describeApiError(
        new ApiError(500, 'internal_error', SERVER_TEXT),
      );
      expect(fault.title).toBe('Something went wrong');
      expect(fault.message).not.toBe(described.message);
    },
  );

  it('tells the two "Request not accepted" refusals apart', () => {
    const csrf = describeApiError(new ApiError(403, 'csrf_failed', 'x'));
    const media = describeApiError(
      new ApiError(415, 'unsupported_media_type', 'x'),
    );
    expect(csrf.message).toMatch(/security token/);
    expect(media.message).toMatch(/format of this request/);
    for (const described of [csrf, media]) {
      expect(described.message).toMatch(/nothing was changed/);
    }
  });

  it('says a refused change was to a deleted link for slug_conflict', () => {
    expect(
      describeApiError(new ApiError(409, 'slug_conflict', 'x')).message,
    ).toBe(LINK_DELETED_MESSAGE);
  });

  it('offers no retry for a server failure that did not come as a 5xx', () => {
    expect(
      describeApiError(new ApiError(400, 'repository', 'x')).retryable,
    ).toBe(false);
  });
});

describe('describeApiError: every known code', () => {
  it('knows every code the server can send', () => {
    for (const code of SERVER_ERROR_CODES) {
      expect(isKnownApiErrorCode(code)).toBe(true);
    }
    expect(new Set(KNOWN_API_ERROR_CODES).size).toBe(
      KNOWN_API_ERROR_CODES.length,
    );
  });

  it.each(KNOWN_API_ERROR_CODES)('describes %s', (code) => {
    const described = describeApiError(new ApiError(400, code, 'x', 'req_1'));
    expect(described.title).not.toBe('');
    expect(described.message).not.toBe('');
    expect(described.requestId).toBe('req_1');
    // A specific explanation for the mutation codes; the generic one,
    // naming the code, for those no console request can produce.
    expect(UNEXPLAINED.test(described.message)).toBe(
      !Object.hasOwn(MUTATION_CODES, code),
    );
    if (UNEXPLAINED.test(described.message)) {
      expect(described.message).toContain(`code: ${code}`);
    }
  });
});

describe('describeApiError: a code the console does not know', () => {
  it('falls back to a generic message with the code and the request id', () => {
    expect(isKnownApiErrorCode('quota_exceeded')).toBe(false);
    expect(
      describeApiError(
        new ApiError(422, 'quota_exceeded', SERVER_TEXT, 'req_abc123'),
      ),
    ).toEqual({
      title: 'Something went wrong',
      message:
        'The request failed with an error this console cannot explain ' +
        '(code: quota_exceeded, request ID: req_abc123).',
      retryable: false,
      requestId: 'req_abc123',
    });
  });

  it('names the code alone when the server sent no request id', () => {
    const described = describeApiError(
      new ApiError(400, 'quota_exceeded', SERVER_TEXT),
    );
    expect(described.message).toBe(
      'The request failed with an error this console cannot explain ' +
        '(code: quota_exceeded).',
    );
    expect(described.requestId).toBeUndefined();
  });

  it('offers a retry for an unknown 5xx, still naming code and request id', () => {
    const described = describeApiError(
      new ApiError(503, 'overloaded', SERVER_TEXT, 'req_9'),
    );
    expect(described.retryable).toBe(true);
    expect(described.message).toBe(
      'The request failed with an error this console cannot explain ' +
        '(code: overloaded, request ID: req_9). Try again.',
    );
  });

  it.each(['constructor', 'toString', '__proto__', ''])(
    'treats %j as unknown, not as a property of the mapping',
    (code) => {
      expect(isKnownApiErrorCode(code)).toBe(false);
      const described = describeApiError(new ApiError(400, code, 'x', 'r'));
      expect(described.title).toBe('Something went wrong');
      expect(described.message).toContain(`code: ${code}, request ID: r`);
    },
  );

  it('cuts an over-long code', () => {
    const described = describeApiError(
      new ApiError(400, 'x'.repeat(500), 'x', 'req_1'),
    );
    expect(described.message).toContain(`code: ${'x'.repeat(64)}…, request`);
    expect(described.message.length).toBeLessThan(200);
  });
});
