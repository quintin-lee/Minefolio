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
}
trap cleanup EXIT INT TERM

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
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$LINK_FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$LINK_FUND_CAT,\"transaction_type\":\"buy\",\"amount\":500,\"quantity\":1,\"price_per_unit\":500,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-09\"}" >/dev/null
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
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-14\"}" >/dev/null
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
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":200,\"quantity\":100,\"price_per_unit\":2,\"fee\":5,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-16\"}" >/dev/null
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
  -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID2,\"category_id\":$FUND_CAT2,\"transaction_type\":\"buy\",\"amount\":100,\"quantity\":50,\"price_per_unit\":2,\"fee\":3,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-20\"}" > /dev/null
FEE_NOTE=$(sqlite3 "$DB" "SELECT note FROM transactions WHERE transaction_type='fee' AND asset_id=$FUND_ID AND transaction_date='2026-08-20' LIMIT 1")
check "T7 fee 行 note 非空（原 note 为空）" "fee" "$FEE_NOTE"

echo ""
echo "== 33. 持仓报表 =="

# H1: 空态 — 新空用户持仓为空，summary 全 0
# JWT 使用测试注入的随机密钥伪造
EMPTY_UID=$(sqlite3 "$DB" "INSERT INTO users (username, password) VALUES ('holdings_empty','x'); SELECT last_insert_rowid();")
EMPTY_TOKEN=$(node -e "
const crypto = require('crypto');
const secret = process.env.TEST_JWT_SECRET || 'minefolio-dev-secret-change-in-production';
const h = Buffer.from(JSON.stringify({alg:'HS256',typ:'JWT'})).toString('base64url');
const p = Buffer.from(JSON.stringify({sub:$EMPTY_UID,iat:Math.floor(Date.now()/1000),exp:Math.floor(Date.now()/1000)+604800,v:0})).toString('base64url');
const s = crypto.createHmac('sha256', secret).update(h+'.'+p).digest('base64url');
process.stdout.write(h+'.'+p+'.'+s);
")
H1=$(curl -s -H "Authorization: Bearer $EMPTY_TOKEN" "$BASE/reports/holdings")
H1_EMPTY=$(echo "$H1" | jq -r '.data.holdings | length')
H1_MARKET=$(echo "$H1" | jq -r '.data.summary.total_market_value | floor')
H1_PCT=$(echo "$H1" | jq -r '.data.summary.floating_pct | floor')
check "H1 空用户 holdings 为空数组" "0" "$H1_EMPTY"
check "H1 空用户 summary 总市值 0" "0" "$H1_MARKET"
check "H1 空用户 floating_pct 0（无 NaN）" "0" "$H1_PCT"

# 新建基金分类与资产供 H2-H4 使用（不复用 T 段的 XX基金，保证数值独立）
# 载荷与 ID 读取严格对齐 T 段现有测试：category POST 带 currency，asset POST 带 current_value:0 无 type 字段，ID 一律用 sqlite3 读取
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/categories" \
  -d '{"name":"基金二号类","type":"asset","asset_type":"fund","currency":"CNY"}' > /dev/null
H2_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE name='基金二号类' AND type='asset' LIMIT 1")
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/assets" \
  -d "{\"name\":\"基金二号\",\"category_id\":$H2_CAT,\"current_value\":0,\"currency\":\"CNY\"}" > /dev/null
H2_ASSET=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='基金二号' LIMIT 1")

# H2: 建仓浮动盈亏 — 买 1000×2，PUT net_value=2.5 → floating=500, pct=25
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/transactions" \
  -d "{\"asset_id\":$H2_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"currency\":\"CNY\",\"transaction_date\":\"2026-01-01\"}" > /dev/null
curl -s -H "$AUTH" -H "Content-Type: application/json" -X PUT "$BASE/assets/$H2_ASSET" \
  -d '{"net_value":2.5}' > /dev/null
H2=$(curl -s -H "$AUTH" "$BASE/reports/holdings")
H2_ROW=$(echo "$H2" | jq -c '.data.holdings[] | select(.name=="基金二号")')
check "H2 建仓 floating_pnl=500" "500" "$(echo "$H2_ROW" | jq -r '.floating_pnl | floor')"
check "H2 建仓 floating_pct=25" "25" "$(echo "$H2_ROW" | jq -r '.floating_pct | floor')"
check "H2 建仓 current_value=2500" "2500" "$(echo "$H2_ROW" | jq -r '.current_value | floor')"
check "H2 建仓 realized_pnl=0" "0" "$(echo "$H2_ROW" | jq -r '.realized_pnl | floor')"

# H2b: fee 计入成本口径 — 买 1000×2 fee=1（成本池 2001），卖 100×2.5 → realized = 250 - 2001*0.1 = 49.9 → 49
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/assets" \
  -d "{\"name\":\"基金三号\",\"category_id\":$H2_CAT,\"current_value\":0,\"currency\":\"CNY\"}" > /dev/null
H2B_ASSET=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='基金三号' LIMIT 1")
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/transactions" \
  -d "{\"asset_id\":$H2B_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"fee\":1,\"currency\":\"CNY\",\"transaction_date\":\"2026-01-02\"}" > /dev/null
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/transactions" \
  -d "{\"asset_id\":$H2B_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"sell\",\"amount\":250,\"quantity\":100,\"price_per_unit\":2.5,\"currency\":\"CNY\",\"transaction_date\":\"2026-01-03\"}" > /dev/null
H2B=$(curl -s -H "$AUTH" "$BASE/reports/holdings")
H2B_ROW=$(echo "$H2B" | jq -c '.data.holdings[] | select(.name=="基金三号")')
check "H2b 带 fee 买入后 realized=49（成本含 fee）" "49" "$(echo "$H2B_ROW" | jq -r '.realized_pnl | floor')"

# H3: 卖出已实现盈亏 — 买 1000×2，卖 400×3 → realized=400, quantity=600
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/assets" \
  -d "{\"name\":\"基金四号\",\"category_id\":$H2_CAT,\"current_value\":0,\"currency\":\"CNY\"}" > /dev/null
H3_ASSET=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='基金四号' LIMIT 1")
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/transactions" \
  -d "{\"asset_id\":$H3_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"currency\":\"CNY\",\"transaction_date\":\"2026-02-01\"}" > /dev/null
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/transactions" \
  -d "{\"asset_id\":$H3_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"sell\",\"amount\":1200,\"quantity\":400,\"price_per_unit\":3,\"currency\":\"CNY\",\"transaction_date\":\"2026-02-02\"}" > /dev/null
H3=$(curl -s -H "$AUTH" "$BASE/reports/holdings")
H3_ROW=$(echo "$H3" | jq -c '.data.holdings[] | select(.name=="基金四号")')
check "H3 卖出 realized=400" "400" "$(echo "$H3_ROW" | jq -r '.realized_pnl | floor')"
check "H3 卖出后 quantity=600" "600" "$(echo "$H3_ROW" | jq -r '.quantity | floor')"

# H4: 多资产聚合 — 各行字段求和 == summary 各总数；持仓行数
H4=$(curl -s -H "$AUTH" "$BASE/reports/holdings")
H4_COUNT=$(echo "$H4" | jq -r '.data.holdings | length')
H4_SUM_MARKET=$(echo "$H4" | jq -r '[.data.holdings[].current_value] | add | floor')
H4_SUM_COST=$(echo "$H4" | jq -r '[.data.holdings[].cost_basis] | add | floor')
H4_SUM_FLOAT=$(echo "$H4" | jq -r '[.data.holdings[].floating_pnl] | add | floor')
H4_SUM_REAL=$(echo "$H4" | jq -r '[.data.holdings[].realized_pnl] | add | floor')
H4_MARKET=$(echo "$H4" | jq -r '.data.summary.total_market_value | floor')
H4_COST=$(echo "$H4" | jq -r '.data.summary.total_cost_basis | floor')
H4_FLOAT=$(echo "$H4" | jq -r '.data.summary.total_floating_pnl | floor')
H4_REAL=$(echo "$H4" | jq -r '.data.summary.total_realized_pnl | floor')
check "H4 持仓行数=5（基金二号/三号/四号/XX基金/买入测试基金）" "5" "$H4_COUNT"
check "H4 summary.total_market_value == Σcurrent_value" "$H4_SUM_MARKET" "$H4_MARKET"
check "H4 summary.total_cost_basis == Σcost_basis" "$H4_SUM_COST" "$H4_COST"
check "H4 summary.total_floating_pnl == Σfloating_pnl" "$H4_SUM_FLOAT" "$H4_FLOAT"
check "H4 summary.total_realized_pnl == Σrealized_pnl" "$H4_SUM_REAL" "$H4_REAL"

# H5: 零持仓 — 全卖光 XX基金（T 段资产）：quantity=0 行仍返回，floating_pnl=0, floating_pct=0
# XX基金 状态: T7 调整后结存份额全部卖出清仓
REM_QTY=$(sqlite3 "$DB" "SELECT quantity FROM assets WHERE id=$FUND_ID")
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/transactions" \
  -d "{\"asset_id\":$FUND_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"sell\",\"amount\":125,\"quantity\":$REM_QTY,\"price_per_unit\":2.5,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-21\"}" > /dev/null
H5=$(curl -s -H "$AUTH" "$BASE/reports/holdings")
H5_ROW=$(echo "$H5" | jq -c --argjson aid "$FUND_ID" '.data.holdings[] | select(.asset_id==$aid)')
check "H5 零持仓行仍返回 quantity=0" "0" "$(echo "$H5_ROW" | jq -r '.quantity | floor')"
check "H5 零持仓 floating_pnl=0" "0" "$(echo "$H5_ROW" | jq -r '.floating_pnl | floor')"
check "H5 零持仓 floating_pct=0（无 NaN）" "0" "$(echo "$H5_ROW" | jq -r '.floating_pct | floor')"

# H6: 分红 — 对基金四号做 income 100 → realized 由 400 变为 500
# income 类型 qty_independent，载荷含 linked/category/currency 以对齐其他交易载荷
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/transactions" \
  -d "{\"asset_id\":$H3_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"income\",\"amount\":100,\"currency\":\"CNY\",\"transaction_date\":\"2026-02-03\"}" > /dev/null
H6=$(curl -s -H "$AUTH" "$BASE/reports/holdings")
H6_ROW=$(echo "$H6" | jq -c --argjson aid "$H3_ASSET" '.data.holdings[] | select(.asset_id==$aid)')
check "H6 分红后 realized=500（400+100）" "500" "$(echo "$H6_ROW" | jq -r '.realized_pnl | floor')"

# I1: 投资类资产创建 — 只传份额/净值，不传成本/市值 → 自动推导 cost_basis=份额×净值、current_value=份额×净值
I1_CAT=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/categories" \
  -d '{"name":"直接建仓类","type":"asset","asset_type":"fund","currency":"CNY"}' > /dev/null; sqlite3 "$DB" "SELECT id FROM categories WHERE name='直接建仓类' ORDER BY id DESC LIMIT 1")
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/assets" \
  -d "{\"name\":\"直接建仓基金\",\"category_id\":$I1_CAT,\"quantity\":500,\"net_value\":2.5,\"currency\":\"CNY\"}" > /dev/null
I1_ASSET=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='直接建仓基金' ORDER BY id DESC LIMIT 1")
I1_POS=$(sqlite3 "$DB" "SELECT printf('%.2f',quantity)||'|'||printf('%.2f',cost_basis)||'|'||printf('%.2f',net_value)||'|'||printf('%.2f',current_value) FROM assets WHERE id=$I1_ASSET")
check "I1 自动推导 cost_basis=500×2.5=1250" "500.00|1250.00|2.50|1250.00" "$I1_POS"

# I1b: 投资类资产 PUT 改净值 → current_value 跟随重算（quantity/cost_basis 保留）
curl -s -H "$AUTH" -H "Content-Type: application/json" -X PUT "$BASE/assets/$I1_ASSET" \
  -d '{"net_value":3.0}' > /dev/null
I1_POS2=$(sqlite3 "$DB" "SELECT printf('%.2f',quantity)||'|'||printf('%.2f',cost_basis)||'|'||printf('%.2f',net_value)||'|'||printf('%.2f',current_value) FROM assets WHERE id=$I1_ASSET")
check "I1b PUT 净值后 current_value=500×3.0=1500" "500.00|1250.00|3.00|1500.00" "$I1_POS2"

# I2: 投资类资产 PUT 改份额+成本 → 一并持久化（不再丢弃）
curl -s -H "$AUTH" -H "Content-Type: application/json" -X PUT "$BASE/assets/$I1_ASSET" \
  -d '{"quantity":600,"cost_basis":1500}' > /dev/null
I1_POS3=$(sqlite3 "$DB" "SELECT printf('%.2f',quantity)||'|'||printf('%.2f',cost_basis)||'|'||printf('%.2f',net_value)||'|'||printf('%.2f',current_value) FROM assets WHERE id=$I1_ASSET")
check "I2 PUT 份额+成本 → quantity=600 cost=1500 current=600×3.0=1800" "600.00|1500.00|3.00|1800.00" "$I1_POS3"

# I3: 非投资类资产创建不受影响 — current_value 透传
I3_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE name='流动资产' ORDER BY id DESC LIMIT 1")
curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/assets" \
  -d "{\"name\":\"普通钱包测试\",\"category_id\":$I3_CAT,\"current_value\":8888,\"currency\":\"CNY\"}" > /dev/null
I3_POS=$(sqlite3 "$DB" "SELECT printf('%.2f',current_value) FROM assets WHERE name='普通钱包测试' ORDER BY id DESC LIMIT 1")
check "I3 非投资资产 current_value 透传=8888" "8888.00" "$I3_POS"

echo ""
echo "== 34. AI Trace 读取链路（回归：详情返回对象、单引号模型往返）=="
# 直接播种一条 trace（模型名含单引号，验证读取路径对特殊字符的完整性）
sqlite3 "$DB" "INSERT INTO ai_traces (user_id, provider, model, input_messages, output_content, system_prompt, prompt_tokens, completion_tokens, total_tokens, latency_ms, first_token_ms, tokens_per_sec, cost_usd, temperature, max_tokens, top_p, status, error_message, metadata) VALUES ((SELECT id FROM users WHERE username='linktest'), 'openai', 'gpt-4''turbo', '[]', 'hi', '', 10, 5, 15, 1200, 300, 12.5, 0.001, 0.7, 256, 0.9, 'ok', '', '{}')"
TRACE_STATS=$(curl -s -H "$AUTH" "$BASE/ai/traces/stats")
check "trace stats total_traces=1" "1" "$(echo "$TRACE_STATS" | jq -r '.data.total_traces | floor')"
check "trace stats total_tokens=15" "15" "$(echo "$TRACE_STATS" | jq -r '.data.total_tokens | floor')"
TRACE_LIST=$(curl -s -H "$AUTH" "$BASE/ai/traces?page=1&page_size=10")
check "trace list 返回 1 条" "1" "$(echo "$TRACE_LIST" | jq -r '.data.list | length')"
check "trace list 模型名含单引号" "gpt-4'turbo" "$(echo "$TRACE_LIST" | jq -r '.data.list[0].model')"
TRACE_DETAIL=$(curl -s -H "$AUTH" "$BASE/ai/traces/1")
check "trace detail 返回对象（非数组）" "object" "$(echo "$TRACE_DETAIL" | jq -r '.data | type')"
check "trace detail 模型名含单引号" "gpt-4'turbo" "$(echo "$TRACE_DETAIL" | jq -r '.data.model')"
check "trace detail 含 token 字段" "15" "$(echo "$TRACE_DETAIL" | jq -r '.data.total_tokens | floor')"

echo ""
echo "== 35. AI 设置保存与 API Key 保持（回归：保存配置不丢失已有 API Key）=="
AI_KEY_ENC=$(rsa_encrypt "sk-test-secret-key-12345")
# 1. 首次保存带加密的 API Key
PUT_RES=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/settings/ai" \
  -d "{\"providers\":[{\"id\":\"agnes\",\"name\":\"Agnes AI\",\"base_url\":\"https://apihub.agnes-ai.com/v1\",\"api_key_enc\":\"$AI_KEY_ENC\",\"models\":[\"agnes-2.5-flash\"]}],\"default_provider\":\"agnes\",\"default_model\":\"agnes-2.5-flash\",\"context_size\":20,\"system_prompt\":\"测试\"}")
check "AI 设置首次保存成功" "0" "$(echo "$PUT_RES" | jq -r '.code | floor')"

AI_SETTINGS_1=$(curl -s -H "$AUTH" "$BASE/settings/ai")
check "AI 设置查询 has_api_key=true" "true" "$(echo "$AI_SETTINGS_1" | jq -r '.data.providers[0].has_api_key')"

# 2. 第二次保存（模拟前端留空 API Key，仅修改其他配置）
PUT_RES2=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/settings/ai" \
  -d "{\"providers\":[{\"id\":\"agnes\",\"name\":\"Agnes AI\",\"base_url\":\"https://apihub.agnes-ai.com/v1\",\"models\":[\"agnes-2.5-flash\"]}],\"default_provider\":\"agnes\",\"default_model\":\"agnes-2.5-flash\",\"context_size\":30,\"system_prompt\":\"测试更新\"}")
check "AI 设置二次保存成功" "0" "$(echo "$PUT_RES2" | jq -r '.code | floor')"

AI_SETTINGS_2=$(curl -s -H "$AUTH" "$BASE/settings/ai")
check "AI 设置二次保存后仍保持 has_api_key=true" "true" "$(echo "$AI_SETTINGS_2" | jq -r '.data.providers[0].has_api_key')"
check "AI 设置二次保存后 context_size 更新为 30" "30" "$(echo "$AI_SETTINGS_2" | jq -r '.data.context_size | floor')"

# 3. 验证数据库中真实保存了解密后的密钥
DB_AI_KEY=$(sqlite3 "$DB" "SELECT json_extract(config_json, '$.providers[0].api_key') FROM ai_settings WHERE id=1")
check "数据库中持久化了正确的 API Key" "sk-test-secret-key-12345" "$DB_AI_KEY"

# 4. 实例管理员门禁（回归：非管理员不得改写/探测全局 AI 配置）
AI_AUTH="Authorization: Bearer $LOGIN_TOKEN"
NON_ADMIN_PUT=$(curl -s -X PUT -H "$AI_AUTH" -H "Content-Type: application/json" "$BASE/settings/ai" \
  -d '{"context_size":10}' | jq -r '.code | floor')
check "非管理员保存 AI 设置被拒 code=1004" "1004" "$NON_ADMIN_PUT"
NON_ADMIN_TEST=$(curl -s -X POST -H "$AI_AUTH" -H "Content-Type: application/json" "$BASE/settings/ai/test" \
  -d '{"id":"probe","base_url":"https://example.com/v1","api_key":"k"}' | jq -r '.code | floor')
check "非管理员 AI 连通测试被拒 code=1004" "1004" "$NON_ADMIN_TEST"
NON_ADMIN_FETCH=$(curl -s -X POST -H "$AI_AUTH" -H "Content-Type: application/json" "$BASE/settings/ai/fetch-models" \
  -d '{"id":"probe","base_url":"https://example.com/v1","api_key":"k"}' | jq -r '.code | floor')
check "非管理员拉取模型列表被拒 code=1004" "1004" "$NON_ADMIN_FETCH"
NON_ADMIN_GET=$(curl -s -H "$AI_AUTH" "$BASE/settings/ai" | jq -r '.code | floor')
check "非管理员可读 AI 元数据（聊天/OCR 依赖）code=0" "0" "$NON_ADMIN_GET"
AI_SETTINGS_3=$(curl -s -H "$AUTH" "$BASE/settings/ai")
check "非管理员被拒后配置未被篡改" "30" "$(echo "$AI_SETTINGS_3" | jq -r '.data.context_size | floor')"

# =========================================================================
# Case 36: AI 财务工作流 (Workflows List & Execution Engine)
# =========================================================================
echo ""
echo "--- Case 36: AI 财务工作流测试 ---"

# 0. 鉴权边界测试：未携带 Token 访问工作流接口应被拦截 (401)
NOAUTH_LIST_STATUS=$(curl -s -o /dev/null -w "%{http_code}" "$BASE/ai/workflows")
check "未授权访问 GET /api/ai/workflows 返回 401" "401" "$NOAUTH_LIST_STATUS"

NOAUTH_RUN_STATUS=$(curl -s -o /dev/null -w "%{http_code}" -X POST -H "Content-Type: application/json" \
  -d '{"workflow_id":"wf_monthly_review"}' \
  "$BASE/ai/workflows/run")
check "未授权访问 POST /api/ai/workflows/run 返回 401" "401" "$NOAUTH_RUN_STATUS"

# 1. 查询工作流模板列表
WF_LIST_RES=$(curl -s -H "$AUTH" "$BASE/ai/workflows")
WF_CODE=$(echo "$WF_LIST_RES" | jq -r '.code | floor')
check "GET /api/ai/workflows 返回 code=0" "0" "$WF_CODE"

WF_COUNT=$(echo "$WF_LIST_RES" | jq '.data | length')
test "$WF_COUNT" -ge 3 && WF_GE3="true" || WF_GE3="false"
check "返回预置工作流数量 >= 3" "true" "$WF_GE3"

WF_FIRST_ID=$(echo "$WF_LIST_RES" | jq -r '.data[0].id')
check "第一个工作流为 wf_monthly_review" "wf_monthly_review" "$WF_FIRST_ID"

# 2. 会话归属鉴权边界测试 (IDOR 防护)
SESS_U1_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"title":"用户1专属复盘会话"}' \
  "$BASE/ai/sessions")
SESS_U1_ID=$(echo "$SESS_U1_RES" | jq -r '.data.id')
test -n "$SESS_U1_ID" && test "$SESS_U1_ID" != "null" && SESS_U1_OK="yes" || SESS_U1_OK="no"
check "用户 1 成功创建 AI 会话" "yes" "$SESS_U1_OK"

# 用户 2 (使用 LOGIN_TOKEN) 尝试越权指定用户 1 的 session_id 执行工作流
CROSS_RUN_RES=$(curl -s -H "Authorization: Bearer $LOGIN_TOKEN" -H "Content-Type: application/json" \
  -d "{\"workflow_id\":\"wf_monthly_review\",\"session_id\":$SESS_U1_ID}" \
  "$BASE/ai/workflows/run")
CROSS_CODE=$(echo "$CROSS_RUN_RES" | jq -r 'if .code != null then (.code | floor) else empty end')
check "用户 2 越权指定用户 1 session_id 执行工作流被拦截 code=1003" "1003" "$CROSS_CODE"

# 3. 用户 1 在自身 session_id 下正常执行月末财务复盘工作流 (SSE Stream)
WF_RUN_RES=$(curl -s -N -H "$AUTH" -H "Content-Type: application/json" \
  -d "{\"workflow_id\":\"wf_monthly_review\",\"session_id\":$SESS_U1_ID}" \
  "$BASE/ai/workflows/run")

WF_HAS_START=$(echo "$WF_RUN_RES" | grep -c "event: workflow_start" || true)
check "工作流 SSE 包含 workflow_start 事件" "1" "$WF_HAS_START"

WF_HAS_STEP=$(echo "$WF_RUN_RES" | grep -c "event: step_start" || true)
[ "$WF_HAS_STEP" -ge 4 ] && HAS_4_STEPS="yes" || HAS_4_STEPS="no"
check "工作流 SSE 包含全部步骤 step_start" "yes" "$HAS_4_STEPS"

WF_HAS_DONE=$(echo "$WF_RUN_RES" | grep -c "event: workflow_complete" || true)
check "工作流 SSE 包含 workflow_complete 事件" "1" "$WF_HAS_DONE"

# =========================================================================
# Case 37: 工作流真实数据驱动验证 (wf_health_score / wf_emergency_fund / wf_bill_calendar)
# =========================================================================
echo ""
echo "--- Case 37: AI 工作流真实数据提取与计算验证 ---"

# 1. 运行财务健康分工作流
WF_HS_RUN=$(curl -s -N -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"workflow_id":"wf_health_score"}' \
  "$BASE/ai/workflows/run")

WF_HS_HAS_DATA=$(echo "$WF_HS_RUN" | grep -c "健康分" || true)
test "$WF_HS_HAS_DATA" -ge 1 && HS_PASS="1" || HS_PASS="0"
check "财务健康分工作流提取真实数据并产出健康分" "1" "$HS_PASS"

# 2. 运行应急备用金工作流
WF_EF_RUN=$(curl -s -N -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"workflow_id":"wf_emergency_fund"}' \
  "$BASE/ai/workflows/run")

WF_EF_HAS_DATA=$(echo "$WF_EF_RUN" | grep -c "流动现金" || true)
test "$WF_EF_HAS_DATA" -ge 1 && EF_PASS="1" || EF_PASS="0"
check "应急备用金工作流提取真实流动现金与月均支出" "1" "$EF_PASS"

# 3. 运行账单日历工作流
WF_BC_RUN=$(curl -s -N -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"workflow_id":"wf_bill_calendar"}' \
  "$BASE/ai/workflows/run")

WF_BC_HAS_DATA=$(echo "$WF_BC_RUN" | grep -c "账单" || true)
test "$WF_BC_HAS_DATA" -ge 1 && BC_PASS="1" || BC_PASS="0"
check "账单日历工作流提取真实排期与负债账单" "1" "$BC_PASS"

# =========================================================================
# Case 38: Ledger Engine 事件溯源状态重建接口验证 (Single & Portfolio Rebuild)
# =========================================================================
echo ""
echo "--- Case 38: Ledger Engine 状态重算与重建 API 验证 ---"

# 1. 创建独立测试投资资产与买入交易
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"溯源重建测试基金\",\"category_id\":$FUND_CAT,\"current_value\":0,\"currency\":\"CNY\",\"quantity\":0,\"cost_basis\":0,\"net_value\":0}" >/dev/null
TEST_AST_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='溯源重建测试基金' LIMIT 1")

# 买入 1000 份 @ 2.00 (支出 2000，手续费 10)
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$TEST_AST_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"price_per_unit\":2.00,\"quantity\":1000,\"fee\":10,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-20\"}" >/dev/null
# 买入 500 份 @ 3.00 (支出 1500，手续费 5)
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$TEST_AST_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":1500,\"price_per_unit\":3.00,\"quantity\":500,\"fee\":5,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-21\"}" >/dev/null
# 卖出 300 份 @ 4.00 (收入 1200，手续费 8)
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$TEST_AST_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"sell\",\"amount\":1200,\"price_per_unit\":4.00,\"quantity\":300,\"fee\":8,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-22\"}" >/dev/null

# 记录当前标准状态 (Quantity: 1200, Cost Basis: 2812.00)
ORIG_QTY=$(sqlite3 "$DB" "SELECT printf('%.4f', quantity) FROM assets WHERE id=$TEST_AST_ID")
ORIG_COST=$(sqlite3 "$DB" "SELECT printf('%.2f', cost_basis) FROM assets WHERE id=$TEST_AST_ID")
ORIG_VAL=$(sqlite3 "$DB" "SELECT printf('%.2f', current_value) FROM assets WHERE id=$TEST_AST_ID")

# 2. 人为篡改/清空该资产物化状态
sqlite3 "$DB" "UPDATE assets SET quantity=0, cost_basis=0, net_value=0, current_value=0 WHERE id=$TEST_AST_ID"

# 3. 调用单资产重建 API: POST /api/assets/:id/rebuild (Async)
REBUILD_SUB=$(curl -s -X POST -H "$AUTH" "$BASE/assets/$TEST_AST_ID/rebuild")
REBUILD_CODE=$(echo "$REBUILD_SUB" | jq -r '.code | floor')
check "POST /assets/:id/rebuild 单资产重建 code=0" "0" "$REBUILD_CODE"
check "POST /assets/:id/rebuild 返回异步 task_id" "1" "$(echo "$REBUILD_SUB" | jq -r 'if (.data.task_id // 0) > 0 then 1 else 0 end')"
REBUILD_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$REBUILD_SUB")

# 4. 验证数据库中该资产状态是否被 Ledger Engine 从交易事实精确还原
REST_QTY=$(sqlite3 "$DB" "SELECT printf('%.4f', quantity) FROM assets WHERE id=$TEST_AST_ID")
REST_COST=$(sqlite3 "$DB" "SELECT printf('%.2f', cost_basis) FROM assets WHERE id=$TEST_AST_ID")
REST_VAL=$(sqlite3 "$DB" "SELECT printf('%.2f', current_value) FROM assets WHERE id=$TEST_AST_ID")
check "单资产重建后 quantity 精确还原" "$ORIG_QTY" "$REST_QTY"
check "单资产重建后 cost_basis 精确还原" "$ORIG_COST" "$REST_COST"
check "单资产重建后 current_value 精确还原" "$ORIG_VAL" "$REST_VAL"

# 5. 全量组合重建 API: POST /api/assets/rebuild (Async)
ALL_REBUILD_SUB=$(curl -s -X POST -H "$AUTH" "$BASE/assets/rebuild")
ALL_REBUILD_CODE=$(echo "$ALL_REBUILD_SUB" | jq -r '.code | floor')
check "POST /assets/rebuild 全量投资组合重建 code=0" "0" "$ALL_REBUILD_CODE"
check "POST /assets/rebuild 返回异步 task_id" "1" "$(echo "$ALL_REBUILD_SUB" | jq -r 'if (.data.task_id // 0) > 0 then 1 else 0 end')"
ALL_REBUILD_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$ALL_REBUILD_SUB")
AST_COUNT=$(sqlite3 "$DB" "SELECT COUNT(*) FROM assets WHERE user_id=(SELECT id FROM users WHERE username='linktest')")
test "$AST_COUNT" -gt 0 && AST_PASS="1" || AST_PASS="0"
check "全量重建后数据库资产数量 > 0" "1" "$AST_PASS"

echo ""
echo "--- Case 39: 资产与净资产历史趋势重溯 (Balance Log Rollback) 验证 ---"
# 1. 验证 GET /api/reports/asset/trend 返回成功，包含 labels, assets, liabilities, net_worth
TREND_RES=$(curl -s -H "$AUTH" "$BASE/reports/asset/trend?period=30d")
TREND_CODE=$(echo "$TREND_RES" | jq -r '.code | floor')
check "GET /reports/asset/trend code=0" "0" "$TREND_CODE"
TREND_LABELS_LEN=$(echo "$TREND_RES" | jq -r '.data.labels | length')
check "GET /reports/asset/trend 返回 5 个采样时间点" "5" "$TREND_LABELS_LEN"

# 2. 验证 GET /api/summary 返回的 30 天 trend 数组长度为 30
DASH_RES=$(curl -s -H "$AUTH" "$BASE/summary")
DASH_CODE=$(echo "$DASH_RES" | jq -r '.code | floor')
check "GET /summary code=0" "0" "$DASH_CODE"
DASH_TREND_LEN=$(echo "$DASH_RES" | jq -r '.data.trend | length')
check "GET /summary 包含 30 天连续趋势" "30" "$DASH_TREND_LEN"

echo ""
echo "--- Case 40: 账户维度 (accounts) 验证 ---"
# 1. 懒种子钩子：默认账本已创建「默认账户」
DEFAULT_ACCT=$(sqlite3 "$DB" "SELECT id FROM accounts WHERE user_id=(SELECT id FROM users WHERE username='linktest') AND name='默认账户' AND institution='cash_wallet' LIMIT 1")
test -n "$DEFAULT_ACCT" && DEF_ACCT_PASS="1" || DEF_ACCT_PASS="0"
check "懒种子：默认账本已创建默认账户" "1" "$DEF_ACCT_PASS"

# 2. 存量回填：钱包/信用卡资产的 account_id 已挂到默认账户
WALLET_ACCT=$(sqlite3 "$DB" "SELECT account_id FROM assets WHERE id=$WALLET_ID")
check "存量资产回填 account_id 指向默认账户" "$DEFAULT_ACCT" "$WALLET_ACCT"

# 3. 账户列表 API：GET /api/accounts 返回默认账户，含 asset_count
ACCT_LIST=$(curl -s -H "$AUTH" "$BASE/accounts")
ACCT_LIST_CODE=$(echo "$ACCT_LIST" | jq -r '.code | floor')
check "GET /accounts code=0" "0" "$ACCT_LIST_CODE"
ACCT_COUNT=$(echo "$ACCT_LIST" | jq -r --argjson d "$DEFAULT_ACCT" '[.data.list[] | select((.id|tostring) == ($d|tostring))] | length')
check "默认账户出现在列表中" "1" "$ACCT_COUNT"
check "accounts 返回 total>=1" "1" "$(echo "$ACCT_LIST" | jq -r 'if (.data.total | floor) >= 1 then 1 else 0 end')"

# 4. 创建账户
NEW_ACCT_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/accounts" -d '{"name":"招行储蓄卡","institution":"bank_card","account_no":"6225****1234","currency":"CNY"}')
NEW_ACCT_CODE=$(echo "$NEW_ACCT_RES" | jq -r '.code | floor')
check "创建银行卡账户 code=0" "0" "$NEW_ACCT_CODE"
NEW_ACCT_ID=$(echo "$NEW_ACCT_RES" | jq -r '.data.id | floor')
DB_ACCT_NAME=$(sqlite3 "$DB" "SELECT name FROM accounts WHERE id=$NEW_ACCT_ID AND user_id=(SELECT id FROM users WHERE username='linktest')")
check "新账户落库" "招行储蓄卡" "$DB_ACCT_NAME"

# 5. 创建重名账户 → 1004 冲突
DUP_ACCT_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/accounts" -d '{"name":"招行储蓄卡","institution":"bank_card"}')
DUP_ACCT_CODE=$(echo "$DUP_ACCT_RES" | jq -r '.code | floor')
DUP_ACCT_MSG=$(echo "$DUP_ACCT_RES" | jq -r '.message // ""')
check "重名账户 code=1004" "1004" "$DUP_ACCT_CODE"
check "重名账户提示含同名账户" "1" "$(echo "$DUP_ACCT_MSG" | grep -c '同名账户' || echo 0)"

# 5b. 更新重名为已存在账户名 → 1004 冲突（非 1003）
DUP_UPD_RES=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/accounts/$NEW_ACCT_ID" -d '{"name":"默认账户"}')
DUP_UPD_CODE=$(echo "$DUP_UPD_RES" | jq -r '.code | floor')
DUP_UPD_MSG=$(echo "$DUP_UPD_RES" | jq -r '.message // ""')
check "更新重名账户 code=1004" "1004" "$DUP_UPD_CODE"
check "更新重名账户提示含同名账户" "1" "$(echo "$DUP_UPD_MSG" | grep -c '同名账户' || echo 0)"

# 6. 更新账户（归档）
ARCH_CODE=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/accounts/$NEW_ACCT_ID" -d '{"archived":true,"institution":"platform"}' | jq -r '.code | floor')
check "归档账户 code=0" "0" "$ARCH_CODE"
ARCH_FLAG=$(sqlite3 "$DB" "SELECT CASE WHEN archived THEN 1 ELSE 0 END FROM accounts WHERE id=$NEW_ACCT_ID")
check "账户 archived 标志已置位" "1" "$ARCH_FLAG"

# 6b. 列表过滤：默认列表不含已归档账户；include_archived=1 含
ARCH_EXCLUDED=$(curl -s -H "$AUTH" "$BASE/accounts" | jq -r --arg id "$NEW_ACCT_ID" '[.data.list[] | select((.id|tostring) == $id)] | length')
check "默认列表过滤已归档账户" "0" "$ARCH_EXCLUDED"
ARCH_INCLUDED_RES=$(curl -s -H "$AUTH" "$BASE/accounts?include_archived=1")
ARCH_INCLUDED=$(echo "$ARCH_INCLUDED_RES" | jq -r --arg id "$NEW_ACCT_ID" '[.data.list[] | select((.id|tostring) == $id)] | length')
check "include_archived=1 返回已归档账户" "1" "$ARCH_INCLUDED"
ACCT_P1=$(curl -s -H "$AUTH" "$BASE/accounts?include_archived=1&page=1&page_size=1")
check "accounts page_size=1 返回 1 条" "1" "$(echo "$ACCT_P1" | jq -r '.data.list | length')"

# 7. 资产挂新账户：创建资产时携带 account_id
HANG_ASSET_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"支付宝余额\",\"category_id\":$ASSET_CAT,\"current_value\":200,\"currency\":\"CNY\",\"account_id\":$NEW_ACCT_ID}")
check "创建资产携带 account_id code=0" "0" "$(echo "$HANG_ASSET_RES" | jq -r '.code | floor')"
HANG_ASSET_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='支付宝余额' AND user_id=1 LIMIT 1")
HANG_ASSET_ACCT=$(sqlite3 "$DB" "SELECT account_id FROM assets WHERE id=$HANG_ASSET_ID")
check "资产已挂到指定账户" "$NEW_ACCT_ID" "$HANG_ASSET_ACCT"

# 8. 资产按账户过滤：GET /api/assets?account_id=<new> 仅含新资产
FILT_TOTAL=$(curl -s -H "$AUTH" "$BASE/assets?account_id=$NEW_ACCT_ID" | jq -r '.data.total | floor')
check "assets?account_id 过滤命中 1 条" "1" "$FILT_TOTAL"

# 9. 资产 detail 含 account_name
DETAIL_RES=$(curl -s -H "$AUTH" "$BASE/assets/$HANG_ASSET_ID")
DETAIL_ACCT_NAME=$(echo "$DETAIL_RES" | jq -r '.data.account_name // empty')
check "资产详情含 account_name" "招行储蓄卡" "$DETAIL_ACCT_NAME"

# 10. 删除账户：有资产 → 拒绝
DEL_ACCT_CODE=$(curl -s -X DELETE -H "$AUTH" "$BASE/accounts/$NEW_ACCT_ID" | jq -r '.code | floor')
check "含资产的账户删除被拒绝 code=1004" "1004" "$DEL_ACCT_CODE"
# 恢复归档便于后续用例
curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/accounts/$NEW_ACCT_ID" -d '{"archived":false}' >/dev/null

# 11. 资产重挂账户：PUT /assets/:id 携带 account_id
REHANG_CODE=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets/$HANG_ASSET_ID" -d "{\"account_id\":$DEFAULT_ACCT}" | jq -r '.code | floor')
check "资产重挂账户 code=0" "0" "$REHANG_CODE"
REHANG_ACCT=$(sqlite3 "$DB" "SELECT account_id FROM assets WHERE id=$HANG_ASSET_ID")
check "重挂后 account_id 已更新" "$DEFAULT_ACCT" "$REHANG_ACCT"
# 删除测试资产
curl -s -X DELETE -H "$AUTH" "$BASE/assets/$HANG_ASSET_ID" >/dev/null

# =========================================================================
# Case 41: AI 批量拟录入与原子执行 (AI Propose & Confirm Batch Actions)
# =========================================================================
echo ""
echo "--- Case 41: AI 批量拟录入与原子执行测试 ---"

# 0. 鉴权边界：未带 Token 访问 POST /api/ai/actions/confirm-batch 返回 401
NOAUTH_BATCH_STATUS=$(curl -s -o /dev/null -w "%{http_code}" -X POST "$BASE/ai/actions/confirm-batch")
check "未授权访问 POST /api/ai/actions/confirm-batch 返回 401" "401" "$NOAUTH_BATCH_STATUS"

# 1. 参数校验：缺少 draft_token 或 actions 数组返回 code=1002
BAD_BODY_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/ai/actions/confirm-batch" -d '{"actions":[]}')
check "缺少 draft_token 返回 code=1002" "1002" "$(echo "$BAD_BODY_RES" | jq -r '.code | floor')"

BAD_BODY_RES2=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/ai/actions/confirm-batch" -d '{"draft_token":"mf_batch_v1.dummy"}')
check "缺少 actions 数组返回 code=1002" "1002" "$(echo "$BAD_BODY_RES2" | jq -r '.code | floor')"

# 2. 为批量执行准备两个测试资产
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"批量测试账户A\",\"category_id\":$ASSET_CAT,\"current_value\":1000,\"currency\":\"CNY\"}" >/dev/null
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"批量测试账户B\",\"category_id\":$ASSET_CAT,\"current_value\":500,\"currency\":\"CNY\"}" >/dev/null
BATCH_A1_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='批量测试账户A' AND user_id=1 LIMIT 1")
BATCH_A2_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='批量测试账户B' AND user_id=1 LIMIT 1")

# 构建包含 1 笔支出 (80 CNY 从 A1) 和 1 笔转账 (200 CNY 从 A1 到 A2) 的动作数组
BATCH_ACTIONS="[{\"action_type\":\"daily_expense\",\"amount\":80.0,\"category_id\":$EXPENSE_CAT,\"asset_id\":$BATCH_A1_ID,\"note\":\"批量外卖\"},{\"action_type\":\"transfer\",\"amount\":200.0,\"from_asset_id\":$BATCH_A1_ID,\"to_asset_id\":$BATCH_A2_ID,\"note\":\"批量备用金\"}]"

# 3. 使用 test_ai_batch_confirmation --sign 签名生成真实合法 draft_token
BATCH_DRAFT_TOKEN=$(MINEFOLIO_JWT_SECRET="$TEST_JWT_SECRET" "$BUILD_DIR/test_ai_batch_confirmation" --sign 1 "$BATCH_ACTIONS")
test -n "$BATCH_DRAFT_TOKEN" && echo "$BATCH_DRAFT_TOKEN" | grep -q "^mf_batch_v1" && BATCH_TOKEN_OK="yes" || BATCH_TOKEN_OK="no"
check "成功生成 mf_batch_v1 批量草案令牌" "yes" "$BATCH_TOKEN_OK"

# 4. 执行批量原子确认 POST /api/ai/actions/confirm-batch
CONFIRM_BATCH_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/ai/actions/confirm-batch" \
  -d "{\"draft_token\":\"$BATCH_DRAFT_TOKEN\",\"actions\":$BATCH_ACTIONS}")
check "批量确认执行成功 code=0" "0" "$(echo "$CONFIRM_BATCH_RES" | jq -r '.code | floor')"
check "批量执行数量 executed_count=2" "2" "$(echo "$CONFIRM_BATCH_RES" | jq -r '.data.executed_count | floor')"

# 5. 校验数据库及账户余额联动
# A1 初始 1000 - 支出 80 - 转出 200 = 720
# A2 初始 500 + 转入 200 = 700
BAL_A1=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$BATCH_A1_ID")
BAL_A2=$(sqlite3 "$DB" "SELECT printf('%.1f', current_value) FROM assets WHERE id=$BATCH_A2_ID")
check "批量入账后 A1 余额更新为 720.0" "720.0" "$BAL_A1"
check "批量入账后 A2 余额更新为 700.0" "700.0" "$BAL_A2"

# 6. 防重放校验：再次使用相同 draft_token 请求必被拒绝 (code=1004)
REPLAY_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/ai/actions/confirm-batch" \
  -d "{\"draft_token\":\"$BATCH_DRAFT_TOKEN\",\"actions\":$BATCH_ACTIONS}")
check "二次重复执行相同令牌被拦截 code=1004" "1004" "$(echo "$REPLAY_RES" | jq -r '.code | floor')"

# 7. 防篡改校验：修改任意动作参数必须导致令牌失效并被拦截 (code=1002)
TAMPER_ACTIONS="[{\"action_type\":\"daily_expense\",\"amount\":999.0,\"category_id\":$EXPENSE_CAT,\"asset_id\":$BATCH_A1_ID,\"note\":\"篡改金额\"},{\"action_type\":\"transfer\",\"amount\":200.0,\"from_asset_id\":$BATCH_A1_ID,\"to_asset_id\":$BATCH_A2_ID,\"note\":\"批量备用金\"}]"
BATCH_DRAFT_TOKEN2=$(MINEFOLIO_JWT_SECRET="$TEST_JWT_SECRET" "$BUILD_DIR/test_ai_batch_confirmation" --sign 1 "$TAMPER_ACTIONS")
TAMPER_PAYLOAD="[{\"action_type\":\"daily_expense\",\"amount\":10.0,\"category_id\":$EXPENSE_CAT,\"asset_id\":$BATCH_A1_ID,\"note\":\"篡改金额\"},{\"action_type\":\"transfer\",\"amount\":200.0,\"from_asset_id\":$BATCH_A1_ID,\"to_asset_id\":$BATCH_A2_ID,\"note\":\"批量备用金\"}]"
TAMPER_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/ai/actions/confirm-batch" \
  -d "{\"draft_token\":\"$BATCH_DRAFT_TOKEN2\",\"actions\":$TAMPER_PAYLOAD}")
check "篡改参数执行被拦截 code=1002" "1002" "$(echo "$TAMPER_RES" | jq -r '.code | floor')"

# 清理测试资产
curl -s -X DELETE -H "$AUTH" "$BASE/assets/$BATCH_A1_ID" >/dev/null
curl -s -X DELETE -H "$AUTH" "$BASE/assets/$BATCH_A2_ID" >/dev/null

# =========================================================================
# Case 42: Wave 2 深度安全防御纵深校验 (2FA 临时令牌隔离、2FA 解绑凭证校验、OAuth 客户端防伪造)
# =========================================================================
echo ""
echo "--- Case 42: Wave 2 深度安全防御纵深验证 ---"

# 1. 2FA 启用状态下登录返回 temp_token，且 temp_token 无法越权访问受保护路由
sqlite3 "$DB" "UPDATE users SET totp_secret='JBSWY3DPEHPK3PXP', totp_enabled=TRUE WHERE id=1"
LOGIN_2FA_PASS=$(rsa_encrypt "newpass123")
LOGIN_2FA_RES=$(curl -s -X POST -H "Content-Type: application/json" "$BASE/auth/login" -d "{\"username\":\"linktest\",\"password_enc\":\"$LOGIN_2FA_PASS\"}")
check "2FA 开启时登录要求二次验证 require_2fa=true" "true" "$(echo "$LOGIN_2FA_RES" | jq -r '.data.require_2fa')"
TEMP_TOKEN=$(echo "$LOGIN_2FA_RES" | jq -r '.data.temp_token')
test -n "$TEMP_TOKEN" && [ "$TEMP_TOKEN" != "null" ] && HAS_TEMP_TOKEN="yes" || HAS_TEMP_TOKEN="no"
check "2FA 开启时签发 temp_token" "yes" "$HAS_TEMP_TOKEN"

# 尝试使用 2fa_pending 的 temp_token 访问受保护路由 /api/accounts
TEMP_AUTH_STATUS=$(curl -s -o /dev/null -w "%{http_code}" -H "Authorization: Bearer $TEMP_TOKEN" "$BASE/accounts")
check "使用 temp_token 访问保护路由 /api/accounts 被 401 拦截" "401" "$TEMP_AUTH_STATUS"

# 2. 2FA 解绑二次安全凭证校验
# 2.1 无密码或验证码直接解绑被拦截 (code=1002)
DISABLE_NO_CRED_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/auth/2fa/disable" -d '{}')
check "无凭证解绑 2FA 返回 code=1002" "1002" "$(echo "$DISABLE_NO_CRED_RES" | jq -r '.code | floor')"

# 2.2 错误密码解绑被拦截 (code=1002)
DISABLE_BAD_PW_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/auth/2fa/disable" -d '{"password":"wrong_password"}')
check "错误密码解绑 2FA 返回 code=1002" "1002" "$(echo "$DISABLE_BAD_PW_RES" | jq -r '.code | floor')"

# 2.3 正确密码解绑成功 (code=0)
DISABLE_OK_RES=$(curl -s -H "$AUTH" -H "Content-Type: application/json" -X POST "$BASE/auth/2fa/disable" -d '{"password":"newpass123"}')
check "正确密码解绑 2FA 成功 code=0" "0" "$(echo "$DISABLE_OK_RES" | jq -r '.code | floor')"
TOTP_AFTER_DISABLE=$(sqlite3 "$DB" "SELECT CASE WHEN totp_enabled THEN 1 ELSE 0 END FROM users WHERE id=1")
check "数据库中 2FA 状态已关闭 totp_enabled=0" "0" "$TOTP_AFTER_DISABLE"

# 2FA 解绑会递增 token_version 吊销旧 Token，重新登录获取最新有效 Token
LOGIN_AFTER_2FA_PASS=$(rsa_encrypt "newpass123")
LOGIN_AFTER_2FA_RES=$(req POST /auth/login "{\"username\":\"linktest\",\"password_enc\":\"$LOGIN_AFTER_2FA_PASS\"}")
TOKEN=$(echo "$LOGIN_AFTER_2FA_RES" | jq -r '.data.token')
AUTH="Authorization: Bearer $TOKEN"

# 3. OAuth 客户端防伪造与服务端权威 Code 置换校验
# 3.1 尝试伪造 oauth_id 且不传有效 code 返回 code=1002
OAUTH_SPOOF_RES=$(curl -s -H "Content-Type: application/json" -X POST "$BASE/auth/oauth/callback" -d '{"provider":"github","oauth_id":"spoofed_id"}')
check "伪造 oauth_id 且缺少 code 返回 code=1002" "1002" "$(echo "$OAUTH_SPOOF_RES" | jq -r '.code | floor')"

# 3.2 传入空 code 返回 code=1002
OAUTH_EMPTY_CODE_RES=$(curl -s -H "Content-Type: application/json" -X POST "$BASE/auth/oauth/callback" -d '{"provider":"github","code":""}')
check "传入空 code 返回 code=1002" "1002" "$(echo "$OAUTH_EMPTY_CODE_RES" | jq -r '.code | floor')"

# 3.3 未配置服务端 Secret 或无效 Code 拒绝置换返回 code=1002
OAUTH_BAD_CODE_RES=$(curl -s -H "Content-Type: application/json" -X POST "$BASE/auth/oauth/callback" -d '{"provider":"github","code":"invalid_code"}')
check "无效 Code 拒绝置换返回 code=1002" "1002" "$(echo "$OAUTH_BAD_CODE_RES" | jq -r '.code | floor')"

# =========================================================================
# Case 42b: 用户删除级联回归 (User Delete Cascade Regression)
# 修复点: mf_auth_repo_delete_user_cascade 误删全局 ai_settings(id=1) 表, 导致删除任何用户失败
# =========================================================================
echo ""
echo "--- Case 42b: 用户删除级联回归测试 ---"

# 1. 注册待删用户
curl -s -X POST -H "Content-Type: application/json" "$BASE/auth/register" \
  -d "$(printf '{"username":"cascade_del","password_enc":"%s"}' "$(rsa_encrypt deluser123)")" >/dev/null
CASCADE_UID=$(sqlite3 "$DB" "SELECT id FROM users WHERE username='cascade_del'")
check "级联删除测试用户已建" "yes" "$([ -n "$CASCADE_UID" ] && echo yes || echo no)"

# 2. 保存全局 AI 配置单行 (id=1, 无 user_id 维度), 作为删除前的存在锚点
curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/settings/ai" \
  -d '{"context_size":20,"system_prompt":"cascade_regression_anchor"}' >/dev/null
SETTINGS_BEFORE=$(sqlite3 "$DB" "SELECT COUNT(*) FROM ai_settings WHERE id=1")
check "全局 ai_settings 单行存在 (id=1)" "1" "$SETTINGS_BEFORE"

# 3. 级联删除待删用户 (回归: 旧二进制误删 ai_settings 致级联回滚, 删除失败)
DEL_RES=$(curl -s -X DELETE -H "$AUTH" "$BASE/admin/users/$CASCADE_UID")
check "级联删除普通用户成功 code=0" "0" "$(echo "$DEL_RES" | jq -r '.code | floor')"
DEL_ROW=$(sqlite3 "$DB" "SELECT COUNT(*) FROM users WHERE id=$CASCADE_UID")
check "用户行已删除" "0" "$DEL_ROW"
SETTINGS_AFTER=$(sqlite3 "$DB" "SELECT COUNT(*) FROM ai_settings WHERE id=1")
check "全局 ai_settings 单行保留 (不被级联误删)" "1" "$SETTINGS_AFTER"

# 4. 管理员删除保护: 删除自身被拦截
SELF_DEL_RES=$(curl -s -X DELETE -H "$AUTH" "$BASE/admin/users/1")
check "管理员删除自身被拦截 code=1004" "1004" "$(echo "$SELF_DEL_RES" | jq -r '.code | floor')"

# =========================================================================
# Case 43: Agent Skills 技能管理端到端测试
# =========================================================================
echo ""
echo "--- Case 43: Agent Skills 技能管理与生命周期测试 ---"

# 1. 鉴权边界：未授权访问 GET /api/ai/skills 返回 401
SKILL_NOAUTH_STATUS=$(curl -s -o /dev/null -w "%{http_code}" "$BASE/ai/skills")
check "未授权访问 GET /api/ai/skills 返回 401" "401" "$SKILL_NOAUTH_STATUS"

# 2. 默认预置技能数量验证：/api/system/setup 初始化后用户应已自动拥有 4 个默认金融技能
SKILLS_LIST_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills")
check "获取技能列表 code=0" "0" "$(echo "$SKILLS_LIST_RES" | jq -r '.code | floor')"
SKILLS_COUNT=$(echo "$SKILLS_LIST_RES" | jq -r '.data.list | length')
check "预置金融技能数量应为 4" "4" "$SKILLS_COUNT"
check "预置金融技能 total 应为 4" "4" "$(echo "$SKILLS_LIST_RES" | jq -r '.data.total | floor')"
SKILLS_P1=$(curl -s -H "$AUTH" "$BASE/ai/skills?page=1&page_size=1")
check "ai/skills page_size=1 返回 1 条" "1" "$(echo "$SKILLS_P1" | jq -r '.data.list | length')"
check "ai/skills page_size=1 total=4" "4" "$(echo "$SKILLS_P1" | jq -r '.data.total | floor')"

# 2.1 非法非数字 ID 严格解析拦截 (parse_query_int_strict -> code=1002)
BAD_ID_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills/12abc")
check "非法技能路径 ID 12abc 被严格拦截返回 code=1002" "1002" "$(echo "$BAD_ID_RES" | jq -r '.code | floor')"

# 3. 验证默认技能名称存在
HAS_AUDITOR=$(echo "$SKILLS_LIST_RES" | jq -r '.data.list[] | select(.name=="financial-health-auditor") | .name')
check "预置技能包含 financial-health-auditor" "financial-health-auditor" "$HAS_AUDITOR"

# 4. 分类过滤查询：category=tax, category=finance, category=expense
TAX_SKILLS_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills?category=tax")
TAX_COUNT=$(echo "$TAX_SKILLS_RES" | jq -r '.data.list | length')
check "税务分类过滤技能数量为 1" "1" "$TAX_COUNT"

FIN_SKILLS_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills?category=finance")
FIN_COUNT=$(echo "$FIN_SKILLS_RES" | jq -r '.data.list | length')
check "财务分类过滤技能数量为 1" "1" "$FIN_COUNT"

EXP_SKILLS_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills?category=expense")
EXP_COUNT=$(echo "$EXP_SKILLS_RES" | jq -r '.data.list | length')
check "支出分类过滤技能数量为 1" "1" "$EXP_COUNT"

# 5. 创建自定义技能：合法创建
CREATE_SKILL_PAYLOAD='{"name":"crypto-arbitrage-scanner","description":"扫描多交易所数字资产套利机会","category":"investment","tags":"crypto,arbitrage","instructions_l2":"# 套利规则\n监控跨交易所价差超过1.5%时的无风险套利路径。","enabled":1}'
CREATE_SKILL_RES=$(curl -s -X POST -H "$AUTH" -H "Content-Type: application/json" "$BASE/ai/skills" -d "$CREATE_SKILL_PAYLOAD")
check "创建自定义技能 code=0" "0" "$(echo "$CREATE_SKILL_RES" | jq -r '.code | floor')"
CUSTOM_SKILL_ID=$(echo "$CREATE_SKILL_RES" | jq -r '.data.id | floor')
test -n "$CUSTOM_SKILL_ID" && [ "$CUSTOM_SKILL_ID" -gt 0 ] && HAS_SKILL_ID="yes" || HAS_SKILL_ID="no"
check "创建成功返回合法技能 id" "yes" "$HAS_SKILL_ID"

# 6. 非法参数校验：非 kebab-case 命名被拦截 (code=1002)
INVALID_NAME_PAYLOAD='{"name":"Invalid_Name!","description":"非法名称","category":"investment"}'
INVALID_NAME_RES=$(curl -s -X POST -H "$AUTH" -H "Content-Type: application/json" "$BASE/ai/skills" -d "$INVALID_NAME_PAYLOAD")
check "非法命名格式返回 code=1002" "1002" "$(echo "$INVALID_NAME_RES" | jq -r '.code | floor')"

# 7. 重名校验：已存在的技能名称被拦截 (code=1004)
DUP_NAME_RES=$(curl -s -X POST -H "$AUTH" -H "Content-Type: application/json" "$BASE/ai/skills" -d "$CREATE_SKILL_PAYLOAD")
check "重复技能名称返回 code=1004" "1004" "$(echo "$DUP_NAME_RES" | jq -r '.code | floor')"

# 8. 查询技能详情：GET /api/ai/skills/:id
GET_SKILL_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills/$CUSTOM_SKILL_ID")
check "获取单个技能详情 code=0" "0" "$(echo "$GET_SKILL_RES" | jq -r '.code | floor')"
GET_SKILL_NAME=$(echo "$GET_SKILL_RES" | jq -r '.data.name')
check "查询返回的技能名称匹配" "crypto-arbitrage-scanner" "$GET_SKILL_NAME"

# 9. 启闭状态切换：POST /api/ai/skills/:id/toggle
TOGGLE_RES=$(curl -s -X POST -H "$AUTH" -H "Content-Type: application/json" "$BASE/ai/skills/$CUSTOM_SKILL_ID/toggle" -d '{"enabled":0}')
check "禁用技能 code=0" "0" "$(echo "$TOGGLE_RES" | jq -r '.code | floor')"
TOGGLED_SKILL_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills/$CUSTOM_SKILL_ID")
TOGGLED_ENABLED=$(echo "$TOGGLED_SKILL_RES" | jq -r '.data.enabled')
check "禁用后 enabled 字段为 0" "0" "$TOGGLED_ENABLED"

# 10. enabled_only 过滤
ENABLED_ONLY_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills?enabled_only=1")
ENABLED_MATCH=$(echo "$ENABLED_ONLY_RES" | jq -r ".data.list[] | select(.id==$CUSTOM_SKILL_ID) | .name")
check "enabled_only=1 列表中不包含已禁用的技能" "" "$ENABLED_MATCH"

# 重新启用
curl -s -X POST -H "$AUTH" -H "Content-Type: application/json" "$BASE/ai/skills/$CUSTOM_SKILL_ID/toggle" -d '{"enabled":1}' >/dev/null

# 11. 导出技能为 Markdown (SKILL.md)
EXPORT_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills/$CUSTOM_SKILL_ID/export")
check "导出技能 Markdown code=0" "0" "$(echo "$EXPORT_RES" | jq -r '.code | floor')"
EXPORT_CONTENT=$(echo "$EXPORT_RES" | jq -r '.data.content')
test -n "$EXPORT_CONTENT" && echo "$EXPORT_CONTENT" | grep -q "name: crypto-arbitrage-scanner" && HAS_EXP_NAME="yes" || HAS_EXP_NAME="no"
check "导出的 Markdown 包含 YAML Frontmatter name" "yes" "$HAS_EXP_NAME"

# 12. 从 Markdown 导入技能
IMPORT_MD_BODY=$(cat << 'EOF'
---
name: custom-portfolio-stress-tester
description: 压力测试投资组合在极端市场行情下的最大回撤
category: risk
tags: stress-test,risk
license: Apache-2.0
---
## 压力测试规则
模拟标普500单日下挫10%、中概指数重挫15%情景，测算各持仓平仓风险。
EOF
)
IMPORT_PAYLOAD=$(jq -n --arg content "$IMPORT_MD_BODY" '{"content": $content}')
IMPORT_RES=$(curl -s -X POST -H "$AUTH" -H "Content-Type: application/json" "$BASE/ai/skills/import" -d "$IMPORT_PAYLOAD")
check "从 Markdown 导入技能 code=0" "0" "$(echo "$IMPORT_RES" | jq -r '.code | floor')"
IMPORTED_ID=$(echo "$IMPORT_RES" | jq -r '.data.id | floor')
test -n "$IMPORTED_ID" && [ "$IMPORTED_ID" -gt 0 ] && HAS_IMP_ID="yes" || HAS_IMP_ID="no"
check "导入成功返回合法技能 id" "yes" "$HAS_IMP_ID"

# 13. 测试执行技能运行测试 (L2 保持同步, 也兼容 async task_id)
TEST_EXEC_RES=$(curl -s -X POST -H "$AUTH" -H "Content-Type: application/json" "$BASE/ai/skills/$CUSTOM_SKILL_ID/test" -d '{"arguments":"{\"test_param\":123}"}')
TEST_EXEC_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$TEST_EXEC_RES")
check "测试执行技能 code=0" "0" "$(echo "$TEST_EXEC_RES" | jq -r '.code | floor')"
TEST_STATUS=$(echo "$TEST_EXEC_RES" | jq -r '.data.status')
check "指令型技能执行状态为 success" "success" "$TEST_STATUS"

# 13b. 显式 ?async=1 上传文本触发异步 file_parse 任务验证
printf 'hello async file parser\n' > /tmp/mf_async_file.txt
FILE_ASYNC_SUB=$(curl -s -X POST -H "$AUTH" -F "file=@/tmp/mf_async_file.txt" "$BASE/files/upload?async=1")
rm -f /tmp/mf_async_file.txt
check "异步文件解析返回 task_id" "1" "$(echo "$FILE_ASYNC_SUB" | jq -r 'if (.data.task_id // 0) > 0 then 1 else 0 end')"
FILE_ASYNC_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$FILE_ASYNC_SUB")
check "异步文件解析完成 status=parsed" "parsed" "$(echo "$FILE_ASYNC_RES" | jq -r '.data.status')"

# 14. 清理创建的技能
curl -s -X DELETE -H "$AUTH" "$BASE/ai/skills/$CUSTOM_SKILL_ID" >/dev/null
curl -s -X DELETE -H "$AUTH" "$BASE/ai/skills/$IMPORTED_ID" >/dev/null
DEL_VERIFY_RES=$(curl -s -H "$AUTH" "$BASE/ai/skills/$CUSTOM_SKILL_ID")
check "删除后查询返回 code=1002" "1002" "$(echo "$DEL_VERIFY_RES" | jq -r '.code | floor')"

# 15. 删除不存在的技能返回 code=1002
DEL_NONEXIST_RES=$(curl -s -X DELETE -H "$AUTH" "$BASE/ai/skills/999999")
check "删除不存在的技能返回 code=1002" "1002" "$(echo "$DEL_NONEXIST_RES" | jq -r '.code | floor')"

echo ""
echo "== 36. 持仓总览（position-overview）与资产详情扩展字段 =="
# 36.1 position-overview 返回 code=0 且含关键键
PO_RES=$(curl -s -H "$AUTH" "$BASE/reports/position-overview")
check "position-overview code=0" "0" "$(echo "$PO_RES" | jq -r '.code | floor')"
PO_KEYS=$(echo "$PO_RES" | jq -r '[.data | has("total_assets"),has("net_worth"),has("hhi"),has("daily_pnl"),has("daily_pnl_pct"),has("by_category")] | map(if . then 1 else 0 end) | add')
check "position-overview data 含 6 个关键键" "6" "$PO_KEYS"
# 36.2 持仓接口与每日盈亏历史接口校验
HOLDINGS_DAILY_RES=$(curl -s -H "$AUTH" "$BASE/reports/holdings")
check "holdings summary 含 total_daily_pnl 键" "true" "$(echo "$HOLDINGS_DAILY_RES" | jq '.data.summary | has("total_daily_pnl")')"
check "holdings summary 含 latest_nav_date 键" "true" "$(echo "$HOLDINGS_DAILY_RES" | jq '.data.summary | has("latest_nav_date")')"
DAILY_PNL_HIST=$(curl -s -H "$AUTH" "$BASE/reports/holdings/daily-pnl?days=30")
check "holdings daily-pnl code=0" "0" "$(echo "$DAILY_PNL_HIST" | jq -r '.code | floor')"
check "holdings daily-pnl 含 days 数组" "true" "$(echo "$DAILY_PNL_HIST" | jq '.data.days | type == "array"')"
# 36.3 资产详情含 portfolio_weight 与 transactions
ASSET_DETAIL=$(curl -s -H "$AUTH" "$BASE/assets/$WALLET_ID")
check "asset detail data 含 portfolio_weight 键" "true" "$(echo "$ASSET_DETAIL" | jq '.data | has("portfolio_weight")')"
check "asset detail data 含 transactions 键" "true" "$(echo "$ASSET_DETAIL" | jq '.data | has("transactions")')"

echo ""
echo "== 41. 数据与灾备中心管理 (Database Hot Backup & Disaster Recovery) =="

# 41.1 查询灾备状态
BACKUP_STATUS_RES=$(curl -s -H "$AUTH" "$BASE/system/backup/status")
check "获取灾备状态 code=0" "0" "$(echo "$BACKUP_STATUS_RES" | jq -r '.code | floor')"
check "灾备状态包含 db_driver" "true" "$(echo "$BACKUP_STATUS_RES" | jq '.data | has("db_driver")')"
check "灾备状态包含 disk_free_bytes" "true" "$(echo "$BACKUP_STATUS_RES" | jq '.data | has("disk_free_bytes")')"

# 41.2 一键在线热备份
if [ "$DB_DRIVER" = "postgres" ]; then
  BACKUP_CREATE_RES=$(curl -s -X POST -H "$AUTH" "$BASE/system/backup/create")
  check "PostgreSQL 模式创建热备份返回 code=1005" "1005" "$(echo "$BACKUP_CREATE_RES" | jq -r '.code | floor')"

  # 41.3 路径穿越攻击拦截 (RF-01)
  TRAVERSAL_RES=$(curl -s -w "%{http_code}" -H "$AUTH" "$BASE/system/backup/download/..%2F..%2Fetc%2Fpasswd" -o /dev/null)
  check "路径穿越下载请求被拒绝 (非 200)" "true" "$( [ "$TRAVERSAL_RES" -ne 200 ] && echo "true" || echo "false" )"
else
  BACKUP_CREATE_SUB=$(curl -s -X POST -H "$AUTH" "$BASE/system/backup/create")
  check "创建热备份 code=0" "0" "$(echo "$BACKUP_CREATE_SUB" | jq -r '.code | floor')"
  check "创建热备份返回异步 task_id" "1" "$(echo "$BACKUP_CREATE_SUB" | jq -r 'if (.data.task_id // 0) > 0 then 1 else 0 end')"
  BACKUP_CREATE_RES=$(db_poll_task "${BASE%/api}" "$AUTH" "$BACKUP_CREATE_SUB")
  BACKUP_FILENAME=$(echo "$BACKUP_CREATE_RES" | jq -r '.data.filename')
  test -n "$BACKUP_FILENAME" && echo "$BACKUP_FILENAME" | grep -q "minefolio_backup_.*\.db$" && VALID_FN="yes" || VALID_FN="no"
  check "创建备份返回合规文件名" "yes" "$VALID_FN"

  # 41.3 安全流式下载备份
  DOWNLOAD_HTTP_CODE=$(curl -s -o /tmp/downloaded_backup.db -w "%{http_code}" -H "$AUTH" "$BASE/system/backup/download/$BACKUP_FILENAME")
  check "下载备份 HTTP 状态码 200" "200" "$DOWNLOAD_HTTP_CODE"
  test -s /tmp/downloaded_backup.db && HAS_DATA="yes" || HAS_DATA="no"
  check "下载的备份文件非空" "yes" "$HAS_DATA"
  rm -f /tmp/downloaded_backup.db

  # 41.4 路径穿越攻击拦截 (RF-01)
  TRAVERSAL_RES=$(curl -s -w "%{http_code}" -H "$AUTH" "$BASE/system/backup/download/..%2F..%2Fetc%2Fpasswd" -o /dev/null)
  check "路径穿越下载请求被拒绝 (非 200)" "true" "$( [ "$TRAVERSAL_RES" -ne 200 ] && echo "true" || echo "false" )"

  # 41.5 删除备份
  BACKUP_DEL_RES=$(curl -s -X DELETE -H "$AUTH" "$BASE/system/backup/$BACKUP_FILENAME")
  check "删除备份 code=0" "0" "$(echo "$BACKUP_DEL_RES" | jq -r '.code | floor')"

  # 41.6 重复删除返回错误
  BACKUP_DEL2_RES=$(curl -s -X DELETE -H "$AUTH" "$BASE/system/backup/$BACKUP_FILENAME")
  check "重复删除返回错误" "true" "$(echo "$BACKUP_DEL2_RES" | jq -r '.code != 0')"
fi

echo ""
echo "结果: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ] || exit 1

