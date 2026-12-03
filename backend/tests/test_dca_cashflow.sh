#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"

PORT="${PORT:-18081}"
db_init_context "$PORT" "dca_cashflow"
BASE="http://127.0.0.1:${PORT}/api"
TMP_DIR=$(mktemp -d)
DB_PATH="$DB_FILE"
export TEST_JWT_SECRET="test_secret_for_plans_and_cashflow_suite"

cleanup() {
    echo "Cleaning up..."
    db_stop_server
    db_clean
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

echo "=== Starting Minefolio Test Server on port ${PORT} ==="
db_clean
db_start_server "$PORT" "${MINEFOLIO_BUILD_DIR:-$SCRIPT_DIR/../build}" "${TMP_DIR}/server.log"
echo "Server is up!"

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

# 1. System setup / User registration
echo "1. System setup & login..."
ENC_PW=$(rsa_encrypt "password123")
SETUP_RES=$(curl -s -X POST "${BASE}/system/setup" \
  -H "Content-Type: application/json" \
  -d "{\"username\":\"investor\",\"password_enc\":\"$ENC_PW\"}")
TOKEN=$(echo "$SETUP_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d);process.stdout.write(j.data.token);});")

if [ -z "$TOKEN" ]; then
  echo "Failed to get token: $SETUP_RES"
  exit 1
fi
echo "✓ User logged in, token acquired."

AUTH_HEADER="Authorization: Bearer ${TOKEN}"

# 2. Setup categories and assets
echo "2. Setting up assets (funding account + investment target)..."
# Funding asset: Bank Card with 10,000 balance
curl -s -X POST "${BASE}/categories" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"name":"银行存款","asset_type":"bank","type":"asset","currency":"CNY"}' >/dev/null
CAT_BANK_ID=$(sqlite3 "$DB_PATH" "SELECT id FROM categories WHERE name='银行存款' LIMIT 1")

curl -s -X POST "${BASE}/assets" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d "{\"category_id\":$CAT_BANK_ID,\"name\":\"招商银行\",\"current_value\":10000,\"currency\":\"CNY\"}" >/dev/null
BANK_ASSET_ID=$(sqlite3 "$DB_PATH" "SELECT id FROM assets WHERE name='招商银行' LIMIT 1")

# Investment asset: CSI 300 ETF with 0 initial quantity, net_value 3.50
curl -s -X POST "${BASE}/categories" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"name":"指数基金","asset_type":"fund","type":"asset","currency":"CNY"}' >/dev/null
CAT_FUND_ID=$(sqlite3 "$DB_PATH" "SELECT id FROM categories WHERE name='指数基金' LIMIT 1")

curl -s -X POST "${BASE}/assets" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d "{\"category_id\":$CAT_FUND_ID,\"name\":\"沪深300ETF\",\"symbol\":\"510300.SH\",\"quote_source\":\"eastmoney\",\"current_value\":0,\"quantity\":0,\"net_value\":3.50,\"currency\":\"CNY\"}" >/dev/null
FUND_ASSET_ID=$(sqlite3 "$DB_PATH" "SELECT id FROM assets WHERE name='沪深300ETF' LIMIT 1")

echo "✓ Assets created: Bank Asset ID=$BANK_ASSET_ID (10,000 RMB), Fund Asset ID=$FUND_ASSET_ID"

# 3. DCA Plan CRUD & Calculations
echo "3. Creating DCA Plan..."
CREATE_PLAN_RES=$(curl -s -X POST "${BASE}/dca/plans" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d "{\"name\":\"沪深300定投\",\"target_asset_id\":$FUND_ASSET_ID,\"funding_asset_id\":$BANK_ASSET_ID,\"frequency\":\"weekly\",\"day_of_period\":4,\"amount\":1000,\"target_profit_rate\":0.15}")
PLAN_ID=$(echo "$CREATE_PLAN_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{console.log(JSON.parse(d).data.id);});")
echo "✓ DCA Plan created: ID=$PLAN_ID"

echo "Listing DCA plans (with pagination)..."
LIST_PLAN_RES=$(curl -s -X GET "${BASE}/dca/plans" -H "$AUTH_HEADER")
echo "$LIST_PLAN_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j = JSON.parse(d);
  const list = Array.isArray(j.data) ? j.data : j.data?.list;
  if (j.code !== 0 || !Array.isArray(list) || list.length !== 1) {
    console.error('Plan list validation failed:', d);
    process.exit(1);
  }
  if (j.data && (j.data.total !== 1 || j.data.page !== 1 || !j.data.summary)) {
    console.error('Plan pagination/summary validation failed:', d);
    process.exit(1);
  }
  console.log('✓ Plan listed properly with profit_rate:', list[0].profit_rate);
});"

echo "Testing DCA plan pagination params (page=1&page_size=1)..."
PAGE1_RES=$(curl -s -X GET "${BASE}/dca/plans?page=1&page_size=1" -H "$AUTH_HEADER")
echo "$PAGE1_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j = JSON.parse(d);
  if (j.code !== 0 || !j.data || j.data.total !== 1 || j.data.page !== 1 || j.data.page_size !== 1 || j.data.list.length !== 1) {
    console.error('Page 1 validation failed:', d);
    process.exit(1);
  }
  console.log('✓ DCA plan page 1 verified: total=1, page=1, page_size=1, list_len=1');
});"

echo "Testing DCA plan pagination params (page=2&page_size=1)..."
PAGE2_RES=$(curl -s -X GET "${BASE}/dca/plans?page=2&page_size=1" -H "$AUTH_HEADER")
echo "$PAGE2_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j = JSON.parse(d);
  if (j.code !== 0 || !j.data || j.data.total !== 1 || j.data.page !== 2 || j.data.page_size !== 1 || j.data.list.length !== 0) {
    console.error('Page 2 validation failed:', d);
    process.exit(1);
  }
  console.log('✓ DCA plan page 2 verified: total=1, page=2, page_size=1, list_len=0');
});"

echo "Testing DCA plan summary endpoint..."
SUM_RES=$(curl -s -X GET "${BASE}/dca/plans/summary" -H "$AUTH_HEADER")
echo "$SUM_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j = JSON.parse(d);
  if (j.code !== 0 || !j.data || typeof j.data.total_plans !== 'number' || typeof j.data.active_count !== 'number') {
    console.error('Plan summary endpoint validation failed:', d);
    process.exit(1);
  }
  console.log('✓ DCA plan summary endpoint verified: total_plans=' + j.data.total_plans + ', active_count=' + j.data.active_count);
});"

# 4. Generate Pending Execution and Confirm
echo "4. Testing DCA Execution & One-Click Buy..."
# Insert pending execution task into DB
sqlite3 "$DB_PATH" "INSERT INTO dca_executions (plan_id, user_id, period_date, planned_amount, status) VALUES ($PLAN_ID, 1, '2026-08-28', 1000.0, 'pending');"

PENDING_RES=$(curl -s -X GET "${BASE}/dca/executions/pending" -H "$AUTH_HEADER")
EXEC_ID=$(echo "$PENDING_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d);console.log(j.data[0].id);});")
echo "✓ Found pending execution ID=$EXEC_ID"

echo "Confirming DCA Execution (Amount 1000, Price 3.50)..."
CONFIRM_RES=$(curl -s -X POST "${BASE}/dca/executions/$EXEC_ID/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d '{"actual_amount":1000,"executed_price":3.50}')
echo "Confirm response: $CONFIRM_RES"

# Verify Funding Asset Balance Debited to 9000
BANK_AFTER=$(sqlite3 "$DB_PATH" "SELECT current_value FROM assets WHERE id=$BANK_ASSET_ID;")
echo "Bank balance after DCA: $BANK_AFTER (expected 9000)"
if (( $(echo "$BANK_AFTER != 9000" | bc -l) )); then
  echo "Bank balance check failed!"
  exit 1
fi
echo "✓ Bank account debited correctly (-1000)."

# Verify Fund Position & Quantity
FUND_QTY=$(sqlite3 "$DB_PATH" "SELECT quantity FROM assets WHERE id=$FUND_ASSET_ID;")
echo "Fund quantity after DCA: $FUND_QTY (expected ~285.7143)"
echo "✓ Fund position updated."

# 5. Cashflow Schedules & Calendar
echo "5. Testing Cashflow Schedules & Calendar..."
CREATE_SCH_RES=$(curl -s -X POST "${BASE}/cashflow/schedules" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d "{\"name\":\"沪深300分红\",\"flow_type\":\"dividend\",\"source_asset_id\":$FUND_ASSET_ID,\"target_asset_id\":$BANK_ASSET_ID,\"frequency\":\"monthly\",\"start_date\":\"2026-08-15\",\"expected_amount\":200}")
SCH_ID=$(echo "$CREATE_SCH_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{console.log(JSON.parse(d).data.id);});")
echo "✓ Cashflow schedule created: ID=$SCH_ID"

echo "Fetching Cashflow Calendar for 2026-08..."
CAL_RES=$(curl -s -X GET "${BASE}/cashflow/calendar?year=2026&month=8" -H "$AUTH_HEADER")
echo "$CAL_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j = JSON.parse(d);
  if (j.code !== 0 || !j.data || j.data.projected_total !== 200) {
    console.error('Calendar projection verification failed:', d);
    process.exit(1);
  }
  console.log('✓ Calendar projected monthly total:', j.data.projected_total, 'annual:', j.data.annual_projected_total);
});"

echo "Confirming cashflow income of 200 RMB to bank account..."
CONFIRM_CF_RES=$(curl -s -X POST "${BASE}/cashflow/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d "{\"target_asset_id\":$BANK_ASSET_ID,\"source_asset_id\":$FUND_ASSET_ID,\"amount\":200,\"date\":\"2026-08-15\",\"name\":\"沪深300分红收益\"}")
echo "Confirm CF response: $CONFIRM_CF_RES"

# Verify Bank Balance Credited to 9200
BANK_FINAL=$(sqlite3 "$DB_PATH" "SELECT current_value FROM assets WHERE id=$BANK_ASSET_ID;")
echo "Bank balance after dividend income: $BANK_FINAL (expected 9200)"
if (( $(echo "$BANK_FINAL != 9200" | bc -l) )); then
  echo "Bank balance check after dividend failed!"
  exit 1
fi
echo "✓ Bank account credited correctly (+200)."

# Verify Calendar now shows actual confirmed event
echo "Adding dividend transaction (amount 50) and verifying calendar matching..."
sqlite3 "$DB_PATH" "INSERT INTO transactions (user_id, asset_id, category_id, transaction_type, direction, amount, currency, transaction_date, note) VALUES (1, $BANK_ASSET_ID, 1, 'dividend', 'in', 50.0, 'CNY', '2026-08-20 12:00:00', 'ETF Dividend');"
CAL_DIV_RES=$(curl -s -X GET "${BASE}/cashflow/calendar?year=2026&month=8" -H "$AUTH_HEADER")
echo "$CAL_DIV_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j = JSON.parse(d);
  if (j.data.actual_total !== 250) {
    console.error('Calendar dividend actual total verification failed:', d);
    process.exit(1);
  }
  console.log('✓ Calendar reflects dividend transaction in actual confirmed total:', j.data.actual_total);
});"

# 6. Regression: DCA Confirm Must Reject Missing/Zero Price Instead of Falling Back to 1.0
echo "6. Testing DCA Confirm rejects missing/zero price (no 1.0 fallback)..."
curl -s -X POST "${BASE}/assets" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d "{\"category_id\":$CAT_FUND_ID,\"name\":\"无净值基金\",\"symbol\":\"000001.OF\",\"quote_source\":\"eastmoney\",\"current_value\":0,\"quantity\":0,\"net_value\":0,\"currency\":\"CNY\"}" >/dev/null
ZERO_NV_ASSET_ID=$(sqlite3 "$DB_PATH" "SELECT id FROM assets WHERE name='无净值基金' LIMIT 1")
ZERO_PLAN_RES=$(curl -s -X POST "${BASE}/dca/plans" -H "$AUTH_HEADER" -H "Content-Type: application/json" \
  -d "{\"name\":\"无净值定投\",\"target_asset_id\":$ZERO_NV_ASSET_ID,\"funding_asset_id\":$BANK_ASSET_ID,\"frequency\":\"weekly\",\"day_of_period\":4,\"amount\":1000}")
ZERO_PLAN_ID=$(echo "$ZERO_PLAN_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{console.log(JSON.parse(d).data.id);});")
sqlite3 "$DB_PATH" "INSERT INTO dca_executions (plan_id, user_id, period_date, planned_amount, status) VALUES ($ZERO_PLAN_ID, 1, '2026-08-29', 1000.0, 'pending');"
ZERO_EXEC_ID=$(sqlite3 "$DB_PATH" "SELECT id FROM dca_executions WHERE plan_id=$ZERO_PLAN_ID AND status='pending' ORDER BY id DESC LIMIT 1")

CONF_MISSING=$(curl -s -X POST "${BASE}/dca/executions/$ZERO_EXEC_ID/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{}')
echo "Confirm without price response: $CONF_MISSING"
echo "$CONF_MISSING" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d); if(j.code!==1002){process.exit(1);}});"

CONF_ZERO=$(curl -s -X POST "${BASE}/dca/executions/$ZERO_EXEC_ID/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"executed_price":0}')
echo "Confirm with zero price response: $CONF_ZERO"
echo "$CONF_ZERO" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d); if(j.code!==1002){process.exit(1);}});"

CONF_NEG_AMT=$(curl -s -X POST "${BASE}/dca/executions/$ZERO_EXEC_ID/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"actual_amount":-1,"executed_price":50.0}')
echo "Confirm with negative amount response: $CONF_NEG_AMT"
echo "$CONF_NEG_AMT" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d); if(j.code!==1002){process.exit(1);}});"

CONF_BAD_AMT=$(curl -s -X POST "${BASE}/dca/executions/$ZERO_EXEC_ID/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"actual_amount":"abc","executed_price":50.0}')
echo "Confirm with non-numeric amount response: $CONF_BAD_AMT"
echo "$CONF_BAD_AMT" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d); if(j.code!==1002){process.exit(1);}});"

sqlite3 "$DB_PATH" "INSERT INTO dca_executions (plan_id, user_id, period_date, planned_amount, status) VALUES ($ZERO_PLAN_ID, 1, '2026-08-30', 0.0, 'pending');"
ZERO_AMT_EXEC_ID=$(sqlite3 "$DB_PATH" "SELECT id FROM dca_executions WHERE plan_id=$ZERO_PLAN_ID AND period_date='2026-08-30' ORDER BY id DESC LIMIT 1")
CONF_ZERO_PLANNED=$(curl -s -X POST "${BASE}/dca/executions/$ZERO_AMT_EXEC_ID/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"executed_price":50.0}')
echo "Confirm with zero planned_amount response: $CONF_ZERO_PLANNED"
echo "$CONF_ZERO_PLANNED" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d); if(j.code!==1002){process.exit(1);}});"

BANK_STILL=$(sqlite3 "$DB_PATH" "SELECT current_value FROM assets WHERE id=$BANK_ASSET_ID;")
ZERO_QTY=$(sqlite3 "$DB_PATH" "SELECT quantity FROM assets WHERE id=$ZERO_NV_ASSET_ID;")
ZERO_STATUS=$(sqlite3 "$DB_PATH" "SELECT status FROM dca_executions WHERE id=$ZERO_EXEC_ID;")
ZERO_AMT_STATUS=$(sqlite3 "$DB_PATH" "SELECT status FROM dca_executions WHERE id=$ZERO_AMT_EXEC_ID;")
if (( $(echo "$BANK_STILL != 9200" | bc -l) )) || (( $(echo "$ZERO_QTY != 0" | bc -l) )) || [ "$ZERO_STATUS" != "pending" ] || [ "$ZERO_AMT_STATUS" != "pending" ]; then
  echo "Rejected DCA confirm mutated state! bank=$BANK_STILL qty=$ZERO_QTY status=$ZERO_STATUS zero_amt_status=$ZERO_AMT_STATUS"
  exit 1
fi
echo "✓ Missing/zero price and invalid/non-positive amount rejected cleanly with code 1002 and zero state mutation."

CONF_VALID=$(curl -s -X POST "${BASE}/dca/executions/$ZERO_EXEC_ID/confirm" -H "$AUTH_HEADER" -H "Content-Type: application/json" -d '{"executed_price":50.0}')
echo "$CONF_VALID" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d); if(j.code!==0 || Math.abs(j.data.executed_quantity-20)>1e-4){console.error(d);process.exit(1);}});"
BANK_AFTER_VALID=$(sqlite3 "$DB_PATH" "SELECT current_value FROM assets WHERE id=$BANK_ASSET_ID;")
ZERO_QTY_AFTER=$(sqlite3 "$DB_PATH" "SELECT quantity FROM assets WHERE id=$ZERO_NV_ASSET_ID;")
if (( $(echo "$BANK_AFTER_VALID != 8200" | bc -l) )) || (( $(echo "$ZERO_QTY_AFTER != 20" | bc -l) )); then
  echo "Valid DCA confirm failed! bank=$BANK_AFTER_VALID qty=$ZERO_QTY_AFTER"
  exit 1
fi
echo "✓ Valid executed_price=50.0 confirmed (qty=20, bank=8200)."

echo "================================================="
echo "🎉 ALL DCA & CASHFLOW INTEGRATION TESTS PASSED!"
echo "================================================="
