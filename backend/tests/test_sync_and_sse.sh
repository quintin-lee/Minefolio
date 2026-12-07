#!/usr/bin/env bash
# Dual-engine (SQLite / PostgreSQL) HTTP integration regression for:
#   1. Incremental sync (?updated_since, /api/sync/tombstones, truncated flag)
#   2. Optimistic concurrency (If-Match -> code 1004 + data.remote_payload)
#   3. Non-blocking async SSE offloading under strict MINEFOLIO_WORKERS=1
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"
BUILD_DIR="${MINEFOLIO_BUILD_DIR:-$(cd "$SCRIPT_DIR/../build" && pwd)}"
db_init_context 18097 "sync_and_sse"
MOCK_PORT="${MOCK_PORT:-18098}"
BASE="http://127.0.0.1:$PORT/api"
ROOT_URL="http://127.0.0.1:$PORT"
TMP_DIR="$(mktemp -d)"
MOCK_LOG="$TMP_DIR/mock.log"
SERVER_LOG="$TMP_DIR/server.log"
PASS=0
FAIL=0
SERVER_PID=""
MOCK_PID=""

cleanup() {
  db_stop_server "$SERVER_PID"
  if [ -n "$MOCK_PID" ]; then
    kill "$MOCK_PID" 2>/dev/null || true
    wait "$MOCK_PID" 2>/dev/null || true
  fi
  db_clean
  rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

pass() {
  PASS=$((PASS + 1))
  echo "  ✅ $1"
}

fail() {
  FAIL=$((FAIL + 1))
  echo "  ❌ $1"
}

echo "=== Sync incremental, If-Match & async SSE regression ==="
db_clean

MOCK_TEXT_ONLY=1 MOCK_TEXT_PARTS=8 MOCK_CHUNK_DELAY_MS=300 MOCK_PORT="$MOCK_PORT" \
  node "$SCRIPT_DIR/mock_ai_tool_server.js" > "$MOCK_LOG" 2>&1 &
MOCK_PID=$!
for _ in $(seq 1 25); do
  curl -sf -o /dev/null "http://127.0.0.1:$MOCK_PORT/v1/models" && break
  sleep 0.2
done

cat > "$TMP_DIR/ai.json" <<EOF
{"providers":[{"id":"mockai","name":"Mock AI","api_key":"dummy","base_url":"http://127.0.0.1:$MOCK_PORT/v1","models":["mock-model"]}],"default_provider":"mockai","default_model":"mock-model","context_size":20,"system_prompt":"你是测试助手"}
EOF

export TEST_JWT_SECRET="test-jwt-secret-sync-and-sse-32bytes!"
(
  cd "$BUILD_DIR"
  MINEFOLIO_PORT="$PORT" PORT="$PORT" MINEFOLIO_WORKERS=1 \
    MINEFOLIO_DB_DRIVER="$DB_DRIVER" MINEFOLIO_DB_DSN="$MINEFOLIO_DB_DSN" \
    MINEFOLIO_JWT_SECRET="$TEST_JWT_SECRET" AI_CONFIG="$TMP_DIR/ai.json" \
    MINEFOLIO_AI_ALLOW_LOCAL=1 MINEFOLIO_AI_SSE_WORKERS=4 \
    MINEFOLIO_SYNC_TOMBSTONE_RETENTION_DAYS=90 \
    mf_exec_isolated ./minefolio > "$SERVER_LOG" 2>&1
) &
SERVER_PID=$!

for _ in $(seq 1 40); do
  curl -sf "$ROOT_URL/healthz" >/dev/null 2>&1 && break
  sleep 0.25
done
if ! kill -0 "$SERVER_PID" 2>/dev/null; then
  echo "❌ backend failed to start"; tail -30 "$SERVER_LOG"; exit 1
fi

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
  -d "{\"username\":\"synctester\",\"password_enc\":\"$SETUP_PASS\"}")
TOKEN=$(node -e "const r=JSON.parse(process.argv[1]);process.stdout.write(r?.data?.token||'')" "$SETUP_RES")
CSRF=$(awk '$6 == "csrf_token" { print $7 }' "$JAR" | head -1)
if [ -n "$TOKEN" ]; then pass "setup user & JWT"; else fail "setup failed: $SETUP_RES"; exit 1; fi

api_req() {
  local method="$1" path="$2" body="${3:-}" extra_hdr="${4:-}"
  if [ -n "$extra_hdr" ] && [ -n "$body" ]; then
    curl -s -b "$JAR" -c "$JAR" -X "$method" "$BASE$path" \
      -H "Content-Type: application/json" -H "Authorization: Bearer $TOKEN" \
      -H "X-CSRF-Token: $CSRF" -H "$extra_hdr" -d "$body"
  elif [ -n "$extra_hdr" ]; then
    curl -s -b "$JAR" -c "$JAR" -X "$method" "$BASE$path" \
      -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" -H "$extra_hdr"
  elif [ -n "$body" ]; then
    curl -s -b "$JAR" -c "$JAR" -X "$method" "$BASE$path" \
      -H "Content-Type: application/json" -H "Authorization: Bearer $TOKEN" \
      -H "X-CSRF-Token: $CSRF" -d "$body"
  else
    curl -s -b "$JAR" -c "$JAR" -X "$method" "$BASE$path" \
      -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF"
  fi
}

echo "=== Part A: Incremental sync, tombstones & If-Match ==="
R_A1=$(api_req POST "/accounts" '{"name":"Sync A1","currency":"CNY"}')
R_A2=$(api_req POST "/accounts" '{"name":"Sync A2","currency":"CNY"}')
A1=$(node -e "console.log(JSON.parse(process.argv[1])?.data?.id||0)" "$R_A1")
A2=$(node -e "console.log(JSON.parse(process.argv[1])?.data?.id||0)" "$R_A2")
R_T1=$(api_req POST "/tags" '{"name":"BeforeCursorTag","color":"#22aa66"}')
[ "$A1" -gt 0 ] && [ "$A2" -gt 0 ] && pass "created seed accounts ($A1, $A2)" || fail "account seed failed"

# Cross the 1-second timestamp boundary so seed records precede baseline T0
sleep 1.2
TOMB0=$(api_req GET "/sync/tombstones")
T0=$(node -e "console.log(JSON.parse(process.argv[1])?.data?.server_time||'')" "$TOMB0")
[ -n "$T0" ] && pass "baseline server_time=$T0" || fail "missing server_time: $TOMB0"

sleep 1.1
UPD_RES=$(api_req PUT "/accounts/$A2" '{"name":"Sync A2 Updated","currency":"CNY"}')
DEL_RES=$(api_req DELETE "/accounts/$A1")
node -e "process.exit(JSON.parse(process.argv[1]).code===0?0:1)" "$UPD_RES" && pass "updated A2" || fail "update A2: $UPD_RES"
node -e "process.exit(JSON.parse(process.argv[1]).code===0?0:1)" "$DEL_RES" && pass "deleted A1" || fail "delete A1: $DEL_RES"

ACCT_DELTA=$(api_req GET "/accounts?updated_since=$(node -e "console.log(encodeURIComponent(process.argv[1]))" "$T0")")
node -e "
  const list = JSON.parse(process.argv[1])?.data?.list || [];
  const ids = list.map(x => Number(x.id));
  if (!ids.includes($A2) || ids.includes($A1)) process.exit(1);
" "$ACCT_DELTA" && pass "accounts?updated_since includes A2 and excludes A1" || fail "accounts delta mismatch: $ACCT_DELTA"

TAG_DELTA=$(api_req GET "/tags?updated_since=$(node -e "console.log(encodeURIComponent(process.argv[1]))" "$T0")")
node -e "
  const list = JSON.parse(process.argv[1])?.data?.list || [];
  if (list.length !== 0) process.exit(1);
" "$TAG_DELTA" && pass "tags?updated_since excludes stale tag" || fail "tags delta mismatch: $TAG_DELTA"

TOMB1=$(api_req GET "/sync/tombstones?since=$(node -e "console.log(encodeURIComponent(process.argv[1]))" "$T0")")
node -e "
  const d = JSON.parse(process.argv[1])?.data || {};
  const hit = (d.tombstones || []).some(t => t.table_name==='accounts' && Number(t.record_id)===$A1);
  if (!hit || d.truncated !== false || !d.retention_cutoff) process.exit(1);
" "$TOMB1" && pass "tombstones returns deleted A1 with truncated=false" || fail "tombstone check failed: $TOMB1"

TOMB_OLD=$(api_req GET "/sync/tombstones?since=2020-01-01T00:00:00Z")
node -e "
  const d = JSON.parse(process.argv[1])?.data || {};
  if (d.truncated !== true) process.exit(1);
" "$TOMB_OLD" && pass "expired since cursor reports truncated=true" || fail "truncated flag failed: $TOMB_OLD"

STALE_PUT=$(api_req PUT "/accounts/$A2" '{"name":"Stale Write","currency":"CNY"}' "If-Match: 2020-01-01 00:00:00")
node -e "
  const r = JSON.parse(process.argv[1]);
  if (r.code !== 1004 || Number(r?.data?.remote_payload?.id) !== $A2) process.exit(1);
" "$STALE_PUT" && pass "stale If-Match returns code 1004 + data.remote_payload" || fail "stale If-Match failed: $STALE_PUT"

FRESH_TS=$(node -e "console.log(JSON.parse(process.argv[1])?.data?.remote_payload?.updated_at||'')" "$STALE_PUT")
FRESH_PUT=$(api_req PUT "/accounts/$A2" '{"name":"Fresh CAS Write","currency":"CNY"}' "If-Match: $FRESH_TS")
node -e "process.exit(JSON.parse(process.argv[1]).code===0?0:1)" "$FRESH_PUT" && pass "matching If-Match succeeds" || fail "matching If-Match failed: $FRESH_PUT"

echo "=== Part B: Concurrent slow SSE streams must not block MINEFOLIO_WORKERS=1 ==="
SSE1="$TMP_DIR/sse1.txt"; SSE2="$TMP_DIR/sse2.txt"
curl -sN --max-time 30 -b "$JAR" -X POST "$BASE/ai/chat" \
  -H "Content-Type: application/json" -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" \
  -d '{"content":"并发流1","provider":"mockai","model":"mock-model"}' > "$SSE1" 2>/dev/null &
PID1=$!
curl -sN --max-time 30 -b "$JAR" -X POST "$BASE/ai/chat" \
  -H "Content-Type: application/json" -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" \
  -d '{"content":"并发流2","provider":"mockai","model":"mock-model"}' > "$SSE2" 2>/dev/null &
PID2=$!

sleep 0.4
T_START=$(node -e "console.log(Date.now())")
HZ=$(curl -s -w '\n%{http_code}' "$ROOT_URL/healthz")
AC=$(api_req GET "/accounts")
T_END=$(node -e "console.log(Date.now())")
ELAPSED_MS=$((T_END - T_START))

HZ_CODE=$(printf '%s' "$HZ" | tail -n1)
[ "$HZ_CODE" = "200" ] && pass "/healthz returned HTTP 200 during concurrent SSE" || fail "/healthz failed: $HZ"
node -e "process.exit(JSON.parse(process.argv[1]).code===0?0:1)" "$AC" && pass "/api/accounts succeeded during concurrent SSE" || fail "/api/accounts failed: $AC"
[ "$ELAPSED_MS" -lt 1000 ] && pass "non-blocking latency under MINEFOLIO_WORKERS=1 (${ELAPSED_MS}ms < 1000ms)" || fail "blocked on worker loop (${ELAPSED_MS}ms)"

wait "$PID1" || true
wait "$PID2" || true
grep -q 'event: done' "$SSE1" && grep -q 'event: done' "$SSE2" && pass "both concurrent SSE streams emitted event: done" || fail "SSE stream incomplete"
kill -0 "$SERVER_PID" 2>/dev/null && pass "backend process stayed alive cleanly" || fail "backend exited prematurely"

echo "========================================="
echo "PASS: $PASS  FAIL: $FAIL"
[ "$FAIL" -eq 0 ]
