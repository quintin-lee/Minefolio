# ADR-006：定点金融链路在 DB 列与命令结构体边界强制采用字符串契约

- **状态**：已实施（P0/P1/P2 存量缺口及 `transaction` 命令、`daily_pnl_pct`、`V048` 已于 2026-12-01 全量收敛；其余 6 个写入域 `asset`/`cashflow`/`daily_expense`/`dca`/`market`/`transfer` 命令结构体中的 `double` 回退字段也已全部移除，全面切至纯 `*_str` 字符串契约）
- **日期**：2026-12-01
- **适用范围**：`backend/src/application/*/commands.h`、`backend/src/interfaces/http/controllers/`、`backend/src/application/`、`backend/src/infrastructure/repositories/`、`backend/src/common/{db.h,balance.c}`、`backend/src/core/ledger/`、`backend/src/services/`、`backend/sql/`
- **关联 ADR**：[ADR-002](ADR-002-fixed-point-financial-core.md)（128 位金融核心本身）

## 上下文

[ADR-002](ADR-002-fixed-point-financial-core.md) 确立了金融核心（`core/financial/` 与 `core/ledger/`）使用 128 位 `decimal_t` 的规则，并要求「只在 JSON DTO 输出边界才回落 `double`」。但在 2026-12-01 的代码复核与 `holding_daily_pnl` / V032 精度落地后，发现**定点核心的上下游入口仍存在两类对称缺口**：

1. **写入命令入口缺口（已记入 AGENTS.md 已知缺口）**：`create_tx_cmd_t` / `update_tx_cmd_t` 等应用层命令结构体仍以 `double` 接收金额、单价、份额、手续费与汇率，经 `money_from_double()` / `price_from_double()` / `quantity_from_double()` 转换后才进入定点核心；CSV 导入等入口也是先 `strtod()` 转 `double` 再构造 `decimal_t`。
2. **数据库读写路径缺口**：部分仓储查询通过 `CAST(... AS REAL)`（PostgreSQL 中 `REAL` 为 32 位 IEEE-754 `float4`，仅约 7 位有效十进制数字！）或 `db_get_num()` 将数据库列强转为 `double` 后再调用 `*_from_double(..., 4, ...)`；此外 `db_get_decimal()` 在 SQLite `SQLITE_FLOAT`（`number` 节点）路径也必须经过 `double → snprintf("%.12f")`。而在写回数据库时，多处又把定点数 `*_to_double()` 后以 `snprintf("%.4f"/"%.6f"/"%.8f")` 绑定。

结果是：即使内核是精确的 128 位十进制，输入端与存储读取端的一次 `double` / `REAL` 往返仍会引入二进制表示误差、32 位 `REAL` 有效位截断、或 8 位精度（V032）向 `scale=4` 的静默退化。

## 决策

**核心不变量：定点金融链路在「DB 列 ↔ 仓储层」与「外部入口（HTTP JSON / CSV / AI 工具）↔ 命令结构体」两侧边界，必须全程通过十进制字符串或强类型定点结构体（`decimal_t` / `money_t` / `quantity_t` / `price_t` / `rate_t`）传递，不得经由 `double` / `float` / SQL `REAL` 中转。**

具体分为 5 条约束：

1. **命令结构体与写入入口边界（Write Input Contract）**
   - `application/*/commands.h` 中的财务数值字段（`amount`、`price`、`quantity`、`fee`、`cost_basis`、`net_value`、`current_value`、`unit_cost`、`rate`、`target_*`）应采用十进制字符串或强类型定点数，由定点解析器（`decimal_from_string` / `money_from_string` 等）在边界直接解析；HTTP JSON 同时兼容原生数字与十进制字符串时，须先于驱动/JSON 原始文本层无损取串，新增接口优先接受十进制字符串或以定点类型直接入队。
   - CSV 批量导入与命令行工具禁止先 `strtod()` 转 `double` 再 `*_from_double()`，应直接将文本列送入 `decimal_from_string()` 链路。

2. **数据库读路径边界（DB Read Contract）**
   - 财务数值列（`amount`、`price`、`prev_price`、`price_per_unit`、`quantity`、`fee`、`cost_basis`、`net_value`、`current_value`、`delta`、`rate`、`fx_rate_to_cny` 等）**严禁使用 `CAST(col AS REAL)`**（在 PostgreSQL 下 `REAL` 等价于 32 位 `float4`，9 位及以上有效数字会直接失真）。
   - 为同时兼容 SQLite（原生数字列可能返回 `SQLITE_INTEGER` / `SQLITE_FLOAT` 节点）与 PostgreSQL（`pg_result_to_json` 全量返回 string 节点），需要精确读入定点引擎的 SQL 列必须使用 `CAST(col AS TEXT)`（或确保持久列为 `TEXT`/`NUMERIC`/`DECIMAL` 且经字符串提取），再通过 `common/db.h` 的 `db_get_decimal()` / `db_get_money()` / `db_get_quantity()` / `db_get_price()` / `db_get_rate()` / `db_get_percentage()` 直接从字符串节点解析，**严禁 `db_get_num()` 后再调用 `*_from_double()`**。
   - 长期应审视并收敛 `common/db.h:286-313` 中 `db_get_decimal()` 对 `csilk_json_is_number` 的 `double` 回退路径，确保财务核心查询一律命中 `csilk_json_is_string` 快速无损路径。

3. **数据库写路径边界（DB Write Contract）**
   - 仓储写入接口涉及金融数值时应直接接收强类型定点数或十进制字符串，使用 `money_to_string()`、`quantity_to_string_fixed(..., 8)`、`price_to_string_fixed(..., 8)`、`decimal_to_string()` 序列化后以参数化字符串绑定写入；**严禁 `*_to_double() → snprintf("%.Nf")` 或 `mf_sql_bind_f64()`** 往返落库。
   - Schema 中仍采用 SQLite `REAL` / PostgreSQL `DOUBLE PRECISION` 的金融/汇率列，新迁移应统一采用 `DECIMAL(...)` / `NUMERIC(...)`（PostgreSQL 对 `NUMERIC` 保留精确十进制，配合字符串读出可做到无损）。

4. **中间计算与跨币种汇率换算边界（Compute & FX Contract）**
   - 禁止在拿到 `money_t` / `quantity_t` / `price_t` 后拆成 `double` 做减法、比较、限幅或除法，再转回 `money_t` / `decimal_t`。
   - 跨币种换算因子 `src_to_cny / target_to_cny` 必须先将两边汇率构造为 `decimal_t` / `rate_t`，使用 `decimal_div()` 计算比值，禁止用 `double` 除法再 `decimal_from_double()`。

5. **精度位宽一致性（Precision Parity, V032 Alignment）**
   - 自 V032 将 `quantity` 与 `price_per_unit` 扩至 8 位小数后，任何仍硬编码 `scale = 4`（例如 `quantity_from_double(..., 4, ...)`、`price_from_double(..., 4, ...)` 或 `snprintf("%.4f")`）的定点边界均会静默截断第 5~8 位精度（直接影响加密货币、`quantity` 细粒度份额及高精密基金净值），应统一对齐到 8 位或按领域常量配置。

## 存量 `double` 误差面全量审计（2026-12-01 基线）

> 说明：AI 采样与观测指标（`ai_config` 单价、`ai_trace` 的 `temperature` / `top_p` / `tokens_per_sec` / `cost_usd`）、纯图表/前端展示用的最外层 JSON DTO 输出（`mf_round_to_decimals(..., 2/4)`）不属于会计对账误差源，不列入以下缺陷清单。

### P0 — 即时截断 / 直接引入精度或计算误差（优先关闭）

| 序号 | 位置 | 现状与误差机制 | 严重度 | 状态 |
| :--- | :--- | :--- | :--- | :--- |
| P0-1 | `backend/src/infrastructure/repositories/asset_repo_impl.c:514-541`<br>`backend/src/infrastructure/repositories/market_repo_impl.c:123,162,224-225,248-249`<br>`backend/src/infrastructure/repositories/portfolio_repo_impl.c:465-466,684-685` | SQL 中显式使用 `CAST(price AS REAL)` / `CAST(prev_price AS REAL)` / `CAST(net_value AS REAL)` / `CAST(quantity AS REAL)`。在 PostgreSQL 下 `REAL` 是 **32 位单精度浮点（`float4`，仅 ~7 位有效数字）**，8 位小数或大市值份额在 SQL 层直接被截断；SQLite 下也会强制转为 64 位浮点再回到 `db_get_num()`。 | **高** | ✅ 已关闭（Stage 1，`CAST(... AS TEXT)`） |
| P0-2 | `backend/src/infrastructure/repositories/asset_repo_write.c:475-482` | `mf_asset_repo_find_by_id()` 已用 `db_get_money` 读 `current_value` / `cost_basis`，但同函数内 `quantity` 与 `net_value` 却用 `db_get_num()` + `quantity_from_double(..., 4)` / `price_from_double(..., 4)`，把 V032 8 位小数资产强行经过 `double` 并截断为 4 位。 | **高** | ✅ 已关闭（Stage 1，`db_get_quantity`/`db_get_price`） |
| P0-3 | `backend/src/common/db.h:286-313` | `db_get_decimal()` 遇到 `csilk_json_is_number(v)`（SQLite 对 `REAL`/`DECIMAL` 存储的 `SQLITE_FLOAT` 行）时，从 `double` 通过 `snprintf("%.12f")` 构造 `decimal_t`；若 SQL 侧未 `CAST(... AS TEXT)`，即使上层调用 `db_get_money()`/`db_get_quantity()` 仍会经过 IEEE-754 `double`。 | **高** | ✅ 已关闭（Stage 1/4，`CAST AS TEXT` + `db_get_decimal_str`） |
| P0-4 | `backend/src/infrastructure/repositories/asset_repo_impl.c:356-391` | `asset_update()` 先用 `db_get_num(prev_row, "current_value")` 读出原值，再用 `double` 直接计算差额 `current_value - prev_val` 并用 `fabs(...) > 0.000001` 判定、以 `snprintf("%.6f")` 写入 `asset_balance_logs.delta`，可产生 ±0.01/尾差漂移。 | **高** | ✅ 已关闭（Stage 2/4，`money_sub` + `asset_update_basic_str`） |
| P0-5 | `backend/src/common/balance.c:124-131,166-171`<br>`backend/src/core/ledger/ledger_engine_ops.c:222-258`<br>`backend/src/application/portfolio/usecases.c:211,236-238` | 跨币种折算先做 `double factor = src_r / tgt_r` 浮点除法再转 `decimal_from_double(factor, 6/8)`；`normalize_price_to_currency` 甚至做 `price_to_double(*p) * (r_src / r_dst)` 后再 `price_from_double(..., 4)`，引入双次舍入与 4 位截断。 | **高** | ✅ 已关闭（Stage 2/5a，`decimal_div(..., 8)` + `*_dec`） |
| P0-6 | `backend/src/application/asset/usecases.c:101-110,320-345,435`<br>`backend/src/application/market/usecases.c:152,182,234-236,258,1068-1112`<br>`backend/src/application/dca/usecases.c:372`<br>`backend/src/services/import_service.c:561-562` | `price_from_double(..., 4)` / `quantity_from_double(..., 4)` 硬编码 `scale=4`，而 `ledger_engine` / `transaction_usecases` 已按 8 位运行，导致资产手动创建/编辑、行情同步、定投、CSV 导入等路径对高精份额与加密资产单价截断后 4 位。 | **高** | ✅ 已关闭（Stage 2/3/4，`scale=8` 与字符串直读） |

### P1 — 写入命令、DB 写入与导入入口经 `double` 中转

| 序号 | 位置 | 现状与误差机制 | 严重度 | 状态 |
| :--- | :--- | :--- | :--- | :--- |
| P1-1 | `backend/src/application/transaction/commands.h:16-19,40-43`<br>`backend/src/application/asset/commands.h:16-23,37-47`<br>`backend/src/application/transfer/commands.h:17`<br>`backend/src/application/daily_expense/commands.h:19,36`<br>`backend/src/application/dca/commands.h:21-23,40-42,54-55`<br>`backend/src/application/cashflow/commands.h:15,30,39`<br>`backend/src/application/market/commands.h:26` | 7 个业务域的命令结构体全部使用 `double` 承载财务入参。HTTP 控制器先通过 `db_get_num(body, ...)` 解析为 `double`，用例层再转定点数，写入链路最外层存在二进制浮点表示误差。 | **中高** | ✅ 已关闭（Stage 4，`*_str` 边界字段 + `db_get_decimal_str`） |
| P1-2 | `backend/src/services/import_service.c:540-562,861`<br>`backend/src/services/ai/tools/batch_tool.c:799`<br>`backend/src/services/ai/tools/expense_tool.c:384` | CSV 导入已有原始十进制文本（`amount_s` / `price_s` / `qty_s` / `fee_s`），却调用 `strtod()` 转成 `double` 再调用 `money_from_double()` / `price_from_double()` / `quantity_from_double()`；AI 工具侧同样通过 `db_get_num` → `money_from_double` 落账。 | **中** | ✅ 已关闭（Stage 3，`decimal_from_string` 与 `db_get_money`） |
| P1-3 | `backend/src/infrastructure/repositories/portfolio_repo_impl.c:519-597`（及 `portfolio/usecases.c:860-894` `persist_daily_pnl_row`）<br>`asset_repo_impl.c:262-265,353,470`、`asset_repo_write.c:64-66`<br>`market_repo_impl.c:20,50-51,91,200,389-390`<br>`cashflow_repo_impl.c:278,340`、`dca_repo_impl.c:324-326,388-390,517,661-663`<br>`daily_expense_repo_impl.c:399,483`、`ai_repo_impl.c:143,301-302,371`、`budget_repo_impl.c:16` | 多处写库路径已经持有 `money_t` / `price_t` / `quantity_t`（或上游已有精确值），却先调用 `*_to_double()` 再用 `snprintf("%.2f"/"%.4f"/"%.6f"/"%.8f")` 或 `mf_sql_bind_f64()` 绑定，尤其 `persist_daily_pnl_row()` 将 `decimal` 结果以 `double` 传参后再存回 `holding_daily_pnl`。 | **中** | ✅ 已关闭（Stage 3/4，仓储侧零 `mf_sql_bind_f64`） |
| P1-4 | `backend/sql/migration.sql:118,290-291,492-498,894-895`<br>`backend/sql/migration_postgres.sql:90,345-347,363-366,387,451,464,476-482,538,881-882` | 部分金融/汇率辅助列仍定义为 `REAL`（SQLite）或 `DOUBLE PRECISION`（PostgreSQL），尤其是 PostgreSQL `exchange_rates.rate`、`transactions.fx_rate_to_cny`、`asset_price_history.price`、`dca_*`、`cashflow_schedules`、`budgets` 与 `savings_goals` 列类型本身即为二进制浮点。 | **中** | ✅ 已关闭（Stage 5b，`V047` PG `NUMERIC` 扩宽） |

### P2 — 可避免的中间往返、报表局部算术与进程内汇率存储

| 序号 | 位置 | 现状与误差机制 | 严重度 | 状态 |
| :--- | :--- | :--- | :--- | :--- |
| P2-1 | `backend/src/services/report/report_asset_trend.c:221-227,250` | 倒推净值已在 `money_t unwound_m` 上完成，仅为 clamp `< 0` 却执行 `double unwound_val = money_to_double(unwound_m) → money_from_double(...)` 往返；`:250` 溢出分支回退到 `double` 减法。 | **低中** | ✅ 已关闭（Stage 2） |
| P2-2 | `backend/src/services/report/report_expense_service.c:222-229` | 分类占比使用 `double amt_d / denom * 100.0` 而非定点数 `percentage_calc()`（同文件后半段第 698、857 行已使用 `percentage_calc()`）。 | **低** | ✅ 已关闭（Stage 2） |
| P2-3 | `backend/src/services/market/exchange_rate_service.c:170-254`（及 `balance.c:52-75`、`portfolio/usecases.c:104-109,865-875,1180-1197`） | 内存汇率表 `g_rates[].rate_to_cny` 与接口均返回 `double`，再在调用侧 `decimal_from_double(rate, 6)` / `rate_from_double(rate, 6, ...)` 转回定点；且 `portfolio_usecase_get_daily_pnl_history` 读取 `holding_daily_pnl` 时先 `db_get_num` 再 `money_from_double`。 | **低中** | ✅ 已关闭（Stage 1/5a，`rate_dec` + `*_dec` + `db_get_decimal`） |
| P2-4 | `backend/src/application/asset/usecases.c:307-345`<br>`backend/src/application/dca/usecases.c:354-374`<br>`backend/src/application/transfer/usecases.c:98-157` | 用例内部从查询 JSON 读出 `db_get_num()` 后做参数选择/运算，再调用 `*_from_double()` 进入 `balance_apply_delta_m()` 或 `ledger_apply_tx()`；其中 `asset_usecase_update` 计算 `uc_total` 后转为 `new_cost = money_to_double(uc_total)`。 | **低中** | ✅ 已关闭（Stage 2/4） |

## 分阶段收敛路线（已于 2026-12-01 完成）

1. **阶段 A（消除 P0 读截断 — 已完成）**：
   - 将所有 SQLite/PG 财务查询中的 `CAST(... AS REAL)` 替换为 `CAST(... AS TEXT)`（PG 同时避免 `REAL` 32 位截断）；
   - 将 `mf_asset_repo_find_by_id`、`asset_update` 差额计算、`report_asset_trend.c:221`、`portfolio_usecase_get_daily_pnl_history` 全部改用 `db_get_decimal` / `db_get_money` / `db_get_quantity` / `db_get_price` + 纯定点比较；
   - 统一各入口 `price_from_double` / `quantity_from_double` 的 `scale` 从 4 提升为 8，修正 `balance.c` / `ledger_engine_ops.c` 交叉汇率用 `decimal_div`。
2. **阶段 B（打通字符串写库与导入无损 — 已完成）**：
   - 改造 `import_service.c` 直接对 CSV 字符串列调用 `decimal_from_string()`；
   - 将 `portfolio_repo_upsert_daily_pnl` 及各仓储写接口参数改为定点数或通过 `*_to_string_fixed(..., 8)` 序列化，彻底移除仓储写库链路中的 `mf_sql_bind_f64`。
3. **阶段 C（关闭命令结构体、外汇与 Schema 浮点边界 — 已完成）**：
   - 已从全部 7 个写入业务域（`transaction`、`asset`、`cashflow`、`daily_expense`、`dca`、`market`、`transfer`）的 `commands.h` 移除 `double` 财务回退字段，统一强制使用无损 `*_str` 十进制字符串入参（`db_get_decimal_str` + `mf_parse_*_str`）；
   - 通过 `V047__decimal_precision_column_alignment.sql` 与 `V048__holding_daily_pnl_pct_numeric.sql` 将 PostgreSQL 金融/汇率与 `holding_daily_pnl.daily_pnl_pct` 收口为 `NUMERIC(28,8)` / `NUMERIC(20,4)` / `NUMERIC(18,6)` / `NUMERIC(18,4)`，`exchange_rate_service` 内部改用 `rate_dec` 与 `*_dec` 查询接口，`holding_daily_pnl` 采用 `percentage_t`，并在 `test_financial_precision_edge.c` 固化跨币种与字符串边界回归用例。

## 后果

**正面**

- 把原本分散在写入端、数据库读端、写回端和跨币种折算端的 `double` 断点收敛为统一契约，消除「内核 128 位但边界偷跑浮点」的认知与审计盲区。
- 明确禁止 `CAST(... AS REAL)`，直接阻断 PostgreSQL 下 32 位 `float4` 对 8 位小数价格/份额的静默截断风险。

**负面 / 成本**

- 命令结构体重构与全量仓储字符串绑定改造涉及较多既有单测构造体调整，需分阶段推进以控制回归范围。
- SQL 查询增加 `CAST(col AS TEXT)` 后需确保不在 `WHERE` / `ORDER BY` 索引列上破坏索引使用（仅用于 `SELECT` 输出列表）。

## 替代方案

- **维持现有 `double` 命令与 `REAL` 读路径、依赖末尾四舍五入掩盖**：在法币两位小数低额场景下可勉强通过容差测试，但无法保障 8 位小数加密货币、高单价跨币种大额对账与长期账本重放一致性，违背 [ADR-002](ADR-002-fixed-point-financial-core.md) 初衷。

## 参考

- [ADR-002：金融核心采用 128 位定点数而非浮点](ADR-002-fixed-point-financial-core.md)
- `AGENTS.md`（Financial Precision — 128-bit Decimal at Use-Case Boundary）
- `backend/src/common/db.h`（`db_get_decimal` / `db_get_money` / `db_get_quantity` / `db_get_price` / `db_get_rate`）
- `docs/code-review-2026-12-01.md`
