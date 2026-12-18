#!/usr/bin/env bash
set -eo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"
BACKEND_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="${MINEFOLIO_BUILD_DIR:-$BACKEND_DIR/build}"
BIN="$BUILD_DIR/minefolio"

PORT="${PORT:-8089}"
MOCK_VISION_PORT="${MOCK_VISION_PORT:-18099}"
db_init_context "$PORT" "fx_oauth"
BASE="http://127.0.0.1:$PORT/api"
TMP_DIR="$(mktemp -d)"
PASS=0
FAIL=0
SERVER_PID=""
MOCK_VISION_PID=""

if [ ! -f "$BIN" ]; then
    echo "❌ Error: minefolio binary not found at $BIN. Build it first."
    exit 1
fi

assert_eq() {
    local desc="$1"
    local actual="$2"
    local expected="$3"
    if [ "$actual" = "$expected" ]; then
        echo "  ✅ $desc"
        PASS=$((PASS + 1))
    else
        echo "  ❌ $desc (expected: '$expected', got: '$actual')"
        FAIL=$((FAIL + 1))
    fi
}

assert_nonzero() {
    local desc="$1"
    local val="$2"
    if [ -n "$val" ] && [ "$val" != "0" ] && [ "$val" != "null" ]; then
        echo "  ✅ $desc ($val)"
        PASS=$((PASS + 1))
    else
        echo "  ❌ $desc (expected non-zero, got: '$val')"
        FAIL=$((FAIL + 1))
    fi
}

rsa_encrypt() {
  local plain="$1"
  node -e "
const http = require('http');
const req = http.get('$BASE/auth/public-key', (res) => {
  let d = '';
  res.on('data', c => d += c);
  res.on('end', async () => {
    try {
      const outer = JSON.parse(d);
      const jwk = typeof outer.data.public_key === 'string'
        ? JSON.parse(outer.data.public_key) : outer.data.public_key;
      const key = await crypto.subtle.importKey('jwk', jwk,
        {name:'RSA-OAEP', hash:'SHA-256'}, false, ['encrypt']);
      const enc = await crypto.subtle.encrypt({name:'RSA-OAEP'}, key, Buffer.from('$plain'));
      const arr = new Uint8Array(enc);
      process.stdout.write(btoa(String.fromCharCode(...arr))
        .replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,''));
    } catch (e) {
      console.error('RSA encryption error:', e.message);
      process.exit(1);
    }
  });
});
req.on('error', (e) => {
  console.error('HTTP connect error:', e.message);
  process.exit(1);
});
"
}

cleanup() {
    db_stop_server
    if [ -n "$MOCK_VISION_PID" ]; then
        kill "$MOCK_VISION_PID" 2>/dev/null || true
        wait "$MOCK_VISION_PID" 2>/dev/null || true
    fi
    db_clean
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

# Start local OpenAI-compatible vision mock server (keyless Ollama provider)
cat > "$TMP_DIR/mock_vision.js" <<'EOF'
const http = require('http');
const port = Number(process.env.MOCK_VISION_PORT || 18099);
const server = http.createServer((req, res) => {
  if (req.method === 'GET' && req.url === '/v1/models') {
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({ data: [{ id: 'llava-mock' }] }));
    return;
  }
  if (req.method === 'POST' && req.url.endsWith('/chat/completions')) {
    req.on('data', () => {});
    req.on('end', () => {
      const receiptJson = JSON.stringify({
        date: '2026-11-20',
        amount: 68.5,
        type: 'expense',
        category: '餐饮美食',
        counterparty: '测试餐馆 13800138000',
        description: '工作餐',
        currency: 'CNY',
        confidence: 0.96,
      });
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({
        id: 'mock-vision-1',
        choices: [{ message: { role: 'assistant', content: receiptJson } }],
      }));
    });
    return;
  }
  res.writeHead(404);
  res.end('not found');
});
server.listen(port, '127.0.0.1');
EOF
MOCK_VISION_PORT="$MOCK_VISION_PORT" node "$TMP_DIR/mock_vision.js" > "$TMP_DIR/mock_vision.log" 2>&1 &
MOCK_VISION_PID=$!
for _ in $(seq 1 20); do
    curl -sf -o /dev/null "http://127.0.0.1:$MOCK_VISION_PORT/v1/models" && break
    sleep 0.2
done

cat > "$TMP_DIR/ai_fx_oauth.json" <<EOF
{"providers":[{"id":"ollama","name":"Mock Vision Ollama","api_key":"","base_url":"http://127.0.0.1:$MOCK_VISION_PORT/v1","models":["llava-mock"]}],"default_provider":"ollama","default_model":"llava-mock","context_size":20}
EOF

echo "=== Starting Test Server on port $PORT ==="
db_clean
(
  cd "$BUILD_DIR"
  MINEFOLIO_DB_DRIVER="$DB_DRIVER" MINEFOLIO_DB_DSN="$MINEFOLIO_DB_DSN" MINEFOLIO_PORT="$PORT" PORT="$PORT" \
  MINEFOLIO_JWT_SECRET="test_fx_oauth_secret_12345678" \
  MINEFOLIO_OAUTH_GITHUB_CLIENT_ID="gh_client_id_test" \
  MINEFOLIO_MARKET_MOCK="${MINEFOLIO_MARKET_MOCK:-1}" \
  MINEFOLIO_TEST_OAUTH_MOCK="1" \
  AI_CONFIG="$TMP_DIR/ai_fx_oauth.json" \
  mf_exec_isolated "$BIN" > /tmp/minefolio_fx_oauth.log 2>&1
) &
SERVER_PID=$!

SERVER_UP=0
for i in $(seq 1 30); do
    if curl -s "$BASE/system/status" > /dev/null 2>&1; then
        SERVER_UP=1
        break
    fi
    sleep 0.2
done

if [ "$SERVER_UP" -eq 0 ]; then
    echo "❌ Server failed to start on port $PORT"
    cat /tmp/minefolio_fx_oauth.log 2>/dev/null || true
    exit 1
fi

echo "=== 1. System Setup ==="
ENC_PASS=$(rsa_encrypt "password123")
SETUP_RES=$(curl -s -X POST "$BASE/system/setup" \
    -H "Content-Type: application/json" \
    -d "{\"username\":\"admin\",\"password_enc\":\"$ENC_PASS\"}")
TOKEN=$(echo "$SETUP_RES" | jq -r '.data.token')
assert_nonzero "Admin token obtained" "$TOKEN"

echo "=== 2. Test FX Rates & History Endpoints ==="
FX_RES=$(curl -s -H "Authorization: Bearer $TOKEN" "$BASE/market/exchange-rates")
FX_CODE=$(echo "$FX_RES" | jq -r '.code | floor')
assert_eq "GET /api/market/exchange-rates returns code 0" "$FX_CODE" "0"

USD_RATE=$(echo "$FX_RES" | jq -r '.data.USD')
assert_nonzero "USD rate exists" "$USD_RATE"

# Update USD rate
UPD_RES=$(curl -s -X POST "$BASE/market/exchange-rates" \
    -H "Authorization: Bearer $TOKEN" \
    -H "Content-Type: application/json" \
    -d '{"currency":"USD","rate":7.35}')
UPD_CODE=$(echo "$UPD_RES" | jq -r '.code | floor')
assert_eq "POST /api/market/exchange-rates returns code 0" "$UPD_CODE" "0"

# Verify updated USD rate
FX_RES2=$(curl -s -H "Authorization: Bearer $TOKEN" "$BASE/market/fx-rates")
USD_RATE2=$(echo "$FX_RES2" | jq -r '.data.USD')
assert_eq "USD rate updated to 7.35" "$USD_RATE2" "7.35"

# Verify historical FX rate curve
FX_HIST=$(curl -s -H "Authorization: Bearer $TOKEN" "$BASE/market/fx-history?currency=USD&days=30")
HIST_CODE=$(echo "$FX_HIST" | jq -r '.code | floor')
assert_eq "GET /api/market/fx-history returns code 0" "$HIST_CODE" "0"
HIST_LEN=$(echo "$FX_HIST" | jq '.data | length')
assert_nonzero "FX history contains points" "$HIST_LEN"

# Test Exchange Rates Sync Endpoints (Async)
SYNC_FX_SUB=$(curl -s -X POST -H "Authorization: Bearer $TOKEN" "$BASE/market/exchange-rates/sync")
SYNC_FX_SUB_CODE=$(echo "$SYNC_FX_SUB" | jq -r '.code | floor')
assert_eq "POST /api/market/exchange-rates/sync returns code 0" "$SYNC_FX_SUB_CODE" "0"
SYNC_FX_TID=$(echo "$SYNC_FX_SUB" | jq -r '.data.task_id // 0 | floor')
assert_nonzero "FX sync returned async task_id" "$SYNC_FX_TID"
SYNC_FX_RES=$(db_poll_task "${BASE%/api}" "Authorization: Bearer $TOKEN" "$SYNC_FX_SUB")
SYNC_USD=$(echo "$SYNC_FX_RES" | jq -r '.data.USD')
assert_nonzero "Synced rates contains USD" "$SYNC_USD"

SYNC_ALIAS_SUB=$(curl -s -X POST -H "Authorization: Bearer $TOKEN" "$BASE/market/fx-rates/sync")
SYNC_ALIAS_SUB_CODE=$(echo "$SYNC_ALIAS_SUB" | jq -r '.code | floor')
assert_eq "POST /api/market/fx-rates/sync alias returns code 0" "$SYNC_ALIAS_SUB_CODE" "0"
SYNC_ALIAS_TID=$(echo "$SYNC_ALIAS_SUB" | jq -r '.data.task_id // 0 | floor')
assert_nonzero "FX sync alias returned async task_id" "$SYNC_ALIAS_TID"
SYNC_ALIAS_RES=$(db_poll_task "${BASE%/api}" "Authorization: Bearer $TOKEN" "$SYNC_ALIAS_SUB")
SYNC_ALIAS_USD=$(echo "$SYNC_ALIAS_RES" | jq -r '.data.USD')
assert_nonzero "Synced alias rates contains USD" "$SYNC_ALIAS_USD"

echo "=== 3. Test Multi-Currency Summary & FX Gain/Loss Report ==="
# Create USD asset and CNY asset
sqlite3 "$DB_FILE" "INSERT INTO categories (user_id, name, type, asset_type, currency) VALUES (1, '美股账户', 'asset', 'stock', 'USD');"
sqlite3 "$DB_FILE" "INSERT INTO assets (user_id, category_id, name, current_value, net_value, quantity, cost_basis, currency, ledger_id) VALUES (1, 1, 'Apple Stock', 1500, 150, 10, 1200, 'USD', 1);"
sqlite3 "$DB_FILE" "INSERT INTO assets (user_id, category_id, name, current_value, net_value, quantity, cost_basis, currency, ledger_id) VALUES (1, 1, '招商银行', 50000, 50000, 1, 50000, 'CNY', 1);"

SUMMARY_RES=$(curl -s -H "Authorization: Bearer $TOKEN" "$BASE/reports/multi-currency-summary?base_currency=CNY")
S_CODE=$(echo "$SUMMARY_RES" | jq -r '.code | floor')
assert_eq "Multi-currency report returns code 0" "$S_CODE" "0"

HAS_USD=$(echo "$SUMMARY_RES" | jq -r '.data.currencies[] | select(.currency == "USD") | .currency')
assert_eq "Report contains USD bucket" "$HAS_USD" "USD"

HAS_CNY=$(echo "$SUMMARY_RES" | jq -r '.data.currencies[] | select(.currency == "CNY") | .currency')
assert_eq "Report contains CNY bucket" "$HAS_CNY" "CNY"

# FX Gain/Loss decomposition report
FX_PNL_RES=$(curl -s -H "Authorization: Bearer $TOKEN" "$BASE/reports/fx-pnl?base_currency=CNY")
FX_PNL_CODE=$(echo "$FX_PNL_RES" | jq -r '.code | floor')
assert_eq "GET /api/reports/fx-pnl returns code 0" "$FX_PNL_CODE" "0"

FX_PNL_ASSET=$(echo "$FX_PNL_RES" | jq -r '.data.assets[0].asset_name')
assert_eq "FX PnL includes Apple Stock" "$FX_PNL_ASSET" "Apple Stock"

COMBINED_PNL=$(echo "$FX_PNL_RES" | jq -r '.data.total_combined_pnl_base')
assert_nonzero "Total combined PnL is computed" "$COMBINED_PNL"

# Test historical FX attribution: asset acquired with historical rate
sqlite3 "$DB_FILE" "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) VALUES ('2026-01-01', 'CNY', 'USD', 7.00);"
sqlite3 "$DB_FILE" "INSERT INTO assets (user_id, category_id, name, current_value, net_value, quantity, cost_basis, currency, ledger_id, created_at) VALUES (1, 1, 'Microsoft Stock', 1200, 120, 10, 1000, 'USD', 1, '2026-01-02 10:00:00');"

HIST_PNL_RES=$(curl -s -H "Authorization: Bearer $TOKEN" "$BASE/reports/fx-pnl?base_currency=CNY")
MSFT_FX_PNL=$(echo "$HIST_PNL_RES" | jq -r '.data.assets[] | select(.asset_name == "Microsoft Stock") | .fx_pnl_base')
# cost 1000 USD * (7.35 current - 7.00 cost) = 350.0 CNY FX gain
assert_eq "Historical FX PnL matches rate delta (350.0)" "$MSFT_FX_PNL" "350.0"



echo "=== 4. Test Receipt OCR Scanning (Async) ==="
# Missing image should fail fast synchronously with code=1002
SCAN_EMPTY=$(curl -s -X POST "$BASE/receipts/scan" \
    -H "Authorization: Bearer $TOKEN" \
    -H "Content-Type: application/json" \
    -d "{}")
assert_eq "POST /api/receipts/scan without image fails fast (1002)" "$(echo "$SCAN_EMPTY" | jq -r '.code | floor')" "1002"

# Mock receipt image base64
DUMMY_IMG="data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg=="
SCAN_SUB=$(curl -s -X POST "$BASE/receipts/scan" \
    -H "Authorization: Bearer $TOKEN" \
    -H "Content-Type: application/json" \
    -d "{\"image\":\"$DUMMY_IMG\"}")
SCAN_CODE=$(echo "$SCAN_SUB" | jq -r '.code | floor')
assert_eq "POST /api/receipts/scan returns code 0" "$SCAN_CODE" "0"
SCAN_TID=$(echo "$SCAN_SUB" | jq -r '.data.task_id // 0 | floor')
assert_nonzero "POST /api/receipts/scan returned async task_id" "$SCAN_TID"

SCAN_RES=$(db_poll_task "${BASE%/api}" "Authorization: Bearer $TOKEN" "$SCAN_SUB")
SCAN_AMT=$(echo "$SCAN_RES" | jq -r '.data.amount')
assert_nonzero "Receipt scan recognized amount" "$SCAN_AMT"
assert_eq "Receipt scan parsed mock vision amount (68.5)" "$SCAN_AMT" "68.5"
SCAN_CP=$(echo "$SCAN_RES" | jq -r '.data.counterparty')
assert_eq "Receipt scan masks phone PII in counterparty" "$(printf '%s' "$SCAN_CP" | grep -q '138\*\*\*\*8000' && echo ok || echo fail)" "ok"

# Invalid SVG image format must fail honestly instead of returning fake fallback
BAD_SUB=$(curl -s -X POST "$BASE/receipts/scan" \
    -H "Authorization: Bearer $TOKEN" \
    -H "Content-Type: application/json" \
    -d '{"image":"data:image/svg+xml;base64,PHN2Zz48L3N2Zz4="}')
BAD_TID=$(echo "$BAD_SUB" | jq -r '.data.task_id // 0 | floor')
assert_nonzero "POST /api/receipts/scan SVG returned async task_id" "$BAD_TID"
BAD_STATUS=""
for _ in $(seq 1 40); do
    BAD_POLL=$(curl -s -H "Authorization: Bearer $TOKEN" "${BASE}/tasks/${BAD_TID}")
    BAD_STATUS=$(echo "$BAD_POLL" | jq -r '.data.status // ""')
    if [ "$BAD_STATUS" != "pending" ] && [ "$BAD_STATUS" != "running" ] && [ -n "$BAD_STATUS" ]; then
        break
    fi
    sleep 0.1
done
assert_eq "Invalid SVG receipt scan fails honestly" "$BAD_STATUS" "failed"

echo "=== 5. Test OAuth Providers & Callback ==="
PROV_RES=$(curl -s "$BASE/auth/oauth/providers")
P_CODE=$(echo "$PROV_RES" | jq -r '.code | floor')
assert_eq "GET /api/auth/oauth/providers returns code 0" "$P_CODE" "0"

HAS_GH=$(echo "$PROV_RES" | jq -r '.data.providers[0].id')
assert_eq "Providers contains GitHub" "$HAS_GH" "github"

GH_AUTH_URL=$(echo "$PROV_RES" | jq -r '.data.providers[0].auth_url')
GH_STATE1=$(python3 -c "import sys, urllib.parse as u; q=u.parse_qs(u.urlparse(sys.argv[1]).query); print(q.get('state',[''])[0])" "$GH_AUTH_URL")
assert_nonzero "GitHub auth_url includes state" "$GH_STATE1"

# Test OAuth callback rejects missing state (1001)
NO_STATE_RES=$(curl -s -X POST "$BASE/auth/oauth/callback" \
    -H "Content-Type: application/json" \
    -d '{"provider":"github","code":"mock_code_gh_user_9988"}')
assert_eq "OAuth callback rejects missing state (1001)" "$(echo "$NO_STATE_RES" | jq -r '.code | floor')" "1001"

# Test OAuth Callback user provision with valid state
CALLBACK_RES=$(curl -s -X POST "$BASE/auth/oauth/callback" \
    -H "Content-Type: application/json" \
    -d "{\"provider\":\"github\",\"code\":\"mock_code_gh_user_9988\",\"state\":\"$GH_STATE1\",\"username\":\"octocat\"}")
CB_CODE=$(echo "$CALLBACK_RES" | jq -r '.code | floor')
assert_eq "OAuth callback creates user and returns code 0" "$CB_CODE" "0"

CB_TOKEN=$(echo "$CALLBACK_RES" | jq -r '.data.token')
assert_nonzero "OAuth login returns JWT token" "$CB_TOKEN"

# Test replaying the consumed state fails with 1001
REPLAY_RES=$(curl -s -X POST "$BASE/auth/oauth/callback" \
    -H "Content-Type: application/json" \
    -d "{\"provider\":\"github\",\"code\":\"mock_code_gh_user_9988\",\"state\":\"$GH_STATE1\"}")
assert_eq "OAuth callback rejects replayed state (1001)" "$(echo "$REPLAY_RES" | jq -r '.code | floor')" "1001"

# Test OAuth login with same user retrieves existing user using fresh state
PROV_RES2=$(curl -s "$BASE/auth/oauth/providers")
GH_AUTH_URL2=$(echo "$PROV_RES2" | jq -r '.data.providers[0].auth_url')
GH_STATE2=$(python3 -c "import sys, urllib.parse as u; q=u.parse_qs(u.urlparse(sys.argv[1]).query); print(q.get('state',[''])[0])" "$GH_AUTH_URL2")
CALLBACK_RES2=$(curl -s -X POST "$BASE/auth/oauth/callback" \
    -H "Content-Type: application/json" \
    -d "{\"provider\":\"github\",\"code\":\"mock_code_gh_user_9988\",\"state\":\"$GH_STATE2\"}")
CB_CODE2=$(echo "$CALLBACK_RES2" | jq -r '.code | floor')
assert_eq "OAuth callback for existing user returns code 0" "$CB_CODE2" "0"

# Test spoofing oauth_id without valid code is rejected
SPOOF_RES=$(curl -s -X POST "$BASE/auth/oauth/callback" \
    -H "Content-Type: application/json" \
    -d '{"provider":"github","oauth_id":"gh_user_9988"}')
SPOOF_CODE=$(echo "$SPOOF_RES" | jq -r '.code | floor')
assert_eq "OAuth callback rejects request without code" "$SPOOF_CODE" "1002"

echo ""
echo "Summary: PASS=$PASS FAIL=$FAIL"
if [ "$FAIL" -gt 0 ]; then
    exit 1
fi
