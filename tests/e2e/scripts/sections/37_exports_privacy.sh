#!/usr/bin/env bash
# tests/e2e/scripts/sections/37_exports_privacy.sh
#
# E2E section 37: exports + Settings privacy end to end against the REAL binary
# (ADR 0004 §5-11; Milestone 0002 Task 08.0; threat model T-219/T-220/T-223/
# T-225/T-228/T-229/T-233 and rulings D1-D5 as amended in status.md 2026-12-06).
# This is the only process-level proof that the admin export surface and the
# read-only Settings view behave as governed over the real admin listener, with
# real session cookies + CSRF, not the direct-dispatch integration harness.
#
# Scenario: an Admin logs in, produces click events through the PUBLIC redirect
#   path, and exports them three ways (analytics aggregate, url-pairs, raw
#   redirect-events); a read-only console user is refused the raw-event export
#   and cannot read the Admin's job; unknown and foreign ids answer one uniform
#   404; a `path` argument is refused; the Settings view publishes the privacy
#   object and leaks no identity salt; the audit log carries the request +
#   completion + retrieval rows for a job and none of the argument values.
# Boundaries: 202 submit + poll to terminal; inline data present; raw-event
#   column allowlist with no client_id_hash / no *_hash; read-only 403 on create
#   and uniform 404 on read; unknown-id body byte-identical (request id ignored);
#   `path` refusal 400; Settings privacy keys present, salt absent; audit rows
#   present and values-free.
# On failure first check: AdminCommandEndpoints::runJobRoute / runExportResultRoute,
#   export_commands.cpp masking + caps, app::make_system_info privacy allowlist,
#   PersistentAuditSink terminal/retrieval rows.
#
# All credentials/salts are generated at runtime; nothing secret is hardcoded.
# Never run the server from the repo root: a fresh owner-only temp data dir holds
# all state and is removed on exit.
set -euo pipefail

echo "=== 37_exports_privacy ==="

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
# A distinctive identity salt: it must never appear in the Settings view.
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

# The first `j-...` job id anywhere in a response body.
_job_id() {
  python3 - "$1" <<'PY'
import re, sys
try:
    with open(sys.argv[1]) as f:
        m = re.search(r'j-[0-9A-Za-z]+', f.read())
        print(m.group(0) if m else "")
except Exception:
    print("")
PY
}

# Two error bodies are equal once the volatile request_id is dropped.
_same_error_ignoring_request_id() {
  python3 - "$1" "$2" <<'PY'
import json, sys
def norm(p):
    with open(p) as f:
        d = json.load(f)
    if isinstance(d, dict) and isinstance(d.get("error"), dict):
        d["error"].pop("request_id", None)
    return d
sys.exit(0 if norm(sys.argv[1]) == norm(sys.argv[2]) else 1)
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

# --- 2. start the real server with a non-default provider + distinctive salt --
env "$SALT_ENV_NAME=$HASH_SALT_VALUE" \
  "$BINARY" --http-port "$PUB_PORT" \
            --http-bind-address 127.0.0.1 \
            --admin-enabled true \
            --admin-port "$ADMIN_PORT" \
            --admin-data-dir "$DATA_DIR" \
            --fingerprint-provider thumbmark \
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
PUB_BASE="http://127.0.0.1:$PUB_PORT/api/v1"
SLUG="e2e-exp-slug"
REF_HOST="ref-export.test"

# --- 3. admin login ----------------------------------------------------------
ADMIN_LOGIN_OUT="$WORKDIR/admin_login.out"
ADMIN_LOGIN_CODE="$(printf '{"username":"%s","password":"%s"}' "$ADMIN_USER" "$ADMIN_PW" \
  | curl -s -o "$ADMIN_LOGIN_OUT" -w '%{http_code}' -c "$ADMIN_JAR" \
      -H 'Content-Type: application/json' --data-binary @- \
      "$ADMIN_BASE/auth/login")"
[[ "$ADMIN_LOGIN_CODE" == "200" ]] || fail "admin login expected 200, got $ADMIN_LOGIN_CODE"
ADMIN_CSRF="$(_json_field "$ADMIN_LOGIN_OUT" csrf_token)"
[[ -n "$ADMIN_CSRF" ]] || fail "admin login did not return a csrf_token"

# --- 4. produce click events via the PUBLIC redirect path --------------------
CREATE_CODE="$(curl -s -o "$WORKDIR/create.out" -w '%{http_code}' \
  -H 'Content-Type: application/json' \
  --data-binary "$(printf '{"target_url":"https://example.com/dest","slug":"%s"}' "$SLUG")" \
  "$PUB_BASE/links")"
[[ "$CREATE_CODE" == "201" || "$CREATE_CODE" == "200" ]] \
  || fail "create $SLUG expected 201/200, got $CREATE_CODE"

for ua in qa-agent-one qa-agent-two; do
  R="$(curl -s -o /dev/null -w '%{http_code}' \
    -H "Referer: https://$REF_HOST/path?q=1" -H "User-Agent: $ua" \
    "http://127.0.0.1:$PUB_PORT/$SLUG")"
  [[ "$R" == "301" || "$R" == "302" ]] || fail "redirect expected 301/302, got $R"
done

# Poll the per-link referrers route until the analytics worker has drained.
REF_OUT="$WORKDIR/referrers.out"
drained=0
for _ in $(seq 1 100); do
  curl -s -o "$REF_OUT" -b "$ADMIN_JAR" \
    "$ADMIN_BASE/analytics/links/$SLUG/referrers" >/dev/null
  if grep -q "$REF_HOST" "$REF_OUT"; then
    drained=1
    break
  fi
  sleep 0.1
done
[[ "$drained" -eq 1 ]] || fail "analytics worker did not surface the referrer"

NOW="$(python3 -c 'import time; print(int(time.time()))')"
FROM=$((NOW - 86400))
TO=$((NOW + 86400))

# A mutation POST to an /exports/{kind} route, with the admin CSRF token.
_export_post() {  # $1 kind, $2 body, $3 out
  curl -s -o "$3" -w '%{http_code}' -b "$ADMIN_JAR" \
    -X POST -H 'Content-Type: application/json' -H "X-CSRF-Token: $ADMIN_CSRF" \
    --data-binary "$2" "$ADMIN_BASE/exports/$1"
}

# Poll GET /exports/{id} as the owner until a terminal state; leaves the final
# body in $1's companion file and echoes the http code of the last read.
_poll_job() {  # $1 id, $2 out, $3 jar
  local code state
  for _ in $(seq 1 300); do
    code="$(curl -s -o "$2" -w '%{http_code}' -b "$3" \
      "$ADMIN_BASE/exports/$1")"
    if [[ "$code" != "200" ]]; then
      echo "$code"
      return 0
    fi
    if grep -Eq '"state":"(succeeded|failed|cancelled)"' "$2"; then
      echo "$code"
      return 0
    fi
    sleep 0.05
  done
  echo "$code"
}

# --- 5. analytics aggregate export (csv) -> 202 -> poll -> inline data --------
AN_SUBMIT="$WORKDIR/an_submit.out"
AN_CODE="$(_export_post analytics \
  "$(printf '{"format":"csv","from":%d,"to":%d,"bucket":"hour","slug":"%s"}' "$FROM" "$TO" "$SLUG")" \
  "$AN_SUBMIT")"
[[ "$AN_CODE" == "202" ]] || fail "analytics export submit expected 202, got $AN_CODE: $(cat "$AN_SUBMIT")"
AN_ID="$(_job_id "$AN_SUBMIT")"
[[ -n "$AN_ID" ]] || fail "analytics export did not return a j- id"
AN_RESULT="$WORKDIR/an_result.out"
[[ "$(_poll_job "$AN_ID" "$AN_RESULT" "$ADMIN_JAR")" == "200" ]] \
  || fail "analytics export poll did not return 200"
grep -q '"state":"succeeded"' "$AN_RESULT" || fail "analytics export did not succeed: $(cat "$AN_RESULT")"
# Inline aggregate data is present (the csv header is embedded in `data`).
grep -q 'bucket_start,redirects' "$AN_RESULT" || fail "analytics export has no inline csv data"

# --- 6. url-pair export (csv) -> 202 -> poll -> the created slug present ------
UP_SUBMIT="$WORKDIR/up_submit.out"
UP_CODE="$(_export_post url-pairs '{"format":"csv"}' "$UP_SUBMIT")"
[[ "$UP_CODE" == "202" ]] || fail "url-pairs export submit expected 202, got $UP_CODE"
UP_ID="$(_job_id "$UP_SUBMIT")"
[[ -n "$UP_ID" ]] || fail "url-pairs export did not return a j- id"
UP_RESULT="$WORKDIR/up_result.out"
[[ "$(_poll_job "$UP_ID" "$UP_RESULT" "$ADMIN_JAR")" == "200" ]] \
  || fail "url-pairs export poll did not return 200"
grep -q '"state":"succeeded"' "$UP_RESULT" || fail "url-pairs export did not succeed"
grep -q "$SLUG" "$UP_RESULT" || fail "url-pairs export did not contain the created slug"

# --- 7. raw redirect-events export as Admin: allowed columns, no hash --------
EV_SUBMIT="$WORKDIR/ev_submit.out"
EV_CODE="$(_export_post redirect-events \
  "$(printf '{"format":"csv","from":%d,"to":%d,"slug":"%s"}' "$FROM" "$TO" "$SLUG")" \
  "$EV_SUBMIT")"
[[ "$EV_CODE" == "202" ]] || fail "raw-event export submit expected 202, got $EV_CODE: $(cat "$EV_SUBMIT")"
EV_ID="$(_job_id "$EV_SUBMIT")"
[[ -n "$EV_ID" ]] || fail "raw-event export did not return a j- id"
EV_RESULT="$WORKDIR/ev_result.out"
[[ "$(_poll_job "$EV_ID" "$EV_RESULT" "$ADMIN_JAR")" == "200" ]] \
  || fail "raw-event export poll did not return 200"
grep -q '"state":"succeeded"' "$EV_RESULT" || fail "raw-event export did not succeed: $(cat "$EV_RESULT")"
# The masked event projection: the allowed columns are present...
grep -q 'event_id' "$EV_RESULT" || fail "raw-event export missing the event_id column"
grep -q 'occurred_at' "$EV_RESULT" || fail "raw-event export missing the occurred_at column"
grep -q 'status_code' "$EV_RESULT" || fail "raw-event export missing the status_code column"
# ...and NO client identifier hash / no *_hash key ever leaks (T-220).
grep -q 'client_id_hash' "$EV_RESULT" && fail "raw-event export leaked client_id_hash"
grep -Eq '_hash' "$EV_RESULT" && fail "raw-event export leaked a *_hash key"

# --- 8. a read-only console user -------------------------------------------
CREATE_RO_OUT="$WORKDIR/create_ro.out"
CREATE_RO_CODE="$(printf '{"username":"%s","password":"%s","role":"read-only"}' "$RO_USER" "$RO_PW" \
  | curl -s -o "$CREATE_RO_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
      -X POST -H 'Content-Type: application/json' -H "X-CSRF-Token: $ADMIN_CSRF" \
      --data-binary @- "$ADMIN_BASE/console-users")"
[[ "$CREATE_RO_CODE" == "200" || "$CREATE_RO_CODE" == "201" ]] \
  || fail "create read-only user expected 200/201, got $CREATE_RO_CODE"

RO_LOGIN_OUT="$WORKDIR/ro_login.out"
RO_LOGIN_CODE="$(printf '{"username":"%s","password":"%s"}' "$RO_USER" "$RO_PW" \
  | curl -s -o "$RO_LOGIN_OUT" -w '%{http_code}' -c "$RO_JAR" \
      -H 'Content-Type: application/json' --data-binary @- \
      "$ADMIN_BASE/auth/login")"
[[ "$RO_LOGIN_CODE" == "200" ]] || fail "read-only login expected 200, got $RO_LOGIN_CODE"
RO_CSRF="$(_json_field "$RO_LOGIN_OUT" csrf_token)"
[[ -n "$RO_CSRF" ]] || fail "read-only login did not return a csrf_token"

# --- 9. read-only is REFUSED the raw-event export (403 not_authorized) -------
RO_RAW_OUT="$WORKDIR/ro_raw.out"
RO_RAW_CODE="$(curl -s -o "$RO_RAW_OUT" -w '%{http_code}' -b "$RO_JAR" \
  -X POST -H 'Content-Type: application/json' -H "X-CSRF-Token: $RO_CSRF" \
  --data-binary "$(printf '{"format":"csv","from":%d,"to":%d,"slug":"%s"}' "$FROM" "$TO" "$SLUG")" \
  "$ADMIN_BASE/exports/redirect-events")"
[[ "$RO_RAW_CODE" == "403" ]] || fail "read-only raw-event export expected 403, got $RO_RAW_CODE"
grep -q 'not_authorized' "$RO_RAW_OUT" || fail "read-only raw-event export missing not_authorized"

# --- 10. read-only reading the Admin's job id -> uniform 404 -----------------
RO_READ_OUT="$WORKDIR/ro_read.out"
RO_READ_CODE="$(curl -s -o "$RO_READ_OUT" -w '%{http_code}' -b "$RO_JAR" \
  "$ADMIN_BASE/exports/$EV_ID")"
[[ "$RO_READ_CODE" == "404" ]] || fail "read-only reading admin raw job expected 404, got $RO_READ_CODE"
grep -q '"code":"not_found"' "$RO_READ_OUT" || fail "foreign read not a not_found"
grep -q '"data"' "$RO_READ_OUT" && fail "foreign 404 leaked a result body"
grep -q 'event_id' "$RO_READ_OUT" && fail "foreign 404 leaked event data"

# --- 11. an unknown id answers the IDENTICAL 404 body (request id ignored) ---
RO_UNKNOWN_OUT="$WORKDIR/ro_unknown.out"
RO_UNKNOWN_CODE="$(curl -s -o "$RO_UNKNOWN_OUT" -w '%{http_code}' -b "$RO_JAR" \
  "$ADMIN_BASE/exports/j-99999999")"
[[ "$RO_UNKNOWN_CODE" == "404" ]] || fail "unknown id expected 404, got $RO_UNKNOWN_CODE"
_same_error_ignoring_request_id "$RO_READ_OUT" "$RO_UNKNOWN_OUT" \
  || fail "foreign-id and unknown-id 404 bodies differ (existence oracle)"

# --- 12. a `path` argument is refused (inline-only, D1/T-225) ----------------
PATH_OUT="$WORKDIR/path.out"
PATH_CODE="$(curl -s -o "$PATH_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
  -X POST -H 'Content-Type: application/json' -H "X-CSRF-Token: $ADMIN_CSRF" \
  --data-binary '{"format":"csv","path":"/tmp/exfil.csv"}' \
  "$ADMIN_BASE/exports/analytics")"
[[ "$PATH_CODE" == "400" ]] || fail "path argument expected 400, got $PATH_CODE"
grep -q 'invalid_request' "$PATH_OUT" || fail "path refusal missing invalid_request"
grep -q '"data"' "$PATH_OUT" && fail "path refusal produced a body"

# --- 13. Settings: privacy object present, no salt / DSN / key material ------
SET_OUT="$WORKDIR/settings.out"
SET_CODE="$(curl -s -o "$SET_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
  "$ADMIN_BASE/settings")"
[[ "$SET_CODE" == "200" ]] || fail "settings expected 200, got $SET_CODE"
grep -q '"privacy":{' "$SET_OUT" || fail "settings missing the privacy object"
grep -q '"masking":"coarse"' "$SET_OUT" || fail "settings missing masking=coarse"
grep -q '"coarse_ip_granularity":"ipv4_24_ipv6_48"' "$SET_OUT" \
  || fail "settings missing the coarse-ip granularity label"
grep -q '"fingerprint_provider":"thumbmark"' "$SET_OUT" \
  || fail "settings did not surface the configured provider"
# The distinctive identity salt must NEVER appear in the Settings view.
grep -qF "$HASH_SALT_VALUE" "$SET_OUT" && fail "settings leaked the identity hash salt"
# No DSN / 64-hex key material in the body.
grep -Eq 'password=|[0-9a-f]{64}' "$SET_OUT" && fail "settings leaked DSN/key material"

# --- 14. audit log: request + completion + retrieval rows for the event job,
#         and NONE of the argument values ------------------------------------
# The owner's first read of the finished job (step 7) wrote the completion and
# retrieval rows admin-side with target_id = the job id.
AUD_OUT="$WORKDIR/audit.out"
AUD_CODE="$(curl -s -o "$AUD_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
  "$ADMIN_BASE/audit-log?target_id=$EV_ID")"
[[ "$AUD_CODE" == "200" ]] || fail "audit-log expected 200, got $AUD_CODE"
grep -q '"action":"export.events"' "$AUD_OUT" \
  || fail "audit log missing the export.events request row"
grep -q '"action":"export.events.completed"' "$AUD_OUT" \
  || fail "audit log missing the export.events.completed row"
grep -q '"action":"export.result.read"' "$AUD_OUT" \
  || fail "audit log missing the export.result.read retrieval row"
# Values-free: the argument VALUES (slug, referrer host) never appear in a row,
# only argument NAMES. (The job id is an addressing target_id, not an argument.)
grep -qF "$SLUG" "$AUD_OUT" && fail "audit log leaked the slug argument value"
grep -qF "$REF_HOST" "$AUD_OUT" && fail "audit log leaked the referrer value"

# --- 15. the PUBLIC port serves none of the admin export/settings routes -----
for route in "exports/analytics" "settings" "exports/$AN_ID"; do
  PUB_ADMIN="$(curl -s -o /dev/null -w '%{http_code}' \
    "http://127.0.0.1:$PUB_PORT/admin/api/v1/$route")"
  [[ "$PUB_ADMIN" != "200" ]] \
    || fail "public port served admin route $route with 200 (isolation violation)"
done

echo "PASS: 37_exports_privacy"
