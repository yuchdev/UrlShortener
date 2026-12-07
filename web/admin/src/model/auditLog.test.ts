import { describe, expect, it } from 'vitest';

import { auditLogEntrySchema } from '../api/auditLogSchemas';
import {
  AUDIT_FILTER_FIELDS,
  AUDIT_LOG_PAGINATION,
  auditFiltersCodec,
  isAuditLogEntry,
  isUnauthenticatedSource,
  MAX_AUDIT_FILTER_BYTES,
  normalizeAuditFilters,
  parseAuditFilterDraft,
  type AuditLogEntry,
} from './auditLog';
import { normalizePageRequest } from './pagination';

const ROW: AuditLogEntry = {
  occurred_at: 1_790_000_000,
  console_user: 'alice',
  transport: 'admin',
  action: 'user.create',
  target_id: '0123456789abcdef0123456789abcdef',
  result: 'ok',
  fields: ['password', 'role'],
  source_present: false,
};

describe('audit filters', () => {
  it('declares exactly the five exact-match filters of audit.list', () => {
    expect(AUDIT_FILTER_FIELDS).toEqual([
      'user',
      'action',
      'result',
      'target_type',
      'target_id',
    ]);
  });

  it('accepts text up to the byte cap and trims surrounding blanks', () => {
    expect(parseAuditFilterDraft('login.failure')).toEqual({
      ok: true,
      value: 'login.failure',
    });
    expect(parseAuditFilterDraft('  alice ')).toEqual({
      ok: true,
      value: 'alice',
    });
    expect(parseAuditFilterDraft('   ')).toEqual({ ok: true, value: '' });
    expect(
      parseAuditFilterDraft('x'.repeat(MAX_AUDIT_FILTER_BYTES)).ok,
    ).toBe(true);
    // Case is kept: the match is exact.
    expect(parseAuditFilterDraft('Alice')).toEqual({ ok: true, value: 'Alice' });
  });

  it('refuses a value over the cap, counted in bytes', () => {
    expect(parseAuditFilterDraft('x'.repeat(129))).toEqual({
      ok: false,
      message: 'Too long: 129 bytes, the limit is 128.',
    });
    // 65 characters, 130 bytes.
    expect(parseAuditFilterDraft('é'.repeat(65)).ok).toBe(false);
    expect(parseAuditFilterDraft('é'.repeat(64)).ok).toBe(true);
  });

  it('refuses control characters', () => {
    expect(parseAuditFilterDraft('a\tb').ok).toBe(false);
    expect(parseAuditFilterDraft('a\u0000b').ok).toBe(false);
    expect(parseAuditFilterDraft('a\u007fb').ok).toBe(false);
  });

  it('keeps only declared names with acceptable values', () => {
    expect(
      normalizeAuditFilters({
        user: ' alice ',
        action: '',
        result: 'x'.repeat(200),
        target_type: 'a\nb',
        target_id: 'abc',
        sort_by: 'occurred_at',
        source_ip_hash: 'deadbeef',
        q: 'free text',
      }),
    ).toEqual({ user: 'alice', target_id: 'abc' });
  });

  it('round-trips through the URL codec under the wire names', () => {
    expect(auditFiltersCodec.keys).toEqual(AUDIT_FILTER_FIELDS);
    const state = auditFiltersCodec.parse({
      user: 'alice',
      action: 'login.failure',
      result: 'failure',
      target_type: 'user',
      target_id: 'abc',
    });
    expect(auditFiltersCodec.serialize(state)).toEqual(state);
    expect(auditFiltersCodec.parse({})).toEqual({});
    expect(auditFiltersCodec.parse({ user: 'a\u0001' })).toEqual({});
  });
});

describe('audit paging', () => {
  it('has no sort: a sort in the URL never reaches a request', () => {
    expect(
      normalizePageRequest(
        { page: 2, page_size: 25, sort_by: 'occurred_at', sort_direction: 'asc' },
        AUDIT_LOG_PAGINATION,
      ),
    ).toEqual({ page: 2, page_size: 25 });
  });
});

describe('audit row shape', () => {
  it('accepts command rows and transport rows', () => {
    expect(isAuditLogEntry(ROW)).toBe(true);
    const transport: AuditLogEntry = {
      occurred_at: '2026-12-01T10:00:00Z',
      console_user: 'mallory',
      transport: 'admin',
      action: 'login.failure',
      result: 'failure',
      request_id: 'req_1',
      source_present: true,
    };
    expect(isAuditLogEntry(transport)).toBe(true);
    expect(auditLogEntrySchema.safeParse(ROW).success).toBe(true);
    expect(auditLogEntrySchema.safeParse(transport).success).toBe(true);
  });

  it('refuses a row with a wrong member', () => {
    expect(isAuditLogEntry({ ...ROW, source_present: 'yes' })).toBe(false);
    expect(isAuditLogEntry({ ...ROW, fields: [1] })).toBe(false);
    expect(isAuditLogEntry({ ...ROW, request_id: 7 })).toBe(false);
    expect(isAuditLogEntry(null)).toBe(false);
  });

  it('the strict schema refuses a source hash in any spelling, and nulls', () => {
    for (const key of ['source_ip_hash', 'source', 'ip_hash', 'metadata_json']) {
      expect(
        auditLogEntrySchema.safeParse({ ...ROW, [key]: 'ab12' }).success,
      ).toBe(false);
    }
    expect(
      auditLogEntrySchema.safeParse({ ...ROW, target_type: null }).success,
    ).toBe(false);
  });

  it('marks only rows written before authentication', () => {
    expect(isUnauthenticatedSource({ action: 'login.failure' })).toBe(true);
    expect(isUnauthenticatedSource({ action: 'login.success' })).toBe(false);
    expect(isUnauthenticatedSource({ action: 'permission_denied' })).toBe(false);
    expect(isUnauthenticatedSource({ action: 'user.create' })).toBe(false);
  });
});
