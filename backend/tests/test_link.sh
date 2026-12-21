#!/usr/bin/env bash
# 收支-资产联动集成测试
# 用法: ./test_link.sh   (需已在 backend/build 构建过 minefolio)
set -euo pipefail

TEST_PORT="${TEST_PORT:-18080}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"

db_init_context "$TEST_PORT" "link_test"
BASE="http://localhost:${PORT}/api"
BUILD_DIR="${MINEFOLIO_BUILD_DIR:-$(cd "$SCRIPT_DIR/../build" && pwd)}"
PASS=0; FAIL=0

cleanup() {
  db_stop_server
  db_clean
  rm -f "${AI_CFG_TMP:-}"
}
trap cleanup EXIT INT TERM

# Isolate AI_CONFIG so PUT /api/settings/ai does not mutate repo/build config/ai.json
AI_CFG_TMP="/tmp/mf_link_ai_$$.json"
printf '{}' > "$AI_CFG_TMP"
export AI_CONFIG="$AI_CFG_TMP"

# Generate a random JWT secret for this test run
export TEST_JWT_SECRET=$(node -e "console.log(require('crypto').randomBytes(32).toString('hex'))")
# --- 启动服务器 ---
db_clean
db_start_server "$PORT" "$BUILD_DIR" "${SERVER_LOG:-/dev/null}"


req() { # req METHOD PATH JSON
  local method="$1" path="$2" data="${3:-}"
  if [ -n "$data" ]; then
    curl -s -X "$method" -H "Content-Type: application/json" "$BASE$path" -d "$data"
  else
    curl -s -X "$method" "$BASE$path"
  fi
}

check() { # check DESC EXPECTED ACTUAL
  if [ "$2" = "$3" ]; then PASS=$((PASS+1)); echo "  ✅ $1"; else FAIL=$((FAIL+1)); echo "  ❌ $1 (期望 $2 实际 $3)"; fi
}

# rsa_encrypt PLAINTEXT → base64url-encoded RSA-OAEP(SHA-256) ciphertext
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
});"
}


echo "== 1. 首次系统初始化（/api/system/setup）=="
INIT_STATUS=$(req GET /system/status | jq -r '.data.initialized')
check "系统初始状态 initialized=false" "false" "$INIT_STATUS"

SETUP_PASS=$(rsa_encrypt "pass1234")
SETUP_RES=$(req POST /system/setup "{\"username\":\"linktest\",\"password_enc\":\"$SETUP_PASS\"}")
TOKEN=$(echo "$SETUP_RES" | jq -r '.data.token')
AUTH="Authorization: Bearer $TOKEN"

INIT_AFTER=$(req GET /system/status | jq -r '.data.initialized')
check "初始化后 status initialized=true" "true" "$INIT_AFTER"

echo "== 安全响应头（全局中间件）=="
SEC_HEADERS=$(curl -s -D - -o /dev/null "$BASE/system/status" | tr -d '\r')
header_value() { echo "$SEC_HEADERS" | grep -i "^$1:" | head -1 | awk '{print $2}'; }
check "X-Frame-Options=DENY" "DENY" "$(header_value x-frame-options)"
check "X-Content-Type-Options=nosniff" "nosniff" "$(header_value x-content-type-options)"
check "Referrer-Policy=strict-origin-when-cross-origin" "strict-origin-when-cross-origin" "$(header_value referrer-policy)"

REG_PASS=$(rsa_encrypt "pass123456")
REG_RES=$(req POST /auth/register "{\"username\":\"linktest2\",\"password_enc\":\"$REG_PASS\"}")
REG_CODE=$(echo "$REG_RES" | jq -r '.code | floor')
check "开放加密注册新用户成功 code=0" "0" "$REG_CODE"

DUP_CODE=$(req POST /auth/register '{"username":"linktest2","password":"pass123456"}' | jq -r '.code | floor')
check "重复用户名注册被拦截 code=1004" "1004" "$DUP_CODE"

# 验证注册后的用户重新登录
LOGIN_PASS=$(rsa_encrypt "pass123456")
LOGIN_RES=$(req POST /auth/login "{\"username\":\"linktest2\",\"password_enc\":\"$LOGIN_PASS\"}")
LOGIN_CODE=$(echo "$LOGIN_RES" | jq -r '.code | floor')
LOGIN_TOKEN=$(echo "$LOGIN_RES" | jq -r '.data.token')
check "注册用户重新登录成功 code=0" "0" "$LOGIN_CODE"
test -n "$LOGIN_TOKEN" && test "$LOGIN_TOKEN" != "null"
check "登录获取到有效 Token" "0" "$?"

ME_USER=$(curl -s -H "Authorization: Bearer $LOGIN_TOKEN" "$BASE/auth/me" | jq -r '.data.username')
check "新用户 Token 请求 /auth/me 返回对应用户名" "linktest2" "$ME_USER"
EXP_CAT_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/categories" -d '{"name":"日常消费","type":"expense","currency":"CNY"}')
check "创建日常消费分类返回 id>0" "1" "$(echo "$EXP_CAT_RES" | jq -r 'if (.data.id // 0) > 0 then 1 else 0 end')"
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/categories" -d '{"name":"工资","type":"income","currency":"CNY"}' >/dev/null
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/categories" -d '{"name":"现金","type":"asset","currency":"CNY"}' >/dev/null
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/categories" -d '{"name":"信用卡","type":"asset","asset_type":"credit_card","currency":"CNY"}' >/dev/null
# 读取真实分类 id（优先精确匹配自定义分类，若无则回退至已播种的默认分类，防止空变量导致语法错误）
EXPENSE_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE user_id=1 AND (name='日常消费' OR type='expense') ORDER BY (name='日常消费') DESC LIMIT 1")
INCOME_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE user_id=1 AND (name='工资' OR type='income') ORDER BY (name='工资') DESC LIMIT 1")
ASSET_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE user_id=1 AND (name='现金' OR type='asset') ORDER BY (name='现金') DESC LIMIT 1")
CC_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE user_id=1 AND (name='信用卡' OR asset_type='credit_card') ORDER BY (name='信用卡') DESC LIMIT 1")

echo "== 2. 建资产 =="
WALLET_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"钱包\",\"category_id\":$ASSET_CAT,\"current_value\":10000,\"currency\":\"CNY\"}")
check "创建钱包资产 code=0" "0" "$(echo "$WALLET_RES" | jq -r '.code | floor')"
check "创建钱包资产返回 id>0" "1" "$(echo "$WALLET_RES" | jq -r 'if (.data.id // 0) > 0 then 1 else 0 end')"
CC_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"信用卡\",\"category_id\":$CC_CAT,\"current_value\":0,\"currency\":\"CNY\"}")
check "创建信用卡资产 code=0" "0" "$(echo "$CC_RES" | jq -r '.code | floor')"
# 用 sqlite3 直接取真实 id（避免依赖 API 返回）
WALLET_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='钱包' AND user_id=1 LIMIT 1")
CC_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='信用卡' AND user_id=1 LIMIT 1")
test -n "$WALLET_ID" && test "$WALLET_ID" != "null"
check "钱包资产已落库" "0" "$?"
test -n "$CC_ID" && test "$CC_ID" != "null"
check "信用卡资产已落库" "0" "$?"

echo "== 3. 记收入 500 → 余额 10500 =="
INC_CREATE_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses" -d "{\"asset_id\":$WALLET_ID,\"category_id\":$INCOME_CAT,\"expense_type\":\"income\",\"amount\":500,\"currency\":\"CNY\",\"expense_date\":\"2026-08-01\"}")
check "创建日常收入返回 id>0" "1" "$(echo "$INC_CREATE_RES" | jq -r 'if (.data.id // 0) > 0 then 1 else 0 end')"
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "普通资产收入+500" "10500.0" "$BAL"
LOG=$(sqlite3 "$DB" "SELECT printf('%.1f', delta) FROM asset_balance_logs WHERE source_type='daily_expense' ORDER BY id DESC LIMIT 1")
check "审计 delta=+500" "500.0" "$LOG"

echo "== 4. 记支出 300 → 余额 10200 =="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses" -d "{\"asset_id\":$WALLET_ID,\"category_id\":$EXPENSE_CAT,\"expense_type\":\"expense\",\"amount\":300,\"currency\":\"CNY\",\"expense_date\":\"2026-08-02\"}" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "普通资产支出-300" "10200.0" "$BAL"

echo "== 5. 更新收入 500→800 → 余额 10500 =="
EXP_ID=$(sqlite3 "$DB" "SELECT id FROM daily_expenses WHERE expense_type='income' LIMIT 1")
curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses/$EXP_ID" -d "{\"asset_id\":$WALLET_ID,\"category_id\":$INCOME_CAT,\"expense_type\":\"income\",\"amount\":800,\"currency\":\"CNY\",\"expense_date\":\"2026-08-01\"}" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "更新同资产合并差量+300" "10500.0" "$BAL"

echo "== 6. 删除支出 300 → 余额 10800 =="
DEL_ID=$(sqlite3 "$DB" "SELECT id FROM daily_expenses WHERE expense_type='expense' LIMIT 1")
curl -s -X DELETE -H "$AUTH" "$BASE/daily-expenses/$DEL_ID" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "删除支出反转+300" "10800.0" "$BAL"

echo "== 7. 信用卡：刷卡支出 500 → 欠款 +500 =="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses" -d "{\"asset_id\":$CC_ID,\"category_id\":$EXPENSE_CAT,\"expense_type\":\"expense\",\"amount\":500,\"currency\":\"CNY\",\"expense_date\":\"2026-08-03\"}" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$CC_ID")
check "负债支出→余额+500" "500.0" "$BAL"

echo "== 8. 信用卡还款 500 → 欠款 0 =="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses" -d "{\"asset_id\":$CC_ID,\"category_id\":$INCOME_CAT,\"expense_type\":\"income\",\"amount\":500,\"currency\":\"CNY\",\"expense_date\":\"2026-08-04\"}" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$CC_ID")
check "负债还款→余额-500" "0.0" "$BAL"

echo "== 9. 余额不足允许负数 =="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses" -d "{\"asset_id\":$WALLET_ID,\"category_id\":$EXPENSE_CAT,\"expense_type\":\"expense\",\"amount\":20000,\"currency\":\"CNY\",\"expense_date\":\"2026-08-05\"}" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "允许负数" "-9200.0" "$BAL"

echo "== 10. 非法资产 → code 1002 且原子回滚 =="
BEFORE=$(sqlite3 "$DB" "SELECT COUNT(*) FROM daily_expenses")
CODE=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses" -d '{"asset_id":99999,"category_id":1,"expense_type":"expense","amount":100,"currency":"CNY","expense_date":"2026-08-06"}' | jq -r '.code | floor')
AFTER=$(sqlite3 "$DB" "SELECT COUNT(*) FROM daily_expenses")
check "非法资产 code=1002" "1002" "$CODE"
check "非法资产主记录不落库" "$BEFORE" "$AFTER"
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "非法资产余额不变" "-9200.0" "$BAL"

echo "== 11. 交易联动：存款 +1000 =="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$WALLET_ID,\"category_id\":$ASSET_CAT,\"transaction_type\":\"deposit\",\"amount\":1000,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-07\"}" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "存款+1000" "-8200.0" "$BAL"

echo "== 12. 转账联动：转出 100 到信用卡 =="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$WALLET_ID,\"linked_asset_id\":$CC_ID,\"category_id\":$ASSET_CAT,\"transaction_type\":\"transfer_out\",\"amount\":100,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-08\"}" >/dev/null
BAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
BAL_CC=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$CC_ID")
check "转账转出钱包 -100" "-8300.0" "$BAL"
check "转账转入信用卡（负债方向） -100" "-100.0" "$BAL_CC"

echo "== 12b. 转账创建与删除回滚（双方余额正确恢复）=="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"临时银行卡\",\"category_id\":$ASSET_CAT,\"current_value\":5000,\"currency\":\"CNY\"}" >/dev/null
TMP_BANK_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='临时银行卡' LIMIT 1")
XFER_CREATE_CODE=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transfers" -d "{\"from_asset_id\":$WALLET_ID,\"to_asset_id\":$TMP_BANK_ID,\"amount\":250,\"transfer_date\":\"2026-08-08\",\"note\":\"link_xfer_del\"}" | jq -r '.code | floor')
check "12b 创建转账 code=0" "0" "$XFER_CREATE_CODE"
check "12b 创建后转出钱包=-8550.0" "-8550.0" "$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")"
check "12b 创建后转入银行卡=5250.0" "5250.0" "$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$TMP_BANK_ID")"
XFER_OUT_ID=$(sqlite3 "$DB" "SELECT id FROM transactions WHERE transaction_type='transfer_out' AND note='link_xfer_del' ORDER BY id DESC LIMIT 1")
XFER_DEL_CODE=$(curl -s -X DELETE -H "$AUTH" "$BASE/transactions/$XFER_OUT_ID" | jq -r '.code | floor')
check "12b 删除 transfer_out code=0" "0" "$XFER_DEL_CODE"
check "12b 删除后转出钱包恢复=-8300.0" "-8300.0" "$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")"
check "12b 删除后转入银行卡恢复=5000.0" "5000.0" "$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$TMP_BANK_ID")"
check "12b 配对 transfer_in 已级联清理" "0" "$(sqlite3 "$DB" "SELECT COUNT(*) FROM transactions WHERE transaction_type='transfer_in' AND note='link_xfer_del'")"
check "12b 配对 transfers 已清理" "0" "$(sqlite3 "$DB" "SELECT COUNT(*) FROM transfers WHERE note='link_xfer_del'")"
curl -s -X DELETE -H "$AUTH" "$BASE/assets/$TMP_BANK_ID" >/dev/null

echo "== 13. 更新时切换关联资产 A→B（钱包→信用卡）=="
# 将步骤 5 的收入记录（800，原资产=钱包）切到信用卡；信用卡是负债（direction=-1），收入 → 欠款减少 → 期望 -800
LOG_CNT_BEFORE=$(sqlite3 "$DB" "SELECT COUNT(*) FROM asset_balance_logs")
curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/daily-expenses/$EXP_ID" -d "{\"asset_id\":$CC_ID,\"category_id\":$INCOME_CAT,\"expense_type\":\"income\",\"amount\":800,\"currency\":\"CNY\",\"expense_date\":\"2026-08-01\"}" >/dev/null
BAL_A=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
BAL_B=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$CC_ID")
LOG_CNT_AFTER=$(sqlite3 "$DB" "SELECT COUNT(*) FROM asset_balance_logs")
check "A 钱包回退 -800" "-9100.0" "$BAL_A"
check "B 信用卡应用 -800（负债反转）" "-900.0" "$BAL_B"
check "切换产生 2 条审计" "$((LOG_CNT_BEFORE + 2))" "$LOG_CNT_AFTER"

echo "== 14. 交易买入联动扣除关联资金账户 =="
# 买入要求正数量且目标为投资资产（零数量买卖被 rules 统一拒绝，见 C1 修复）
# 创建专用基金资产并买入 1 份 @ 500，联动钱包资金账户扣款 500
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/categories" -d '{"name":"买入测试基金类","type":"asset","asset_type":"fund","currency":"CNY"}' >/dev/null
LINK_FUND_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE name='买入测试基金类' AND type='asset' LIMIT 1")
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"买入测试基金\",\"category_id\":$LINK_FUND_CAT,\"current_value\":0,\"currency\":\"CNY\"}" >/dev/null
LINK_FUND_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='买入测试基金' LIMIT 1")
ZQ_CODE=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$LINK_FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$LINK_FUND_CAT,\"transaction_type\":\"buy\",\"amount\":500,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-09\"}" | jq -r '.code | floor')
check "零数量买入拒绝 code=1002" "1002" "$ZQ_CODE"
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$LINK_FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$LINK_FUND_CAT,\"transaction_type\":\"buy\",\"amount\":500,\"quantity\":1,\"price_per_unit\":500,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-09\",\"allow_overdraft\":true}" >/dev/null
BAL_WALLET=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
LINKED_NAME=$(sqlite3 "$DB" "SELECT la.name FROM transactions t JOIN assets la ON t.linked_asset_id=la.id WHERE t.asset_id=$LINK_FUND_ID AND t.transaction_type='buy' LIMIT 1")
check "买入从钱包扣款 -500" "-9600.0" "$BAL_WALLET"
check "关联资金账户名称查出" "钱包" "$LINKED_NAME"

echo ""
echo "== 15. 修改密码：原密码错误 == "
OLD_ENC=$(rsa_encrypt "wrongpass")
NEW_ENC=$(rsa_encrypt "newpass123")
CODE=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/auth/password" -d "{\"old_password_enc\":\"$OLD_ENC\",\"new_password_enc\":\"$NEW_ENC\"}" | jq -r '.code | floor')
check "原密码错误 code=1002" "1002" "$CODE"

echo "== 16. 修改密码：成功 == "
OLD_ENC=$(rsa_encrypt "pass1234")
NEW_ENC=$(rsa_encrypt "newpass123")
CODE=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/auth/password" -d "{\"old_password_enc\":\"$OLD_ENC\",\"new_password_enc\":\"$NEW_ENC\"}" | jq -r '.code | floor')
check "修改密码成功 code=0" "0" "$CODE"

echo "== 17. 用新密码登录 == "
LOGIN_PASS=$(rsa_encrypt "newpass123")
LOGIN_RES=$(req POST /auth/login "{\"username\":\"linktest\",\"password_enc\":\"$LOGIN_PASS\"}")
LOGIN_CODE=$(echo "$LOGIN_RES" | jq -r '.code | floor')
check "新密码登录成功" "0" "$LOGIN_CODE"
TOKEN=$(echo "$LOGIN_RES" | jq -r '.data.token')
AUTH="Authorization: Bearer $TOKEN"

echo "== 18. 分页查询 =="
TX_TOTAL=$(sqlite3 "$DB" "SELECT COUNT(*) FROM transactions")
TX_PAGE=$(curl -s -H "$AUTH" "$BASE/transactions?page=1&page_size=1")
check "transactions total 正确" "$TX_TOTAL" "$(echo "$TX_PAGE" | jq -r '.data.total | floor')"
check "transactions page_size=1 返回 1 条" "1" "$(echo "$TX_PAGE" | jq -r '.data.list | length')"
check "transactions page=1" "1" "$(echo "$TX_PAGE" | jq -r '.data.page | floor')"
check "transactions page_size=1" "1" "$(echo "$TX_PAGE" | jq -r '.data.page_size | floor')"

EXP_TOTAL=$(sqlite3 "$DB" "SELECT COUNT(*) FROM daily_expenses")
EXP_PAGE=$(curl -s -H "$AUTH" "$BASE/daily-expenses?page=1&page_size=1")
check "daily-expenses total 正确" "$EXP_TOTAL" "$(echo "$EXP_PAGE" | jq -r '.data.total | floor')"
check "daily-expenses page_size=1 返回 1 条" "1" "$(echo "$EXP_PAGE" | jq -r '.data.list | length')"

ASSET_TOTAL=$(sqlite3 "$DB" "SELECT COUNT(*) FROM assets")
ASSET_PAGE=$(curl -s -H "$AUTH" "$BASE/assets?page_size=500")
check "assets total 正确" "$ASSET_TOTAL" "$(echo "$ASSET_PAGE" | jq -r '.data.total | floor')"
check "assets page_size=500 全量返回" "$ASSET_TOTAL" "$(echo "$ASSET_PAGE" | jq -r '.data.list | length')"

LOG_TOTAL=$(sqlite3 "$DB" "SELECT COUNT(*) FROM asset_balance_logs")
LOG_PAGE=$(curl -s -H "$AUTH" "$BASE/asset-balance-logs?page=1&page_size=3")
check "asset-balance-logs total 正确" "$LOG_TOTAL" "$(echo "$LOG_PAGE" | jq -r '.data.total | floor')"
check "asset-balance-logs page_size=3 返回 3 条" "3" "$(echo "$LOG_PAGE" | jq -r '.data.list | length')"

MONTH_RES=$(curl -s -H "$AUTH" "$BASE/transactions/monthly?month=2026-08")
check "transactions/monthly total_volume=1600" "1600" "$(echo "$MONTH_RES" | jq -r '.data.total_volume | floor')"
check "transactions/monthly inflows=1000" "1000" "$(echo "$MONTH_RES" | jq -r '.data.inflows | floor')"
check "transactions/monthly outflows=600" "600" "$(echo "$MONTH_RES" | jq -r '.data.outflows | floor')"
check "transactions/monthly count=3" "3" "$(echo "$MONTH_RES" | jq -r '.data.count | floor')"

echo "== 19. 分类树形结构 =="
# Categories are ledger-scoped (see ctx_ledger_id / ledger_get_default): the two
# rows below must carry linktest's default ledger_id, otherwise the ledger-filtered
# GET /api/categories will not return them.
TEST_LEDGER_ID=$(sqlite3 "$DB" "SELECT id FROM ledgers WHERE owner_id=(SELECT id FROM users WHERE username='linktest') AND is_default=1 LIMIT 1")
PARENT_ID=$(sqlite3 "$DB" "INSERT INTO categories (user_id, ledger_id, name, type, asset_type, currency, icon, sort_order) SELECT id, $TEST_LEDGER_ID, '测试父分类', 'expense', 'cash', 'CNY', '', 99 FROM users WHERE username='linktest'; SELECT last_insert_rowid();")
sqlite3 "$DB" "INSERT INTO categories (user_id, ledger_id, name, parent_id, type, asset_type, currency, icon, sort_order) SELECT id, $TEST_LEDGER_ID, '测试子分类', $PARENT_ID, 'expense', 'cash', 'CNY', '', 1 FROM users WHERE username='linktest';"
CATS=$(curl -s -H "$AUTH" "$BASE/categories?page_size=100")
check "categories 返回数组" "array" "$(echo "$CATS" | jq -r '.data.list | type')"
check "categories 非空" "1" "$(echo "$CATS" | jq -r 'if (.data.list | length) > 0 then 1 else 0 end')"
check "categories total>0" "1" "$(echo "$CATS" | jq -r 'if (.data.total | floor) > 0 then 1 else 0 end')"
check "categories 含测试父分类" "1" "$(echo "$CATS" | jq -r '[.data.list[] | select(.name == "测试父分类")] | if length > 0 then 1 else 0 end')"
check "父分类 children 含测试子分类" "1" "$(echo "$CATS" | jq -r '[.data.list[] | select(.name == "测试父分类") | .children[]? | select(.name == "测试子分类")] | if length > 0 then 1 else 0 end')"
check "子分类 parent_id 指向父分类" "$PARENT_ID" "$(echo "$CATS" | jq -r '[.data.list[] | select(.name == "测试父分类") | .children[]? | select(.name == "测试子分类") | .parent_id | floor] | .[0]')"
CATS_P1=$(curl -s -H "$AUTH" "$BASE/categories?page=1&page_size=1")
check "categories page_size=1 返回 1 条" "1" "$(echo "$CATS_P1" | jq -r '.data.list | length')"
check "categories page=1" "1" "$(echo "$CATS_P1" | jq -r '.data.page | floor')"
check "categories page_size=1" "1" "$(echo "$CATS_P1" | jq -r '.data.page_size | floor')"

echo "== 20. 导出日常收支 CSV =="
EXP_CSV=$(curl -s -H "$AUTH" "$BASE/export/daily-expenses")
check "export daily-expenses 含 BOM" "1" "$(echo -n "$EXP_CSV" | head -c 3 | xxd -p | grep -c 'efbbbf' || echo 0)"
check "导出含日期列名" "1" "$(echo "$EXP_CSV" | grep -c 'date,asset_name,category_name')"
check "导出含数据行" "1" "$(echo "$EXP_CSV" | wc -l | awk '{print ($1 > 1) ? 1 : 0}')"
check "导出 Content-Type 正确" "1" "$(curl -s -o /dev/null -w '%{content_type}' -H "$AUTH" "$BASE/export/daily-expenses" | grep -c 'text/csv')"
FORBIDDEN_EXP_CODE=$(curl -s -H "$AUTH" "$BASE/export/daily-expenses?ledger_id=999999" | jq -r '.code // empty')
check "越权导出日常收支被拦截 code=1004" "1004" "$FORBIDDEN_EXP_CODE"

echo "== 21. 导入日常收支 CSV =="
BEFORE_EXP=$(sqlite3 "$DB" "SELECT COUNT(*) FROM daily_expenses")
# Use a temp file with real newlines (not \n escape)
cat > /tmp/mf_import_test.csv << 'CSVEOF'
date,asset_name,category_name,expense_type,amount,currency,note
2026-08-10,钱包,日常消费,expense,100,CNY,测试导入
2026-08-11,钱包,工资,income,200,CNY,测试收入
CSVEOF
IMPORT_SUB=$(curl -s -H "$AUTH" -H 'Content-Type: text/csv; charset=utf-8' --data-binary @/tmp/mf_import_test.csv "$BASE/import/daily-expenses")
rm -f /tmp/mf_import_test.csv
check "导入日常收支返回异步 task_id" "1" "$(echo "$IMPORT_SUB" | jq -r 'if (.data.task_id // 0) > 0 then 1 else 0 end')"
IMPORT_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$IMPORT_SUB")
IMPORTED=$(echo "$IMPORT_RES" | jq -r '.data.imported | floor')
ERRS=$(echo "$IMPORT_RES" | jq -r '.data.errors | floor')
check "导入成功 imported=2" "2" "$IMPORTED"
check "导入成功 errors=0" "0" "$ERRS"
AFTER_EXP=$(sqlite3 "$DB" "SELECT COUNT(*) FROM daily_expenses")
check "数据库新增 2 条记录" "$((BEFORE_EXP + 2))" "$AFTER_EXP"
IMP_LID=$(sqlite3 "$DB" "SELECT ledger_id FROM daily_expenses WHERE note='测试导入' LIMIT 1")
check "导入日常收支自动绑定账本" "1" "$([ -n "$IMP_LID" ] && [ "$IMP_LID" -gt 0 ] && echo 1 || echo 0)"
EXP_LIST_CUR=$(curl -s -H "$AUTH" "$BASE/daily-expenses?ledger_id=$IMP_LID")
check "当前账本能查出导入记录" "1" "$(echo "$EXP_LIST_CUR" | grep -c '测试导入')"

echo "== 22. 导入失败行不中断整体 =="
cat > /tmp/mf_import_fail.csv << 'CSVEOF'
date,asset_name,category_name,expense_type,amount,currency,note
2026-08-12,钱包,日常消费,expense,50,CNY,有效行
2026-08-13,不存在的资产,日常消费,expense,50,CNY,无效行
CSVEOF
IMPORT_SUB2=$(curl -s -H "$AUTH" -H 'Content-Type: text/csv; charset=utf-8' --data-binary @/tmp/mf_import_fail.csv "$BASE/import/daily-expenses")
rm -f /tmp/mf_import_fail.csv
IMPORT_RES2=$(db_poll_task "${BASE%/api}" "$AUTH" "$IMPORT_SUB2")
IMPORTED2=$(echo "$IMPORT_RES2" | jq -r '.data.imported | floor')
ERRS2=$(echo "$IMPORT_RES2" | jq -r '.data.errors | floor')
check "部分失败 imported=1" "1" "$IMPORTED2"
check "部分失败 errors=1" "1" "$ERRS2"
check "部分失败含错误详情" "1" "$(echo "$IMPORT_RES2" | jq -r 'if .data.errors_detail then 1 else 0 end')"

echo "== 22b. 仅表头 CSV 不产生导入行 =="
EMPTY_BEFORE=$(sqlite3 "$DB" "SELECT COUNT(*) FROM daily_expenses")
printf 'date,asset_name,category_name,expense_type,amount,currency,note\n' > /tmp/mf_import_empty.csv
EMPTY_SUB=$(curl -s -H "$AUTH" -H 'Content-Type: text/csv; charset=utf-8' --data-binary @/tmp/mf_import_empty.csv "$BASE/import/daily-expenses")
rm -f /tmp/mf_import_empty.csv
EMPTY_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$EMPTY_SUB")
check "仅表头导入 imported=0" "0" "$(echo "$EMPTY_RES" | jq -r '.data.imported | floor')"
check "仅表头导入 errors=0" "0" "$(echo "$EMPTY_RES" | jq -r '.data.errors | floor')"
check "仅表头导入不改变数据库" "$EMPTY_BEFORE" "$(sqlite3 "$DB" "SELECT COUNT(*) FROM daily_expenses")"

echo "== 22c. 仅 5 列日常收支 CSV 缺省 currency/note 不读取栈残留 =="
cat > /tmp/mf_import_5col.csv << 'CSVEOF'
date,asset_name,category_name,expense_type,amount
2026-08-14,钱包,日常消费,expense,33
CSVEOF
SUB_5C=$(curl -s -H "$AUTH" -H 'Content-Type: text/csv; charset=utf-8' --data-binary @/tmp/mf_import_5col.csv "$BASE/import/daily-expenses")
rm -f /tmp/mf_import_5col.csv
RES_5C=$(db_poll_task "${BASE%/api}" "$AUTH" "$SUB_5C")
check "5 列 CSV 导入 imported=1" "1" "$(echo "$RES_5C" | jq -r '.data.imported | floor')"
check "5 列 CSV 导入 errors=0" "0" "$(echo "$RES_5C" | jq -r '.data.errors | floor')"
CCY_5C=$(sqlite3 "$DB" "SELECT currency FROM daily_expenses WHERE expense_date='2026-08-14' ORDER BY id DESC LIMIT 1")
NOTE_5C=$(sqlite3 "$DB" "SELECT note FROM daily_expenses WHERE expense_date='2026-08-14' ORDER BY id DESC LIMIT 1")
EXP_5C_ID=$(sqlite3 "$DB" "SELECT id FROM daily_expenses WHERE expense_date='2026-08-14' ORDER BY id DESC LIMIT 1")
check "5 列 CSV 缺省 currency 回落 CNY" "CNY" "$CCY_5C"
check "5 列 CSV 缺省 note 为空串" "" "$NOTE_5C"
curl -s -X DELETE -H "$AUTH" "$BASE/daily-expenses/$EXP_5C_ID" >/dev/null

echo "== 23. 导出交易 CSV =="
TX_EXPORT=$(curl -s -H "$AUTH" "$BASE/export/transactions")
check "export transactions 含日期列名" "1" "$(echo "$TX_EXPORT" | grep -c 'date,asset_name,category_name')"
FORBIDDEN_TX_CODE=$(curl -s -H "$AUTH" "$BASE/export/transactions?ledger_id=999999" | jq -r '.code // empty')
check "越权导出交易被拦截 code=1004" "1004" "$FORBIDDEN_TX_CODE"

echo "== 24. 方向数据化：新类型 interest 驱动统计、余额、列表 =="
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$WALLET_ID,\"category_id\":$ASSET_CAT,\"transaction_type\":\"interest\",\"amount\":200,\"currency\":\"CNY\",\"transaction_date\":\"2026-09-01\"}" >/dev/null
# 钱包余额在测试 14 后为 -9600.0，interest(+200, balance_dir=in) → -9400.0
BAL_AFTER=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "interest 余额联动 +200" "-9350.0" "$BAL_AFTER"
DIR_VAL=$(sqlite3 "$DB" "SELECT direction FROM transactions WHERE transaction_type='interest' ORDER BY id DESC LIMIT 1")
check "interest direction 已持久化" "in" "$DIR_VAL"
MONTH9=$(curl -s -H "$AUTH" "$BASE/transactions/monthly?month=2026-09")
check "monthly 2026-09 inflows=200" "200" "$(echo "$MONTH9" | jq -r '.data.inflows | floor')"
check "monthly 2026-09 outflows=0" "0" "$(echo "$MONTH9" | jq -r '.data.outflows | floor')"
check "monthly 2026-09 count=1" "1" "$(echo "$MONTH9" | jq -r '.data.count | floor')"

echo "== 25. 未知交易类型 → 1002 且原子回滚 =="
TX_BEFORE=$(sqlite3 "$DB" "SELECT COUNT(*) FROM transactions")
CODE=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$WALLET_ID,\"category_id\":$ASSET_CAT,\"transaction_type\":\"mystery\",\"amount\":100,\"currency\":\"CNY\",\"transaction_date\":\"2026-09-02\"}" | jq -r '.code | floor')
TX_AFTER=$(sqlite3 "$DB" "SELECT COUNT(*) FROM transactions")
check "未知类型 code=1002" "1002" "$CODE"
check "未知类型不落库" "$TX_BEFORE" "$TX_AFTER"
check "未知类型余额不变" "$BAL_AFTER" "$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")"

echo "== 26. 导入 CSV 含新类型 interest =="
cat > /tmp/mf_import_tx.csv << 'CSVEOF'
date,asset_name,category_name,transaction_type,source_type,amount,price_per_unit,quantity,currency,linked_asset_name,note
2026-09-03,钱包,现金,interest,income,50,0,0,CNY,,imp-int
CSVEOF
IMP_SUB=$(curl -s -H "$AUTH" -H 'Content-Type: text/csv; charset=utf-8' --data-binary @/tmp/mf_import_tx.csv "$BASE/import/transactions")
rm -f /tmp/mf_import_tx.csv
check "导入交易返回异步 task_id" "1" "$(echo "$IMP_SUB" | jq -r 'if (.data.task_id // 0) > 0 then 1 else 0 end')"
IMP_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$IMP_SUB")
check "导入 interest imported=1" "1" "$(echo "$IMP_RES" | jq -r '.data.imported | floor')"
check "导入 interest errors=0" "0" "$(echo "$IMP_RES" | jq -r '.data.errors | floor')"
check "导入行 direction='in'" "in" "$(sqlite3 "$DB" "SELECT direction FROM transactions WHERE note='imp-int' LIMIT 1")"

echo "== 27. 存量数据 direction 持久化 =="
check "存量 deposit 行 direction='in'" "in" "$(sqlite3 "$DB" "SELECT direction FROM transactions WHERE transaction_type='deposit' ORDER BY id DESC LIMIT 1")"
check "存量 transfer_out 行 linked_direction='in'" "in" "$(sqlite3 "$DB" "SELECT linked_direction FROM transactions WHERE transaction_type='transfer_out' ORDER BY id DESC LIMIT 1")"

echo "== 28. 股票基金交易：买入建仓 =="
# 创建基金类资产
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/categories" -d '{"name":"基金","type":"asset","asset_type":"fund","currency":"CNY"}' >/dev/null
FUND_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE user_id=1 AND (name='基金' OR asset_type='fund' OR type='asset') ORDER BY (name='基金') DESC, (asset_type='fund') DESC LIMIT 1")
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"XX基金\",\"category_id\":$FUND_CAT,\"current_value\":0,\"currency\":\"CNY\"}" >/dev/null
FUND_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='XX基金' LIMIT 1")
# 买 1000 份 × 2 元
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-14\",\"allow_overdraft\":true}" >/dev/null
POS=$(sqlite3 "$DB" "SELECT printf('%.4f',quantity),printf('%.4f',cost_basis),printf('%.4f',net_value),printf('%.4f',current_value) FROM assets WHERE id=$FUND_ID")
check "T1 买入后 quantity=1000" "1000.0000" "$(echo "$POS" | cut -d'|' -f1)"
check "T1 买入后 cost_basis=2000" "2000.0000" "$(echo "$POS" | cut -d'|' -f2)"
check "T1 买入后 net_value=2" "2.0000" "$(echo "$POS" | cut -d'|' -f3)"
check "T1 买入后 current_value=2000" "2000.0000" "$(echo "$POS" | cut -d'|' -f4)"

echo "== 29. 净值更新 == "
curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets/$FUND_ID" -d '{"net_value":2.5}' >/dev/null
CUR_VAL=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$FUND_ID")
check "T2 净值更新 current_value=2500" "2500.0" "$CUR_VAL"

echo "== 30. 卖出+已实现盈亏 =="
# 卖出 400 份 × 3 元 = 1200
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"sell\",\"amount\":1200,\"quantity\":400,\"price_per_unit\":3,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-15\"}" >/dev/null
POS2=$(sqlite3 "$DB" "SELECT printf('%.4f',quantity),printf('%.4f',cost_basis) FROM assets WHERE id=$FUND_ID")
check "T3 卖出后 quantity=600" "600.0000" "$(echo "$POS2" | cut -d'|' -f1)"
check "T3 卖出后 cost_basis=1200" "1200.0000" "$(echo "$POS2" | cut -d'|' -f2)"
PERF=$(curl -s -H "$AUTH" "$BASE/reports/transaction/performance")
check "T3 已实现盈亏=400" "400" "$(echo "$PERF" | jq -r '.data.realized_pnl | floor')"

echo "== 31. 浮动盈亏 =="
FLOATING=$(echo "$PERF" | jq -r '.data.floating_pnl | floor')
check "T4 浮动盈亏=300" "300" "$FLOATING"

echo "== 32. 手续费 =="
TX_BUY1=$(sqlite3 "$DB" "SELECT id FROM transactions WHERE asset_id=$FUND_ID AND transaction_type='buy' AND transaction_date='2026-08-14' LIMIT 1")
# 买 100 份 × 2 元 + fee 5 元
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":200,\"quantity\":100,\"price_per_unit\":2,\"fee\":5,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-16\",\"allow_overdraft\":true}" >/dev/null
CB=$(sqlite3 "$DB" "SELECT printf('%.4f', cost_basis) FROM assets WHERE id=$FUND_ID")
check "T5 cost_basis 含 fee" "1405.0000" "$(echo "$CB")"
FEE_ROWS=$(sqlite3 "$DB" "SELECT COUNT(*) FROM transactions WHERE transaction_type='fee' AND note LIKE '%fee%'")
check "T5 fee 行落库" "1" "$FEE_ROWS"

# T6: 交易更新：投资类 buy→deposit — 旧持仓必须回滚且余额联动（回归修复）
TX_BUY_FUND=$(sqlite3 "$DB" "SELECT id FROM transactions WHERE asset_id=$FUND_ID AND transaction_type='buy' AND transaction_date='2026-08-14' LIMIT 1")
WALLET_BAL_BEFORE=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions/$TX_BUY_FUND" \
  -d "{\"transaction_type\":\"deposit\",\"amount\":2000,\"source_type\":\"income\",\"transaction_date\":\"2026-08-14\",\"currency\":\"CNY\",\"category_id\":$ASSET_CAT}"
POS_ROLLBACK=$(sqlite3 "$DB" "SELECT printf('%.4f',quantity),printf('%.4f',cost_basis),printf('%.4f',net_value) FROM assets WHERE id=$FUND_ID")
check "T6 回滚后 quantity=0" "0.0000" "$(echo "$POS_ROLLBACK" | cut -d'|' -f1)"
check "T6 回滚后 cost_basis=0" "0.0000" "$(echo "$POS_ROLLBACK" | cut -d'|' -f2)"
check "T6 回滚后 net_value=0" "0.0000" "$(echo "$POS_ROLLBACK" | cut -d'|' -f3)"
WALLET_BAL_AFTER=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$WALLET_ID")
check "T6 钱包余额还原(原${WALLET_BAL_BEFORE}+2000)" "$(echo "$WALLET_BAL_BEFORE" | awk '{printf "%.1f",$1+2000}')" "$WALLET_BAL_AFTER"

# T7: fee 行 note 空 fallback — 原 note 为空时 fee 行 note='fee'
FUND_CAT2=$(sqlite3 "$DB" "SELECT id FROM categories WHERE user_id=1 AND (name='基金' OR asset_type='fund' OR type='asset') ORDER BY (name='基金') DESC, (asset_type='fund') DESC LIMIT 1")
WALLET_ID2=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='钱包' LIMIT 1")
# 买入有 fee 但无 note 的交易
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" \
  -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID2,\"category_id\":$FUND_CAT2,\"transaction_type\":\"buy\",\"amount\":100,\"quantity\":50,\"price_per_unit\":2,\"fee\":3,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-20\",\"allow_overdraft\":true}" > /dev/null
FEE_NOTE=$(sqlite3 "$DB" "SELECT note FROM transactions WHERE transaction_type='fee' AND asset_id=$FUND_ID AND transaction_date='2026-08-20' LIMIT 1")
check "T7 fee 行 note 非空（原 note 为空）" "fee" "$FEE_NOTE"

echo ""
source "$SCRIPT_DIR/lib/link_report_ai_cases.sh"

source "$SCRIPT_DIR/lib/link_ai_workflow_cases.sh"
