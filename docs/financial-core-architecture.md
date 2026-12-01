# Minefolio Financial Core 金融数值系统架构设计与重构报告

## 1. 架构总览 (Architecture Overview)

为了解决 IEEE 754 二进制浮点数（`double` / `float`）在金融计价、加权平均成本核算、跨币种外汇折算与多轮持仓买卖中引起的累积舍入误差（如 `0.1 + 0.2 != 0.3`、`19.99 * 100 = 1998.99999...`），Minefolio 建立了独立、高复用、类型安全的 **Financial Core** 金融数值系统。

> **精度边界说明（2026-12-01 代码复核）**：定点保证覆盖**进入金融核心之后**的聚合、账本、持仓与绩效计算，JSON DTO 输出边界为唯一的 `double` 回落点。但交易创建/更新命令（`backend/src/application/transaction/commands.h` 的 `create_tx_cmd_t` / `update_tx_cmd_t`）的 `amount` / `price` / `quantity` / `fee` 字段目前仍是 `double` 入参，经 `money_from_double()` 转换后才进入定点核心。因此从 HTTP 请求到命令结构体这一段入口边界仍存在二进制浮点表示误差，不能表述为「全链路彻底消除浮点误差」。关闭该缺口需将命令字段改为定点数或十进制字符串入参。

### 目录结构

```text
backend/src/core/financial/
├── currency.h / currency.c     # ISO 4217 货币定义、精度规范与合法性校验
├── decimal.h / decimal.c       # 128 位定点数算术核心引擎（加减乘除、银行家舍入等6种舍入模式）
├── money.h / money.c           # 货币绑定金额领域强类型（跨币种防混淆与安全比对）
├── quantity.h / quantity.c     # 标的资产份额与数量模型（支持高达 8~12 位微小数）
├── price.h / price.c           # 单位净值/价格模型与量价转换量纲算子
├── rate.h / rate.c             # 汇率/费率模型、求逆与三角套汇链式合成
└── percentage.h / percentage.c # 百分比率模型、收益率与权重计算
```

---

## 2. 强类型金融领域模型设计

```
           +-------------------------------------------------------+
           |                 128-bit Decimal Core                  |
           |        (mantissa: __int128_t, scale: int32_t)         |
           +-------------------------------------------------------+
                                      ▲
                                      |
         +----------------------------+----------------------------+
         |                            |                            |
  +--------------+             +--------------+             +--------------+
  |   money_t    |             |  quantity_t  |             |   price_t    |
  |  (amount,    |             |   (units)    |             | (unit_price, |
  |   currency)  |             +--------------+             |   currency)  |
  +--------------+                    ▲                     +--------------+
         ▲                            |                            ▲
         |     price * quantity       |      money / quantity      |
         +============================+============================+
         |     money / price                                       |
         +=========================================================+
```

### 2.1 核心数据结构

#### 1. `decimal_t` (高精度定点数)
```c
typedef struct {
    __int128_t mantissa; // 128 位带符号整数尾数（支持高达 38 位有效数字）
    int32_t    scale;    // 小数位数 (0 <= scale <= 18)
} decimal_t;
```
* **算术操作**：`decimal_add`, `decimal_sub`, `decimal_mul`, `decimal_div`
* **舍入模式**：`ROUND_HALF_UP`（四舍五入）、`ROUND_HALF_EVEN`（银行家舍入）、`ROUND_DOWN`（向零截断）、`ROUND_UP`、`ROUND_CEIL`、`ROUND_FLOOR`
* **错误防护**：`DECIMAL_ERR_DIV_BY_ZERO`, `DECIMAL_ERR_OVERFLOW`, `DECIMAL_ERR_INVALID_ARG`, `DECIMAL_ERR_PARSE`

#### 2. `money_t` (货币金额)
```c
typedef struct {
    decimal_t  amount;
    currency_t currency;
} money_t;
```
* 跨币种直接相加减自动拦截并返回 `DECIMAL_ERR_INVALID_ARG`，杜绝币种混淆漏洞。

#### 3. 量纲转换算子 (Dimensional Operators)
* $\text{Price} \times \text{Quantity} = \text{Money}$ (`price_times_quantity`)
* $\text{Money} \div \text{Quantity} = \text{Price}$ (`money_div_quantity`)
* $\text{Money} \div \text{Price} = \text{Quantity}$ (`money_div_price`)
* $\text{Money} \times \text{Rate} = \text{Converted Money}$ (`rate_convert_money`)
* $\text{Money} \times \text{Percentage} = \text{Money}$ (`percentage_apply`)
* $(\text{Part} \div \text{Whole}) \times 100 = \text{Percentage}$ (`percentage_calc`)

---

## 3. 模块迁移与覆盖情况

1. **底层数据访问层 (`common/db.h`)**：
   * 新增 `db_get_decimal`, `db_get_money`, `db_get_quantity`, `db_get_price`, `db_get_rate`, `db_get_percentage` 工具方法，优先按高精度字符串解析，避免浮点截断。
2. **核心资金与持仓层 (`common/balance.h` / `common/balance.c`)**：
   * `balance_apply_delta_m`：负债方向符号翻转及原子加减全量基于 `money_t` 执行。
   * `apply_position_fc` & `rollback_position_fc`：买入加权成本均摊、卖出成本核减、单位净值更新全量基于 `quantity_t`, `money_t`, `price_t` 定点数执行。
3. **交易类型推导层 (`common/tx_types.h` / `common/tx_types.c`)**：
   * `tx_delta_m` & `tx_effective_ldelta_m`：完全由 Financial Core 驱动。
4. **实体模型（`domain/*/entity.h`）**：
   * 早期 `backend/src/models/` 下的表映射结构体属 defined-but-unused 的遗留副本，现已移除；强类型实体与定点字段改由 DDD 领域层承载（`domain/*/{entity,repository}.h`），仓储直接返回 `csilk_json_t*`，无独立 model 转换层。字段口径示例：
   * `daily_expense` (`money_t amount`, `currency_t currency`)
   * `asset` (`money_t current_value`, `money_t cost_basis`, `quantity_t quantity`, `price_t net_value`)
   * `transaction` (`money_t amount`, `price_t price_per_unit`, `quantity_t quantity`, `currency_t currency`)
   * `transfer` (`money_t amount`, `currency_t currency`)
5. **外汇与服务层 (`services/market/exchange_rate_service.c`, `services/report_asset_service.c`, `services/dca_service.c`)**：
   * 多币种分桶汇总与外汇双因子归因损益（标的价格盈亏 vs 纯汇率损益）采用 `rate_t`, `money_t`, `percentage_t` 无误差核算。
   * 外汇汇率安全查询语义：`exchange_rate_get_to_cny_safe()` 对未知币种返回 `-1`；原 `exchange_rate_get_to_cny()` 在 1.0 回退时输出 `[WARN]` 日志，杜绝静默吞掉汇率配置缺失。
   * Point-in-Time 历史汇率（V020）：`exchange_rate_get_historical_or_latest()` 取交易日期当日（`rate_date <= sample_date` 的最近一条）`exchange_rate_history` 快照、无则回退 `exchange_rate_get_to_cny()` 当前值；交易写入路径把该值固化到 `transactions.fx_rate_to_cny`，历史资产趋势评估按当日汇率折算而非当前汇率。
6. **应用用例层 128 位化 (`application/asset/usecases.c`, `application/market/usecases.c`)**：
   * 资产与行情用例的聚合/算术全程在 `decimal_t`（128 位）内完成，仅在 JSON DTO 边界经 `mf_round_to_decimals()` 转 double 输出；`test_financial_precision_edge` 钉住回归。
7. **投资绩效与持仓对齐 (`application/portfolio/usecases.c`, `domain/portfolio/rules.c`)**：
   * 彻底移除 `portfolio_usecase_get_performance` 中的静态 `trackers[256]` 限制，改为根据交易流数量动态分配。
   * 交易绩效计算（均价、成本扣除、已实现盈亏）全面重构为 Financial Core 定点数 (`money_t`, `quantity_t`, `price_t`, `decimal_t`)，与持仓规则对齐。
   * 仓储层 `mf_portfolio_repo_get_trade_events` 严格过滤 `parent_tx_id IS NULL OR parent_tx_id = 0` 手续费子行。
   * 引入 `mf_round_to_decimals()` 工具规范化输出端浮点 DTO（数量 4 位、金额 2 位；V032 扩展底层数值列精度），消除 JSON 输出的 IEEE 754 尾部毛刺。
8. **投资持仓批次与成本方法 (`V021__asset_cost_method_and_lots.sql`, `transaction_lot_repo_impl.c`)**：
   * 在加权均价法外支持 FIFO 持仓批次（`transaction_lots`）核算，由 `test_transaction_lots` 与 `test_cost_basis_fifo` 单元测试覆盖验证。

---

## 4. 测试与验证报告

### 单元测试集 (Unit Tests)
已全面集成至 CMake 与 CTest（`ctest --test-dir backend/build`）：

| 测试套件 | 覆盖功能 | 状态 |
| :--- | :--- | :---: |
| `test_currency` | 币种代码大写归一化、标准小数精度、相等性及未知校验 | ✅ 100% PASS |
| `test_decimal` | 128 位加减乘除、零除拦截、0.1+0.2==0.3 精确比对、6大舍入模式、极大/微小极值 | ✅ 100% PASS |
| `test_money` | 同币种加减、跨币种加减拦截、币种规格化舍入、正负比对 | ✅ 100% PASS |
| `test_quantity` | 份额加减、加密货币 8 位微份额运算 | ✅ 100% PASS |
| `test_price` | 量价乘除量纲转换、单价推导 | ✅ 100% PASS |
| `test_rate` | 外汇金额折算、反向汇率求逆、三角套汇链式合成、百分比税费与收益率提取 | ✅ 100% PASS |
| `test_pnl` | 连续多次加仓、加权均价核算、部分减仓、分红摊薄、浮动盈亏精确验证 | ✅ 100% PASS |
| `test_fx` | 境外外币资产投资回报之「标的价格涨跌」与「纯汇率波动损益」数学恒等式验证 | ✅ 100% PASS |
| `test_fx_semantics` | 外汇汇率未知币种严格报错与回退告警语义、Point-in-Time 历史汇率取值（V020）测试 | ✅ 100% PASS |
| `test_portfolio_pnl_alignment` | 投资组合交易事件定点重放、手续费摊销与已实现/浮动盈亏一致性测试 | ✅ 100% PASS |
| `test_transaction_lots` / `test_cost_basis_fifo` | 持仓批次拆合、FIFO 先进先出成本核减与实现收益测试 | ✅ 100% PASS |
| `test_financial_precision_edge` | 资产/行情用例 128 位 decimal 聚合边界与浮点回归拦截 | ✅ 100% PASS |

### 集成测试套件 (Integration Tests)
* `test_link.sh` (含 244 个断言，含账户维度、工作流、备份、Skills 闭环)：核心业务集成测试
* `test_ledgers.sh`、`test_2fa.sh`、`test_dca_cashflow.sh`、`test_ai_trace.sh`、`test_market_sync.sh`、`test_fx_oauth.sh`、`test_report_isolation.sh` 等双引擎（SQLite / PostgreSQL）专项回归套件
* **前端全量编译与类型检查** (`vue-tsc -b && vite build`)：零错误通过

---

## 5. API 协议与向后兼容性 (API Compatibility)

* **HTTP JSON 协议层**：维持既有 RESTful API 与响应封套，金额字段在对外输出时通过定点格式化保证精确无浮点噪声（如 `19.99` 而非 `19.989999999`）；输入侧的 amount/price/quantity/fee 当前经 `double` 命令字段进入（见第 1 节精度边界说明），待后续定点化；
* **内部兼容包装器**：保留了 `balance_apply_delta`、`apply_position`、`rollback_position`、`tx_delta`、`exchange_rate_convert` 等 `double` 入参兼容签名，其底层直接转调 Financial Core 定点数核心引擎，兼顾了渐进式迁移的平滑性与计算过程的绝对精确性。
