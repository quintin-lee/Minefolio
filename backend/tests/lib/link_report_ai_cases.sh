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
  -d "{\"asset_id\":$H2_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"currency\":\"CNY\",\"transaction_date\":\"2026-01-01\",\"allow_overdraft\":true}" > /dev/null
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
  -d "{\"asset_id\":$H2B_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"fee\":1,\"currency\":\"CNY\",\"transaction_date\":\"2026-01-02\",\"allow_overdraft\":true}" > /dev/null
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
  -d "{\"asset_id\":$H3_ASSET,\"linked_asset_id\":$WALLET_ID,\"category_id\":$H2_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"quantity\":1000,\"price_per_unit\":2,\"currency\":\"CNY\",\"transaction_date\":\"2026-02-01\",\"allow_overdraft\":true}" > /dev/null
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
I3_CAT=$(sqlite3 "$DB" "SELECT id FROM categories WHERE user_id=1 AND name='流动资产' ORDER BY id DESC LIMIT 1")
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

# 5. 清理 Case 35 写入的假外部 AI Provider，避免后续工作流集成测试请求公网 apihub.agnes-ai.com 导致 LLM 报错终止
AI_RESET_RES=$(curl -s -X PUT -H "$AUTH" -H "Content-Type: application/json" "$BASE/settings/ai" \
  -d '{"providers":[],"default_provider":"","default_model":""}')
check "清理测试 AI Provider 配置 code=0" "0" "$(echo "$AI_RESET_RES" | jq -r '.code | floor')"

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
WF_RUN_RES=$(curl -s -N --max-time 30 -H "$AUTH" -H "Content-Type: application/json" \
  -d "{\"workflow_id\":\"wf_monthly_review\",\"session_id\":$SESS_U1_ID}" \
  "$BASE/ai/workflows/run")

WF_HAS_START=$(echo "$WF_RUN_RES" | grep -c "event: workflow_start" || true)
check "工作流 SSE 包含 workflow_start 事件" "1" "$WF_HAS_START"

WF_HAS_STEP=$(echo "$WF_RUN_RES" | grep -c "event: step_start" || true)
[ "$WF_HAS_STEP" -ge 4 ] && HAS_4_STEPS="yes" || HAS_4_STEPS="no"
check "工作流 SSE 包含全部步骤 step_start" "yes" "$HAS_4_STEPS"

WF_HAS_DONE=$(echo "$WF_RUN_RES" | grep -c "event: workflow_complete" || true)
check "工作流 SSE 包含 workflow_complete 事件" "1" "$WF_HAS_DONE"
