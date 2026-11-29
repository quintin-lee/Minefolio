# Minefolio 主动式财务洞察引擎设计规范

> **日期**：2026-11-29
> **状态**：设计待审阅（Spec Review）
> **前置基础**：`2026-11-29-embedded-context-copilot-design.md`（已落地嵌入式上下文 Copilot、`minefolio:data-updated` 事件总线与 `minefolio://` 站内深链）
> **范围**：新增 `insight` DDD 领域、V043 静默与推送偏好双引擎迁移、5 大零 Token 确定性检测器、Dashboard 洞察卡片区 + 一键唤起 Copilot 闭环、Scheduler 每日高优 IM 汇总推送

---

## 1. 背景、目标与范围边界

### 1.1 现状与核心痛点

Minefolio 已经具备成熟的 AI 对话/工作流能力以及桌面端全站嵌入式 Copilot，但系统仍停留在**「用户主动发现问题 → 找 AI 问」**的被动模式：

- 当月消费已按当前流速即将超支、近几天出现疑似重复扣款、单一持仓集中度/回撤越线、7 天内存在到期账单/定投、或大量流水未分类打标时，用户在进入 `Dashboard` 时缺乏一眼可见的主动提示。
- 已有 `wf_budget_guard`、`wf_anomaly_detect` 等工作流需要手动进入对话触发且每次消耗 LLM Token，不适合首页每次打开时自动跑模型。

### 1.2 设计目标

1. **零 Token、零延迟、零幻觉评估**：首屏洞察完全由后端确定性规则实时聚合生成（不调用 LLM），打开 `Dashboard` 即毫秒级呈现精确指标，账本数据修复后洞察即刻自愈消失。
2. **洞察 → Copilot 无缝闭环**：每条洞察卡绑定结构化 `action_link`（站内深链）与 `copilot_action`（一键打开右侧 `CopilotSidebar` 并精准注入实体/月份上下文或直达对应工作流）。
3. **写后自动重算**：通过既有 `minefolio:data-updated` 总线订阅账本变动，用户在 Copilot 或快捷记账中修正问题后，Dashboard 洞察自动刷新移除已解决告警。
4. **可静默与高优防打扰推送**：支持单条 7 天静默或永久忽略；可选开启每日高优汇总推送（复用既有 Scheduler + iLink/微信 outbox），严格限制每日每账本最多 1 条且同指纹 3 天防刷屏。

### 1.3 非目标（Explicit Non-Goals）

- **不做后台全量 LLM 定时巡检**：不引入定时大模型总结任务（保持日常零 LLM 成本，仅在用户主动点击「让 Copilot 深入分析」时才消耗 Token）。
- **不做复杂可视化规则编辑器**：首批 5 大规则采用经过验证的开箱即用默认阈值，不在设置页增加多维度规则表单编辑器。
- **不物化历史洞察生命周期表**：不持久化每次扫描产出的洞察副本，避免账本删改后产生脏提示或同步维护负担。
- **不做顶栏全局通知中心抽屉**：本次站内聚焦 `Dashboard.vue` 主动洞察区，不重构全局导航栏消息中心。
- **不包含移动端适配**：本次聚焦桌面端与后端/IM 推送链路，移动端保持现有视图结构不变。

---

## 2. DDD 四层架构、V043 迁移与 REST API

### 2.1 后端 DDD 四层落位（严格单向依赖、零裸 SQL）

在后端 `domain/`、`application/`、`infrastructure/`、`interfaces/` 新增第 22 个独立领域 **`insight`**：

```mermaid
flowchart LR
  subgraph Interfaces["Interfaces Layer"]
    Ctrl["insight_controller.c<br/>GET/POST/DELETE /api/ai/insights*"]
    Sched["scheduler_engine.c<br/>proactive_insights_digest (20:00)"]
  end
  subgraph Application["Application Layer (纯编排，零裸 SQL)"]
    UC["application/insight/usecases.c<br/>5 大检测器评估 + 静默过滤 + 排序 + 每日推送汇总"]
  end
  subgraph Domain["Domain Layer (纯规则，零外部依赖)"]
    Rule["domain/insight/entity.h, repository.h, rules.c<br/>严重度判定、稳定指纹校验、阈值逻辑、去噪排序"]
  end
  subgraph Infra["Infrastructure Layer"]
    Repo["infrastructure/repositories/insight_repo_impl.c<br/>5 组聚合 SQL (含 RBAC 过滤) + V043 状态表读写"]
  end
  Ctrl --> UC
  Sched --> UC
  UC --> Rule
  UC --> Repo
```

- `backend/src/domain/insight/{entity.h,repository.h,rules.h,rules.c}`：零外部库依赖（仅可引用 `core/financial` 如有需要），封装 `mf_insight_item_t`、`mf_insight_dismissal_t`、`mf_insight_push_pref_t`、枚举校验、稳定指纹合法性校验及排序裁剪逻辑。
- `backend/src/application/insight/{commands.h,usecases.h,usecases.c}`：纯编排，零裸 SQL，负责串联多规则聚合读取、静默/RBAC 过滤、JSON 装配及每日推送去重逻辑。
- `backend/src/infrastructure/repositories/insight_repo_impl.{h,c}`：承载全部 SQLite/PostgreSQL 双引擎兼容 SQL。
- `backend/src/interfaces/http/controllers/insight_controller.{h,c}`：薄 HTTP 控制器，并在 `main.c` 注册 `register_insight_routes(app)`。

### 2.2 数据库迁移 `V043__ai_insight_state.sql`

同步新增 `backend/sql/migrations/sqlite/V043__ai_insight_state.sql` 与 `backend/sql/migrations/postgres/V043__ai_insight_state.sql`，并保持 `backend/sql/migration.sql`、`backend/sql/migration_postgres.sql` 全量基线一致；同时在 `mf_auth_repo_delete_user_cascade()` 补齐用户注销级联清理。

#### SQLite (`backend/sql/migrations/sqlite/V043__ai_insight_state.sql`)

```sql
-- V043: 主动式财务洞察忽略状态与每日高优推送偏好
CREATE TABLE IF NOT EXISTS ai_insight_dismissals (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id      INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id    INTEGER NOT NULL DEFAULT 0,
    fingerprint  TEXT NOT NULL,
    snooze_until TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, fingerprint)
);

CREATE INDEX IF NOT EXISTS idx_ai_insight_dismissals_lookup
    ON ai_insight_dismissals(user_id, ledger_id, snooze_until);

CREATE TABLE IF NOT EXISTS ai_insight_push_prefs (
    user_id               INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id             INTEGER NOT NULL DEFAULT 0,
    enabled               INTEGER NOT NULL DEFAULT 0,
    min_severity          TEXT NOT NULL DEFAULT 'warning' CHECK (min_severity IN ('warning', 'critical')),
    last_push_date        TEXT NOT NULL DEFAULT '',
    last_fingerprints_hash TEXT NOT NULL DEFAULT '',
    updated_at            TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY(user_id, ledger_id)
);
```

#### PostgreSQL (`backend/sql/migrations/postgres/V043__ai_insight_state.sql`)

```sql
-- V043: 主动式财务洞察忽略状态与每日高优推送偏好
CREATE TABLE IF NOT EXISTS ai_insight_dismissals (
    id           BIGSERIAL PRIMARY KEY,
    user_id      BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id    BIGINT NOT NULL DEFAULT 0,
    fingerprint  TEXT NOT NULL,
    snooze_until TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, fingerprint)
);

CREATE INDEX IF NOT EXISTS idx_ai_insight_dismissals_lookup
    ON ai_insight_dismissals(user_id, ledger_id, snooze_until);

CREATE TABLE IF NOT EXISTS ai_insight_push_prefs (
    user_id                BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id              BIGINT NOT NULL DEFAULT 0,
    enabled                INTEGER NOT NULL DEFAULT 0,
    min_severity           TEXT NOT NULL DEFAULT 'warning' CHECK (min_severity IN ('warning', 'critical')),
    last_push_date         TEXT NOT NULL DEFAULT '',
    last_fingerprints_hash TEXT NOT NULL DEFAULT '',
    updated_at             TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY(user_id, ledger_id)
);
```

### 2.3 REST API 契约与洞察 JSON 模型

所有接口均走 JWT + CSRF 鉴权，并经 `ctx_ledger_id(c, user_id, "viewer")` 校验账本读取权限（`dismiss` 与 `push-pref` 属于个人偏好视图，按 `(user_id, ledger_id)` 隔离，viewer 成员亦可管理自己的静默和推送开关）：

| 端点 | 方法 | 请求 / 查询参数 | 响应 `data` 结构 |
| :--- | :--- | :--- | :--- |
| `/api/ai/insights` | `GET` | `X-Ledger-Id`（可选，回落默认账本） | `{ items: InsightItem[], total_evaluated: number, dismissed_count: number, evaluated_at: string }` |
| `/api/ai/insights/dismiss` | `POST` | `{ fingerprint: string, days: number }`（`days=0` 永久忽略，`1..90` 静默天数，常用 `7`） | `{ fingerprint: string, snooze_until: string }` |
| `/api/ai/insights/dismiss` | `DELETE` | `?fingerprint=...`（可选；不传则恢复当前账本下全部已忽略项） | `{ restored: number }` |
| `/api/ai/insights/push-pref` | `GET` | `X-Ledger-Id` | `{ enabled: boolean, min_severity: 'warning' \| 'critical', last_push_date: string }` |
| `/api/ai/insights/push-pref` | `PUT` | `{ enabled: boolean, min_severity: 'warning' \| 'critical' }` | `{ enabled: boolean, min_severity: 'warning' \| 'critical' }` |

#### `InsightItem` JSON 结构示例

```json
{
  "fingerprint": "holding_conc:asset:42",
  "rule_code": "holding_concentration",
  "severity": "warning",
  "category": "portfolio",
  "title": "单一持仓集中度偏高",
  "summary": "「腾讯控股」占当前投资组合 41.2%，已超过 35% 建议分散上限。",
  "metric_label": "组合占比",
  "metric_value": "41.2%",
  "is_amount_sensitive": false,
  "action_link": "minefolio://asset/42",
  "copilot_action": {
    "label": "让 Copilot 诊断仓位",
    "mode": "send",
    "prompt": "深度诊断持仓「腾讯控股」占比过高的风险，并给出分批再平衡建议",
    "page_context": {
      "page_key": "asset_detail",
      "entity_type": "asset",
      "entity_id": 42
    }
  }
}
```

对于 `mode: "workflow"` 的项，`copilot_action` 携带 `workflow_id` 与 `workflow_params`（如 `{ "month": "2026-11" }`），不带 `prompt`。

---

## 3. 5 大确定性检测器规则、去噪排序与安全边界

### 3.1 5 大检测器触发口径与联动映射

| # | 检测器 (`rule_code`) | 触发条件与默认阈值 | 严重度分级 (`severity`) | 稳定指纹 (`fingerprint`) | 单类上限 | `action_link` 与 `copilot_action` |
| :- | :--- | :--- | :--- | :--- | :- | :--- |
| 1 | **预算消耗与超支预警**<br>`budget_pace` | 沿用 `wf_budget_guard` / `get_budget_status` 口径：以近 3 个完整自然月均支出 × `1.2` 作为动态基线（历史有效支出月份 `< 1` 个月时跳过，防冷启动误报）。当月实际支出 `>= 100%` 基线，或月进度 `>= 20%` 时按日均外推月底预计 `>= 100%` 基线，或已达 `>= 85%` 基线 | 实际 `>= 100%` → `critical`<br>预计月底 `>= 100%` 或已达 `>= 85%` → `warning` | 总览：`budget_pace:total:YYYY-MM`<br>分类：`budget_pace:cat:<category_id>:YYYY-MM` | 最多 2 条（总览 1 + 最重超支分类 1） | `minefolio://daily-expenses?month=YYYY-MM`<br>`mode: "workflow"`, `workflow_id: "wf_budget_guard"`, `workflow_params: { month }` |
| 2 | **异常大额 & 疑似重复消费**<br>`anomaly_expense` / `duplicate_expense` | ① **异常大额**：近 7 天单笔日常支出 `>=` 同分类近 90 天均值的 `2.5` 倍且金额 `>= 200`（要求该分类近 90 天样本 `>= 3` 笔）；<br>② **疑似重复**：近 7 天内同分类（`category_id` 相同）且时间间隔 `<= 48` 小时、金额差值 `< 0.01` 的 `>= 2` 笔支出 | 异常 `>= 4.0` 倍均值或重复金额 `>= 500` → `critical`<br>其余 → `warning` | `anomaly_exp:<expense_id>`<br>`dup_exp:<min_id>:<max_id>` | 异常最多 2 条 + 重复最多 2 条 | `minefolio://daily-expenses?month=YYYY-MM`<br>异常消费：`mode: "send"` 携带 `{ page_key: "daily_expenses", month }` 追问该笔消费；重复消费：`mode: "workflow"`, `workflow_id: "wf_anomaly_detect"` |
| 3 | **持仓集中度 & 显著回撤**<br>`holding_concentration` / `holding_drawdown` | 统计当前账本内 `quantity > 0` 的投资类资产（`stock`/`fund`/`bond`/`crypto`），按最新汇率折算至 CNY 汇总组合总市值（总市值 `> 0`）：<br>① **集中度**：有效投资标的数 `>= 2` 时，单标的市值占比 `> 35%`；<br>② **显著回撤**：`cost_basis > 0` 且浮亏率 `(current_value - cost_basis) / cost_basis <= -15%` | 占比 `> 50%` 或浮亏 `<= -25%` → `critical`<br>其余 → `warning` | `holding_conc:asset:<asset_id>`<br>`holding_dd:asset:<asset_id>` | 集中度最多 1 条 + 回撤最多 2 条 | `minefolio://asset/<asset_id>`<br>`mode: "send"`, `page_context: { page_key: "asset_detail", entity_type: "asset", entity_id }` |
| 4 | **近期固定账单 & 待执行定投**<br>`upcoming_commitments` | 汇总未来 7 天内到期的启用态 `cashflow_schedules`（按 `next_run_date` / `day_of_month` 判定）+ 状态为 `pending` / 到期未执行的 `dca_plans`，合并为 1 条结构化提醒 | 含 48 小时内到期大额固定支出（`>= 1000`） → `warning`<br>其余 → `info` | `upcoming:<nearest_due_YYYY-MM-DD>` | 最多 1 条 | `minefolio://plans`<br>`mode: "workflow"`, `workflow_id: "wf_bill_calendar"` |
| 5 | **未打标 / 未分类账单积压**<br>`unorganized_expenses` | 当月日常支出总笔数 `>= 5` 时：未绑定任何 `expense_tags` 的支出占比 `>= 60%`，或 `category_id <= 0` / 分类名为「其他」占比 `>= 30%` | `info` | `unorganized:YYYY-MM` | 最多 1 条 | `minefolio://daily-expenses?month=YYYY-MM`<br>`mode: "send"`, `page_context: { page_key: "daily_expenses", month }` 引导分类/打标建议 |

### 3.2 去噪排序、冷启动与自愈策略

1. **统一排序与 Top-6 裁剪**：所有未静默洞察统一按 `severity`（`critical=3 > warning=2 > info=1`）→ 规则基础权重（`budget_pace` > `duplicate_expense`/`anomaly_expense` > `holding_*` > `upcoming_commitments` > `unorganized_expenses`）→ 偏离幅度分值降序排列，全局截断保留 **Top 6** 条。
2. **冷启动零误报**：新用户或空账本无足够历史数据时，规则 1/2/3/5 自动跳过，绝不产出「0 元异常」或单标的「100% 集中」虚假告警。
3. **自愈与惰性过期清理**：洞察每次读取均实时计算，问题解决后即刻消失；每次读取同时删除当前 `(user_id, ledger_id)` 下 `snooze_until < today` 的过期静默行（永久忽略 `'9999-12-31'` 除外）。

### 3.3 RBAC 与金额脱敏安全边界

- **严格执行 V031 Account RBAC**：所有涉及资产余额、持仓市值与日常支出/交易明细的 SQL 查询（规则 1/2/3/5）必须强制套用 `MF_RBAC_ASSET_UNMASKED_SQL`，既隔离 `permission_level = 'none'` 的隐藏账户，也排除 `mask_balance = 1` 的脱敏账户，杜绝通过洞察摘要或占比百分比旁路反推被遮蔽账户资金。
- **前端隐私遮罩兼容**：接口在每条洞察返回 `is_amount_sensitive` 布尔标识（占比、百分比、笔数等指标为 `false`；涉及绝对金额的指标为 `true`），前端仅对 `is_amount_sensitive === true` 的指标容器挂载 `.mf-amount-mask` 类，完整响应顶栏 `AmountMaskToggle`。

---

## 4. 前端 Dashboard 洞察卡片区与闭环交互

### 4.1 API 封装与组件结构

- **新增 `frontend/src/api/insights.ts`**：
  - 定义类型 `InsightSeverity` (`'critical' | 'warning' | 'info'`)、`InsightItem`、`InsightsResponse`、`InsightPushPref`。
  - 封装 `getInsights()`、`dismissInsight(fingerprint, days)`、`restoreInsights(fingerprint?)`、`getInsightPushPref()`、`updateInsightPushPref(pref)`，全部复用 `@/utils/http`（自动附带 JWT、CSRF 与 `X-Ledger-Id`）。
- **新增 `frontend/src/components/dashboard/ProactiveInsightsCard.vue`**：挂载于 `frontend/src/views/Dashboard.vue` 顶部 Bento 资产概览区下方。

### 4.2 三态展示与防首屏挤压原则

| 状态 | UI 表现 |
| :--- | :--- |
| **有洞察（1~6 条）** | 顶部标题栏（`AI 主动洞察` + `严重/预警` 计数徽标 + `恢复已忽略 (N)` + 推送偏好设置 Popover + 刷新按钮）+ 自适应 2~3 列卡片网格；默认首屏最多展示 **3 条**，超出 3 条时显示「展开其余 N 条」切换按钮 |
| **零异常健康态（0 条）** | 折叠为单行紧凑健康条：`✅ 当前账本未发现预算、消费或持仓异常` + 右侧「财务健康体检」轻按钮（触发 `wf_health_score`） |
| **请求失败 / 离线** | 静默降级展示轻量提示条与「重新检测」按钮，不弹全局 Error Toast，绝不阻塞 `Dashboard.vue` 主体资产卡片渲染 |

### 4.3 卡片交互、写后自动重算与偏好设置

1. **主操作「让 Copilot 深入分析」**：
   - `copilot_action.mode === 'workflow'` → 调用 `copilotStore.runContextualWorkflow(workflow_id, workflow_params)`；
   - `copilot_action.mode === 'send'` → 调用 `copilotStore.askWithContext(prompt, { overrideContext: page_context })`；
   - 自动展开右侧 `CopilotSidebar` 并附带对应资产/月份结构化上下文。
2. **次操作「查看现场」**：调用 `resolveInternalLink(action_link)` 跳转至 `/assets/:id`、`/daily-expenses?month=YYYY-MM` 或 `/plans`。
3. **单卡去噪菜单（`⋯`）**：提供「7 天内不再提示」（`days: 7`）与「永久忽略」（`days: 0`），点击乐观移除卡片并自增 `dismissed_count`。
4. **写后自动重算闭环**：组件内接入 `useDataRefresh(['expenses', 'transactions', 'assets', 'accounts', 'plans', 'categories', 'tags', 'reports'], loadInsights)`；在 Copilot 确认记账、删除重复流水或通过 `QuickRecordDialog` 修改后自动静默重算。
5. **轻量 IM 推送设置 Popover**：点击铃铛图标打开设置浮层，包含「开启每日高优预警 IM 推送」开关、最低级别选择（`仅严重 (critical)` / `警告及以上 (warning)`），并附带前往 `/scheduler` 绑定微信/iLink 通道的快捷链接。

---

## 5. Scheduler 每日高优汇总推送、边界处理与测试策略

### 5.1 内置调度任务与每日防打扰汇总

1. **内置任务注册（`application/scheduler/usecases.c` + `core/scheduler/scheduler_engine.c`）**：
   - 在 `scheduler_usecase_seed_builtin_jobs()` 的 `seeds[]` 新增：
     - 名称：`AI 主动财务预警每日汇总`
     - Cron：`0 20 * * *`（每日 20:00）
     - `job_type`：`"system_builtin"`，`handler`：`"proactive_insights_digest"`，`delivery_channel`：`"silent_db"`（由处理器按开启用户的个人偏好向其有效通道投递）。
   - 在 `scheduler_engine.c` 的 `system_builtin` 分支增加 `strcmp(handler, "proactive_insights_digest") == 0`，调用 `insight_usecase_run_daily_digest(ctx->pool)`。
2. **每日推送去重算法**：
   - 查询所有 `ai_insight_push_prefs.enabled = 1` 的 `(user_id, ledger_id)`；
   - 复核 `ledger_get_user_role(pool, ledger_id, user_id, ...)`（已退出共享账本的用户跳过）；
   - 若 `last_push_date == today`，跳过（保证**每日每账本最多 1 次**）；
   - 执行 `insight_usecase_evaluate(pool, user_id, ledger_id, ...)`，仅保留未静默且满足 `severity >= min_severity` 的项；若为空则跳过；
   - 将命中项的 `fingerprint` 升序排列拼接后计算 64 位 FNV-1a 十六进制摘要 `fp_hash`（与 `last_push_date` 组合判断）：若 `fp_hash == last_fingerprints_hash` 且距离 `last_push_date` 不足 **3 天**，跳过（避免同一未处理旧预警连续 3 天内重复轰炸）；若有新触发指纹或间隔 `>= 3` 天，则构造紧凑纯文本汇总调用 `s_push_hooks.enqueue` 入队（仅记录 `warning`/`critical` 数量、标题与一句摘要，遵循通道安全投递），成功入队后更新 `last_push_date = today` 与 `last_fingerprints_hash = fp_hash`。

### 5.2 异常与输入安全边界

- **参数校验**：`POST /api/ai/insights/dismiss` 严格校验 `fingerprint` 长度 `1..96` 且仅含 `[a-zA-Z0-9:_-]`、`days` 必须为 `0` 或 `1..90`；`PUT /api/ai/insights/push-pref` 校验 `min_severity` 仅允许 `"warning"` / `"critical"`。
- **跨用户与跨账本隔离**：所有查询、静默、撤销、推送偏好均以服务端鉴权后的 `(user_id, ledger_id)` 为键，禁止前端在 body 中覆盖 `user_id`。
- **单检测器故障降级**：若外币汇率缺失，规则 3 回退汇率 `1.0` 并继续产出其余资产与规则结果，单个子查询异常不拖垮整个 `/api/ai/insights` 响应。

### 5.3 全栈测试与验证矩阵

1. **后端领域规则单测（CTest：`test_domain_insight`）**：
   - 验证 5 大规则全部边界阈值：预算 `84%`（不触发）/ `85%`（`warning`）/ `100%`（`critical`）/ 无历史（跳过）；异常支出 `2.4x`（跳过）/ `2.5x`（`warning`）/ `4.0x`（`critical`）/ 金额 `< 200`（跳过）；48h 重复扣款；单标的 `100%` 不报集中度；多标的 `35%`/`50%` 集中度与 `-15%`/`-25%` 回撤；未打标 `60%` 阈值；排序与 Top-6 截断；指纹字符校验。
2. **后端 Usecase + RBAC + 推送单测（CTest：`test_insight_usecases`）**：
   - 在 SQLite 内存/临时库运行 V001~V043 全量迁移，验证：5 规则端到端聚合、`dismiss(days=7 / days=0)` 过滤与过期恢复、`permission_level='none'` 与 `mask_balance=1` 账户零泄露、以及 `insight_usecase_run_daily_digest()` 的当日 1 次与 3 天同指纹防刷屏逻辑。
3. **后端双引擎集成测试（`backend/tests/test_insights.sh`，接入 `db_helper.sh`）**：
   - 验证 `GET /api/ai/insights`、`POST/DELETE /api/ai/insights/dismiss`、`GET/PUT /api/ai/insights/push-pref` 及账本越权返回 `1004`。
4. **前端单测（Vitest：`frontend/tests/proactive-insights.spec.ts`）**：
   - 验证健康态折叠条、Top-3 展开其余、`.mf-amount-mask` 仅挂载于 `is_amount_sensitive=true`、乐观静默与恢复、点击「让 Copilot 深入分析」触发 `copilotStore.askWithContext` / `runContextualWorkflow`、以及 `emitDataUpdated` 自动重算。
5. **全量门禁**：
   - 后端：`cmake -B build -G "Unix Makefiles" && cmake --build build --parallel && ctest --test-dir build --output-on-failure && ./tests/test_insights.sh`
   - 前端：`cd frontend && npm run build && npm run test`
