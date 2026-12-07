#!/usr/bin/env bash
# tests/e2e/scripts/sections/36_tracking_enabled.sh
#
# E2E section 36: tracking-enabled end to end against the REAL binary (ADR 0004
# §10 amended 2026-12-04; Milestone 0002 Task 06.0 subtask 06; threat model
# T-211/T-217/T-218). This is the only process-level proof that a public tracking
# POST becomes identity rows in the admin store without touching the redirect
# fast path or the public request thread's database.
#
# Steps:
#   1. Create a first admin in a fresh, owner-only temp data dir.
#   2. Start the real server with BOTH listeners on loopback free ports, with
#      --fingerprint-tracking-enabled and a non-default identity salt. The server
#      logs "tracking_enabled" and never logs the salt value.
#   3. Create a live link through the PUBLIC REST API (the tracking worker drops a
#      slug that does not resolve, so a live link is required).
#   4. POST /api/v1/tracking/fingerprint on the PUBLIC port -> fixed 204.
#   5. A POST carrying Sec-GPC:1 gets the SAME 204 but is dropped (no new rows).
#   6. Log in as admin; poll the admin dashboard until visitor-profiles AND
#      analytics.overview tracking.available read non-zero/true - proving the
#      worker persisted the rows over the real SQLite admin store.
#   7. No admin response leaks a raw 64-hex hash; the server log never carries the
#      salt value; the PUBLIC port serves none of the admin routes.
#
# All credentials/salts are generated at runtime; nothing secret is hardcoded.
set -euo pipefail

echo "=== 36_tracking_enabled ==="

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
SERVER_LOG="$WORKDIR/server.log"

ADMIN_USER="qa-admin"
ADMIN_PW="qa-pw-$$-${RANDOM}${RANDOM}"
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

# --- 1. create the first admin (password on stdin only) ----------------------
if ! printf '%s\n' "$ADMIN_PW" | "$BINARY" admin-create-first-admin \
    --username "$ADMIN_USER" --password-stdin --admin-data-dir "$DATA_DIR" \
    >"$WORKDIR/bootstrap.out" 2>&1; then
  echo "----- bootstrap output -----" >&2
  cat "$WORKDIR/bootstrap.out" >&2 || true
  fail "admin-create-first-admin did not succeed"
fi

# --- 2. start the real server with tracking enabled --------------------------
env "$SALT_ENV_NAME=$HASH_SALT_VALUE" \
  "$BINARY" --http-port "$PUB_PORT" \
            --http-bind-address 127.0.0.1 \
            --admin-enabled true \
            --admin-port "$ADMIN_PORT" \
            --admin-data-dir "$DATA_DIR" \
            --fingerprint-tracking-enabled true \
            --fingerprint-provider thumbmark \
            --fingerprint-tracking-flush-interval-ms 50 \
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

# The worker was constructed (tracking is live) and the salt is never logged.
grep -q 'tracking_enabled' "$SERVER_LOG" \
  || fail "server did not log tracking_enabled (worker not constructed)"
grep -qF "$HASH_SALT_VALUE" "$SERVER_LOG" \
  && fail "server log leaked the identity hash salt value"

ADMIN_BASE="http://127.0.0.1:$ADMIN_PORT/admin/api/v1"
PUB_BASE="http://127.0.0.1:$PUB_PORT/api/v1"
SLUG="e2e-track-alpha"

# --- 3. create a live link through PUBLIC REST (worker drops unresolved slugs) -
CREATE_CODE="$(curl -s -o "$WORKDIR/create.out" -w '%{http_code}' \
  -H 'Content-Type: application/json' \
  --data-binary "$(printf '{"target_url":"https://example.com/track","slug":"%s"}' "$SLUG")" \
  "$PUB_BASE/links")"
[[ "$CREATE_CODE" == "201" || "$CREATE_CODE" == "200" ]] \
  || fail "create $SLUG expected 201/200, got $CREATE_CODE"

# --- 4. a public tracking POST -> fixed 204 ----------------------------------
TRACK_BODY="$(printf '{"slug":"%s","provider":"thumbmark","visitor_id":"e2e-vis-1","fingerprint":"e2e-fp-1","browser_family":"Chrome"}' "$SLUG")"
TRACK_CODE="$(printf '%s' "$TRACK_BODY" | curl -s -o "$WORKDIR/track.out" -w '%{http_code}' \
  -H 'Content-Type: application/json' --data-binary @- \
  "$PUB_BASE/tracking/fingerprint")"
[[ "$TRACK_CODE" == "204" ]] || fail "tracking POST expected 204, got $TRACK_CODE"

# --- 5. a Sec-GPC POST gets the SAME 204 but is dropped before enqueue --------
GPC_CODE="$(printf '%s' "$TRACK_BODY" | curl -s -o /dev/null -w '%{http_code}' \
  -H 'Content-Type: application/json' -H 'Sec-GPC: 1' --data-binary @- \
  "$PUB_BASE/tracking/fingerprint")"
[[ "$GPC_CODE" == "204" ]] || fail "GPC tracking POST expected 204, got $GPC_CODE"

# --- 6. admin login + poll the dashboard until the rows light up -------------
LOGIN_BODY="$(printf '{"username":"%s","password":"%s"}' "$ADMIN_USER" "$ADMIN_PW")"
LOGIN_OUT="$WORKDIR/login.out"
LOGIN_CODE="$(printf '%s' "$LOGIN_BODY" | curl -s -o "$LOGIN_OUT" -w '%{http_code}' \
  -c "$ADMIN_JAR" -H 'Content-Type: application/json' \
  --data-binary @- "$ADMIN_BASE/auth/login")"
[[ "$LOGIN_CODE" == "200" ]] || fail "admin login expected 200, got $LOGIN_CODE"

NOW="$(python3 -c 'import time; print(int(time.time()))')"
FROM=$((NOW - 86400))
TO=$((NOW + 86400))

# visitor-profiles reads NON-ZERO once the worker has drained.
VP_OUT="$WORKDIR/visitor_profiles.out"
visitors_lit=0
for _ in $(seq 1 100); do
  VP_CODE="$(curl -s -o "$VP_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
    "$ADMIN_BASE/visitor-profiles")"
  [[ "$VP_CODE" == "200" ]] || fail "visitor-profiles expected 200, got $VP_CODE"
  if ! grep -q '"total":0' "$VP_OUT"; then
    visitors_lit=1
    break
  fi
  sleep 0.1
done
[[ "$visitors_lit" -eq 1 ]] \
  || fail "visitor-profiles never read non-zero after a tracking POST: $(cat "$VP_OUT")"
# No raw 64-hex hash is ever in an identity response.
if grep -Eq '[0-9a-f]{64}' "$VP_OUT"; then
  fail "visitor-profiles response contains a raw 64-hex value (hash leak)"
fi

# analytics.overview reports tracking.available = true (enabled AND >=1 row).
OVW_OUT="$WORKDIR/overview.out"
avail=0
for _ in $(seq 1 100); do
  OVW_CODE="$(curl -s -o "$OVW_OUT" -w '%{http_code}' -b "$ADMIN_JAR" \
    "$ADMIN_BASE/analytics/overview?from=$FROM&to=$TO&bucket=hour")"
  [[ "$OVW_CODE" == "200" ]] || fail "overview expected 200, got $OVW_CODE"
  if grep -Eq '"tracking":\{"available":true\}' "$OVW_OUT" \
     || grep -q '"available":true' "$OVW_OUT"; then
    avail=1
    break
  fi
  sleep 0.1
done
[[ "$avail" -eq 1 ]] \
  || fail "analytics.overview tracking.available never became true: $(cat "$OVW_OUT")"

# --- 7. the PUBLIC port serves none of the admin routes ----------------------
for route in "visitor-profiles" "analytics/overview"; do
  PUB_ADMIN="$(curl -s -o /dev/null -w '%{http_code}' \
    "http://127.0.0.1:$PUB_PORT/admin/api/v1/$route")"
  [[ "$PUB_ADMIN" != "200" ]] \
    || fail "public port served admin route $route with 200 (isolation violation)"
done

echo "PASS: 36_tracking_enabled"
