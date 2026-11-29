# 长期个人财务记忆与完整执行闭环设计文档

**日期**: 2026-11-29  
**状态**: 已确认并实施（方案 A）

## 1. 目标与范围

将 Minefolio AI 助手从「单会话、偏只读、仅支持 6 类新建动作」升级为具备**跨会话个人财务记忆**与**全领域安全写闭环**的个人财务管家：

1. **长期个人财务记忆（`ai_user_memories`）**
   - 持久化存储用户的财务画像（`profile`）、记账偏好（`preference`）、风控/预算规则（`rule`）与长期事实（`fact`）。
   - 支持全局（`ledger_id = 0`）与账本级（`ledger_id > 0`）作用域；通过 `memory_key` 实现 AI 写入时的幂等覆盖更新。
   - **采集策略**：对话中 AI 主动识别长期偏好并调用 `save_user_memory` / `delete_user_memory` 即时落库，前端对话消息内展示「已记住：… · 撤销」轻提示；同时在设置页及对话侧边抽屉提供独立的「AI 记忆与预算」管理面板。
   - **注入策略**：每轮对话由 `user_memory` 模块检索启用记忆（按 `pinned DESC, updated_at DESC` 截断至最多 30 条 / ~2400 字节），经过提示注入清洗后封装在 `[USER_FINANCIAL_MEMORY]...[/USER_FINANCIAL_MEMORY]` 非持久化系统消息中注入，与 `[PAGE_CONTEXT]` 并行协作，且显式声明当用户当轮指令冲突时以用户当轮指令为准。

2. **持久化月度预算底座（`budgets`）**
   - 新增 `budgets` 表（支持 `category_id = 0` 月度总预算与分类级月度预算上限、预警阈值 `alert_threshold_pct`、备注）。
   - 同时打通 `get_budget_status` AI 工具与主动洞察 `budget_pace` 检测器：优先使用用户配置预算，未配置时平滑回退历史 3 月均值基线。

3. **完整执行闭环写工具（14 组 `propose_*` / `confirm_proposed_*`）**
   - 覆盖领域：日常收支（修改 / 删除）、投资交易（修改 / 删除）、资产账户（新建 / 修改 / 删除）、月度预算（设置 / 删除）、储蓄目标（删除，补齐已有新建/修改）、定投计划（新建 / 修改 / 启停切换 / 删除）。
   - **安全契约**：
     - 所有财务写操作继续严格执行 `propose_*` 签发 HMAC 单次防重放 `draft_token` + `confirm_proposed_*` 标记 `internal_only = true` 经 `/api/ai/actions/confirm` 验签执行。
     - 底层全部委派既有 Application Usecases（`daily_expense_usecase_*`、`tx_usecase_*`、`asset_usecase_*`、`dca_usecase_*` 等）及仓储，严禁在控制器或工具层跳过余额回滚、历史快照失效与 RBAC 鉴权。
     - 修改类工具在 `propose` 阶段预查原记录并与入参部分合并，生成标准 `diff` 数组，前端卡片统一展示「修改前 → 修改后」对比；删除类工具标记 `AI_RISK_HIGH` 并在卡片渲染高危红色警示框与受影响记录摘要。

## 2. 数据库设计（V044）

双引擎迁移文件：
- `backend/sql/migrations/sqlite/V044__ai_user_memory_and_budgets.sql`
- `backend/sql/migrations/postgres/V044__ai_user_memory_and_budgets.sql`

### 2.1 `ai_user_memories`
- `id`: 主键
- `user_id`: `users(id) ON DELETE CASCADE`
- `ledger_id`: 0 表示跨账本全局，>0 表示指定账本
- `kind`: `profile | preference | rule | fact`
- `memory_key`: 幂等键（同 `user_id + ledger_id` 唯一）
- `title`, `content`, `source` (`user | ai`), `pinned`, `enabled`, `created_at`, `updated_at`
- 索引：`idx_ai_user_memories_lookup(user_id, ledger_id, enabled, pinned, updated_at)`
- 单用户数量上限：100 条

### 2.2 `budgets`
- `id`: 主键
- `user_id`: `users(id) ON DELETE CASCADE`
- `ledger_id`: 账本 ID
- `category_id`: 0 表示月度总预算，>0 表示支出分类 ID
- `monthly_limit`: 月度上限（`> 0`）
- `alert_threshold_pct`: 预警阈值百分比（默认 `80.0`）
- `note`, `created_at`, `updated_at`
- 唯一约束：`UNIQUE(user_id, ledger_id, category_id)`
- 索引：`idx_budgets_lookup(user_id, ledger_id)`

并在 `mf_auth_repo_delete_user_cascade()` 中补充两张表的级联清理。

## 3. REST API 与工具清单

### 3.1 HTTP 接口（`ai_memory_controller.c`）
- `GET /api/ai/memories`（支持 `ledger_id`、`kind`、`include_disabled`）
- `POST /api/ai/memories`（创建或按 `memory_key` 幂等覆盖）
- `PUT /api/ai/memories/:id`
- `DELETE /api/ai/memories/:id`
- `GET /api/budgets`（支持 `ledger_id`）
- `PUT /api/budgets`（创建或更新总预算/分类预算）
- `DELETE /api/budgets/:id`

### 3.2 AI 工具矩阵
- **记忆工具**：`list_user_memories`（只读）、`save_user_memory`（LOW 风险直接落库 + 撤销）、`delete_user_memory`（LOW 风险）
- **新增写工具对**（均走 `propose_*` → `/api/ai/actions/confirm` → `confirm_proposed_*`）：
  1. `propose_update_daily_expense` / `confirm_proposed_update_expense` (`update_daily_expense`)
  2. `propose_delete_daily_expense` / `confirm_proposed_delete_expense` (`delete_daily_expense`)
  3. `propose_update_transaction` / `confirm_proposed_update_transaction` (`update_transaction`)
  4. `propose_delete_transaction` / `confirm_proposed_delete_transaction` (`delete_transaction`)
  5. `propose_create_asset` / `confirm_proposed_create_asset` (`create_asset`)
  6. `propose_update_asset` / `confirm_proposed_update_asset` (`update_asset`)
  7. `propose_delete_asset` / `confirm_proposed_delete_asset` (`delete_asset`)
  8. `propose_set_budget` / `confirm_proposed_set_budget` (`set_budget`)
  9. `propose_delete_budget` / `confirm_proposed_delete_budget` (`delete_budget`)
  10. `propose_delete_savings_goal` / `confirm_proposed_delete_savings_goal` (`delete_savings_goal`)
  11. `propose_create_dca_plan` / `confirm_proposed_create_dca_plan` (`create_dca_plan`)
  12. `propose_update_dca_plan` / `confirm_proposed_update_dca_plan` (`update_dca_plan`)
  13. `propose_toggle_dca_plan` / `confirm_proposed_toggle_dca_plan` (`toggle_dca_plan`)
  14. `propose_delete_dca_plan` / `confirm_proposed_delete_dca_plan` (`delete_dca_plan`)

## 4. 前端交互设计

- **通用增强 `ActionCard.vue`**：兼容新建、修改（Diff 字段对比表格）与删除（高危红色警示头部、不可撤销提醒、`type="danger"` 确认按钮），优先通过 `draft_args_json` 回传规范化参数确保 HMAC 校验严格通过，并扩展 `data-events.ts` 领域事件刷新映射。
- **记忆即时反馈与撤销**：`ChatMessageContent.vue` 对 `save_user_memory` 的结果渲染轻量「已记住」气泡与一键撤销按钮。
- **记忆与预算管理中心**：`AiMemoryManager.vue` 同时挂载于设置页 `ai-memory` 标签页及 Chat / Copilot 侧边抽屉入口。

## 5. 验证策略

- **后端单测**：`test_ai_memory`（记忆 CRUD、提示清洗注入、记忆工具、预算读写联动）、`test_ai_write_tools`（14 组 write tool 的 `propose -> confirm` 全流程、Diff 生成、余额/持仓回滚、HMAC 防篡改/防重放、跨用户越权拦截），均运行 Release 与 ASan+UBSan+LeakSanitizer。
- **后端双引擎集成测试**：`backend/tests/test_ai_memory_and_actions.sh`（覆盖记忆/预算 REST CRUD、租户隔离及伪造令牌拦截）。
- **前端构建与单测**：`npm run build` 0 错误；`frontend/tests/ai-memory-and-action-card.spec.ts` 覆盖 Diff/高危卡片、`normalizeActionCard`、域名事件映射与 `AiMemoryManager.vue`。
