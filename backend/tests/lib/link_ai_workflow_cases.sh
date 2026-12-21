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
check "财务健康分工作流 SSE 包含 workflow_complete 事件" "1" "$(echo "$WF_HS_RUN" | grep -c "event: workflow_complete" || true)"

# 2. 运行应急备用金工作流
WF_EF_RUN=$(curl -s -N -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"workflow_id":"wf_emergency_fund"}' \
  "$BASE/ai/workflows/run")

WF_EF_HAS_DATA=$(echo "$WF_EF_RUN" | grep -c "流动现金" || true)
test "$WF_EF_HAS_DATA" -ge 1 && EF_PASS="1" || EF_PASS="0"
check "应急备用金工作流提取真实流动现金与月均支出" "1" "$EF_PASS"
check "应急备用金工作流 SSE 包含 workflow_complete 事件" "1" "$(echo "$WF_EF_RUN" | grep -c "event: workflow_complete" || true)"

# 3. 运行账单日历工作流
WF_BC_RUN=$(curl -s -N -H "$AUTH" -H "Content-Type: application/json" \
  -d '{"workflow_id":"wf_bill_calendar"}' \
  "$BASE/ai/workflows/run")

WF_BC_HAS_DATA=$(echo "$WF_BC_RUN" | grep -c "账单" || true)
test "$WF_BC_HAS_DATA" -ge 1 && BC_PASS="1" || BC_PASS="0"
check "账单日历工作流提取真实排期与负债账单" "1" "$BC_PASS"
check "账单日历工作流 SSE 包含 workflow_complete 事件" "1" "$(echo "$WF_BC_RUN" | grep -c "event: workflow_complete" || true)"

# =========================================================================
# Case 38: Ledger Engine 事件溯源状态重建接口验证 (Single & Portfolio Rebuild)
# =========================================================================
echo ""
echo "--- Case 38: Ledger Engine 状态重算与重建 API 验证 ---"

# 1. 创建独立测试投资资产与买入交易
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/assets" -d "{\"name\":\"溯源重建测试基金\",\"category_id\":$FUND_CAT,\"current_value\":0,\"currency\":\"CNY\",\"quantity\":0,\"cost_basis\":0,\"net_value\":0}" >/dev/null
TEST_AST_ID=$(sqlite3 "$DB" "SELECT id FROM assets WHERE name='溯源重建测试基金' LIMIT 1")

# 买入 1000 份 @ 2.00 (支出 2000，手续费 10)
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$TEST_AST_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":2000,\"price_per_unit\":2.00,\"quantity\":1000,\"fee\":10,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-20\",\"allow_overdraft\":true}" >/dev/null
# 买入 500 份 @ 3.00 (支出 1500，手续费 5)
curl -s -H "$AUTH" -H "Content-Type: application/json" "$BASE/transactions" -d "{\"asset_id\":$TEST_AST_ID,\"linked_asset_id\":$WALLET_ID,\"category_id\":$FUND_CAT,\"transaction_type\":\"buy\",\"amount\":1500,\"price_per_unit\":3.00,\"quantity\":500,\"fee\":5,\"currency\":\"CNY\",\"transaction_date\":\"2026-08-21\",\"allow_overdraft\":true}" >/dev/null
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

# 3.3 携带有效 code 但缺失 state 时必须被 state 校验拦截返回 code=1001
OAUTH_NO_STATE_RES=$(curl -s -H "Content-Type: application/json" -X POST "$BASE/auth/oauth/callback" -d '{"provider":"github","code":"invalid_code"}')
check "缺少 OAuth state 拒绝回调返回 code=1001" "1001" "$(echo "$OAUTH_NO_STATE_RES" | jq -r '.code | floor')"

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
