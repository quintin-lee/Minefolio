# ADR-002：金融核心采用 128 位定点数而非浮点

- **状态**：已接受
- **日期**：2026-11-30
- **适用范围**：`backend/src/core/financial/`、`backend/src/core/ledger/`、`backend/src/application/{asset,market}/usecases.c`

## 上下文

财务软件中 `0.1 + 0.2 != 0.3` 这类 IEEE 754 误差会直接体现为账目对不上。系统需要：

- 金额、份额、单价、汇率、百分比、盈亏各自有量纲且不可混算；
- 四舍五入模式可审计（会计 HALF_UP、银行家 HALF_EVEN、截断等）；
- 大规模聚合时不累积误差，且溢出必须显式报错而不是静默回绕。

## 决策

1. 以 `decimal_t { decimal_i128_t mantissa; int32_t scale; }` 表示任意定点数，真实值 = `mantissa × 10^-scale`，scale 限制 0~18。
2. 底层 128 位整数原语通过独立头文件双后端抽象（`MINEFOLIO_DECIMAL_USE_INT128`）：支持 `__SIZEOF_INT128__` 的 64 位 GCC/Clang（含 x86_64、AArch64）走原生 `__int128` 路径（`decimal_int128_native.h`）；MSVC 及 32 位目标（ARMv7、i686、wasm32）自动回退到纯 ISO C 2×64 位实现（`decimal_int128_portable.h`），并可通过 `MINEFOLIO_DECIMAL_FORCE_PORTABLE=1` 在 CTest（`test_decimal_portable`）中以 `-Wall -Wextra -Wpedantic -Werror` 持续验证。
3. 乘除先用自实现的 256 位无符号中间量保留完整精度，再一次性舍入回 128 位；所有可能溢出路径返回 `DECIMAL_ERR_*`，不允许 UB。
4. 在 `decimal_t` 之上构造强类型 `money_t` / `quantity_t` / `price_t` / `rate_t` / `percentage_t`，跨币种加减必须显式走汇率，不允许隐式换算。
5. 128 位运算只到 JSON DTO 输出边界才回落 `double`；用例层聚合（资产、行情）与账本/绩效计算全程定点数。
6. 账本引擎以「Transaction 是唯一金融事实」为准，持仓/成本/盈亏由事件重放推导，并提供检查点快照加速重建。
7. **已知边界缺口（2026-12-01 代码复核，详见 [ADR-006](ADR-006-fixed-point-boundary-string-contract.md)）**：128 位定点保证**从定点核心入口开始**，而在「写入命令入口（`create_tx_cmd_t` / `update_tx_cmd_t` 等仍使用 `double` 入参）」与「数据库读取端（部分仓储仍通过 `CAST(... AS REAL)` / `db_get_num()` 转为 `double` 再构造定点数）」两侧边界仍存在 `double` 断点。后续边界收敛须遵守 [ADR-006](ADR-006-fixed-point-boundary-string-contract.md) 确立的「DB 列与命令结构体两侧边界必须以十进制字符串传递、不得经 `double` 中转」契约。

## 后果

**正面**

- 消除二进制浮点误差与跨币种混算漏洞；
- 舍入模式显式、可测试；溢出与非法参数是显式返回值；
- 账本可重建、可自愈，回溯改账能级联失效下游快照。

**负面**

- 64 位 GCC/Clang 走原生 `__int128` 快速路径；MSVC 与 32 位目标走纯 ISO C 2×64 位便携回退，便携路径相对原生路径存在额外软件算术开销，但保持完整语义一致并由 `test_decimal_portable` 在严格 `-Wpedantic -Werror` 下持续回归；
- 除法与格式化比原生 double 慢（微基准见 `docs/benchmarks/BENCHMARK_REPORT.md`），但绝对开销在微秒以下，不构成瓶颈；
- 业务层必须遵守「只在 DTO 边界转 double」的纪律，否则回归测试会捕获；
- 当前交易命令入口（见决策第 6 条）尚未定点化，「消除二进制浮点误差」的收益尚不覆盖写入路径的最外层。

## 替代方案

- **全程 double + epsilon 比较**：实现简单，但财务对账不可接受。
- **第三方 decimal 库（如 decNumber、GMP）**：精度更强但引入外部依赖、ABI 与许可证复杂度，且与强类型量纲模型重复。
- **整数分（最小货币单位）**：对单一法币足够，但无法覆盖 8 位小数加密货币与份额精度。

## 参考

- `backend/src/core/financial/decimal_int128_native.h`（原生 `__int128` 后端）
- `backend/src/core/financial/decimal_int128_portable.h`（纯 ISO C 2×64 位便携回退后端）
- `backend/src/core/financial/decimal_internal.h`、`decimal.c`、`decimal_parse.c`（幂表、256 位中间量与运算引擎）
- `backend/src/core/ledger/ledger_engine.h:10-269`
- `backend/tests/unit/test_core_edges.c`、`test_financial_precision_edge.c`
- [ADR-006：定点金融链路在 DB 列与命令结构体边界强制采用字符串契约](ADR-006-fixed-point-boundary-string-contract.md)
