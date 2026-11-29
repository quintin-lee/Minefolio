#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"

PORT=${MINEFOLIO_PORT:-18103}
db_init_context "$PORT" "ai_memory_actions"
BASE="http://127.0.0.1:${PORT}/api"
TMP_DIR=$(mktemp -d)
export MINEFOLIO_JWT_SECRET="test_secret_ai_memory_actions_32b"
export TEST_JWT_SECRET="$MINEFOLIO_JWT_SECRET"

cleanup() {
    local rc=$?
    db_stop_server
    if [ "$rc" -ne 0 ] && [ -f "${TMP_DIR}/server.log" ]; then
        echo "=== server.log tail ==="
        tail -n 60 "${TMP_DIR}/server.log" || true
    fi
    db_clean
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

db_clean
db_start_server "$PORT" "${MINEFOLIO_BUILD_DIR:-$SCRIPT_DIR/../build}" "${TMP_DIR}/server.log"

rsa_encrypt() {
  local plain="$1"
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
    const enc = await crypto.subtle.encrypt({name:'RSA-OAEP'}, key, Buffer.from('$plain'));
    const arr = new Uint8Array(enc);
    process.stdout.write(btoa(String.fromCharCode(...arr))
      .replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,''));
  });
});
"
}

PASS=0
FAIL=0
check() {
    local desc="$1" actual="$2" expected="$3"
    if [ "$actual" = "$expected" ]; then
        echo "  ✅ $desc"
        PASS=$((PASS + 1))
    else
        echo "  ❌ $desc (expected='$expected', actual='$actual')"
        FAIL=$((FAIL + 1))
    fi
}

echo "=== AI Memory & Budgets Integration Test ==="

UNAUTH=$(curl -s -o /dev/null -w "%{http_code}" "$BASE/ai/memories")
check "Unauthenticated GET /api/ai/memories returns 401" "$UNAUTH" "401"

PASS_ENC=$(rsa_encrypt "Password123!")
AUTH_A=$(curl -s -X POST "$BASE/system/setup" -H "Content-Type: application/json" \
  -d "{\"username\":\"alice\",\"password_enc\":\"$PASS_ENC\"}")
TOKEN_A=$(echo "$AUTH_A" | jq -r '.data.token')
check "setup returns token" "$([ -n "$TOKEN_A" ] && [ "$TOKEN_A" != "null" ] && echo 1 || echo 0)" "1"

# Create Bob for multi-user isolation tests
db_exec "INSERT INTO users (username, password) VALUES ('bob', 'dummyhash')"
USER_B_ID=$(db_query "SELECT id FROM users WHERE username='bob'")
TOKEN_B=$(node -e "
const crypto = require('crypto');
const header = Buffer.from(JSON.stringify({alg:'HS256',typ:'JWT'})).toString('base64url');
const now = Math.floor(Date.now()/1000);
const payload = Buffer.from(JSON.stringify({sub: $USER_B_ID, user_id: $USER_B_ID, v: 0, exp: now + 604800, iat: now})).toString('base64url');
const sig = crypto.createHmac('sha256', '$MINEFOLIO_JWT_SECRET').update(header + '.' + payload).digest('base64url');
process.stdout.write(header + '.' + payload + '.' + sig);
")

# 1. Create / upsert memory
M_CREATE=$(curl -s -X POST "$BASE/ai/memories" \
  -H "Authorization: Bearer $TOKEN_A" \
  -H "Content-Type: application/json" \
  -d '{"kind":"preference","memory_key":"default_food_acct","title":"餐饮默认账户","content":"优先招行储蓄卡","pinned":true}')
check "POST /api/ai/memories returns 0" "$(echo "$M_CREATE" | jq -r '.code')" "0"
MEM_ID=$(echo "$M_CREATE" | jq -r '.data.id|tonumber|floor')

# 2. Idempotent upsert overwrites same id
M_UPSERT=$(curl -s -X POST "$BASE/ai/memories" \
  -H "Authorization: Bearer $TOKEN_A" \
  -H "Content-Type: application/json" \
  -d '{"kind":"preference","memory_key":"default_food_acct","title":"餐饮默认账户","content":"改为支付宝余额","pinned":true}')
check "POST same memory_key updates same id" "$(echo "$M_UPSERT" | jq -r '.data.id|tonumber|floor')" "$MEM_ID"

# 3. List & update memory
M_LIST=$(curl -s -X GET "$BASE/ai/memories" -H "Authorization: Bearer $TOKEN_A")
check "GET /api/ai/memories returns 1 item" "$(echo "$M_LIST" | jq -r '.data.total|tonumber|floor')" "1"
check "memory content updated" "$(echo "$M_LIST" | jq -r '.data.memories[0].content')" "改为支付宝余额"

M_UPD=$(curl -s -X PUT "$BASE/ai/memories/$MEM_ID" \
  -H "Authorization: Bearer $TOKEN_A" \
  -H "Content-Type: application/json" \
  -d '{"enabled":false}')
check "PUT /api/ai/memories/:id disables item" "$(echo "$M_UPD" | jq -r '.data.enabled|tonumber|floor')" "0"

# 4. Bob cannot modify/delete Alice's memory
BOB_DEL=$(curl -s -X DELETE "$BASE/ai/memories/$MEM_ID" -H "Authorization: Bearer $TOKEN_B")
check "Bob cannot delete Alice memory (1003)" "$(echo "$BOB_DEL" | jq -r '.code')" "1003"

# 5. Budgets CRUD + isolation
B_PUT=$(curl -s -X PUT "$BASE/budgets" \
  -H "Authorization: Bearer $TOKEN_A" \
  -H "Content-Type: application/json" \
  -d '{"category_id":0,"monthly_limit":8000,"alert_threshold_pct":80,"note":"总预算"}')
check "PUT /api/budgets returns 0" "$(echo "$B_PUT" | jq -r '.code')" "0"
BUDGET_ID=$(echo "$B_PUT" | jq -r '.data.id|tonumber|floor')

B_LIST=$(curl -s -X GET "$BASE/budgets" -H "Authorization: Bearer $TOKEN_A")
check "GET /api/budgets returns 1 budget" "$(echo "$B_LIST" | jq -r '.data.budgets|length')" "1"

BOB_BDEL=$(curl -s -X DELETE "$BASE/budgets/$BUDGET_ID" -H "Authorization: Bearer $TOKEN_B")
check "Bob cannot delete Alice budget (1003)" "$(echo "$BOB_BDEL" | jq -r '.code')" "1003"

B_DEL=$(curl -s -X DELETE "$BASE/budgets/$BUDGET_ID" -H "Authorization: Bearer $TOKEN_A")
check "DELETE /api/budgets/:id returns 0" "$(echo "$B_DEL" | jq -r '.code')" "0"

# 6. Action confirm rejects forged token for new action types
FORGED=$(curl -s -X POST "$BASE/ai/actions/confirm" \
  -H "Authorization: Bearer $TOKEN_A" \
  -H "Content-Type: application/json" \
  -d '{"action_type":"delete_daily_expense","draft_token":"forged_token_abc","id":1}')
check "POST /api/ai/actions/confirm rejects forged token on delete_daily_expense" \
  "$(echo "$FORGED" | jq -r '.data.error // .message' | grep -qiE 'invalid|token|非法|错误|过期|签名' && echo 1 || echo 0)" "1"

# 7. Delete Alice memory
M_DEL=$(curl -s -X DELETE "$BASE/ai/memories/$MEM_ID" -H "Authorization: Bearer $TOKEN_A")
check "DELETE /api/ai/memories/:id returns 0" "$(echo "$M_DEL" | jq -r '.code')" "0"

echo "PASS: $PASS  FAIL: $FAIL"
[ "$FAIL" -eq 0 ]
