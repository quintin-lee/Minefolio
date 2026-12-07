# Minefolio M1 技术设计说明书：支出侧周期账单、订阅与负债摊还引擎

> **版本**：v1.0（对应数据库迁移 `V059`）  
> **日期**：2026-12-07  
> **适用范围**：C23 后端四层 DDD + Financial Core + Scheduler + 通知/AI 联动 + Vue 3 桌面/移动端  
> **强约束基线**：[ADR-002](../adr/ADR-002-fixed-point-financial-core.md)（128 位定点核心）、[ADR-006](../adr/ADR-006-fixed-point-boundary-string-contract.md)（边界十进制字符串契约）、单文件 `< 800` 行门禁、SQLite 3.35+ / PostgreSQL 16+ 双方言一致。

---

## 1. 系统架构设计（总-图-分）

### 1.1 总（Overview）

本方案新增独立的 `recurring` 业务域与 128 位定点摊还计算核，补齐 Minefolio 在**订阅会员、固定账单、房贷/消费贷（等额本息/等额本金/先息后本）、信用卡分期与还款日提醒**上的支出侧自动化能力。系统通过内置调度任务 `recurring_bill_tick` 每日按 `next_due_date` 扫描到期计划，在单个数据库 Savepoint 内原子落账为 `daily_expense`（消费/利息/手续费）与 `transfer`（负债本金偿还），并将双向现金流预测统一汇入现有现金流日历，支持 30/90 天资金缺口预警（单次 500 条活跃计划扫描耗时 P99 ≤ 150ms，前端试算接口 P99 ≤ 20ms）。

### 1.2 图（Architecture Diagram）

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440',
    'primaryColor': '#81A1C1',
    'primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4',
    'secondaryColor': '#3B4252',
    'secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9',
    'lineColor': '#81A1C1',
    'textColor': '#ECEFF4',
    'mainBkg': '#3B4252',
    'nodeBorder': '#4C566A',
    'clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A',
    'titleColor': '#ECEFF4',
    'edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph clients["fa:fa-desktop 客户端与交互层"]
        web_plans["fa:fa-globe 桌面端 Plans.vue 与双向现金流日历"]
        mobile_plans["fa:fa-mobile-alt 移动端 PlansMobile.vue"]
        ai_tools["fa:fa-robot AI Tools 与主动洞察检测器"]
    end

    subgraph interfaces["fa:fa-plug Interfaces 接口层"]
        rec_ctrl["fa:fa-route recurring_bill_controller"]
        cf_ctrl["fa:fa-calendar cashflow_controller 扩展"]
    end

    subgraph app["fa:fa-cogs Application 应用层"]
        rec_uc["fa:fa-tasks recurring_usecases 编排"]
        exp_uc["fa:fa-receipt daily_expense_usecases"]
        tr_uc["fa:fa-exchange-alt transfer_usecases"]
        notif_uc["fa:fa-bell notification_usecases"]
    end

    subgraph core_domain["fa:fa-shield-alt Domain 与 Financial Core"]
        rec_dom["fa:fa-file-invoice domain/recurring 实体与规则"]
        amort_core["fa:fa-calculator core/financial/amortization 128位摊还核"]
        sched_eng["fa:fa-clock core/scheduler recurring_bill_tick"]
    end

    subgraph infra["fa:fa-database Infrastructure 数据层"]
        rec_repo["fa:fa-hdd recurring_bill_repo_impl"]
        db_store[("fa:fa-database SQLite / PostgreSQL V059")]
    end

    web_plans -->|"HTTP JSON + JWT/CSRF"| rec_ctrl
    web_plans -->|"include_outflows=true"| cf_ctrl
    mobile_plans -->|"HTTP JSON + Idempotency-Key"| rec_ctrl
    ai_tools -->|"只读查询与提案"| rec_uc
    rec_ctrl --> rec_uc
    cf_ctrl --> rec_uc
    sched_eng -->|"每日 Cron 扫描"| rec_uc
    rec_uc --> rec_dom
    rec_uc --> amort_core
    rec_uc -->|"订阅与利息费用"| exp_uc
    rec_uc -->|"贷款本金与信用卡还款"| tr_uc
    rec_uc -->|"到期与余额预警"| notif_uc
    rec_uc --> rec_repo
    rec_repo --> db_store
```

### 1.3 分（Component Breakdown）

- **Financial Core（`backend/src/core/financial/amortization.{h,c}`）**
  - **职责**：纯无状态 128 位 `decimal_t` / `money_t` 贷款与分期摊还计算器，支持等额本息（PMT）、等额本金、先息后本、固定费率分期与零息分期；MUST 保证所有期数本金之和严格等于贷款本金（尾期调平，零 0.01 尾差）。
  - **指标**：360 期（30 年房贷）全表计算耗时 P99 ≤ 1ms，零动态内存泄漏（ASan/UBSan 全覆盖）。
- **Domain 层（`backend/src/domain/recurring/{entity,rules,repository}.{h,c}`）**
  - **职责**：定义 `mf_recurring_bill_t` 与 `mf_recurring_occurrence_t` 强类型实体、频次推进算法（月末 29/30/31 日安全钳位）、状态机合法转移规则；MUST 保持零 `csilk` / 零 DB 依赖。
- **Application 层（`backend/src/application/recurring/{commands,dtos,usecases,posting}.{h,c}`）**
  - **职责**：编排 CRUD、试算、期次生成、确认/跳过与原子双边落账；拆分为 `usecases.c`（CRUD 与查询）与 `posting.c`（落账与调度扫描）确保单文件严格 `< 800` 行。
  - **数据流**：复调用既有 `daily_expense/commands.h` 与 `transfer/commands.h`，全程采用 `*_str` 十进制字符串入参。
- **Scheduler 与 Notification 联动**
  - **职责**：在 `core/scheduler/scheduler_report_builder.c` 注册内置任务处理器 `recurring_bill_tick`（默认每日 `08:00` 运行），触发到期生成、自动入账、并通过 `application/notification` 写入站内提醒与余额不足告警。
- **Interfaces 层（`recurring_bill_controller.c` + 扩展 `cashflow_controller.c`）**
  - **通信协议**：HTTP/1.1 JSON（兼容全链路 RSA-OAEP + AES-GCM 加密中间件），受 JWT + CSRF + RBAC 账本角色与账户级写权限保护。

---

## 2. 核心架构选型对比

在建模方式上，对比“在既有 `cashflow_schedules` 表上硬扩字段”与“独立 `recurring_bills` + `recurring_bill_occurrences` 双表域”：

| 维度 | 方案 A：扩展 `cashflow_schedules` 单表 | 方案 B：独立 `recurring` 领域双表（推荐） | 说明 |
|:-----|:------:|:------:|:-----|
| **系统复杂度** | ⭐⭐⭐ 3/5 | ⭐⭐⭐⭐ 4/5 | `cashflow_schedules` 仅有 `source_asset_id`/`target_asset_id` 面向收入；硬塞分类、标签、年利率、总期数、本息拆分与还款状态会导致大量空列与条件分支，破坏 `cashflow/entity.h` 单一职责。独立双表与 `dca_plans`/`dca_executions` 模式完全对称。 |
| **运维成本** | ⭐⭐ 2/5 | ⭐⭐⭐⭐ 4/5 | 方案 B 仅新增两张独立表（`V059`），对存量 `cashflow_schedules` 零 `ALTER TABLE` 锁表风险，支持 SQLite/PG 零停机平滑升级与回滚。 |
| **吞吐量** | 单次日历查询 ~40ms | 单次日历查询 ≤ 25ms | 独立复合索引 `(ledger_id, status, next_due_date)` 避免与被动收入全表混扫；500 计划扫描 P99 ≤ 150ms。 |
| **数据一致性** | 中（缺期次幂等表） | **强一致（ACID + 唯一约束）** | `recurring_bill_occurrences` 通过 `UNIQUE(bill_id, period_date)` 与 `idempotency_key` 在数据库层根绝重复扣款与调度重入问题。 |

**结论**：**MUST 采用方案 B**；并在 `GET /api/cashflow/calendar` 聚合读接口中通过 `include_outflows=true` 融合两域数据，对上层日历展示保持统一体验且完全向后兼容。

---

## 3. 数据模型设计（`V059__recurring_bills_and_amortization.sql`）

> 双方言脚本：`backend/sql/migrations/sqlite/V059__recurring_bills_and_amortization.sql` 与 `backend/sql/migrations/postgres/V059__recurring_bills_and_amortization.sql` **MUST** 严格对齐，且同步更新基准 schema 与 `check_migration_versions.sh` 校验。

### 3.1 `recurring_bills`（周期账单与负债计划主表）

| 列名 | SQLite 类型 | PostgreSQL 类型 | 约束与语义 |
| :--- | :--- | :--- | :--- |
| `id` | `INTEGER PRIMARY KEY AUTOINCREMENT` | `BIGSERIAL PRIMARY KEY` | 主键 |
| `user_id` | `INTEGER NOT NULL` | `BIGINT NOT NULL` | `REFERENCES users(id) ON DELETE CASCADE` |
| `ledger_id` | `INTEGER NOT NULL` | `BIGINT NOT NULL` | 账本隔离 ID（与多账本协作一致） |
| `name` | `TEXT NOT NULL` | `VARCHAR(128) NOT NULL` | 账单名（如“招商房贷”“Apple iCloud+”“招行信用卡账单”） |
| `bill_type` | `TEXT NOT NULL` | `VARCHAR(24) NOT NULL` | 枚举：`subscription` \| `recurring_expense` \| `loan` \| `installment` \| `credit_card_bill` |
| `funding_asset_id` | `INTEGER NOT NULL` | `BIGINT NOT NULL` | 付款资金资产 ID（如银行卡/现金钱包，`REFERENCES assets(id)`） |
| `liability_asset_id` | `INTEGER` | `BIGINT` | 目标负债资产 ID（`loan`/`installment`/`credit_card_bill` 必填，须满足 `mf_asset_is_liability`） |
| `category_id` | `INTEGER` | `BIGINT` | 支出/利息/手续费归属分类 ID（`REFERENCES categories(id)`） |
| `tag_ids_json` | `TEXT NOT NULL DEFAULT '[]'` | `TEXT NOT NULL DEFAULT '[]'` | 落账自动附带的标签 ID JSON 数组 |
| `currency` | `TEXT NOT NULL DEFAULT 'CNY'` | `VARCHAR(16) NOT NULL DEFAULT 'CNY'` | 结算币种 |
| `amount` | `DECIMAL(18,4) NOT NULL DEFAULT 0` | `NUMERIC(18,4) NOT NULL DEFAULT 0` | 每期金额（订阅/固定支出为每期费；贷款/分期为初始总本金） |
| `remaining_principal` | `DECIMAL(18,4) NOT NULL DEFAULT 0` | `NUMERIC(18,4) NOT NULL DEFAULT 0` | 贷款/分期当前剩余本金（每次确认/自动入账后原子扣减；存量建档支持显式覆写） |
| `amortization_method` | `TEXT NOT NULL DEFAULT 'none'` | `VARCHAR(24) NOT NULL DEFAULT 'none'` | `none` \| `equal_installment` \| `equal_principal` \| `interest_only` \| `fixed_fee_installment` |
| `annual_rate_pct` | `DECIMAL(10,6) NOT NULL DEFAULT 0` | `NUMERIC(10,6) NOT NULL DEFAULT 0` | 年利率百分比（如 `3.450000` 表示 3.45%）或分期每期费率 |
| `total_periods` | `INTEGER NOT NULL DEFAULT 0` | `INTEGER NOT NULL DEFAULT 0` | 总期数（`0` 表示无限续订） |
| `completed_periods` | `INTEGER NOT NULL DEFAULT 0` | `INTEGER NOT NULL DEFAULT 0` | 已入账期数 |
| `frequency` | `TEXT NOT NULL DEFAULT 'monthly'` | `VARCHAR(24) NOT NULL DEFAULT 'monthly'` | `weekly` \| `biweekly` \| `monthly` \| `quarterly` \| `semi_annual` \| `annual` |
| `day_of_period` | `INTEGER NOT NULL DEFAULT 1` | `INTEGER NOT NULL DEFAULT 1` | 扣款/还款日（周 1–7；月/季/年 1–31，小月自动钳位到月末） |
| `statement_day` | `INTEGER NOT NULL DEFAULT 0` | `INTEGER NOT NULL DEFAULT 0` | 信用卡账单日（仅 `credit_card_bill` 使用，1–31；0 表示未设） |
| `start_date` | `TEXT NOT NULL` | `VARCHAR(16) NOT NULL` | 首期起始日期 `YYYY-MM-DD` |
| `end_date` | `TEXT DEFAULT ''` | `VARCHAR(16) DEFAULT ''` | 截止日期（可选） |
| `next_due_date` | `TEXT NOT NULL` | `VARCHAR(16) NOT NULL` | 下一次待触发到期日 `YYYY-MM-DD` |
| `lead_days` | `INTEGER NOT NULL DEFAULT 3` | `INTEGER NOT NULL DEFAULT 3` | 提前提醒天数（0–30） |
| `auto_post` | `INTEGER NOT NULL DEFAULT 0` | `BOOLEAN NOT NULL DEFAULT false` | `1/true` 到期日自动入账；`0/false` 仅生成 `pending` 待用户确认；`credit_card_bill` 强制为 `false` |
| `status` | `TEXT NOT NULL DEFAULT 'active'` | `VARCHAR(24) NOT NULL DEFAULT 'active'` | `active` \| `paused` \| `completed` \| `archived` |
| `idempotency_key` | `TEXT` | `VARCHAR(128)` | 创建接口幂等键（唯一局部索引 `(user_id, idempotency_key)`） |
| `note` | `TEXT NOT NULL DEFAULT ''` | `TEXT NOT NULL DEFAULT ''` | 备注 |
| `created_at` / `updated_at` | `DATETIME DEFAULT CURRENT_TIMESTAMP` | `TIMESTAMPTZ DEFAULT NOW()` | 审计时间戳 |

**核心索引**：
- `idx_recurring_bills_due` ON `(status, next_due_date)`（调度器每日扫描主路径）
- `idx_recurring_bills_ledger` ON `(user_id, ledger_id, status)`
- `idx_recurring_bills_idem` UNIQUE ON `(user_id, idempotency_key)` WHERE `idempotency_key IS NOT NULL`

### 3.2 `recurring_bill_occurrences`（每期执行与本息明细表）

| 列名 | SQLite 类型 | PostgreSQL 类型 | 约束与语义 |
| :--- | :--- | :--- | :--- |
| `id` | `INTEGER PRIMARY KEY AUTOINCREMENT` | `BIGSERIAL PRIMARY KEY` | 主键 |
| `bill_id` | `INTEGER NOT NULL` | `BIGINT NOT NULL` | `REFERENCES recurring_bills(id) ON DELETE CASCADE` |
| `user_id` | `INTEGER NOT NULL` | `BIGINT NOT NULL` | 归属用户 |
| `ledger_id` | `INTEGER NOT NULL` | `BIGINT NOT NULL` | 归属账本 |
| `period_no` | `INTEGER NOT NULL` | `INTEGER NOT NULL` | 第几期（从 1 递增） |
| `period_date` | `TEXT NOT NULL` | `VARCHAR(16) NOT NULL` | 计划到期日 `YYYY-MM-DD` |
| `principal_amount` | `DECIMAL(18,4) NOT NULL DEFAULT 0` | `NUMERIC(18,4) NOT NULL DEFAULT 0` | 本期本金（订阅为 `0`） |
| `interest_amount` | `DECIMAL(18,4) NOT NULL DEFAULT 0` | `NUMERIC(18,4) NOT NULL DEFAULT 0` | 本期利息 |
| `fee_amount` | `DECIMAL(18,4) NOT NULL DEFAULT 0` | `NUMERIC(18,4) NOT NULL DEFAULT 0` | 本期手续费 / 订阅金额 |
| `total_amount` | `DECIMAL(18,4) NOT NULL` | `NUMERIC(18,4) NOT NULL` | 计划应付总额（`credit_card_bill` 生成时默认预填负债余额绝对值） |
| `actual_amount` | `DECIMAL(18,4) NOT NULL DEFAULT 0` | `NUMERIC(18,4) NOT NULL DEFAULT 0` | 实际落账总额（确认时允许覆盖微调） |
| `status` | `TEXT NOT NULL DEFAULT 'pending'` | `VARCHAR(24) NOT NULL DEFAULT 'pending'` | `pending` \| `confirmed` \| `auto_posted` \| `skipped` |
| `expense_id` | `INTEGER` | `BIGINT` | 关联落账的 `daily_expenses.id`（订阅/利息/手续费） |
| `transfer_id` | `INTEGER` | `BIGINT` | 关联落账的 `transfers.id`（本金偿还/信用卡还款） |
| `idempotency_key` | `TEXT NOT NULL` | `VARCHAR(128) NOT NULL` | 固定格式 `rec:<bill_id>:<period_date>` |
| `last_error` | `TEXT NOT NULL DEFAULT ''` | `TEXT NOT NULL DEFAULT ''` | 自动入账降级为 `pending` 时的失败原因 |
| `executed_at` | `TEXT` | `TIMESTAMPTZ` | 实际确认/自动入账时间 |
| `created_at` / `updated_at` | `DATETIME DEFAULT CURRENT_TIMESTAMP` | `TIMESTAMPTZ DEFAULT NOW()` | 审计时间戳 |

**核心约束**：
- `UNIQUE (bill_id, period_date)`：数据库层强防重，保证调度器任意重试或并发触发绝不产生重复期次。
- **ADR-006 合规要求**：所有金融列查询 **MUST** 使用 `CAST(col AS TEXT)` + `db_get_decimal()` / `db_get_money()` 读取，写入 **MUST** 使用十进制字符串参数绑定，严禁 `REAL` 与 `mf_sql_bind_f64`。

---

## 4. 金融数学核与原子记账语义

### 4.1 128 位定点摊还计算规范（`core/financial/amortization.c`）

1. **等额本息（`equal_installment`）**
   - 设贷款本金 $P_0$（`money_t`）、总期数 $N$、月利率 $r = \text{decimal\_div}(\text{annual\_rate\_pct}, 1200, 12)$。
   - 若 $r = 0$，退化为均分本金 $P_k = \text{round}(P_0 / N, 2)$。
   - 若 $r > 0$，使用 128 位定点快速幂计算 $F = (1 + r)^N$（中间精度 12 位小数，每次乘法截断至 scale 12 防溢出）：
     $$\text{PMT} = \text{round\_half\_up}\left(\frac{P_0 \cdot r \cdot F}{F - 1},\ 2\right)$$
   - 第 $k$ 期（$1 \le k < N$）：$I_k = \text{round\_half\_up}(B_{k-1} \cdot r, 2)$，$P_k = \text{PMT} - I_k$，$B_k = B_{k-1} - P_k$。
   - **尾期调平（$k = N$）**：$I_N = \text{round\_half\_up}(B_{N-1} \cdot r, 2)$，$P_N = B_{N-1}$，$\text{Total}_N = P_N + I_N$，$B_N = 0$。
2. **等额本金（`equal_principal`）**
   - 每期固定本金 $P_{\text{base}} = \text{round\_half\_up}(P_0 / N, 2)$；第 $N$ 期 $P_N = B_{N-1}$；每期利息 $I_k = \text{round\_half\_up}(B_{k-1} \cdot r, 2)$。
3. **先息后本（`interest_only`）**
   - 第 $1 \sim N-1$ 期：$P_k = 0$，$I_k = \text{round\_half\_up}(P_0 \cdot r, 2)$；第 $N$ 期：$P_N = P_0$，$I_N = \text{round\_half\_up}(P_0 \cdot r, 2)$。
4. **固定费率/零息分期（`fixed_fee_installment`）**
   - 每期本金 $P_{\text{base}} = \text{round\_half\_up}(P_0 / N, 2)$（尾期调平），每期手续费 $F_k = \text{round\_half\_up}(P_0 \cdot \text{rate\_pct} / 100, 2)$（零息时为 `0`）。
5. **存量房贷建档双模式**
   - 同时支持传入 `completed_periods`（从初始总本金按期推算剩余本金）与显式传入 `remaining_principal`（十进制字符串）。当显式 `remaining_principal > 0` 时以显式值为准，结合剩余期数 `total_periods - completed_periods` 计算下期本息。

### 4.2 原子落账语义（防重复计支出）

确认或自动入账时，**MUST** 在同一数据库连接与 Savepoint（`sp_rec_post`）内执行，并根据 `bill_type` 区分会计口径：

| `bill_type` | 资金账户变动 | 负债账户变动 | 支出报表影响 | 底层复用用例 |
| :--- | :--- | :--- | :--- | :--- |
| `subscription` / `recurring_expense` | 扣减 `total_amount` | 无 | 计入日常支出（`category_id` + `tags`） | `daily_expense_usecase_create()` |
| `loan` / `installment` | 本金 + 利息/手续费扣减 | 负债余额减少 `principal_amount`（经 `balance.c` 自动符号翻转） | **仅利息与手续费计入支出**；本金走转账，绝不虚增月度消费 | 1) `transfer_usecase_create(funding → liability, principal)`<br>2) 若 `interest + fee > 0`，`daily_expense_usecase_create(funding, interest + fee)` |
| `credit_card_bill` | 扣减还款额 | 信用卡欠款减少还款额 | 不重复计入消费（消费已在刷卡时记录） | `transfer_usecase_create(funding → liability, actual_amount)` |

---

## 5. 调度执行与异常边界（总-图-分）

### 5.1 总（Overview）

每日定时任务 `recurring_bill_tick` 扫描到达提醒窗口（`next_due_date <= today + lead_days`）的活跃账单，生成带唯一键的期次记录。当账单开启 `auto_post=true` 且已到期时在 Savepoint 内执行自动落账；若遇到付款账户被归档、账户级 RBAC 拒绝或校验失败，**MUST** 回滚事务并自动降级为 `pending` 待确认状态同时发送站内告警，防止静默丢账。

### 5.2 图（Sequence Diagram with Exception Branches）

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440',
    'primaryColor': '#81A1C1',
    'primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4',
    'secondaryColor': '#3B4252',
    'secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9',
    'lineColor': '#81A1C1',
    'textColor': '#ECEFF4',
    'mainBkg': '#3B4252',
    'nodeBorder': '#4C566A',
    'clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A',
    'titleColor': '#ECEFF4',
    'edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  }
}}%%
sequenceDiagram
    participant Sched as SchedulerEngine
    participant UC as RecurringUsecase
    participant Amort as AmortizationCore
    participant DB as DBPoolSavepoint
    participant Ledger as ExpenseTransferUC
    participant Notif as NotificationUC

    Sched->>UC: trigger recurring_bill_tick(today)
    UC->>DB: list active bills where next_due_date <= today + lead_days
    loop Each due bill
        UC->>Amort: calc_period_split(bill, period_no)
        Amort-->>UC: principal, interest, fee, total (decimal_t)
        UC->>DB: INSERT OR IGNORE occurrence (bill_id, period_date)
        alt Occurrence already exists
            DB-->>UC: 0 rows affected (idempotent skip)
        else New occurrence & auto_post = false
            DB-->>UC: status = pending
            UC->>Notif: create due_reminder notification
        else New occurrence & auto_post = true & due_date <= today
            UC->>DB: BEGIN SAVEPOINT sp_rec_post
            UC->>Ledger: post principal transfer + interest/fee expense (key=rec:id:date)
            alt Post succeeds
                Ledger-->>UC: transfer_id, expense_id
                UC->>DB: UPDATE occurrence status=auto_posted, advance next_due_date
                UC->>DB: RELEASE SAVEPOINT sp_rec_post
                UC->>Notif: create auto_posted summary notification
            else Funding asset archived / RBAC denied / validation error
                Ledger-->>UC: error code (1002/2001)
                UC->>DB: ROLLBACK TO sp_rec_post
                UC->>DB: keep occurrence status=pending, record last_error
                UC->>Notif: create auto_post_failed alert notification
            end
        end
    end
```

### 5.3 分（Failure & Idempotency Guarantees）

- **调度幂等性**：`INSERT ... ON CONFLICT (bill_id, period_date) DO NOTHING` 保证同一账单同一天无论定时触发、重启补跑还是手动触发，最多生成 1 条期次；`daily_expense` 同时携带 `rec:<bill_id>:<period_date>` 幂等键作为二道防线。
- **单账单失败隔离**：循环内单条账单自动入账失败 **MUST NOT** 中断后续账单处理，仅回滚当前 `sp_rec_post` 并记录 `last_error`。
- **账户余额缺口预警**：扫描完成后额外汇总未来 7 天待付总额，若超过 `funding_asset_id` 当前可用余额（排除被 RBAC 掩码的账户泄露），写入一条 `bill_balance_shortfall` 通知并暴露给主动洞察卡片。

---

## 6. HTTP API 契约规范

> 统一响应信封沿用 `common/response.h`：`{"code": 0, "message": "ok", "data": ...}`；所有写入接口 **MUST** 携带 `X-CSRF-Token` 与 `X-Ledger-Id`（缺省取默认账本）。

### 6.1 `POST /api/recurring-bills`（创建周期账单/贷款计划）

| 要素 | 值 |
| :--- | :--- |
| Method | `POST` |
| Path | `/api/recurring-bills` |
| Auth | Bearer JWT + CSRF + 账本 `editor` 角色 + 关联账户写权限 |
| Idempotency | 幂等（支持 `Idempotency-Key` Header；同 key 重复提交返回原 `id`） |

```json
// Request
{
  "name": "招行公积金+商贷房贷",             // String | 必填 | 1-128 字符
  "bill_type": "loan",                       // String | 必填 | subscription | recurring_expense | loan | installment | credit_card_bill
  "funding_asset_id": 12,                    // Int64  | 必填 | 付款资金资产 ID
  "liability_asset_id": 19,                  // Int64  | 条件必填 | loan/installment/credit_card_bill 必填且为负债类资产
  "category_id": 8,                          // Int64  | 可选 | 消费/利息费用分类 ID
  "tag_ids": [1, 4],                         // Int64[]| 可选 | 自动附带的标签 ID 列表
  "currency": "CNY",                         // String | 可选 | 默认 CNY，3 位 ISO 币种码
  "amount": "1200000.00",                    // String | 必填 | ADR-006 十进制字符串（订阅=每期额，贷款/分期=本金）
  "remaining_principal": "1172540.32",       // String | 可选 | 存量贷款显式当前剩余本金（>0 时优先于 completed_periods 推算）
  "amortization_method": "equal_installment",// String | 可选 | none | equal_installment | equal_principal | interest_only | fixed_fee_installment
  "annual_rate_pct": "3.45",                 // String | 可选 | 年利率(%)，十进制字符串，0-100
  "total_periods": 360,                      // Int    | 条件必填 | 贷款/分期 >= 1；订阅可为 0（无限续订）
  "completed_periods": 12,                   // Int    | 可选 | 存量贷款已还期数，默认 0
  "frequency": "monthly",                    // String | 必填 | weekly | biweekly | monthly | quarterly | semi_annual | annual
  "day_of_period": 20,                       // Int    | 必填 | 1-31（周频 1-7）
  "statement_day": 0,                        // Int    | 可选 | 仅 credit_card_bill 使用（1-31）
  "start_date": "2025-01-20",                // String | 必填 | YYYY-MM-DD
  "lead_days": 3,                            // Int    | 可选 | 提前提醒天数 0-30，默认 3
  "auto_post": false,                        // Bool   | 可选 | 是否到期自动入账（credit_card_bill 强制 false）
  "note": "每月20日自动扣款"                   // String | 可选 | <= 256 字符
}

// Response 200 (Envelope data)
{
  "id": 42,                                  // Int64  | 新建计划 ID
  "next_due_date": "2026-12-20",             // String | 计算出的下期到期日
  "remaining_principal": "1172540.32",       // String | 计算出的当前剩余本金（十进制字符串）
  "next_period_preview": {
    "period_no": 13,                         // Int    | 下期期号
    "principal_amount": "2012.45",           // String | 下期应还本金
    "interest_amount": "3371.05",            // String | 下期应还利息
    "fee_amount": "0.00",                    // String | 下期手续费
    "total_amount": "5383.50"                // String | 下期合计
  }
}
```

### 6.2 `POST /api/recurring-bills/preview-amortization`（无状态 128 位本息试算）

| 要素 | 值 |
| :--- | :--- |
| Method | `POST` |
| Path | `/api/recurring-bills/preview-amortization` |
| Auth | Bearer JWT（任意已登录用户，只读纯计算无持久化） |
| Idempotency | 天然幂等（无副作用） |

```json
// Request
{
  "principal": "1200000.00",                 // String | 必填 | 贷款/分期本金（十进制字符串）
  "amortization_method": "equal_installment",// String | 必填 | equal_installment | equal_principal | interest_only | fixed_fee_installment
  "annual_rate_pct": "3.45",                 // String | 必填 | 年利率(%)或每期费率(%)
  "total_periods": 360,                      // Int    | 必填 | 1-600
  "start_date": "2026-12-20",                // String | 必填 | 首期日期 YYYY-MM-DD
  "frequency": "monthly"                     // String | 可选 | 默认 monthly
}

// Response 200 (Envelope data)
{
  "summary": {
    "principal_total": "1200000.00",         // String | 总本金
    "interest_total": "738060.12",           // String | 总利息
    "fee_total": "0.00",                     // String | 总手续费
    "repayment_total": "1938060.12",         // String | 还款总额
    "first_period_amount": "5383.50",        // String | 首期还款额
    "last_period_amount": "5383.48"          // String | 尾期还款额（含调平）
  },
  "schedule": [                              // Array  | 完整期次明细（<= 600 期）
    {
      "period_no": 1,                        // Int    | 期号
      "due_date": "2026-12-20",              // String | 还款日
      "principal_amount": "1933.50",         // String | 本金
      "interest_amount": "3450.00",          // String | 利息
      "fee_amount": "0.00",                  // String | 手续费
      "total_amount": "5383.50",             // String | 当期合计
      "remaining_principal": "1198066.50"    // String | 期末剩余本金
    }
  ]
}
```

### 6.3 `POST /api/recurring-bills/occurrences/:occ_id/confirm`（确认一期并原子入账）

| 要素 | 值 |
| :--- | :--- |
| Method | `POST` |
| Path | `/api/recurring-bills/occurrences/:occ_id/confirm` |
| Auth | Bearer JWT + CSRF + 账本 `editor` + 关联账户写权限 |
| Idempotency | 幂等（状态非 `pending` 时返回 `1004 conflict`，不重复入账） |

```json
// Request（全部字段可选，留空则严格按计划拆分数额入账）
{
  "actual_date": "2026-12-20",               // String | 可选 | 实际入账日期，默认 period_date
  "actual_principal": "2012.45",             // String | 可选 | 覆写实还本金（如提前还部分本金）
  "actual_interest": "3371.05",              // String | 可选 | 覆写实付利息（如 LPR 重定价微调）
  "actual_fee": "0.00",                      // String | 可选 | 覆写实付手续费/订阅费
  "funding_asset_id": 12,                    // Int64  | 可选 | 临时切换本次扣款账户
  "note": "12月房贷已扣款"                     // String | 可选 | 覆写备注
}

// Response 200 (Envelope data)
{
  "occurrence_id": 108,                      // Int64  | 期次 ID
  "status": "confirmed",                     // String | 状态
  "transfer_id": 904,                        // Int64|null | 生成的本金还款转账 ID
  "expense_id": 2311,                        // Int64|null | 生成的利息/订阅支出 ID
  "remaining_principal": "1170527.87",       // String | 扣减后剩余本金
  "next_due_date": "2027-01-20"              // String | 推进后的下一到期日
}
```

### 6.4 其余端点清单

| Method | Path | Auth | Idempotency | 职责 |
| :--- | :--- | :--- | :--- | :--- |
| `GET` | `/api/recurring-bills` | JWT + `viewer` | 幂等 | 分页查询账单列表（支持 `bill_type` / `status` 筛选） |
| `PUT` | `/api/recurring-bills/:id` | JWT + CSRF + `editor` | 幂等 | 更新账单参数、暂停/恢复状态 |
| `DELETE` | `/api/recurring-bills/:id` | JWT + CSRF + `editor` | 幂等 | 删除或归档账单（已落账的历史 `daily_expense`/`transfer` 保留不删） |
| `GET` | `/api/recurring-bills/pending` | JWT + `viewer` | 幂等 | 获取当前账本全部 `pending` 待确认期次与 7 天缺口汇总 |
| `GET` | `/api/recurring-bills/:id/occurrences` | JWT + `viewer` | 幂等 | 分页查看某计划的历史与待处理期次 |
| `POST` | `/api/recurring-bills/occurrences/:occ_id/skip` | JWT + CSRF + `editor` | 幂等 | 跳过本期并推进 `next_due_date` |
| `GET` | `/api/cashflow/calendar` | JWT + `viewer` | 幂等 | 新增查询参数 `include_outflows=true` 与 `horizon_days=30\|90`，返回 `outflows`、`outflow_projected_total`、`net_projected_total` 与 `shortfall_warnings[]` |

### 6.5 全局错误码、限流与安全边界

| 业务 Code | `error_key` | 含义 | 客户端重试策略 |
| :---: | :--- | :--- | :--- |
| `1001` | `unauthorized` | 未登录或 JWT 过期/已吊销 | 刷新凭证或跳转登录，不盲目重试 |
| `1002` | `bad_request` | 参数非法（金额 ≤ 0、期数越界、非负债资产绑定贷款） | 立刻提示表单错误，修复后重试 |
| `1003` | `not_found` | 计划或期次不存在 / 不属于当前账本 | 刷新列表，不重试 |
| `1004` | `conflict` | 期次已确认/已跳过，或 `Idempotency-Key` 载荷冲突 | 刷新期次状态，不重试 |
| `2001` | `forbidden` | 账本权限不足或目标账户被 RBAC 禁止写入 | 立刻报错，不重试 |
| `429` | `rate_limited` | 触发频控限流 | **指数退避重试**（1s → 2s → 4s，最多 3 次） |
| `500` | `internal_error` | 数据库锁冲突或内部错误 | 携带同一 `Idempotency-Key` 指数退避重试（500ms 起） |

- **限流边界**：复用既有 `rate_limit` 中间件——单 IP 写入 ≤ 60 req/min（突发 100），试算接口 `preview-amortization` 单用户 ≤ 120 req/min，超限返回 HTTP 429 + `Retry-After`。
- **传输与隐私安全**：生产环境 **MUST** 启用 TLS 1.3 + 全链路混合载荷加密（RSA-OAEP + AES-GCM）；当账户在 `account_permissions` 中被配置为 `mask_balance=true` 时，余额缺口预警 **MUST** 仅返回脱敏状态提示，禁止泄漏账户真实余额。

---

## 7. 前端与移动端集成设计

1. **桌面端**
   - `Plans.vue`：在「定投计划」「现金流日历」旁新增第三个 Tab **「周期账单与还款」**，顶部放置待确认横幅（一键确认/微调/跳过待处理账单），表格支持按类型（订阅 / 固定支出 / 房贷 / 分期 / 信用卡）筛选与剩余本金进度条展示。
   - 新增 `RecurringBillDialog.vue`：选择 `loan` / `installment` 时自动调用 `POST /api/recurring-bills/preview-amortization`，在弹窗侧边/折叠区实时展示总利息、月供与本息表，并支持存量房贷手动覆写当前剩余本金。
   - 升级 `CashflowCalendar.vue`：默认开启 `include_outflows=true`，在原有月度日历中区分预期收入与预期账单/还款、底部增加 **30/90 天净现金流与账户余额缺口预警条**。
2. **移动端**
   - `PlansMobile.vue`：对齐新增「账单与还款」分段视图 + 顶部待确认卡片 + 底部确认面板（支持快速覆写实付金额后一键入账）。
   - **i18n 门禁**：所有新增 Vue 组件与 composable **MUST** 100% 使用 `vue-i18n`（同步补齐 `zh-CN` / `en-US` 词条），严禁引入硬编码中文。
3. **AI 与主动洞察联动**
   - 注册只读 AI 工具 `get_recurring_bills` 与写提案工具 `propose_recurring_bill` / `confirm_proposed_recurring_bill`（走既有 Policy 确认流）。
   - 在 `insight` 检测器中新增 **7 天大额账单到期 / 付款账户余额不足** 检测器，自动浮现在 Dashboard 主动洞察卡片。

---

## 8. 实施路线与阶段验证门禁

| 阶段 | 交付内容 | 关键产物（全部 `< 800` 行） | 阶段验收标准 |
| :---: | :--- | :--- | :--- |
| **P1** | 128 位定点摊还数学核 + 单元测试 | `backend/src/core/financial/amortization.{h,c}`<br>`backend/tests/unit/test_amortization.c` | 等额本息/等额本金/先息后本/分期/0 利率/360 期尾期调平全过；金融核心覆盖率维持 `lines≥75 / funcs≥90 / branches≥60` |
| **P2** | `V059` 双方言迁移 + Domain + Repository | `backend/sql/migrations/{sqlite,postgres}/V059__*.sql`<br>`backend/src/domain/recurring/*`<br>`backend/src/infrastructure/repositories/recurring_bill_repo_impl.{h,c}` | `check_migration_versions.sh` & `check_db_contract.sh` 通过；SQLite 单元与 User Purge 测试全过 |
| **P3** | Application 用例 + 原子落账 + Scheduler 钩子 | `backend/src/application/recurring/{commands,dtos,usecases,posting}.{h,c}`<br>`backend/src/core/scheduler/scheduler_report_builder.c` | 确认/自动入账/回滚降级/幂等防重/负债余额扣减单元测试（ASan+UBSan）全绿 |
| **P4** | HTTP 控制器 + 现金流日历双向扩展 + OpenAPI | `backend/src/interfaces/http/controllers/recurring_bill_controller.{h,c}`<br>`backend/src/application/cashflow/usecases.c`<br>`docs/openapi/openapi.yaml` | `check_openapi_contract.sh` & `check_test_manifest.sh` 通过；双引擎 HTTP 集成测试 `test_recurring_bills.sh` 通过 |
| **P5** | AI 工具 + 余额缺口主动洞察检测器 | `backend/src/services/ai/tools/recurring_tool.{h,c}`<br>`backend/src/application/insight/insight_recurring_detector.c` | AI 工具注册单测 + RBAC 掩码不泄漏测试通过 |
| **P6** | 前端 API 类型生成 + 桌面/移动端 UI + i18n | `frontend/src/api/recurring.ts`<br>`frontend/src/components/plans/*`<br>`frontend/src/views/Plans.vue` & `views-mobile/PlansMobile.vue` | `lint` / `format:check` / `typecheck` / `test` / `build` / `build:mobile` 全绿，0 `explicit any`，0 硬编码中文 |
| **P7** | 全量验证与文档同步 | `./scripts/verify.sh`<br>`CHANGELOG.md` / `docs/architecture.md` | 契约门禁、前后端覆盖率门禁与全量回归全绿 |
