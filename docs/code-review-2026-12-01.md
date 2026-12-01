# Minefolio 完整代码评价（2026-12-01）

> 范围：`master` 分支 HEAD `4ceb5bc3`（v1.5.1），覆盖 C23 后端、Vue 3 前端、Capacitor 移动端、Node IM 网关、CI/部署配置与核心文档。本次为只读分析，未改动任何生产代码。

## 1. 总体定位

Minefolio 是**超出"个人记账"量级的自托管全资产/投资追踪系统**：C23 原生后端（csilk 框架）+ Vue 3 桌面端 + Capacitor/sql.js WASM 离线移动端 + Node IM 网关。工程化程度在个人项目中属于罕见的高水平——具备 DDD 分层、128 位定点金融核心、事件溯源账本引擎、双引擎数据库迁移、完整 CI（ASan/UBSan/覆盖率门禁）。

## 2. 验证结果（实际运行）

| 检查项 | 结果 |
| --- | --- |
| 后端 CTest 单元测试 | **100/100 通过**（15s，内存隔离运行） |
| 前端 Vitest 单元测试 | **581/581 通过** |
| 网关 Node 测试 | **71/71 通过** |
| 前端 lint + format + 桌面/移动端严格类型构建 | **全部通过** |
| DB 契约检查 / 迁移双方言对齐门禁 | **通过** |

说明：首次全量并行跑 Vitest 时 `tests/mobile-parity-p0-p1.spec.ts` 有一例（"DailyExpensesMobile filters both online list and offline local SQLite"）偶发失败；单独运行该文件 6/6 通过、完整复跑 581/581 通过，判定为并行时序 flaky，非逻辑缺陷。

## 3. 主要优点

1. **架构真实落地**：`domain/` 层经 grep 确认零上向依赖（无 application/infrastructure/services 引用、无裸 DB 调用）；账本写入路径 `backend/src/core/ledger/ledger_engine.c:579` 的 `ledger_apply_tx` 在一个保存点内原子完成 upsert → 持仓 → FIFO lot → 费用子行 → 余额 → 快照失效，任一步失败整体回滚，"Transaction 是唯一金融事实"的自愈模型扎实。
2. **金融核心严谨**：`backend/src/core/financial/decimal.c` 自研 256 位中间量完成精确乘除、六种舍入模式、INT128_MIN 边界特判，溢出路径返回错误码而非 UB。核心金融/账本覆盖率门禁（行 ≥ 75% / 函数 ≥ 90% / 分支 ≥ 60%）显著高于整体门禁。
3. **事件溯源与自愈**：`ledger_snapshots` 检查点（V020）支持增量重建，回溯改账级联失效下游快照；交易落库固化 Point-in-Time 汇率，历史估值不随今日牌价漂移。
4. **安全门禁到位**：Secret Provider 对弱口令主动熔断、JWT 版本号即时吊销、RSA-OAEP 口令加密、离线库 AES-256-GCM 非导出密钥、生产启动硬校验、AN 网关只读工具白名单。
5. **CI 与质量工程**：`backend / backend-postgres / backend-asan / backend-coverage / gateway / frontend / docker / android / ios` 多作业并行，含 ASan+UBSan、gcovr 覆盖率阈值、Playwright E2E、镜像冒烟测试。

## 4. 主要问题（按优先级）

### P0 — 精度声明与实现存在落差（已同步修正文档）

README/AGENTS.md 曾宣称"全程 128 位 / 彻底消除浮点误差"，但交易写入命令结构体 `backend/src/application/transaction/commands.h` 的 `create_tx_cmd_t` / `update_tx_cmd_t` 中 `amount` / `price` / `quantity` / `fee` 均为 `double`，在 `application/transaction/usecases.c` 中经 `money_from_double()` 转换后才进入定点核心。即精度保证从定点核心入口起算，HTTP 请求到命令结构体这一段仍存在二进制浮点表示误差。文档已修订；代码层面的彻底关闭需将命令字段改为定点数或十进制字符串入参。

### P1 — 自定"单文件 < 800 行"约束无门禁且被大面积违反

AGENTS.md 强制手写源码单文件严格小于 800 行，但实测约 32 个手写文件超限（不含自动生成的 `sql-wasm-base64.ts`），最严重的包括：

| 文件 | 行数 |
| --- | --- |
| `backend/src/application/portfolio/usecases.c` | 1419 |
| `backend/src/core/financial/decimal.c` | 1355 |
| `backend/src/application/market/usecases.c` | 1318 |
| `backend/src/application/asset/usecases.c` | 1007 |
| `frontend/src/types/index.ts` | 1003 |
| `backend/src/application/transaction/usecases.c` | 1003 |

该约束无 CI 检查兜底。建议加 CI 行数门禁并分批拆分存量文件。AGENTS.md 已补充现状说明。

### P2 — 汇率引擎单实例假设

`backend/src/services/market/exchange_rate_service.c` 的 `g_rates[]` 为进程内静态表，多副本部署时各实例内存表可能不一致，导致同一资产在不同实例估值分歧。AGENTS.md 已列出三个方向（读路径优先查 history / 行锁单写者仲裁 / 明确标注单实例），均未落地；当前 `docker-compose.yml` 为单后端实例部署，与假设一致。扩容前必须实施（a）或（b）。

### P3 — 离线同步缺少幂等键

`backend/src/core/ledger/ledger_types.h` 预留 `idempotency_key` 字段但全仓未使用；`frontend/src/sync/SyncEngine.ts` 的 `pushLocal()` 在 create 请求服务端已落库但响应丢失时重试会造成重复入账。长期方案是为队列项生成稳定客户端幂等键并在服务端写入端点校验去重。AGENTS.md 已补充缺口说明。

### P3 — 前端测试偶发 flaky

`tests/mobile-parity-p0-p1.spec.ts` 在全量并行运行时偶发单例失败，单独运行/完整复跑均通过。建议限制 Vitest 并发或对离线分支使用确定性等待。

## 5. 结论

架构、正确性、测试、安全、CI 均达到生产级个人项目的上上限，账本引擎与金融核心是真正的亮点。主要短板集中在**"对外声明精度"与"入口仍用 double"的落差**，以及**自定的 800 行约束未被门禁兜住**。这两点是长期可信度与可维护性的关键，建议优先修正。

## 6. 本次同步修订的文档

- `README.md`：精度声明改为"定点核心内消除浮点误差"，并补充交易命令入口仍为 `double` 的边界说明。
- `AGENTS.md`：精度段落补充已知边界缺口；800 行约束补充现状；Market/FX 段落补充复核结论；移动端离线读取段落补充幂等性缺口。
- `docs/architecture.md`：修正绝对化精度表述，补充边界说明。
- `docs/financial-core-architecture.md`：§1 增加精度边界说明，API 兼容性段落同步修订。
- `docs/adr/ADR-002-fixed-point-financial-core.md`：决策第 6 条记录边界缺口，后果段落补充对应负面影响。
