#!/usr/bin/env bash
# tests/e2e/scripts/sections/34_admin_url_pair_management.sh
#
# E2E section 34: process-level admin URL-pair management + per-link analytics
# against the REAL binary (ADR 0004 §3/§6/§7/§8; Milestone 0002 Task 04.0,
# threat model T-157..T-163). Complements section 32 (list) and 33 (overview).
#
# Steps:
#   1. Create a first admin in a fresh, owner-only temp data dir.
#   2. Start the real server with BOTH listeners on loopback free ports.
#   3. Create a link through the PUBLIC REST API; drive two redirects with
#      distinct Referer/User-Agent; poll the admin referrers route until the
#      background analytics worker has drained the click events.
#   4. Log in; GET the url-pair detail.
#   5. PATCH disable WITHOUT a CSRF token -> 403; WITH the token -> 200.
#   6. The PUBLIC redirect is then refused (not a 301/302).
#   7. Re-enable; the public redirect works again.
#   8. PATCH an immutable field (target_url) -> 400 invalid_request.
#   9. GET per-link summary / timeseries / referrers / events; assert the
#      referrer is present and NO client_id_hash appears in any body (T-159).
#  10. A hostile slug -> 400; a wrong method -> 405.
#  11. The PUBLIC port serves none of the admin routes.
#
# All credentials/salts are generated at runtime; nothing secret is hardcoded.
set -euo pipefail

echo "=== 34_admin_url_pair_management ==="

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
JAR="$WORKDIR/cookies.txt"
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

# --- 1. create the first admin ------------------------------------------------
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
PUB_BASE="http://127.0.0.1:$PUB_PORT/api/v1"
SLUG="e2e-mng-1"

# --- 3. create a link and drive two distinct redirects -----------------------
CREATE_CODE="$(curl -s -o "$WORKDIR/create.out" -w '%{http_code}' \
  -H 'Content-Type: application/json' \
  --data-binary "$(printf '{"target_url":"https://example.com/dest","slug":"%s"}' "$SLUG")" \
  "$PUB_BASE/links")"
[[ "$CREATE_CODE" == "201" || "$CREATE_CODE" == "200" ]] \
  || fail "create $SLUG expected 201/200, got $CREATE_CODE"

R1="$(curl -s -o /dev/null -w '%{http_code}' \
  -H 'Referer: https://ref-one.test/' -H 'User-Agent: qa-agent-one' \
  "http://127.0.0.1:$PUB_PORT/$SLUG")"
[[ "$R1" == "301" || "$R1" == "302" ]] || fail "first redirect expected 301/302, got $R1"
R2="$(curl -s -o /dev/null -w '%{http_code}' \
  -H 'Referer: https://ref-two.test/' -H 'User-Agent: qa-agent-two' \
  "http://127.0.0.1:$PUB_PORT/$SLUG")"
[[ "$R2" == "301" || "$R2" == "302" ]] || fail "second redirect expected 301/302, got $R2"

# --- 4. login ----------------------------------------------------------------
LOGIN_BODY="$(printf '{"username":"%s","password":"%s"}' "$ADMIN_USER" "$ADMIN_PW")"
LOGIN_OUT="$WORKDIR/login.out"
LOGIN_CODE="$(printf '%s' "$LOGIN_BODY" | curl -s -o "$LOGIN_OUT" -w '%{http_code}' \
  -c "$JAR" -H 'Content-Type: application/json' \
  --data-binary @- "$ADMIN_BASE/auth/login")"
[[ "$LOGIN_CODE" == "200" ]] || fail "login expected 200, got $LOGIN_CODE"
CSRF="$(python3 - "$LOGIN_OUT" <<'PY'
import json, sys
with open(sys.argv[1]) as f:
    print(json.load(f).get("csrf_token", ""))
PY
)"
[[ -n "$CSRF" ]] || fail "login did not return a csrf_token"

# Poll the referrers route until the analytics worker has drained the clicks.
REF_OUT="$WORKDIR/referrers.out"
drained=0
for _ in $(seq 1 50); do
  curl -s -o "$REF_OUT" -b "$JAR" "$ADMIN_BASE/analytics/links/$SLUG/referrers" >/dev/null
  if grep -q 'ref-one.test' "$REF_OUT" && grep -q 'ref-two.test' "$REF_OUT"; then
    drained=1
    break
  fi
  sleep 0.1
done
[[ "$drained" -eq 1 ]] || fail "analytics worker did not surface both referrers"
grep -q 'client_id_hash' "$REF_OUT" && fail "referrers body leaked client_id_hash"

# --- 4b. detail GET ----------------------------------------------------------
DETAIL_OUT="$WORKDIR/detail.out"
DETAIL_CODE="$(curl -s -o "$DETAIL_OUT" -w '%{http_code}' -b "$JAR" \
  "$ADMIN_BASE/url-pairs/$SLUG")"
[[ "$DETAIL_CODE" == "200" ]] || fail "url-pair detail expected 200, got $DETAIL_CODE"
grep -q "\"slug\":\"$SLUG\"" "$DETAIL_OUT" || fail "detail missing slug"

# --- 5. disable without CSRF (403) then with CSRF (200) ----------------------
NOCSRF_CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$JAR" \
  -X PATCH -H 'Content-Type: application/json' \
  --data-binary '{"enabled":false}' "$ADMIN_BASE/url-pairs/$SLUG")"
[[ "$NOCSRF_CODE" == "403" ]] || fail "PATCH without CSRF expected 403, got $NOCSRF_CODE"

CSRF_CODE="$(curl -s -o "$WORKDIR/disable.out" -w '%{http_code}' -b "$JAR" \
  -X PATCH -H 'Content-Type: application/json' -H "X-CSRF-Token: $CSRF" \
  --data-binary '{"enabled":false}' "$ADMIN_BASE/url-pairs/$SLUG")"
[[ "$CSRF_CODE" == "200" ]] || fail "PATCH disable with CSRF expected 200, got $CSRF_CODE"
grep -q '"status":"disabled"' "$WORKDIR/disable.out" || fail "disable did not report disabled status"

# --- 6. public redirect now refused ------------------------------------------
PUB_DISABLED="$(curl -s -o /dev/null -w '%{http_code}' \
  "http://127.0.0.1:$PUB_PORT/$SLUG")"
[[ "$PUB_DISABLED" != "301" && "$PUB_DISABLED" != "302" ]] \
  || fail "public redirect still served after disable (got $PUB_DISABLED)"

# --- 7. re-enable; redirect works again --------------------------------------
EN_CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$JAR" \
  -X PATCH -H 'Content-Type: application/json' -H "X-CSRF-Token: $CSRF" \
  --data-binary '{"enabled":true}' "$ADMIN_BASE/url-pairs/$SLUG")"
[[ "$EN_CODE" == "200" ]] || fail "re-enable expected 200, got $EN_CODE"
PUB_ENABLED="$(curl -s -o /dev/null -w '%{http_code}' \
  "http://127.0.0.1:$PUB_PORT/$SLUG")"
[[ "$PUB_ENABLED" == "301" || "$PUB_ENABLED" == "302" ]] \
  || fail "public redirect not restored after re-enable (got $PUB_ENABLED)"

# --- 8. immutable field -> 400 -----------------------------------------------
IMM_CODE="$(curl -s -o "$WORKDIR/imm.out" -w '%{http_code}' -b "$JAR" \
  -X PATCH -H 'Content-Type: application/json' -H "X-CSRF-Token: $CSRF" \
  --data-binary '{"target_url":"https://evil.example"}' "$ADMIN_BASE/url-pairs/$SLUG")"
[[ "$IMM_CODE" == "400" ]] || fail "immutable target_url expected 400, got $IMM_CODE"
grep -q 'invalid_request' "$WORKDIR/imm.out" || fail "immutable field missing invalid_request"

# --- 9. per-link analytics reads ---------------------------------------------
for sub in "" "/timeseries?bucket=hour" "/referrers" "/events"; do
  OUT="$WORKDIR/an.out"
  CODE="$(curl -s -o "$OUT" -w '%{http_code}' -b "$JAR" \
    "$ADMIN_BASE/analytics/links/$SLUG$sub")"
  [[ "$CODE" == "200" ]] || fail "analytics links/$SLUG$sub expected 200, got $CODE"
  grep -q 'client_id_hash' "$OUT" && fail "analytics$sub leaked client_id_hash"
done
# The events body carries the distinct user agents, not the visitor hash.
EV_OUT="$WORKDIR/events.out"
curl -s -o "$EV_OUT" -b "$JAR" "$ADMIN_BASE/analytics/links/$SLUG/events" >/dev/null
grep -q 'qa-agent-one' "$EV_OUT" || fail "events missing qa-agent-one user agent"

# --- 10. hostile slug (400) and wrong method (405) ---------------------------
HOSTILE_CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$JAR" \
  "$ADMIN_BASE/url-pairs/..%2Fetc")"
[[ "$HOSTILE_CODE" == "400" ]] || fail "hostile slug expected 400, got $HOSTILE_CODE"

METHOD_CODE="$(curl -s -o /dev/null -w '%{http_code}' -b "$JAR" \
  -X DELETE -H 'Content-Type: application/json' -H "X-CSRF-Token: $CSRF" \
  "$ADMIN_BASE/url-pairs/$SLUG")"
[[ "$METHOD_CODE" == "405" ]] || fail "wrong method expected 405, got $METHOD_CODE"

# --- 11. public port serves none of the admin routes -------------------------
for route in "url-pairs/$SLUG" "analytics/links/$SLUG" "analytics/links/$SLUG/events"; do
  PUB_ADMIN="$(curl -s -o /dev/null -w '%{http_code}' \
    "http://127.0.0.1:$PUB_PORT/admin/api/v1/$route")"
  [[ "$PUB_ADMIN" != "200" ]] \
    || fail "public port served admin route $route with 200 (R13 violation)"
done

echo "PASS: 34_admin_url_pair_management"
