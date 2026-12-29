#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"

PORT="${PORT:-18092}"
db_init_context "$PORT" "recurring_bills"
BASE="http://127.0.0.1:${PORT}/api"
TMP_DIR=$(mktemp -d)
export TEST_JWT_SECRET="test_secret_for_recurring_bills_suite"

cleanup() {
    local rc=$?
    echo "Cleaning up..."
    if [ "$rc" -ne 0 ] && [ -f "${TMP_DIR}/server.log" ]; then
      echo "--- server.log tail ---"
      tail -n 30 "${TMP_DIR}/server.log"
    fi
    db_stop_server
    db_clean
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

echo "=== Starting Minefolio Test Server on port ${PORT} (driver=${MINEFOLIO_DB_DRIVER:-sqlite}) ==="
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

echo "1. System setup & login..."
ENC_PW=$(rsa_encrypt "password123")
SETUP_RES=$(curl -s -X POST "${BASE}/system/setup" \
  -H "Content-Type: application/json" \
  -d "{\"username\":\"rec_user\",\"password_enc\":\"$ENC_PW\"}")
TOKEN=$(echo "$SETUP_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d);process.stdout.write(j.data?.token||'');});")
if [ -z "$TOKEN" ]; then
  echo "Failed to setup user: $SETUP_RES"
  exit 1
fi
AUTH="Authorization: Bearer ${TOKEN}"

echo "2. Create funding bank, mortgage liability, and expense category..."
CAT_BANK_RESP=$(curl -s -X POST "${BASE}/categories" -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"name":"测试储蓄账户","asset_type":"cash","type":"asset","currency":"CNY"}')
CAT_BANK=$(db_query "SELECT id FROM categories WHERE name='测试储蓄账户' LIMIT 1")
if [ -z "$CAT_BANK" ]; then
  echo "Failed CAT_BANK: $CAT_BANK_RESP"
  exit 1
fi

curl -s -X POST "${BASE}/categories" -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"name":"住房贷款","asset_type":"loan","type":"asset","currency":"CNY"}' >/dev/null
CAT_LOAN=$(db_query "SELECT id FROM categories WHERE name='住房贷款' LIMIT 1")

curl -s -X POST "${BASE}/categories" -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"name":"数字订阅","asset_type":"cash","type":"expense","currency":"CNY"}' >/dev/null
CAT_EXP=$(db_query "SELECT id FROM categories WHERE name='数字订阅' LIMIT 1")

curl -s -X POST "${BASE}/assets" -H "$AUTH" -H "Content-Type: application/json" \
  -d "{\"category_id\":$CAT_BANK,\"name\":\"招行储蓄卡\",\"current_value\":\"20000.00\",\"currency\":\"CNY\"}" >/dev/null
BANK_ASSET=$(db_query "SELECT id FROM assets WHERE name='招行储蓄卡' LIMIT 1")

curl -s -X POST "${BASE}/assets" -H "$AUTH" -H "Content-Type: application/json" \
  -d "{\"category_id\":$CAT_LOAN,\"name\":\"住房按揭\",\"current_value\":\"1000000.00\",\"currency\":\"CNY\"}" >/dev/null
LOAN_ASSET=$(db_query "SELECT id FROM assets WHERE name='住房按揭' LIMIT 1")
echo "  Assets: CAT_BANK=$CAT_BANK CAT_LOAN=$CAT_LOAN CAT_EXP=$CAT_EXP BANK_ASSET=$BANK_ASSET LOAN_ASSET=$LOAN_ASSET"

echo "3. Preview 12-period amortization..."
PREV_RES=$(curl -s -X POST "${BASE}/recurring-bills/preview-amortization" -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"principal":"120000.00","currency":"CNY","amortization_method":"equal_installment","annual_rate_pct":"3.60","total_periods":12,"start_date":"2026-12-10","frequency":"monthly"}')
echo "$PREV_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  if(j.code!==0 || j.data.summary.principal_total!=='120000.00' || j.data.schedule.length!==12){
    console.error('Preview failed:', d); process.exit(1);
  }
});"

echo "4. Create recurring subscription & loan (idempotent create)..."
TODAY=$(date +%Y-%m-%d)
DAY_OF_MONTH=$(date +%-d)
# 以月中 15 号为基准回推 10 个月，避免 29-31 号运行时 GNU date 溢出到次月，
# 导致贷款 next_due_date 落到下月、日历当月 outflows 断言失败
LOAN_START=$(date -d "$(date +%Y-%m-15) -10 months" +%Y-%m-%d)
SUB_RES=$(curl -s -X POST "${BASE}/recurring-bills" -H "$AUTH" -H "Idempotency-Key: http-sub-1" -H "Content-Type: application/json" \
  -d "{\"name\":\"GitHub Copilot\",\"bill_type\":\"subscription\",\"funding_asset_id\":$BANK_ASSET,\"category_id\":$CAT_EXP,\"currency\":\"CNY\",\"amount\":\"72.00\",\"frequency\":\"monthly\",\"day_of_period\":$DAY_OF_MONTH,\"start_date\":\"$TODAY\",\"lead_days\":3,\"auto_post\":false}")
SUB_ID=$(echo "$SUB_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d);if(!j.data){console.error('SUB_RES error:',d);process.exit(1);}console.log(j.data.id);});")

SUB_RES2=$(curl -s -X POST "${BASE}/recurring-bills" -H "$AUTH" -H "Idempotency-Key: http-sub-1" -H "Content-Type: application/json" \
  -d "{\"name\":\"GitHub Copilot\",\"bill_type\":\"subscription\",\"funding_asset_id\":$BANK_ASSET,\"category_id\":$CAT_EXP,\"currency\":\"CNY\",\"amount\":\"72.00\",\"frequency\":\"monthly\",\"day_of_period\":$DAY_OF_MONTH,\"start_date\":\"$TODAY\",\"lead_days\":3,\"auto_post\":false}")
SUB_ID2=$(echo "$SUB_RES2" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>console.log(JSON.parse(d).data.id));")
if [ "$SUB_ID" != "$SUB_ID2" ]; then
  echo "Idempotency failed: $SUB_ID != $SUB_ID2"
  exit 1
fi

LOAN_RES=$(curl -s -X POST "${BASE}/recurring-bills" -H "$AUTH" -H "Content-Type: application/json" \
  -d "{\"name\":\"招行按揭\",\"bill_type\":\"loan\",\"funding_asset_id\":$BANK_ASSET,\"liability_asset_id\":$LOAN_ASSET,\"category_id\":$CAT_EXP,\"currency\":\"CNY\",\"amount\":\"1000000.00\",\"remaining_principal\":\"950000.00\",\"amortization_method\":\"equal_installment\",\"annual_rate_pct\":\"3.45\",\"total_periods\":360,\"completed_periods\":10,\"frequency\":\"monthly\",\"day_of_period\":$DAY_OF_MONTH,\"start_date\":\"$LOAN_START\",\"lead_days\":3,\"auto_post\":false}")
LOAN_ID=$(echo "$LOAN_RES" | node -e "let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{const j=JSON.parse(d);if(j.code!==0||j.data.remaining_principal!=='950000.00')process.exit(1);console.log(j.data.id);});")

echo "5. List bills, get single bill, update bill, and check bidirectional cashflow calendar..."
curl -s -X GET "${BASE}/recurring-bills?page=1&page_size=20" -H "$AUTH" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  if(j.code!==0 || j.data.total!==2){ console.error('List failed:', d); process.exit(1); }
});"
curl -s -X GET "${BASE}/recurring-bills/${LOAN_ID}" -H "$AUTH" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  if(j.code!==0 || j.data.id!==${LOAN_ID}){ console.error('Get failed:', d); process.exit(1); }
});"
curl -s -X PUT "${BASE}/recurring-bills/${SUB_ID}" -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"note":"updated note","status":"active"}' | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d); if(j.code!==0){ console.error('Update failed:', d); process.exit(1); }
});"

YM_YEAR=$(date +%Y)
YM_MONTH=$(date +%-m)
CAL_RES=$(curl -s -X GET "${BASE}/cashflow/calendar?year=${YM_YEAR}&month=${YM_MONTH}&include_outflows=true&horizon_days=30" -H "$AUTH")
echo "$CAL_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  if(j.code!==0 || !Array.isArray(j.data.outflows) || j.data.outflows.length < 2 || typeof j.data.net_projected_total !== 'string'){
    console.error('Calendar bidirectional failed:', d); process.exit(1);
  }
});"

echo "6. Trigger recurring_bill_tick via scheduler builtin job and confirm pending occurrence..."
TICK_JOB_ID=$(db_query "SELECT id FROM scheduled_jobs WHERE payload_config LIKE '%recurring_bill_tick%' LIMIT 1")
if [ -z "$TICK_JOB_ID" ]; then
  echo "Missing recurring_bill_tick builtin job!"
  exit 1
fi
curl -s -X POST "${BASE}/scheduler/jobs/${TICK_JOB_ID}/run" -H "$AUTH" >/dev/null
sleep 1

PEND_RES=$(curl -s -X GET "${BASE}/recurring-bills/pending" -H "$AUTH")
OCC_ID=$(echo "$PEND_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  const items=j.data?.items||[];
  const loanOcc=items.find(x=>x.bill_id===${LOAN_ID});
  if(!loanOcc){ console.error('Missing pending loan occ:', d); process.exit(1); }
  console.log(loanOcc.id);
});")

CONF_RES=$(curl -s -X POST "${BASE}/recurring-bills/occurrences/${OCC_ID}/confirm" -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"actual_principal":"3000.00","actual_interest":"2500.00","actual_fee":"0.00"}')
echo "$CONF_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  if(j.code!==0 || j.data.status!=='confirmed' || j.data.remaining_principal!=='947000.00'){
    console.error('Confirm failed:', d); process.exit(1);
  }
});"

echo "7. Verify occurrences list, skip second pending, and delete bill..."
curl -s -X GET "${BASE}/recurring-bills/${LOAN_ID}/occurrences" -H "$AUTH" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  if(j.code!==0 || j.data.total!==1){ console.error('Occurrences list failed:', d); process.exit(1); }
});"

SUB_OCC_ID=$(echo "$PEND_RES" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d);
  const subOcc=(j.data?.items||[]).find(x=>x.bill_id===${SUB_ID});
  console.log(subOcc ? subOcc.id : '');
});")
if [ -n "$SUB_OCC_ID" ]; then
  curl -s -X POST "${BASE}/recurring-bills/occurrences/${SUB_OCC_ID}/skip" -H "$AUTH" | node -e "
  let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
    const j=JSON.parse(d); if(j.code!==0 || j.data.status!=='skipped') process.exit(1);
  });"
fi

curl -s -X DELETE "${BASE}/recurring-bills/${SUB_ID}" -H "$AUTH" | node -e "
let d='';process.stdin.on('data',c=>d+=c);process.stdin.on('end',()=>{
  const j=JSON.parse(d); if(j.code!==0) process.exit(1);
});"

echo "✅ All recurring bills integration tests passed!"
