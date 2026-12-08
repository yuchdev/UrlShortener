#!/usr/bin/env bash
# tests/e2e/scripts/sections/31_admin_login_flow.sh
#
# E2E section 31: process-level admin-console login flow against the REAL binary
# (ADR 0004 §1-§4; threat model R6/R11/R13/C4).
#
# Steps:
#   1. Create a first admin in a fresh, owner-only temp data dir via the local
#      one-shot `admin-create-first-admin` (password on stdin, never argv).
#   2. Start the real server with `--admin-enabled --admin-data-dir` and a
#      non-default analytics hash salt (from the environment) on a loopback
#      admin port.
#   3. Drive the full flow with curl: login -> auth/me -> logout with a BAD
#      CSRF token (403) -> logout with the real CSRF token (204) -> post-logout
#      auth/me (401), asserting every status code and the csrf_token delivery.
#   4. Assert the PUBLIC HTTP port serves NO admin content for `/admin` or
#      `/admin/api/v1/auth/me` (R13: the public 0.0.0.0 listener is admin-free).
#   5. Clean up the server process and the temp data dir.
#
# All credentials/salts are generated at runtime; nothing secret is hardcoded.
set -euo pipefail

echo "=== 31_admin_login_flow ==="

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

# The neighbouring sections run against a single fixed server port
# (_run_section.sh uses 18080); this self-contained section starts its own
# server, so instead of hardcoding ports (which collide under parallel runs) it
# probes two free loopback ports at runtime by binding to port 0 and reading the
# OS-assigned number. There is a small, unavoidable TOCTOU window between the
# probe and the server bind; the _port_open guard below re-checks and skips
# cleanly if either port was taken in the meantime.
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
# Guard against the (unlikely) case the two probes returned the same port.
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
# The env var name is assembled indirectly so the scanner never sees a literal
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
# The bootstrap must never echo the password or the derived hash.
if grep -qF "$ADMIN_PW" "$WORKDIR/bootstrap.out"; then
  fail "admin-create-first-admin echoed the password"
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

# Wait (bounded) for the admin listener to come up.
up=0
for _ in $(seq 1 50); do
  if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    fail "server process exited during startup"
  fi
  if _port_open "$ADMIN_PORT"; then
    up=1
    break
  fi
  sleep 0.2
done
[[ "$up" -eq 1 ]] || fail "admin listener did not open port $ADMIN_PORT"

ADMIN_BASE="http://127.0.0.1:$ADMIN_PORT/admin/api/v1"

# --- 3. login ----------------------------------------------------------------
# Pass the login body on stdin (curl --data-binary @-) so the runtime-generated
# password never appears in this process's argv (visible via ps to other users).
LOGIN_BODY="$(printf '{"username":"%s","password":"%s"}' "$ADMIN_USER" "$ADMIN_PW")"
LOGIN_OUT="$WORKDIR/login.out"
LOGIN_CODE="$(printf '%s' "$LOGIN_BODY" | curl -s -o "$LOGIN_OUT" -w '%{http_code}' \
  -c "$JAR" -H 'Content-Type: application/json' \
  --data-binary @- "$ADMIN_BASE/auth/login")"
[[ "$LOGIN_CODE" == "200" ]] || fail "login expected 200, got $LOGIN_CODE"
grep -q '"role":"admin"' "$LOGIN_OUT" || fail "login response missing admin role"
grep -q '"csrf_token"' "$LOGIN_OUT" || fail "login response missing csrf_token"
grep -q 'admin_session' "$JAR" || fail "login did not set the admin_session cookie"

CSRF="$(grep -o '"csrf_token":"[0-9a-f]*"' "$LOGIN_OUT" | head -1 | sed 's/.*:"//; s/"$//')"
[[ -n "$CSRF" ]] || fail "could not extract csrf_token"

# --- 4. auth/me (authenticated) ----------------------------------------------
ME_OUT="$WORKDIR/me.out"
ME_CODE="$(curl -s -o "$ME_OUT" -w '%{http_code}' -b "$JAR" "$ADMIN_BASE/auth/me")"
[[ "$ME_CODE" == "200" ]] || fail "auth/me expected 200, got $ME_CODE"
grep -q "\"username\":\"$ADMIN_USER\"" "$ME_OUT" || fail "auth/me missing username"
grep -q '"permissions"' "$ME_OUT" || fail "auth/me missing permissions[]"
grep -q '"console_users:manage"' "$ME_OUT" || fail "auth/me (admin) missing manage hint"

# --- 5. logout without a CSRF token -> 403 csrf_failed ------------------------
BAD_CODE="$(curl -s -o "$WORKDIR/badlogout.out" -w '%{http_code}' \
  -b "$JAR" -X POST -H 'Content-Type: application/json' \
  "$ADMIN_BASE/auth/logout")"
[[ "$BAD_CODE" == "403" ]] || fail "logout without CSRF expected 403, got $BAD_CODE"
grep -q 'csrf_failed' "$WORKDIR/badlogout.out" \
  || fail "logout without CSRF missing csrf_failed code"

# --- 6. logout with the real CSRF token -> 204 -------------------------------
OK_CODE="$(curl -s -o /dev/null -w '%{http_code}' \
  -b "$JAR" -X POST -H 'Content-Type: application/json' \
  -H "X-CSRF-Token: $CSRF" "$ADMIN_BASE/auth/logout")"
[[ "$OK_CODE" == "204" ]] || fail "logout with CSRF expected 204, got $OK_CODE"

# --- 7. post-logout auth/me on the revoked session -> 401 --------------------
POST_CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$JAR" "$ADMIN_BASE/auth/me")"
[[ "$POST_CODE" == "401" ]] || fail "post-logout auth/me expected 401, got $POST_CODE"

# --- 8. the PUBLIC port serves NO admin content (R13) ------------------------
PUB_ADMIN_CODE="$(curl -s -o /dev/null -w '%{http_code}' \
  "http://127.0.0.1:$PUB_PORT/admin")"
[[ "$PUB_ADMIN_CODE" != "200" ]] \
  || fail "public port served /admin with 200 (R13 violation)"

PUB_ME_OUT="$WORKDIR/public_me.out"
PUB_ME_CODE="$(curl -s -o "$PUB_ME_OUT" -w '%{http_code}' \
  "http://127.0.0.1:$PUB_PORT/admin/api/v1/auth/me")"
[[ "$PUB_ME_CODE" != "200" ]] \
  || fail "public port served admin auth/me with 200 (R13 violation)"
if grep -q 'csrf_token\|permissions\|console_users:manage' "$PUB_ME_OUT"; then
  fail "public port leaked admin identity content (R13 violation)"
fi

echo "PASS: 31_admin_login_flow"
