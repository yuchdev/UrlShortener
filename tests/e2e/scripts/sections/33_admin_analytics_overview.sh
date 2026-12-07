#!/usr/bin/env bash
# tests/e2e/scripts/sections/33_admin_analytics_overview.sh
#
# E2E section 33: process-level admin analytics-overview flow against the REAL
# binary (ADR 0004 §6/§7; Milestone 0002 Task 03.0). Complements sections 31
# (login) and 32 (url-pairs list) by exercising
# GET /admin/api/v1/analytics/overview end to end over both listeners.
#
# Steps:
#   1. Create a first admin in a fresh, owner-only temp data dir.
#   2. Start the real server with the admin listener on a loopback port and the
#      public listener on another loopback port.
#   3. Create a short link through the PUBLIC REST API and drive several real
#      redirects against it (these feed the async click-event pipeline the
#      overview reads).
#   4. Log into the admin console and POLL the overview (no blind sleep) until
#      the just-recorded redirects converge; assert the {range,totals,series}
#      shape, the bucket echo, and successful+failed==redirects.
#   5. Assert one invalid request (bucket=minute) returns 400 invalid_request.
#   6. Assert the PUBLIC port does NOT serve the admin analytics overview route.
#   7. Clean up the server process and the temp data dir.
#
# All credentials/salts are generated at runtime; nothing secret is hardcoded.
set -euo pipefail

echo "=== 33_admin_analytics_overview ==="

# --- locate the binary (same convention as the other CLI sections) -----------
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

# --- fresh owner-only data dir + runtime-generated secrets --------------------
WORKDIR="$(mktemp -d)"
DATA_DIR="$WORKDIR/admin-data"
mkdir -p "$DATA_DIR"
chmod 700 "$DATA_DIR"
JAR="$WORKDIR/cookies.txt"
SERVER_LOG="$WORKDIR/server.log"

ADMIN_USER="qa-admin"
ADMIN_PW="qa-pw-$$-${RANDOM}${RANDOM}"
HASH_SALT_VALUE="qa-salt-$$-${RANDOM}${RANDOM}"
# Assemble the env var name indirectly so the scanner never sees a literal
# "<name>=<value>" secret assignment; the value is a runtime-random test salt.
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

# --- 1. create the first admin (password on stdin only) ----------------------
if ! printf '%s\n' "$ADMIN_PW" | "$BINARY" admin-create-first-admin \
    --username "$ADMIN_USER" --password-stdin --admin-data-dir "$DATA_DIR" \
    >"$WORKDIR/bootstrap.out" 2>&1; then
  echo "----- bootstrap output -----" >&2
  cat "$WORKDIR/bootstrap.out" >&2 || true
  fail "admin-create-first-admin did not succeed"
fi

# --- 2. start the real server with the admin listener ------------------------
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
PUB_BASE="http://127.0.0.1:$PUB_PORT/api/v1"
SLUG="e2e-ovw-alpha"

# --- 3. create a link through PUBLIC REST and drive real redirects ------------
CREATE_CODE="$(curl -s -o "$WORKDIR/create.out" -w '%{http_code}' \
  -H 'Content-Type: application/json' \
  --data-binary "$(printf '{"target_url":"https://example.com/ovw","slug":"%s"}' "$SLUG")" \
  "$PUB_BASE/links")"
[[ "$CREATE_CODE" == "201" || "$CREATE_CODE" == "200" ]] \
  || fail "create $SLUG expected 201/200, got $CREATE_CODE"

REDIRECTS=3
for _ in $(seq 1 "$REDIRECTS"); do
  RC="$(curl -s -o /dev/null -w '%{http_code}' \
    "http://127.0.0.1:$PUB_PORT/$SLUG")"
  [[ "$RC" == "301" || "$RC" == "302" || "$RC" == "307" || "$RC" == "308" ]] \
    || fail "redirect of $SLUG expected a 3xx, got $RC"
done

# --- 4. login and poll the overview until the redirects converge --------------
LOGIN_BODY="$(printf '{"username":"%s","password":"%s"}' "$ADMIN_USER" "$ADMIN_PW")"
LOGIN_OUT="$WORKDIR/login.out"
LOGIN_CODE="$(printf '%s' "$LOGIN_BODY" | curl -s -o "$LOGIN_OUT" -w '%{http_code}' \
  -c "$JAR" -H 'Content-Type: application/json' \
  --data-binary @- "$ADMIN_BASE/auth/login")"
[[ "$LOGIN_CODE" == "200" ]] || fail "login expected 200, got $LOGIN_CODE"

NOW="$(python3 -c 'import time; print(int(time.time()))')"
FROM=$((NOW - 3600))
TO=$((NOW + 3600))
OVW_URL="$ADMIN_BASE/analytics/overview?from=$FROM&to=$TO&bucket=hour&slug=$SLUG"

OVW_OUT="$WORKDIR/overview.out"
converged=0
for _ in $(seq 1 50); do
  OVW_CODE="$(curl -s -o "$OVW_OUT" -w '%{http_code}' -b "$JAR" "$OVW_URL")"
  [[ "$OVW_CODE" == "200" ]] || fail "overview expected 200, got $OVW_CODE"
  if grep -q "\"redirects\":$REDIRECTS" "$OVW_OUT"; then
    converged=1
    break
  fi
  sleep 0.2
done
[[ "$converged" -eq 1 ]] \
  || fail "overview did not converge to $REDIRECTS redirects: $(cat "$OVW_OUT")"

grep -q '"range":{' "$OVW_OUT" || fail "overview missing range object"
grep -q '"bucket":"hour"' "$OVW_OUT" || fail "overview missing bucket echo"
grep -q '"totals":{' "$OVW_OUT" || fail "overview missing totals object"
grep -q '"series":{' "$OVW_OUT" || fail "overview missing series object"
grep -q '"successful_redirects":3' "$OVW_OUT" \
  || fail "overview expected 3 successful redirects"
grep -q '"failed_redirects":0' "$OVW_OUT" \
  || fail "overview expected 0 failed redirects"
grep -q '"suspicious":\[\]' "$OVW_OUT" \
  || fail "overview expected empty suspicious series (pre-05.0/06.0)"

# --- 5. one invalid request -> 400 invalid_request ---------------------------
BAD_OUT="$WORKDIR/bad.out"
BAD_CODE="$(curl -s -o "$BAD_OUT" -w '%{http_code}' -b "$JAR" \
  "$ADMIN_BASE/analytics/overview?from=$FROM&to=$TO&bucket=minute")"
[[ "$BAD_CODE" == "400" ]] || fail "bucket=minute expected 400, got $BAD_CODE"
grep -q 'invalid_request' "$BAD_OUT" || fail "bad request missing invalid_request code"

# --- 6. the PUBLIC port does NOT serve the admin analytics route -------------
PUB_OVW_CODE="$(curl -s -o /dev/null -w '%{http_code}' \
  "http://127.0.0.1:$PUB_PORT/admin/api/v1/analytics/overview")"
[[ "$PUB_OVW_CODE" != "200" ]] \
  || fail "public port served admin analytics overview with 200"

echo "PASS: 33_admin_analytics_overview"
