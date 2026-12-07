#!/usr/bin/env bash
# tests/e2e/scripts/sections/35_admin_readonly_user.sh
#
# E2E section 35: process-level read-only console-user restrictions against the
# REAL binary (ADR 0004 §3/§5/§6; Milestone 0002 Task 07.0, threat model
# T-186/T-187/T-190/T-192/T-193/T-203, required e2e). This is the first Task that
# can create a read-only console user, so it proves the restrictions against the
# real admin router (not mocks).
#
# Steps:
#   1. Create a first admin in a fresh, owner-only temp data dir.
#   2. Start the real server with BOTH listeners on loopback free ports.
#   3. Log in as the admin; create a read-only user via the console-users API.
#   4. Log in as the read-only user; auth/me permissions are EXACTLY the four
#      read-only hints and carry no manage/write/audit hint.
#   5. The read-only session is refused (403 not_authorized) on: console-users
#      list + create, audit-log, a url-pairs PATCH (with a valid CSRF token so
#      the refusal is authz, not CSRF), and visitor-profiles.
#   6. The admin disables the read-only user; the read-only session then 401s.
#   7. The last-admin guard refuses disabling AND demoting the only admin (400
#      invalid_request).
#   8. The admin reads the audit log: it carries the rows with field NAMES only
#      - no password value and no raw 64-hex hash (source_ip_hash projection).
#   9. The PUBLIC port serves none of the admin routes.
#
# All credentials/salts are generated at runtime; nothing secret is hardcoded.
set -euo pipefail

echo "=== 35_admin_readonly_user ==="

BINARY="${URLSHORTENER_BIN:-}"
if [[ -z "$BINARY" ]]; then
  for candidate in \
      cmake-build/url_shortener \
      cmake-build/Debug/url_shortener \
      build/url_shortener; do
    if [[ -x "$candidate" ]]; then
      BINARY="$candidate"
      break
    fi
  done
fi
if [[ -z "$BINARY" || ! -x "$BINARY" ]]; then
  echo "ERROR: url_shortener binary not found. Set URLSHORTENER_BIN or build first." >&2
  exit 2
fi

if ! command -v curl >/dev/null 2>&1; then
  echo "SKIP: curl not available; cannot drive the HTTP flow."
  exit 0
fi
if ! command -v python3 >/dev/null 2>&1; then
  echo "SKIP: python3 not available; cannot probe ports."
  exit 0
fi

_free_port() {
  python3 - <<'PY'
import socket
s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
}

PUB_PORT="$(_free_port)"
ADMIN_PORT="$(_free_port)"
while [[ "$ADMIN_PORT" == "$PUB_PORT" ]]; do
  ADMIN_PORT="$(_free_port)"
done

_port_open() {
  python3 - "$1" <<'PY'
import socket, sys
port = int(sys.argv[1])
with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
    s.settimeout(0.5)
    try:
        s.connect(("127.0.0.1", port))
        sys.exit(0)
    except (ConnectionRefusedError, OSError, TimeoutError):
        sys.exit(1)
PY
}

if _port_open "$PUB_PORT" || _port_open "$ADMIN_PORT"; then
  echo "SKIP: port $PUB_PORT or $ADMIN_PORT already in use; skipping to avoid a false failure."
  exit 0
fi

WORKDIR="$(mktemp -d)"
DATA_DIR="$WORKDIR/admin-data"
mkdir -p "$DATA_DIR"
chmod 700 "$DATA_DIR"
ADMIN_JAR="$WORKDIR/admin_cookies.txt"
RO_JAR="$WORKDIR/ro_cookies.txt"
SERVER_LOG="$WORKDIR/server.log"

ADMIN_USER="qa-admin"
ADMIN_PW="qa-pw-$$-${RANDOM}${RANDOM}"
RO_USER="qa-viewer"
RO_PW="qa-ro-$$-${RANDOM}${RANDOM}"
HASH_SALT_VALUE="qa-salt-$$-${RANDOM}${RANDOM}"
SALT_ENV_NAME="URL_SHORTENER_ANALYTICS_HASH""_SALT"

SERVER_PID=""
cleanup() {
  if [[ -n "$SERVER_PID" ]] && kill -0 "$SERVER_PID" 2>/dev/null; then
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    for _ in 1 2 3 4 5 6 7 8 9 10; do
      kill -0 "$SERVER_PID" 2>/dev/null || break
      sleep 0.2
    done
    kill -KILL "$SERVER_PID" 2>/dev/null || true
  fi
  rm -rf "$WORKDIR"
}
trap cleanup EXIT

fail() {
  echo "FAIL: $*" >&2
  echo "----- server.log -----" >&2
  cat "$SERVER_LOG" >&2 2>/dev/null || true
  exit 1
}

# Extracts a JSON string field (top level) from a file via python3.
_json_field() {
  python3 - "$1" "$2" <<'PY'
import json, sys
try:
    with open(sys.argv[1]) as f:
        print(json.load(f).get(sys.argv[2], ""))
except Exception:
    print("")
PY
}

# --- 1. create the first admin (password on stdin only) ----------------------
if ! printf '%s\n' "$ADMIN_PW" | "$BINARY" admin-create-first-admin \
    --username "$ADMIN_USER" --password-stdin --admin-data-dir "$DATA_DIR" \
    >"$WORKDIR/bootstrap.out" 2>&1; then
  echo "----- bootstrap output -----" >&2
  cat "$WORKDIR/bootstrap.out" >&2 || true
  fail "admin-create-first-admin did not succeed"
fi

# --- 2. start the real server -------------------------------------------------
env "$SALT_ENV_NAME=$HASH_SALT_VALUE" \
  "$BINARY" --http-port "$PUB_PORT" \
            --http-bind-address 127.0.0.1 \
            --admin-enabled true \
            --admin-port "$ADMIN_PORT" \
            --admin-data-dir "$DATA_DIR" \
  >"$SERVER_LOG" 2>&1 &
SERVER_PID=$!

up=0
for _ in $(seq 1 50); do
  if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    fail "server process exited during startup"
  fi
  if _port_open "$ADMIN_PORT" && _port_open "$PUB_PORT"; then
    up=1
    break
  fi
  sleep 0.2
done
[[ "$up" -eq 1 ]] || fail "listeners did not open ports $ADMIN_PORT / $PUB_PORT"

ADMIN_BASE="http://127.0.0.1:$ADMIN_PORT/admin/api/v1"

# --- 3. admin login + create the read-only user ------------------------------
ADMIN_LOGIN_OUT="$WORKDIR/admin_login.out"
printf '{"username":"%s","password":"%s"}' "$ADMIN_USER" "$ADMIN_PW" \
  | curl -s -o "$ADMIN_LOGIN_OUT" -w '' -c "$ADMIN_JAR" \
      -H 'Content-Type: application/json' --data-binary @- \
      "$ADMIN_BASE/auth/login" >/dev/null
ADMIN_CSRF="$(_json_field "$ADMIN_LOGIN_OUT" csrf_token)"
[[ -n "$ADMIN_CSRF" ]] || fail "admin login did not return a csrf_token"

CREATE_OUT="$WORKDIR/create_user.out"
CREATE_CODE="$(printf '{"username":"%s","password":"%s","role":"read-only"}' \
    "$RO_USER" "$RO_PW" \
  | curl -s -o "$CREATE_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
      -X POST -H 'Content-Type: application/json' -H "X-CSRF-Token: $ADMIN_CSRF" \
      --data-binary @- "$ADMIN_BASE/console-users")"
[[ "$CREATE_CODE" == "200" || "$CREATE_CODE" == "201" ]] \
  || fail "create read-only user expected 200/201, got $CREATE_CODE"

# --- 4. read-only login + exact permissions ----------------------------------
RO_LOGIN_OUT="$WORKDIR/ro_login.out"
RO_LOGIN_CODE="$(printf '{"username":"%s","password":"%s"}' "$RO_USER" "$RO_PW" \
  | curl -s -o "$RO_LOGIN_OUT" -w '%{http_code}' -c "$RO_JAR" \
      -H 'Content-Type: application/json' --data-binary @- \
      "$ADMIN_BASE/auth/login")"
[[ "$RO_LOGIN_CODE" == "200" ]] || fail "read-only login expected 200, got $RO_LOGIN_CODE"
grep -q '"role":"read-only"' "$RO_LOGIN_OUT" || fail "read-only login missing role"
RO_CSRF="$(_json_field "$RO_LOGIN_OUT" csrf_token)"
[[ -n "$RO_CSRF" ]] || fail "read-only login did not return a csrf_token"

RO_ME_OUT="$WORKDIR/ro_me.out"
curl -s -o "$RO_ME_OUT" -b "$RO_JAR" "$ADMIN_BASE/auth/me" >/dev/null
EXPECTED_PERMS='"permissions":["analytics:read","url_pairs:read","settings:read","exports:create_aggregate"]'
grep -qF "$EXPECTED_PERMS" "$RO_ME_OUT" \
  || fail "read-only auth/me permissions are not exactly the four read-only hints"
for forbidden in console_users:manage url_pairs:write exports:create_raw \
                 audit_log:read visitor_profiles:read fingerprints:read ips:read; do
  grep -q "$forbidden" "$RO_ME_OUT" \
    && fail "read-only auth/me leaked admin-only hint $forbidden"
done

# --- 5. read-only refusals (403 not_authorized) ------------------------------
_ro_status() { curl -s -o "$WORKDIR/ro_denied.out" -w '%{http_code}' -b "$RO_JAR" "$@"; }

CODE="$(_ro_status "$ADMIN_BASE/console-users")"
[[ "$CODE" == "403" ]] || fail "read-only console-users list expected 403, got $CODE"

CODE="$(printf '{"username":"qa-evil","password":"x-nope-123456","role":"admin"}' \
  | _ro_status -X POST -H 'Content-Type: application/json' -H "X-CSRF-Token: $RO_CSRF" \
      --data-binary @- "$ADMIN_BASE/console-users")"
[[ "$CODE" == "403" ]] || fail "read-only console-users create expected 403, got $CODE"
grep -q 'not_authorized' "$WORKDIR/ro_denied.out" \
  || fail "read-only console-users create missing not_authorized"

CODE="$(_ro_status "$ADMIN_BASE/audit-log")"
[[ "$CODE" == "403" ]] || fail "read-only audit-log expected 403, got $CODE"

# A url-pairs PATCH with a VALID read-only CSRF token: the refusal is authz, not
# CSRF. (The slug need not exist; authorization is checked first.)
CODE="$(printf '{"enabled":false}' \
  | _ro_status -X PATCH -H 'Content-Type: application/json' -H "X-CSRF-Token: $RO_CSRF" \
      --data-binary @- "$ADMIN_BASE/url-pairs/any-slug")"
[[ "$CODE" == "403" ]] || fail "read-only url-pairs PATCH expected 403, got $CODE"
grep -q 'not_authorized' "$WORKDIR/ro_denied.out" \
  || fail "read-only url-pairs PATCH missing not_authorized"

CODE="$(_ro_status "$ADMIN_BASE/visitor-profiles")"
[[ "$CODE" == "403" ]] || fail "read-only visitor-profiles expected 403, got $CODE"

# --- 6. admin disables the read-only user; its session then 401s -------------
DISABLE_CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$ADMIN_JAR" \
  -X POST -H 'Content-Type: application/json' -H "X-CSRF-Token: $ADMIN_CSRF" \
  --data-binary '{}' "$ADMIN_BASE/console-users/$RO_USER/disable")"
[[ "$DISABLE_CODE" == "200" ]] || fail "disable read-only user expected 200, got $DISABLE_CODE"

RO_AFTER_CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$RO_JAR" \
  "$ADMIN_BASE/auth/me")"
[[ "$RO_AFTER_CODE" == "401" ]] \
  || fail "disabled read-only session expected 401, got $RO_AFTER_CODE"

# --- 7. last-admin guard refuses disabling AND demoting the only admin -------
LAST_DISABLE_CODE="$(curl -s -o "$WORKDIR/last_disable.out" -w '%{http_code}' \
  -b "$ADMIN_JAR" -X POST -H 'Content-Type: application/json' \
  -H "X-CSRF-Token: $ADMIN_CSRF" --data-binary '{}' \
  "$ADMIN_BASE/console-users/$ADMIN_USER/disable")"
[[ "$LAST_DISABLE_CODE" == "400" ]] \
  || fail "disabling the last admin expected 400, got $LAST_DISABLE_CODE"
grep -q 'invalid_request' "$WORKDIR/last_disable.out" \
  || fail "last-admin disable missing invalid_request"

LAST_DEMOTE_CODE="$(curl -s -o "$WORKDIR/last_demote.out" -w '%{http_code}' \
  -b "$ADMIN_JAR" -X PATCH -H 'Content-Type: application/json' \
  -H "X-CSRF-Token: $ADMIN_CSRF" --data-binary '{"role":"read-only"}' \
  "$ADMIN_BASE/console-users/$ADMIN_USER")"
[[ "$LAST_DEMOTE_CODE" == "400" ]] \
  || fail "demoting the last admin expected 400, got $LAST_DEMOTE_CODE"
grep -q 'invalid_request' "$WORKDIR/last_demote.out" \
  || fail "last-admin demote missing invalid_request"

# --- 8. admin reads the audit log: field NAMES only, no secret, no raw hash --
AUDIT_OUT="$WORKDIR/audit.out"
AUDIT_CODE="$(curl -s -o "$AUDIT_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
  "$ADMIN_BASE/audit-log")"
[[ "$AUDIT_CODE" == "200" ]] || fail "admin audit-log expected 200, got $AUDIT_CODE"
grep -q 'user.create' "$AUDIT_OUT" || fail "audit log missing the user.create row"
grep -qF "$RO_PW" "$AUDIT_OUT" && fail "audit log leaked the read-only password"
grep -qF "$ADMIN_PW" "$AUDIT_OUT" && fail "audit log leaked the admin password"
# No raw 64-hex value (password hash or full source_ip_hash) in the projection
# (T-193: source_ip_hash is presence-only, never the raw HMAC).
if grep -Eq '[0-9a-f]{64}' "$AUDIT_OUT"; then
  fail "audit log contains a raw 64-hex value (hash/source_ip_hash leak)"
fi

# --- 8b. identity explorer: admin sees empty lists, hostile ids 400, and the
#        reads leave values-free read-audit rows (Task 05.0 e2e; 36_ is reserved
#        for Task 06.0, so the identity-explorer assertions live here). ---------
for list in "visitor-profiles" "fingerprints" "ips"; do
  ID_OUT="$WORKDIR/identity_${list}.out"
  ID_CODE="$(curl -s -o "$ID_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
    "$ADMIN_BASE/$list")"
  [[ "$ID_CODE" == "200" ]] || fail "admin $list expected 200, got $ID_CODE"
  # The exact empty admin page envelope (items/total/page/page_size).
  grep -q '"items":\[\],"total":0,"page":1,"page_size":' "$ID_OUT" \
    || fail "admin $list did not return the exact empty page envelope"
  # No raw 64-hex surrogate hash is ever present in an identity response.
  if grep -Eq '[0-9a-f]{64}' "$ID_OUT"; then
    fail "admin $list response contains a raw 64-hex value (hash leak)"
  fi
done

# A hostile {id}: a 64-hex hash (too long for a 32-hex surrogate id) and a
# non-hex token are both 400 before any command (never a store probe).
HOSTILE_HASH="$(printf 'a%.0s' $(seq 1 64))"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$ADMIN_JAR" \
  "$ADMIN_BASE/fingerprints/$HOSTILE_HASH")"
[[ "$CODE" == "400" ]] || fail "hostile fingerprint id expected 400, got $CODE"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$ADMIN_JAR" \
  "$ADMIN_BASE/visitor-profiles/not-a-valid-id")"
[[ "$CODE" == "400" ]] || fail "hostile visitor id expected 400, got $CODE"

# The successful identity list reads wrote values-free read-audit rows: the
# audit log now carries the identity list actions and still no raw 64-hex value.
ID_AUDIT_OUT="$WORKDIR/identity_audit.out"
ID_AUDIT_CODE="$(curl -s -o "$ID_AUDIT_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
  "$ADMIN_BASE/audit-log")"
[[ "$ID_AUDIT_CODE" == "200" ]] || fail "audit-log expected 200, got $ID_AUDIT_CODE"
grep -q 'visitor.list' "$ID_AUDIT_OUT" \
  || fail "audit log missing the identity read-audit row (visitor.list)"
if grep -Eq '[0-9a-f]{64}' "$ID_AUDIT_OUT"; then
  fail "identity read-audit rows contain a raw 64-hex value (hash leak)"
fi

# --- 9. public port serves none of the admin routes --------------------------
for route in "console-users" "audit-log" "visitor-profiles"; do
  PUB_ADMIN="$(curl -s -o /dev/null -w '%{http_code}' \
    "http://127.0.0.1:$PUB_PORT/admin/api/v1/$route")"
  [[ "$PUB_ADMIN" != "200" ]] \
    || fail "public port served admin route $route with 200 (R13 violation)"
done

echo "PASS: 35_admin_readonly_user"
