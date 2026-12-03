#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"

PORT="${PORT:-8091}"
db_init_context "$PORT" "market_sync"
BASE_URL="http://127.0.0.1:${PORT}"
TMP_DIR=$(mktemp -d)
DB_PATH="$DB_FILE"
export TEST_JWT_SECRET="test_secret_for_market_integration_suite"

cleanup() {
    echo "Cleaning up..."
    db_stop_server
    db_clean
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

echo "=== Starting Minefolio Test Server on port ${PORT} ==="
# 默认启用离线 mock 行情（MINEFOLIO_MARKET_MOCK=1），使整套行情链路（搜索/报价/同步/历史/连通性）
# 可完全离线、确定性地运行，CI 不依赖 Yahoo/东财等外部行情源（避免限流/网络抖动导致误红）。
# 需要验证真实行情源集成时，设置 MINEFOLIO_TEST_LIVE_MARKET=1 切换为实时抓取。
if [ "${MINEFOLIO_TEST_LIVE_MARKET:-0}" = "1" ]; then
    echo "(live market mode: MINEFOLIO_TEST_LIVE_MARKET=1)"
else
    export MINEFOLIO_MARKET_MOCK=1
    # mock 昨收价 1680：验证无 prev_nav_date 时同步合成上一日 quote_prev bar，
    # 使今日 bar 的 prev_price>0，持仓（无交易事件）当日盈亏即可算出 (1700-1680)*10=200
    export MINEFOLIO_MARKET_MOCK_PREV_CLOSE=1680
fi

db_clean
db_start_server "$PORT" "${MINEFOLIO_BUILD_DIR:-$SCRIPT_DIR/../build}" "${TMP_DIR}/server.log"

rsa_encrypt() {
  local plain="$1"
  node -e "
const http = require('http');
http.get('$BASE_URL/api/auth/public-key', (res) => {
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
      .replace(/\\+/g,'-').replace(/\\//g,'_').replace(/=+$/,''));
  });
});
"
}

echo "=== 1. Register and Obtain Token ==="
ENC_PW=$(rsa_encrypt "password123")
REGISTER_RES=$(curl -s -X POST "${BASE_URL}/api/auth/register" \
    -H "Content-Type: application/json" \
    -d "{\"username\":\"market_tester\",\"password\":\"$ENC_PW\"}")
echo "Register response: ${REGISTER_RES}"

TOKEN=$(node -e "const r=JSON.parse(process.argv[1]); console.log(r.data.token);" "$REGISTER_RES")
if [ -z "$TOKEN" ]; then
    echo "FATAL: Failed to obtain JWT token"
    exit 1
fi
AUTH_HEADER="Authorization: Bearer ${TOKEN}"

echo "=== 2. Test Market Symbol Search ==="
SEARCH_RES=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/search?keyword=%E8%8C%85%E5%8F%B0")
echo "Search '茅台': ${SEARCH_RES}"
if ! echo "$SEARCH_RES" | grep -q "600519"; then
    echo "FATAL: Symbol search did not find 600519"
    exit 1
fi

echo "=== 2b. Test Yahoo Finance Symbol Search (USD/CNY & Gold) ==="
SEARCH_YAHOO=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/search?keyword=USDCNY")
echo "Search 'USDCNY': ${SEARCH_YAHOO}"
if ! echo "$SEARCH_YAHOO" | grep -q "USDCNY=X"; then
    echo "FATAL: Symbol search did not find USDCNY=X"
    exit 1
fi

echo "=== 3. Test Single Market Quote Fetch ==="
QUOTE_RES=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/quote?symbol=sh600519&source=stock_cn")
echo "Quote 'sh600519': ${QUOTE_RES}"
if ! echo "$QUOTE_RES" | grep -q '"current_price":'; then
    echo "FATAL: Quote did not return current_price"
    exit 1
fi

echo "=== 3b. Test Yahoo Forex Quote Fetch (USDCNY=X) ==="
QUOTE_USD=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/quote?symbol=USDCNY=X&source=yahoo")
echo "Quote 'USDCNY=X': ${QUOTE_USD}"
if ! echo "$QUOTE_USD" | grep -q '"current_price":'; then
    echo "FATAL: Yahoo Quote did not return current_price for USDCNY=X"
    exit 1
fi

echo "=== 4. Create Category and Asset with Market Symbol ==="
CAT_RES=$(curl -s -X POST "${BASE_URL}/api/categories" \
    -H "$AUTH_HEADER" -H "Content-Type: application/json" \
    -d '{"name":"A股股票","type":"asset","asset_type":"stock","currency":"CNY"}')
echo "Category create: ${CAT_RES}"

CAT_LIST=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/categories")
CAT_ID=$(node -e "const r=JSON.parse(process.argv[1]); console.log(r.data.list[0].id);" "$CAT_LIST")

ASSET_RES=$(curl -s -X POST "${BASE_URL}/api/assets" \
    -H "$AUTH_HEADER" -H "Content-Type: application/json" \
    -d "{\"category_id\":${CAT_ID},\"name\":\"贵州茅台\",\"symbol\":\"sh600519\",\"quote_source\":\"stock_cn\",\"quantity\":10,\"net_value\":1000,\"cost_basis\":10000,\"currency\":\"CNY\"}")
echo "Asset create: ${ASSET_RES}"

ASSETS_LIST=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/assets")
echo "Assets list: ${ASSETS_LIST}"
ASSET_ID=$(node -e "const r=JSON.parse(process.argv[1]); console.log(r.data.list[0].id);" "$ASSETS_LIST")
echo "Asset ID: ${ASSET_ID}"

echo "=== 5. Test Single Asset Quote Sync (Async) ==="
SYNC_BAD_RES=$(curl -s -X POST "${BASE_URL}/api/market/sync/999999" -H "$AUTH_HEADER")
echo "Sync non-existent asset: ${SYNC_BAD_RES}"
if ! echo "$SYNC_BAD_RES" | grep -q '"code":1003' || echo "$SYNC_BAD_RES" | grep -q '"task_id":'; then
    echo "FATAL: Non-existent asset sync should fail fast with code=1003 and no task_id"
    exit 1
fi

SYNC_ONE_SUB=$(curl -s -X POST "${BASE_URL}/api/market/sync/${ASSET_ID}" -H "$AUTH_HEADER")
echo "Sync single submit: ${SYNC_ONE_SUB}"
if ! echo "$SYNC_ONE_SUB" | grep -q '"task_id":'; then
    echo "FATAL: Single sync did not return async task_id"
    exit 1
fi
SYNC_ONE_RES=$(db_poll_task "$BASE_URL" "$AUTH_HEADER" "$SYNC_ONE_SUB")
echo "Sync single asset result: ${SYNC_ONE_RES}"
if ! echo "$SYNC_ONE_RES" | grep -q '"net_value":'; then
    echo "FATAL: Single sync failed"
    exit 1
fi

echo "=== 6. Test Bulk Market Sync (Async) ==="
SYNC_ALL_SUB=$(curl -s -X POST "${BASE_URL}/api/market/sync" -H "$AUTH_HEADER")
echo "Sync all submit: ${SYNC_ALL_SUB}"
if ! echo "$SYNC_ALL_SUB" | grep -q '"task_id":'; then
    echo "FATAL: Bulk sync did not return async task_id"
    exit 1
fi
SYNC_ALL_RES=$(db_poll_task "$BASE_URL" "$AUTH_HEADER" "$SYNC_ALL_SUB")
echo "Sync all result: ${SYNC_ALL_RES}"
if ! echo "$SYNC_ALL_RES" | grep -q '"synced_count":1'; then
    echo "FATAL: Sync all did not sync asset"
    exit 1
fi

echo "=== 7. Test Asset Price History ==="
HIST_RES=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/history/${ASSET_ID}?limit=30")
echo "Price history: ${HIST_RES}"
if ! echo "$HIST_RES" | grep -q '"price":'; then
    echo "FATAL: Price history empty"
    exit 1
fi

echo "=== 8. Test Market Settings & Proxy Test ==="
SETTINGS_RES=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/settings")
echo "Settings: ${SETTINGS_RES}"

TEST_PROXY_RES=$(curl -s -X POST "${BASE_URL}/api/market/test-proxy" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"market_proxy":""}')
echo "Test connection: ${TEST_PROXY_RES}"
if ! echo "$TEST_PROXY_RES" | grep -q '"success":true'; then
    echo "FATAL: Connectivity test failed"
    exit 1
fi

echo "=== 9. Test Global Market Indices & Clocks API ==="
INDICES_RES=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/indices?category=all")
echo "Indices: ${INDICES_RES}"
if ! echo "$INDICES_RES" | grep -q '"market_clocks":' || ! echo "$INDICES_RES" | grep -q '"indices":'; then
    echo "FATAL: Indices API missing market_clocks or indices"
    exit 1
fi

echo "=== 10. Test first-day quote_prev bar synthesis and holdings daily PnL ==="
# mock 昨收 1680 / 净值日 = 今天：无 prev_nav_date 时应合成昨日的 quote_prev bar，
# 使今日 bar 的 prev_price>0，持仓（无交易事件）当日盈亏即可算出 (1700-1680)*10=200
TODAY=$(date +%F)
YDAY=$(date -d yesterday +%F)
HIST_RES2=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/market/history/${ASSET_ID}?limit=30")
echo "$HIST_RES2" | TODAY="$TODAY" YDAY="$YDAY" node -e "
let d = '';
process.stdin.on('data', (c) => (d += c));
process.stdin.on('end', () => {
  const today = process.env.TODAY;
  const yday = process.env.YDAY;
  const j = JSON.parse(d);
  if (j.code !== 0) {
    console.error('FATAL: price history code=' + j.code);
    process.exit(1);
  }
  const bars = j.data || [];
  const prev = bars.find((b) => b.price_date === yday);
  if (!prev || prev.price !== 1680) {
    console.error('FATAL: synthesized ' + yday + ' quote_prev bar missing', JSON.stringify(bars));
    process.exit(1);
  }
  const cur = bars.find((b) => b.price_date === today);
  if (!cur || cur.prev_price !== 1680) {
    console.error('FATAL: ' + today + ' bar prev_price not set', JSON.stringify(cur));
    process.exit(1);
  }
  console.log('Synthetic quote_prev bar OK: ' + yday + ' @1680, ' + today + ' prev_price=1680');
});
"
HOLDS_RES=$(curl -s -H "$AUTH_HEADER" "${BASE_URL}/api/reports/holdings")
echo "$HOLDS_RES" | node -e "
let d = '';
process.stdin.on('data', (c) => (d += c));
process.stdin.on('end', () => {
  const j = JSON.parse(d);
  if (j.code !== 0) {
    console.error('FATAL: holdings code=' + j.code);
    process.exit(1);
  }
  const holdings = (j.data && (j.data.holdings || j.data.list)) || [];
  const h = holdings.find((x) => x.symbol === 'sh600519') || holdings[0];
  if (!h || h.has_daily_pnl !== true) {
    console.error('FATAL: holdings has_daily_pnl not true', JSON.stringify(h));
    process.exit(1);
  }
  if (Math.abs(Number(h.daily_pnl) - 200) > 0.01) {
    console.error('FATAL: daily_pnl expected 200', JSON.stringify(h));
    process.exit(1);
  }
  console.log('Holdings daily PnL OK: ' + h.daily_pnl + ' (' + h.daily_pnl_pct + '%)');
});
"

echo "=== ALL MARKET INTEGRATION TESTS PASSED SUCCESSFULLY! ==="
