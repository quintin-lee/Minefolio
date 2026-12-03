# Repository Guidelines

> 本文件是「每次都必须遵守」的全局规则与索引。改动前按区域读取配套文件：
>
> - [`backend/AGENTS.md`](backend/AGENTS.md) — DDD 分层、C 约定、DB/迁移、AI Runtime、后端测试
> - [`frontend/AGENTS.md`](frontend/AGENTS.md) — Vue/移动端、离线同步、前端测试
> - [`CONTRIBUTING.md`](CONTRIBUTING.md) — 提交规范与提交前检查清单
> - [`docs/architecture.md`](docs/architecture.md)、[`docs/adr/`](docs/adr/) — 架构与表结构
> - [`docs/ops/cli-tools.md`](docs/ops/cli-tools.md) — `reset-password` / `delete-user` 运维工具

## Project Overview

Minefolio is a self-hosted personal finance and investment tracker. It supports multiple account types (cash, bank, credit card, loan), tracks investment positions (stocks, funds, bonds, crypto) with full cost-basis and PnL reporting, and offers AI-powered chat. The backend is C23 using the csilk HTTP framework with SQLite or PostgreSQL; the frontend is Vue 3 + TypeScript served as a SPA. A Capacitor-based mobile build uses sql.js WASM for fully offline operation.

## Repository Map

| Path | Purpose |
|------|---------|
| `backend/src/main.c` | Entry point: DB init, migrations, middleware stack, route registration, static serve |
| `backend/CMakeLists.txt` | C23 build with shared `minefolio_core` static library + CTest targets; `-DMINEFOLIO_COVERAGE=ON` enables gcov |
| `backend/src/interfaces/http/controllers/` | Thin HTTP handlers (`register_*_routes(app)`); `main.c` includes only these |
| `backend/src/application/` | Use case orchestration, zero naked SQL |
| `backend/src/domain/` | Entities, repository contracts, business rules (pure, no external deps) |
| `backend/src/infrastructure/repositories/` | `*_repo_impl.c` — all domain persistence SQL |
| `backend/src/infrastructure/database/` | DB abstraction + SQLite/PostgreSQL adapters |
| `backend/src/core/financial/` | Fixed-point arithmetic: money, decimal, quantity, price, rate, pnl |
| `backend/src/core/ledger/` | Ledger engine: replay, rebuild, checkpoint |
| `backend/src/services/ai/` | Unified AI Runtime: session, context, model, tool, workflow, policy, trace, memory |
| `backend/src/common/` | `db.h`, `sql_builder.h`, `balance.h`, `response.h`, `ctx.h`, `tx_types.h`, `jwt.h`, `user_purge.h`, `ledger_utils.h` |
| `backend/src/config/` | DSN config, RSA key manager, Secret Provider |
| `backend/tools/` | Standalone ops binaries (`reset-password.c`, `delete-user.c`) |
| `backend/sql/migrations/{sqlite,postgres}/` | Flyway-style `V<num>__<name>.sql` (use `scripts/check_migration_versions.sh`) |
| `backend/tests/` | CTest targets + integration scripts (see `tests/README.md`) |
| `gateway/` | IM bot gateway (QQ OneBot / WeChat → `/api/im/*`) |
| `frontend/src/main.ts` / `main-mobile.ts` | Desktop / mobile entries |
| `frontend/src/api/` | One file per domain, wraps `utils/http.ts` |
| `frontend/src/stores/` | Pinia: `auth`, `category`, `chat`, `display-settings`, `ledger`, `market`, `sync`, `theme` |
| `frontend/src/views/` / `views-mobile/` | Desktop / mobile pages |
| `frontend/src/db/` | sql.js offline schema (mobile) |
| `frontend/src/utils/http.ts` / `format.ts` | Axios wrapper (JWT + CSRF); `localToday()` / `localThisMonth()` |
| `frontend/android/app/build.gradle` | Android signing, `versionCode`/`versionName` |
| `Dockerfile` / `docker-compose.yml` | Multi-stage build; nginx proxy on :80 |
| `scripts/` | `dev.sh` (local dev), `build.sh` (production) |

## Build & Test

### Backend

```bash
cd backend
cmake -B build -G "Unix Makefiles"   # MUST use Makefiles — Ninja has stale-dependency bugs
cmake --build build --parallel
./build/minefolio                    # DB config via env: MINEFOLIO_DB_DRIVER / MINEFOLIO_DB_DSN
```

**编译目录约定**：始终使用 `backend/build/` 作为 out-of-source 构建目录（`cmake -B build`）。禁止在 `backend/` 源码目录运行 in-source `cmake .`（会生成 `CMakeCache.txt`、`CMakeFiles/`、`_deps/`、`Makefile` 污染源码树）。

**DB driver selection** (env vars are the sole source; `config/db.json` is no longer read):

```bash
MINEFOLIO_DB_DRIVER=sqlite   MINEFOLIO_DB_DSN=./data/minefolio.db                ./build/minefolio
MINEFOLIO_DB_DRIVER=postgres MINEFOLIO_DB_DSN="host=… user=… dbname=…"           ./build/minefolio
```

### Memory-Isolated Build & Test (MANDATORY Locally)

**禁止裸跑 `cmake --build ... --parallel` / `ctest` 不限并行、不限内存**——本机构建/ASan 测试曾导致主机内存不足。必须通过 `backend/tests/run_isolated.sh`（cgroups v2 隔离 + ASan RSS 上限）；不支持 cgroups v2 时至少 `-j 4`：

```bash
./backend/tests/run_isolated.sh build backend/build-asan
./backend/tests/run_isolated.sh unit backend/build-asan
./backend/tests/run_isolated.sh integration backend/build-asan
./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_tools
```

Sanitizer flags、cgroup 参数与全部集成脚本清单见 [`backend/tests/README.md`](backend/tests/README.md)。

### Frontend

```bash
cd frontend
npm install
npm run dev                # :5173, proxies /api → localhost:8080
npm run lint               # eslint . --max-warnings 0 (CI gate)
npm run format:check       # prettier --check . (CI gate; `npm run format` to fix)
npm test                   # vitest (mobile config, jsdom)
npm run test:coverage      # coverage gate: lines ≥50 / functions ≥42 / branches ≥65 / statements ≥50
npm run build              # vue-tsc -b && vite build — must compile with 0 errors
```

Backend coverage uses `-DMINEFOLIO_COVERAGE=ON` + gcovr (`lines ≥40`, `functions ≥50`, `branches ≥29`). Add tests rather than lowering thresholds.

### Mobile

```bash
npm run build:mobile       # vite build --config vite.config.mobile.ts --mode mobile
```

构建/签名/升级细节见 [`frontend/AGENTS.md`](frontend/AGENTS.md)。

### Full Verification & Scripts

```bash
cmake --build backend/build --parallel && npm --prefix frontend run build
./scripts/dev.sh   # builds backend, :8080 + frontend :5173, traps signals
./scripts/build.sh # Release backend build then frontend build
```

### Toolchain

- Backend: gcc-14, C23 + GNU extensions, CMake 3.16+ with Makefiles (never Ninja)
- SQLite 3.35+（21 个 repository 依赖 `RETURNING`）
- Frontend: Node.js 20, `vue-tsc -b` before `vite build`, zero errors
- Mobile: Capacitor 6, full Android SDK; sql.js wasm 以 base64 内嵌，禁止 `locateFile` 网络加载
- `MINEFOLIO_JWT_SECRET` 生产环境必填，缺失时进程直接退出

## Non-Negotiable Rules

### Backend

- 依赖方向严格单向：`main.c` → controllers → application → domain/infrastructure/core/common；`application/*` 永不执行裸 SQL
- 仓储返回 `csilk_json_t*`，全部 SQL 用 `?` 占位符；动态 WHERE/IN/UPDATE 必须走 `mf_sql_builder_t`
- 读 DB 数值必须 `db_get_num/db_get_int/db_get_bool/db_get_decimal`；**严禁** `csilk_json_get_number()`（字符串节点恒为 `0.0`）
- HTTP query/path 整数用 `parse_query_int_strict()`，**禁用** `atoll()`；失败返回 1002
- 多步余额/持仓变更必须包在 `db_tx_scope_begin()/commit()` 内，失败路径回滚，不得部分提交
- JSON 所有权：挂载即转移，禁重复 free；跨文档挂载须 `csilk_json_copy()` 深拷贝
- 响应统一 `{code, message, data}`：0 OK / 1001 Unauthorized / 1002 Bad request / 1003 Not found / 1004 Conflict
- 订单类型必须 `tx_type_lookup()`；资产负债方向由 `balance_apply_delta()` 统一翻转
- 金融聚合在 `decimal_t` 中完成，仅在 DTO 边界转 double；遵守 ADR-006 字符串边界契约（禁 `CAST(... AS REAL)`、禁 `double → snprintf` 写库）
- 新增确认型 AI 工具必须走 `ai_confirmation_verify_and_consume()`，禁止本地布尔判断

### Frontend

- **禁止**在组件中直接 `fetch()`/`axios`；所有请求走 `src/api/<domain>.ts` → `utils/http.ts`（例外：CSV blob、`api/ai.ts` 的 SSE）
- 日期默认值必须用 `localToday()` / `localThisMonth()`，禁止 `toISOString().slice()`
- `onMounted` 异步初始化必须 `try/catch`；并行请求优先 `Promise.allSettled`
- 分类变更后调用 `category.invalidate()`
- 新增按账户隔离的 store 必须实现 `reset()` 并从 `auth.logout()` 调用
- `npm run lint` 与 `npm run format:check` 必须零告警；prettier 基线为 `semi: false`、单引号、`printWidth: 100`
- **提交前必须格式化**：在 `frontend/` 运行 `npm run format`（或至少对改动文件执行 `npx prettier --check <file>`）；禁止手写折行去迁就视觉宽度——折行由 Prettier 按 `printWidth: 100` 决定，手工拆成多行的表达式/条件若本可压成单行，会被 CI 的 `format:check` 判为不合规而阻断构建

### Both

- 手写文件严格 `< 800` 行；接近上限时拆分，禁止向超限文件继续追加。仅豁免自动生成声明（`components*.d.ts`、`auto-imports*.d.ts`、`frontend/src/db/generated/**`）与 SQL schema/migration。
- 提交信息格式：`type(scope): 🎯 subject`，详见 `CONTRIBUTING.md`。

## Architectural Invariants

1. **Fee child rollback**：删除交易必须先 `tx_child_fee_rows()` → 反向 `balance_apply_delta()` → `tx_delete_fee_children()` → 再删父行。
2. **Transfer pairing**：`parent_tx_id` 为权威键，其次 V014 的 `from_tx_id`/`to_tx_id`；属性匹配仅为旧数据兜底，不可移除。
3. **Savepoint scope**：`balance_apply_delta_m()` 自带内部事务作用域，勿盲目再包一层。
4. **Ledger snapshots**：只有 ledger engine 写快照；改/删早于快照日的交易必须 `ledger_snapshot_invalidate_from()` 级联失效。
5. **AI nonces**：确认令牌跨重启防重放，走 policy 校验/消费路径。
6. **定点精度**：use case 内 `decimal_t`，DTO 边界转 double。
7. **账户纯容器**：小计恒为子资产 `SUM(current_value)`；`默认账户` 字面量不可改。
8. **标签按版本增量种入**：`seed_version` 0→全量、1→仅 v2 增量、≥2→no-op；不可重排 `s_default_tags[]`。
9. **迁移引擎**：版本唯一、双 dialect DDL 对齐、checksum 防篡改；**永不 drop 生产库**。
10. **AI Runtime**：controller/workflow 不得手写 LLM 循环，统一走 `ai_runtime_execute(_stream)()` + policy 管线 + 预算。
11. **文件解析**：上传内容写入 `mkstemps` 临时文件（0600、自动 unlink），避免可预测路径。
12. **`/mcp` 错误协议**：未认证/限流返回 JSON-RPC `-32001`。
13. **资产变更按 user_id 过滤**：`balance_apply_delta`/`apply_position_fc`/rebuild 全部 `WHERE id=? AND user_id=?`。
14. **RBAC**：`account_permissions` 控制可见性、字段脱敏与写权限，聚合报表需排除 masked/hidden 账户。

细节见 [`backend/AGENTS.md`](backend/AGENTS.md) 与 `docs/architecture.md`。

## Long-Term Constraints

- **Market/FX 仅支持单实例部署**：`exchange_rate_service.c` 的 `g_rates[]` 是进程内静态表（读路径优先查内存表，未命中才回落 `exchange_rate_history`），多副本会估值不一致；当前 `docker-compose.yml` 默认也是单后端实例。扩容前必须二选一改造：读路径优先查 `exchange_rate_history` 最新行，或引入行锁单写者仲裁；否则在部署文档明确标注。
- **离线同步幂等性缺口**：`SyncEngine.pushLocal()` 重试可能重复入账（后端 `idempotency_key` 未使用）。移动端写路径不得假设"重试天然安全"。
- **800 行上限未纳入 CI 门禁**，存量超限文件多，新增/修改时应主动拆分。

## Known Gotchas

1. **Curl `-d` strips newlines**: 测试中 CSV 用 `curl --data-binary @file` 或 heredoc。
2. **Ninja stale dependencies**: 始终 `-G "Unix Makefiles"`，或 `rm -rf build && cmake -B build`。
3. **`components.d.ts` 自动生成**: 新增 Element Plus 组件用法后跑 `npm run build`，不要手改。
4. **Investment sell cost_basis**: `apply_position()` 按比例削减 `cost_basis`；PnL 报表用独立 `total_cost_for_pnl`（不含 fee），两者不可混用。
5. **Fee row `note` 必须非空**: 测试用 `note LIKE '%fee%'`，原 note 为空时回退字面量 `"fee"`。
6. **Mobile wasm 加载**: Capacitor WebView 无法可靠 `fetch` `capacitor://`，必须 base64 内嵌。
7. **Gradle 增量构建**: `npx cap sync android` 后本地一律 `./gradlew clean assembleDebug`；CI 用 `assembleRelease` + 注入签名。
8. **密码长度**: 所有入口要求 ≥6 字符。
9. **投资交易回滚**: 投资↔非投资类型切换时，必须先回滚旧持仓并反向余额，再应用新交易。
10. **生产 JWT secret**: `MINEFOLIO_JWT_SECRET` 缺失则进程退出。
11. **离线同步 ID 映射**: 本地行 ID 必须与队列 `record_id` 一致（INSERT 显式带 `id`）；同步后重映射依赖行与队列 payload 外键。
12. **Chat 历史前插不触发自动滚动**: 不要 watch `chat.messages.length`，只 watch 最后一条消息 ID。
13. **UTC 日期漂移**: 表单默认值用 `localToday()`，不用 `toISOString().slice(0, 10)`。
14. **交易弹窗 fee 字段**: 新建分支重置 `fee = 0`，编辑分支 `Number(txn.fee) || 0`；切离 buy/sell 时清空。
15. **Release APK 签名与升级**: CI 用 `ANDROID_KEYSTORE_*` secrets 保持证书稳定；禁提交 `*.jks`/`*.keystore`；每次发布 bump `versionCode`。

## Commit

格式 `type(scope): 🎯 subject`（emoji 必须匹配 type），英文小写祈使句。提交纪律：一任务一提交、先验证后提交、只暂存明确路径、本地提交不 push。完整类型/scope 表、body/footer 规则与提交前检查清单见 [`CONTRIBUTING.md`](CONTRIBUTING.md)。
