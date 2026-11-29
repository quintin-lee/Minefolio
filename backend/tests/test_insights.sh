#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"
BUILD_DIR="${MINEFOLIO_BUILD_DIR:-$(cd "$SCRIPT_DIR/../build" && pwd)}"
PORT="${PORT:-18094}"
db_init_context "$PORT" "insights"
BASE="http://127.0.0.1:$PORT/api"
TMP_DIR="$(mktemp -d)"
SERVER_LOG="$TMP_DIR/server.log"
PASS=0
FAIL=0
SERVER_PID=""

cleanup() {
  db_stop_server "$SERVER_PID"
  db_clean
  rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

check() {
  if [ "$2" = "$3" ]; then
    PASS=$((PASS + 1))
    echo "  ✅ $1"
  else
    FAIL=$((FAIL + 1))
    echo "  ❌ $1 (期望: $2, 实际: $3)"
  fi
}

echo "=== Proactive Insights Integration Test ==="
db_clean
export TEST_JWT_SECRET="test-jwt-secret-for-insights-1234567890"
(
  cd "$BUILD_DIR"
  MINEFOLIO_PORT="$PORT" PORT="$PORT" MINEFOLIO_DB_DRIVER="$DB_DRIVER" MINEFOLIO_DB_DSN="$MINEFOLIO_DB_DSN" \
    MINEFOLIO_JWT_SECRET="$TEST_JWT_SECRET" mf_exec_isolated ./minefolio > "$SERVER_LOG" 2>&1
) &
SERVER_PID=$!

for _ in $(seq 1 40); do
  curl -sf "http://127.0.0.1:$PORT/healthz" >/dev/null 2>&1 && break
  sleep 0.25
done

# Unauthenticated access -> 401
UNAUTH_STATUS=$(curl -s -o /dev/null -w "%{http_code}" "$BASE/ai/insights")
check "Unauthenticated GET /api/ai/insights returns 401" "401" "$UNAUTH_STATUS"

rsa_encrypt() {
  node -e "
const http = require('http');
http.get('$BASE/auth/public-key', (res) => {
  let d = '';
  res.on('data', c => d += c);
  res.on('end', async () => {
    const outer = JSON.parse(d);
    const jwk = typeof outer.data.public_key === 'string'
      ? JSON.parse(outer.data.public_key) : outer.data.public_key;
    const key = await crypto.subtle.importKey('jwk', jwk,
      {name:'RSA-OAEP', hash:'SHA-256'}, false, ['encrypt']);
    const enc = await crypto.subtle.encrypt({name:'RSA-OAEP'}, key, Buffer.from('$1'));
    process.stdout.write(Buffer.from(enc).toString('base64')
      .replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,''));
  });
});"
}

JAR="$TMP_DIR/cookies.txt"
SETUP_PASS=$(rsa_encrypt "secret123")
SETUP_RES=$(curl -s -c "$JAR" -b "$JAR" -X POST "$BASE/system/setup" \
  -H "Content-Type: application/json" \
  -d "{\"username\":\"insighter\",\"password_enc\":\"$SETUP_PASS\"}")
TOKEN=$(printf '%s' "$SETUP_RES" | sed -n 's/.*"token":"\([^"]*\)".*/\1/p')
CSRF=$(awk '$6 == "csrf_token" { print $7 }' "$JAR" | head -1)
check "setup returns token" "1" "$([ -n "$TOKEN" ] && echo 1 || echo 0)"

LIST_RES=$(curl -sf -c "$JAR" -b "$JAR" -H "Authorization: Bearer $TOKEN" "$BASE/ai/insights")
LIST_CODE=$(printf '%s' "$LIST_RES" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.code)")
check "GET /api/ai/insights returns code 0" "0" "$LIST_CODE"

BAD_DISMISS_RES=$(curl -s -c "$JAR" -b "$JAR" -X POST "$BASE/ai/insights/dismiss" \
  -H "Content-Type: application/json" -H "Origin: https://localhost" \
  -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" \
  -d '{"fingerprint":"../bad sql","days":7}')
BAD_DISMISS_CODE=$(printf '%s' "$BAD_DISMISS_RES" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.code)")
check "POST /api/ai/insights/dismiss rejects invalid fingerprint with 1002" "1002" "$BAD_DISMISS_CODE"

DISMISS_RES=$(curl -sf -c "$JAR" -b "$JAR" -X POST "$BASE/ai/insights/dismiss" \
  -H "Content-Type: application/json" -H "Origin: https://localhost" \
  -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" \
  -d '{"fingerprint":"budget_pace:total:2026-11","days":7}')
DISMISS_CODE=$(printf '%s' "$DISMISS_RES" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.code)")
check "POST /api/ai/insights/dismiss returns code 0" "0" "$DISMISS_CODE"

RESTORE_RES=$(curl -sf -c "$JAR" -b "$JAR" -X DELETE "$BASE/ai/insights/dismiss?fingerprint=budget_pace:total:2026-11" \
  -H "Origin: https://localhost" -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF")
RESTORED=$(printf '%s' "$RESTORE_RES" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.data?.restored)")
check "DELETE /api/ai/insights/dismiss restores 1 item" "1" "$RESTORED"

PUT_PREF=$(curl -sf -c "$JAR" -b "$JAR" -X PUT "$BASE/ai/insights/push-pref" \
  -H "Content-Type: application/json" -H "Origin: https://localhost" \
  -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" \
  -d '{"enabled":true,"min_severity":"critical"}')
PREF_CODE=$(printf '%s' "$PUT_PREF" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.code)")
check "PUT /api/ai/insights/push-pref returns code 0" "0" "$PREF_CODE"

GET_PREF=$(curl -sf -c "$JAR" -b "$JAR" -H "Authorization: Bearer $TOKEN" "$BASE/ai/insights/push-pref")
PREF_SEV=$(printf '%s' "$GET_PREF" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.data?.min_severity)")
check "GET /api/ai/insights/push-pref persists critical" "critical" "$PREF_SEV"

echo "PASS: $PASS  FAIL: $FAIL"
[ "$FAIL" -eq 0 ]
