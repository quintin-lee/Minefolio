# 全库代码质量拉平设计：动态 SQL 统一构造 + 前端 Lint/Format 工具链 + 巨型文件拆分

**日期**: 2026-11-30
**状态**: 待用户最终批准（已通过 Builder Check 并完成修订）
**范围**: 后端全部 31 个仓储文件、前端工程工具链与 CI 门禁、全库 26 个 ≥ 1,000 行的非生成源码文件（后端 11 个 + 前端 15 个）

---

## 1. 背景与目标

当前代码库在功能快速演进后积累了三类结构性技术债：

1. **动态 SQL 拼接碎片化**：`backend/src/common/db.h` 已定义 `SQL_APPEND` / `SQL_FMT` 宏，但仅 `category_repo_impl.c` 一处使用。其余仓储仍广泛使用 `strncat`、`snprintf(buf + off, ...)` 以及手工并行维护的 `params[]` / `cnt_params[]` 双数组，同时存在大量 `char uid[32]; snprintf(uid, ..., "%lld", ...)` 样板代码。一旦过滤条件或 `COUNT(*)` 同步遗漏，就会产生静默截断或参数错位。
2. **前端缺少静态检查与格式门禁**：`frontend/package.json` 仅有 `vue-tsc -b`、Vitest 和 Playwright，缺少 ESLint 与 Prettier；`.github/workflows/ci.yml` 的 `frontend` 任务也没有 lint/format 门禁，导致潜在 Vue/TS 隐患和格式漂移无法自动拦截。
3. **巨型单文件膨胀**：全库存在 26 个 ≥ 1,000 行的源码文件（不含自动生成的 `frontend/src/db/generated/sql-wasm-base64.ts`），最高达到 2,969 行（`application/auth/usecases.c`）与 2,074 行（`ChatMessageContent.vue`），阅读、审查、并发修改和单测维护成本高。

### 成功标准

- **动态 SQL**：引入 `mf_sql_builder_t`（含可复用条件片段 `mf_sql_clause_t` 与参数槽位内部格式化），全库 31 个仓储的动态 SQL 拼接、动态 `IN (...)`、动态 `UPDATE SET` 及 `COUNT(*)` / 列表成对查询全部收敛到统一 API；新增并跑通 `test_sql_builder` 单元测试，全量 CTest 与集成测试通过。
- **前端工具链**：接入 **ESLint 9 Flat Config + Prettier**，配置 `lint` / `lint:fix` / `format` / `format:check` 脚本并接入 `.github/workflows/ci.yml`；完成全仓存量格式化和规则清理，保证 `npm run lint`、`npm run format:check`、`npm run typecheck`、`npm test`、`npm run build`、`npm run build:mobile` 全部 0 报错通过。
- **巨型文件拆分**：全库 26 个 ≥ 1,000 行的非生成源码文件全部拆解完毕，**这 26 个目标文件及其拆出的全部新子文件均严格 < 800 行**，且**全库非生成源码文件保持 0 个 ≥ 1,000 行**（含格式化与动态 SQL 迁移之后）；对外头文件、HTTP 路由、Store 接口、组件 Props/Emits 保持向后兼容。

### 非目标（Non-Goals）与反目标（Anti-Goals）

- **非目标**：
  - 不修改数据库表结构、SQL 迁移文件（`backend/sql/`）或 API 线协议。
  - 不顺手改写无动态 SQL 构造的静态字面量查询（纯常量字符串直接传 `csilk_db_query_param_json` 更清晰）。
  - 不改变后端 DDD 四层依赖方向，也不重写业务逻辑行为。
  - 不把 `gateway/` 纳入本次前端 lint/split 范围（用户聚焦前端 SPA 与后端）。
- **反目标**：
  - 禁止通过简单 `#include "*.c"` 或机械按行号硬切破坏模块内聚性。
  - 禁止关闭 ESLint 核心错误规则或把大量文件加入 ignore 来“假通过”。
  - 禁止为避开构建调整而在 `CMakeLists.txt` 中删除已有测试或降低覆盖率阈值。

---

## 2. 约束条件

1. **构建与编译约束**：
   - 后端使用 C23 + GCC 14 + `-Wall -Wextra -Wpedantic -Wno-unused-parameter`，且 `backend/CMakeLists.txt` 使用 `file(GLOB_RECURSE SOURCES "src/*.c")` 自动扫描源文件并触发 `clang-format` 预构建检查。
   - 每次新增 `.c` 文件后必须重新执行 `cmake -B build`（使用 `Unix Makefiles`，禁止 Ninja），并必须通过 `backend/tests/run_isolated.sh` 做内存隔离构建与 CTest 测试。
   - `scripts/check_db_contract.sh` 禁止在 `infrastructure/repositories`、`services`、`core/ledger` 中使用 `csilk_json_get_number()`。
2. **双数据库引擎兼容**：所有迁移后的 SQL 必须继续兼容 SQLite 3.35+ 与 PostgreSQL（延续 `?` 占位符、`CAST(... AS TEXT)`、现有 `MF_RBAC_*` / `MF_LEDGER_*` 宏）。
3. **前端构建约束**：
   - 保留 `unplugin-auto-import`（`vue`, `vue-router`, `pinia`, `vue-i18n`）与 `unplugin-vue-components` 机制；`components.d.ts` / `components.mobile.d.ts` 等生成产物不得混入无关改动。
   - 保留 `frontend/src/db/generated/sql-wasm-base64.ts`（在 ESLint 与 Prettier 中显式忽略）。
   - `npm install` 安装新 devDependencies 时需联网权限（执行期单独针对 `npm install` 使用 `BypassSandbox: true`）。

---

## 3. 技术路线与选型对比

### 3.1 动态 SQL 统一构造

| 方案 | 做法 | 优点 | 缺点 | 结论 |
|------|------|------|------|------|
| **方案 A（采用）** | 新增 `mf_sql_builder_t` + `mf_sql_clause_t`，统一封装 SQL 文本缓冲、参数数组、整型/浮点参数内部格式化缓冲、溢出粘性检查及 `COUNT(*)`/`SELECT` 共享条件 | 消除双份 `params[]`/`cnt_params[]` 漂移、消除大量 `char buf[32]; snprintf` 样板、内置溢出报错防静默截断 | 需要一次性迁移所有动态 SQL 仓储并补单测 | **采用** |
| 方案 B | 仅在全库推广 `db.h` 现有 `SQL_APPEND` / `SQL_FMT` 宏 | 改动最薄 | 不绑定 `params[]`，无法保证 `COUNT(*)` 与列表参数同步，仍需手工维护字符串与索引 | 舍弃 |

### 3.2 前端 Lint 与格式化工具链

| 方案 | 做法 | 优点 | 缺点 | 结论 |
|------|------|------|------|------|
| 方案 A | 仅接入 ESLint 9 Flat Config | 零排版 diff 噪音 | 无法强制代码格式统一 | 舍弃 |
| **方案 B（采用）** | 接入 **ESLint 9 Flat Config + Prettier**（`eslint-config-prettier` 消除冲突），Prettier 参数贴合现有代码风格（无分号、单引号、trailingComma: all） | 兼顾 Vue/TS 静态质量与全仓一致排版；按现有代码习惯配 Prettier 可大幅压低首次格式化 diff | 需要单独提交一个全仓 baseline 格式化提交（与拆分提交分离） | **采用** |
| 方案 C | Oxlint | 速度极快 | 对 Vue SFC `<template>` 语义规则支持远弱于 `eslint-plugin-vue` | 舍弃 |

### 3.3 推进顺序

严格按四阶段推进：
1. **阶段 1：动态 SQL 统一构造（`mf_sql_builder_t` + 31 个仓储拉平）** — 先用统一构造器清理 `asset_repo_impl.c`、`im_bot_repo_impl.c` 等仓储样板，减少第 3 阶段拆分时的冗余代码。
2. **阶段 2：前端 ESLint 9 + Prettier 落地并全仓拉平 + 接入 CI** — 先建立静态规则与格式化基线，确保第 4 阶段拆出的所有新文件天然过门禁，且格式化 diff 不污染拆分 diff。
3. **阶段 3：后端 11 个巨型文件拆分** — 每个目标文件拆至 **< 800 行**。
4. **阶段 4：前端 15 个巨型文件拆分** — 每个目标文件拆至 **< 800 行**。

---

## 4. 详细设计

### 4.1 动态 SQL 统一构造器（`common/sql_builder.h` & `common/sql_builder.c`）

#### 4.1.1 核心数据结构

- **`mf_sql_builder_t`**：用于构造一条完整的参数化 SQL 及其 `const char* params[]`。
  - SQL 缓冲：支持固定栈缓冲初始化（`mf_sql_init(&qb, buf, sizeof(buf))`），一般默认推荐 `2048` / `4096` 字节栈缓冲；记录 `len`、`cap`。
  - 参数数组：`const char* params[MF_SQL_MAX_PARAMS + 1]`（例如 `MF_SQL_MAX_PARAMS = 64`），末尾始终维持 `NULL` 哨兵，直接兼容 `csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb))` 与 `csilk_db_exec_param(...)`。
  - 参数文本池（arena）：内置小型固定字符池（如 `char arena[1024]; size_t arena_used;`），用于 `mf_sql_bind_i64` / `mf_sql_bind_f64` / `mf_sql_bind_int` 直接格式化并持有指针，彻底替代调用方散落的 `char uid[32], lid[32], limit_s[32]` 临时变量。
  - **粘性错误标志（`bool overflow`）**：SQL 缓冲写满、参数个数超限或 arena 耗尽时置位 `overflow = true`，后续追加均成为 no-op，`mf_sql_ok(&qb)` 返回 `false`，防止静默截断 SQL 后照常执行错误查询。

- **`mf_sql_clause_t`**：用于 `SELECT COUNT(*)` 与 `SELECT ... LIMIT ? OFFSET ?` 共享同一套动态 `WHERE` 条件与绑定参数（支持 `SELECT` 列自带前置 RBAC 参数的场景，如 `asset_repo_impl.c`）。
  - 内部保存条件片段文本缓冲（`char sql[2048]`）、该条件片断自有的参数指针列表（以及自带参数 arena），支持 `mf_sql_clause_init(&where)`、`mf_sql_clause_append` / `mf_sql_clause_appendf`、`mf_sql_clause_bind_*`、`mf_sql_clause_in_*`。
  - 通过 `mf_sql_append_clause(&qb, &where)` 一次性把 `where` 的 SQL 文本与参数追加进 `cnt_qb` 和 `list_qb`，保证两者条件顺序与参数个数 **结构上不可能漂移**。

#### 4.1.2 核心 API 约定

- 初始化与状态：
  - `void mf_sql_init(mf_sql_builder_t* b, char* buf, size_t cap);`
  - `bool mf_sql_ok(const mf_sql_builder_t* b);`
  - `const char* mf_sql_str(const mf_sql_builder_t* b);`
  - `const char* const* mf_sql_params(mf_sql_builder_t* b);`（返回 `b->params` 且确保 `b->params[b->param_count] == NULL`）
- 文本追加：
  - `void mf_sql_append(mf_sql_builder_t* b, const char* literal);`
  - `void mf_sql_appendf(mf_sql_builder_t* b, const char* fmt, ...) __attribute__((format(printf, 2, 3)));`（保留 GCC `-Wformat` 检查）
- 参数绑定：
  - `void mf_sql_bind_str(mf_sql_builder_t* b, const char* val);`（外层字符串需在执行查询期间保持有效，与现有 `csilk_db_*_param` 生命周期一致）
  - `void mf_sql_bind_str_copy(mf_sql_builder_t* b, const char* val);`（当外层是循环内覆写的临时缓冲时拷贝进 arena）
  - `void mf_sql_bind_i64(mf_sql_builder_t* b, int64_t val);`
  - `void mf_sql_bind_int(mf_sql_builder_t* b, int val);`
  - `void mf_sql_bind_f64(mf_sql_builder_t* b, const char* fmt, double val);`（如 `"%.4f"` / `"%.6f"`，适配金额/价格/汇率不同精度要求）
- 高频组合辅助：
  - `void mf_sql_append_in_i64(mf_sql_builder_t* b, const int64_t* ids, int count);`（生成 `(?, ?, ...)` 并绑定全部整型参数）
  - `void mf_sql_append_in_str(mf_sql_builder_t* b, const char* const* vals, int count);`
  - `void mf_sql_clause_init(mf_sql_clause_t* c);` + 对应的 `mf_sql_clause_append` / `mf_sql_clause_appendf` / `mf_sql_clause_bind_*` / `mf_sql_clause_append_in_*` + `void mf_sql_append_clause(mf_sql_builder_t* b, const mf_sql_clause_t* c);`
  - 动态 `UPDATE SET` 辅助：`bool has_set` 状态可通过 `mf_sql_set_str` / `mf_sql_set_i64` / `mf_sql_set_raw` 简化（自动补 `, ` 分隔符），消除 `ai_session_repo_impl.c` / `scheduler_repo_impl.c` 中的手工逗号拼接。

#### 4.1.3 仓储迁移与旧宏处置

- **全量覆盖 31 个仓储文件**（`backend/src/infrastructure/repositories/*_repo_impl.c`）：
  - 逐文件盘点：当前已确认有动态 SQL / `strncat` / `snprintf` 参数拼装的 16 个仓储（`account`, `ai_memory`, `ai`, `ai_session`, `ai_trace`, `asset`, `async_task`, `auth`, `cashflow`, `category`, `daily_expense`, `dca`, `im_bot`, `portfolio`, `skill`, `transaction`）全部改写为 `mf_sql_builder_t` / `mf_sql_clause_t`。
  - 其余 15 个仓储文件（如 `account_permission`, `budget`, `file`, `import_rule`, `im_push_outbox`, `insight`, `ledger`, `ledger_snapshot`, `market`, `mcp_server`, `scheduler`, `tag`, `transaction_lot`, `transfer`, `ai_settings`）逐一核查：凡存在动态 `WHERE`/`UPDATE`/`snprintf` 参数拼装或 `char id_str[32]; snprintf(...)` 样板的，一并迁到 `mf_sql_builder_t`；纯静态固定字符串查询（无需拼接且无需参数格式化，或静态字面量+直接字符串指针）保持简洁。
- **清理旧宏**：迁移完 `category_repo_impl.c` 中的 `SQL_APPEND` 后，移除 `common/db.h` 中的 `SQL_APPEND` 与 `SQL_FMT` 宏，避免两套风格并存。
- **补充静态检查与单测**：
  - 新增 `backend/tests/unit/test_sql_builder.c`，注册到 `CMakeLists.txt`，覆盖：正常构建、SQL 缓冲边界溢出粘性报错、参数超限报错、arena 溢出报错、`mf_sql_clause_t` 复用于 `COUNT(*)` + `SELECT`、动态 `IN (...)` 与动态 `UPDATE SET`。
  - 在 `scripts/check_db_contract.sh`（或新增独立脚本）中补充检查：禁止 `infrastructure/repositories/` 出现 `strncat(` / `strcat(` 拼接 SQL，防止回退。

---

### 4.2 前端 ESLint 9 + Prettier 工具链与 CI 集成

#### 4.2.1 依赖清单（`frontend/package.json` `devDependencies`）

- `eslint` (`^9.x`)
- `@eslint/js`
- `typescript-eslint`
- `eslint-plugin-vue`
- `vue-eslint-parser`
- `prettier`
- `eslint-config-prettier`
- `globals`

#### 4.2.2 Prettier 配置（`frontend/.prettierrc.json` & `.prettierignore`）

贴合代码库现有格式习惯以最小化基线改动：
- `semi: false`
- `singleQuote: true`
- `trailingComma: "all"`
- `printWidth: 100`
- `tabWidth: 2`
- `endOfLine: "lf"`
- `.prettierignore` 忽略：`dist/`, `dist-mobile/`, `coverage/`, `android/`, `node_modules/`, `src/db/generated/`, `src/auto-imports*.d.ts`, `src/components*.d.ts`, `test-results/`, `playwright-report/`。

#### 4.2.3 ESLint 9 Flat Config（`frontend/eslint.config.js`）

- 全局忽略同 `.prettierignore`。
- 基础配置：`js.configs.recommended` + `...tseslint.configs.recommended` + `...pluginVue.configs['flat/recommended']`。
- `<script setup lang="ts">` 解析：对 `**/*.vue` 配置 `vue-eslint-parser` 作为外层 parser、`tseslint.parser` 作为 `parserOptions.parser`，支持 `extraFileExtensions: ['.vue']`。
- 全局变量：注入 `globals.browser`（源码），对 `tests/**`、`e2e/**`、`*.config*.ts` 适当补充 `globals.node` 及 Vite 编译期常量 `__APP_VERSION__`、`__IS_MOBILE__`。
- 关键规则决策（工程可行性与零误报）：
  - `no-undef: 'off'`（在 `.ts` / `.vue` 中由 `vue-tsc` 结合 `auto-imports.d.ts` 精确校验未定义变量，避免 `unplugin-auto-import` 触发大量误报）。
  - `vue/multi-word-component-names: 'off'`（项目已有大量单词页面/组件如 `Chat.vue`、`Assets.vue`、`Reports.vue`）。
  - `vue/require-default-prop: 'off'`（Vue 3 `withDefaults` / 可选 TS props 惯例）。
  - `@typescript-eslint/no-unused-vars`: `error`（允许 `argsIgnorePattern: '^_'`, `varsIgnorePattern: '^_'`, `caughtErrorsIgnorePattern: '^_'`）。
  - `@typescript-eslint/no-explicit-any`: `off`（经实测全库 `frontend/src/` 存在 461 处存量 `any`，按用户确认优先保障其余全部规则与 Prettier 全仓 0 error / 0 warning 过 CI；在 `eslint.config.js` 保留说明注释，留待后续独立类型收紧专项启用）。
  - 日期截断反模式防护：通过 `no-restricted-syntax: 'error'` 禁用 `.toISOString().slice(...)`（防止本地时区日期偏移），保留 `chat.ts`、`SyncEngine.ts`、`local.ts` 中用于存储完整 UTC 时间戳的 `.toISOString()` 调用。
  - 挂载 `eslintConfigPrettier` 于数组末尾关闭与 Prettier 冲突的样式规则。

#### 4.2.4 脚本与 CI 集成

- `frontend/package.json` 新增：
  - `"lint": "eslint . --max-warnings 0"`
  - `"lint:fix": "eslint . --fix"`
  - `"format": "prettier --write ."`
  - `"format:check": "prettier --check ."`
- `.github/workflows/ci.yml` 的 `frontend` job 在 `npm ci` 之后、耗时长的 E2E 之前增加：
  - `npm run lint`
  - `npm run format:check`

---

### 4.3 巨型文件拆分方案（全部 26 个 ≥ 1,000 行文件，目标全部 < 800 行）

#### 4.3.1 后端 11 个巨型文件拆分映射

原则：保持所有对外头文件（Controller / Usecase / Core / Tool 公开函数签名）不变，通过同目录子模块 `.c` + 私有 `*_internal.h` 拆解；若某仓储经 Stage 1 迁移 `mf_sql_builder_t` 后仍 ≥ 800 行，照样按职责拆分子模块，确保全部 ≤ 799 行。

1. `backend/src/application/auth/usecases.c`（2,969 行）→ 保留 `usecases.h` 不变，拆为：
   - `auth_internal.h`（共享 helper：`set_res`、JWT 失效回调、密码解密、新用户默认数据初始化）
   - `usecases.c`（核心认证：register / login / me / change_password / logout，~450 行）
   - `usecases_2fa.c`（TOTP 重放窗口、2FA status/setup/enable/disable/verify_login，~550 行）
   - `usecases_oauth.c`（GitHub OAuth + OIDC JWK/RSA/ECDSA 验签与回调，~750 行；若 OIDC 验签独立超过 600 行，再拆出 `oidc_verify.c`）
   - `usecases_admin.c`（首次管理员初始化 + 管理员用户 CRUD/禁启用/重置密码，~600 行）
2. `backend/src/services/ai/tools/mcp/mcp_client.c`（1,430 行）→ 保留 `mcp_client.h` 不变，拆为：
   - `mcp_client_internal.h`
   - `mcp_client.c`（生命周期 new/free、initialize、list_tools、call_tool 统一入口与分派，~450 行）
   - `mcp_http_transport.c`（HTTP/SSE 请求、响应头解析、JSON-RPC 封装，~350 行）
   - `mcp_stdio_transport.c`（argv/envp 沙箱清洗、子进程管理、非阻塞 stderr 排空、stdio_call，~650 行）
3. `backend/src/infrastructure/repositories/asset_repo_impl.c`（1,269 行）→ Stage 1 迁完 `mf_sql_builder` 后如仍 ≥ 800 行，按职责拆为：
   - `asset_repo_impl.c`（查询/列表/详情/RBAC 过滤，~550 行）
   - `asset_repo_write.c`（创建/更新/删除/持仓与估值更新，~500 行）
4. `backend/src/core/scheduler/scheduler_engine.c`（1,202 行）→ 保留 `scheduler_engine.h` 不变，拆为：
   - `scheduler_engine_internal.h`
   - `scheduler_engine.c`（调度线程主循环、start/stop/reload、行情事件触发，~500 行）
   - `scheduler_job_runner.c`（`run_job_task` 各类任务执行与用户渠道投递，~650 行）
5. `backend/src/core/ledger/ledger_engine.c`（1,187 行）→ 保留 `ledger_engine.h` 不变，拆为：
   - `ledger_engine.c`（交易 apply/reverse 主流程与 hook 注册，~650 行）
   - `ledger_engine_ops.c`（父交易 upsert、手续费子行处理、费用/转账快捷路径及内部 lot 辅助，~550 行）
6. `backend/src/services/market/quote_engine.c`（1,132 行）→ 保留 `quote_engine.h` 不变，拆为：
   - `quote_engine.c`（HTTP 抓取、重定向校验、search/fetch_quote、连接测试，~500 行）
   - `quote_indices.c`（市场时钟、DST、sparkline 与全局指数缓存/同步，~650 行）
7. `backend/src/infrastructure/repositories/im_bot_repo_impl.c`（1,118 行）→ Stage 1 迁完 `mf_sql_builder` 后，按实体拆为：
   - `im_bot_repo_impl.c`（绑定 token 与用户绑定关系 CRUD，~500 行）
   - `im_bot_instance_repo_impl.c`（`im_bot_instances` 实例生命周期、二维码、验证码、心跳与入站追踪，~600 行）
8. `backend/src/services/ai/tools/budget_tool.c`（1,107 行）→ 保留 `budget_tool.h` 不变，拆为：
   - `budget_tool_internal.h`
   - `budget_tool.c`（预算状态查询、预算 propose/confirm 工具与注册入口，~600 行）
   - `savings_goal_tool.c`（储蓄目标查询与 propose/confirm、DCA/Cashflow 查询工具，~550 行）
9. `backend/src/services/ai/tools/web_search_tool.c`（1,085 行）→ 保留 `web_search_tool.h` 不变，拆为：
   - `web_search_tool.c`（Bing/Wikipedia 解析与 `web_search`、`fetch_webpage` 工具及注册，~600 行）
   - `web_fetch_http.c`（SSRF 重定向校验 HTTP GET、HTML 实体解码与标签清洗、UTF-8 截断，~500 行）
10. `backend/src/services/ai_service.c`（1,022 行）→ 保留 `ai_service.h` 不变，拆为：
    - `ai_service.c`（`ai_init`/`ai_shutdown`、`ai_chat_handler` 与 `ai_service_stream_report_ex`，~580 行）
    - `ai_sse_bridge.c`（SSE chunk/thinking/tool/error/done/persisted 桥接回调与友好错误格式化，~450 行）
11. `backend/src/application/insight/usecases.c`（1,022 行）→ 保留 `usecases.h` 不变，拆为：
    - `insight_internal.h`
    - `usecases.c`（evaluate / dismiss / restore / push_pref / digest / realtime 入口，~450 行）
    - `insight_collector.c`（候选规则采集 `collect_candidates` 与日期辅助，~600 行）

#### 4.3.2 前端 15 个巨型文件拆分映射

原则：保持路由文件（`views/*.vue`）、Store 对外 API（`stores/*.ts`）与公共组件 Props/Emits 契约不变，单文件拆至 **< 800 行**（优先 300–650 行），同时保证 `<style scoped>` 随子组件一并下沉。

1. `frontend/src/components/ChatMessageContent.vue`（2,074 行）→
   - `src/utils/chat-segments.ts`（片段解析、图标/标签映射、记忆反馈解析等纯逻辑）
   - `src/components/chat/MessageThinkingPanel.vue`（思考过程折叠/计时/复制/自动滚动块）
   - `src/components/chat/MessageActionSegments.vue`（ActionCard / 记忆撤销条 / 工具结果片段渲染）
   - `ChatMessageContent.vue`（主体 Markdown 渲染与分段编排，目标 ~600 行）
2. `frontend/src/views/Chat.vue`（1,749 行）→
   - `src/composables/chat/useChatInputController.ts`（输入、斜杠命令菜单、`@` 资产提及菜单、附件/发送控制）
   - `src/components/chat/ChatHeaderBar.vue`（顶部会话标题重命名、隐私模式切换、Token/耗时指标、Trace 跳转）
   - `src/components/chat/ChatComposer.vue`（底部输入区、快捷工作流、多模态上传与发送停止按钮）
   - `Chat.vue`（页面布局编排与消息流容器，目标 ~650 行）
3. `frontend/src/views/Transactions.vue`（1,484 行）→
   - `src/composables/useTransactionsPage.ts`（列表分页、筛选、批量删除、月度统计加载）
   - `src/components/transactions/TransactionFormDialog.vue`（新增/编辑交易弹窗、分步表单与 fee 切换守卫）
   - `src/components/transactions/TransactionImportDialog.vue`（CSV 导入弹窗，或抽入独立组件）
   - `Transactions.vue`（主表格与工具栏，目标 ~550 行）
4. `frontend/src/stores/chat.ts`（1,327 行）→
   - `src/stores/chat-stream.ts`（SSE 流式解析、中止控制、`formatStreamError`、`parseToolCalls` 等流处理纯/状态辅助）
   - `src/stores/chat-sessions.ts` 或 `src/composables/chat/useChatSessionActions.ts`（会话 CRUD、分组/置顶、历史分页与 `sessionSwitchSeq` 竞态守卫）
   - `frontend/src/stores/chat.ts`（统一暴露 `useChatStore()`，保持所有现有 state/actions 导出名完全兼容，目标 ~550 行）
5. `frontend/src/views/Categories.vue`（1,313 行）→
   - `src/components/categories/TagManagerSection.vue`（标签 CRUD、颜色选择器、预设标签管理）
   - `src/components/categories/CategoryEditDialog.vue`（分类新增/编辑弹窗与表单校验）
   - `Categories.vue`（分类树视图与顶部切换栏，目标 ~600 行）
6. `frontend/src/views/Scheduler.vue`（1,210 行）→
   - `src/composables/useSchedulerJobs.ts`（任务列表、立即触发、启停切换、日志分页）
   - `src/components/scheduler/SchedulerJobDialog.vue`（新建/编辑定时任务表单弹窗）
   - `src/components/scheduler/SchedulerRunLogsDrawer.vue`（运行日志抽屉）
   - `Scheduler.vue`（任务卡片/表格主视图，目标 ~550 行）
7. `frontend/src/views/Assets.vue`（1,169 行）→
   - `src/composables/useAssetsPage.ts`（资产列表、账户分组/归档过滤、估值同步与 CRUD）
   - `src/components/assets/AssetFormDialog.vue`（新建/编辑资产弹窗）
   - `Assets.vue`（账户容器与资产卡片/表格展示，目标 ~600 行）
8. `frontend/src/components/ActionCard.vue`（1,128 行）→
   - `src/components/chat/ActionCardDiffSection.vue`（变更前后 Diff 对比与危险操作确认细节）
   - `src/components/chat/ActionCardParamsEditor.vue`（可执行动作摘要与可编辑参数表单）
   - `ActionCard.vue`（卡片外壳、执行状态机与确认/取消操作，目标 ~550 行）
9. `frontend/src/views/Dashboard.vue`（1,117 行）→
   - `src/composables/useDashboardData.ts`（仪表盘多接口聚合加载、周期切换、净值/收益计算）
   - `src/components/dashboard/DashboardChartsGrid.vue`（资产分布、收支趋势等 Bento 图表区块）
   - `Dashboard.vue`（KPI 概览卡、待办/洞察提示与布局编排，目标 ~550 行）
10. `frontend/src/views/DailyExpenses.vue`（1,073 行）→
    - `src/composables/useDailyExpensesPage.ts`（列表分页、多维筛选、标签筛选与增删改查）
    - `src/components/expenses/DailyExpenseFormDialog.vue`（日常收支新增/编辑弹窗）
    - `DailyExpenses.vue`（主列表与月度统计条，目标 ~550 行）
11. `frontend/src/views/AiTraceDetail.vue`（1,063 行）→
    - `src/components/ai/TraceSpanList.vue`（模型/工具 Span 时间线与展开详情）
    - `src/components/ai/TracePromptViewer.vue`（Prompt / Output 格式化展示与一键复制）
    - `AiTraceDetail.vue`（Trace 概览指标与页面编排，目标 ~500 行）
12. `frontend/src/components/settings/ImBotSettings.vue`（1,048 行）→
    - `src/components/settings/ImBotInstanceCard.vue`（iLink 实例状态机、扫码/验证码登录、能力开关、下线控制）
    - `src/components/settings/ImBotBindingsCard.vue`（绑定列表分页、绑定码生成与倒计时、解绑）
    - `ImBotSettings.vue`（双卡片聚合容器，目标 ~250 行）
13. `frontend/src/views/Reports.vue`（1,045 行）→
    - `src/components/reports/ExpenseReportsSection.vue`（月度收支分类、标签分布、趋势图表区块）
    - `src/components/reports/InvestmentReportsSection.vue`（资产配置、收益表现、FX 汇兑损益区块）
    - `Reports.vue`（月份/周期选择、打印头部与数据加载编排，目标 ~450 行）
14. `frontend/src/utils/mermaid.ts`（1,033 行）→
    - `src/utils/mermaid-themes.ts`（`BRAND_PIE_COLORS`、`DARK_THEME_VARIABLES`、`LIGHT_THEME_VARIABLES`、`DARK_CSS_TOKENS`、`LIGHT_CSS_TOKENS`、`getMermaidThemeVariables`、`getMermaidThemeCss`）
    - `src/utils/mermaid.ts`（渲染、SVG 安全清洗、图类型识别、SVG/PNG 导出，并 re-export 主题函数以保持已有调用方零改动，目标 ~450 行）
15. `frontend/src/components/MermaidBlock.vue`（1,000 行）→
    - `src/components/mermaid/MermaidZoomModal.vue`（全屏缩放/拖拽预览弹窗）
    - `MermaidBlock.vue`（内联图表渲染、代码视图切换与导出工具栏，目标 ~550 行）

---

## 5. 验证策略

每个阶段提交前必须全量跑通对应门禁：

1. **后端验证**：
   - `./scripts/check_db_contract.sh` 与 `./scripts/check_migration_versions.sh`
   - 新增动态 SQL 契约检查（禁止 `repositories/` 中出现 `strncat(` / `strcat(`）
   - `backend/tests/run_isolated.sh -m 4G -j 4 build backend/build` 与 `unit backend/build`（含新增 `test_sql_builder` 及全量 CTest）
   - 关键集成测试脚本（`test_link.sh`, `test_ledgers.sh`, `test_dca_cashflow.sh`, `test_ai_trace.sh`, `test_ai_tool_call.sh`, `test_mcp.sh`, `test_scheduler.sh`, `test_im_bot.sh`, `test_im_bot_instance.sh`, `test_fx_oauth.sh` 等）
   - 行数门禁验证：确认 `backend/src/` 中没有任何非生成 `.c`/`.h` 文件 ≥ 1,000 行，且本次拆分的 11 个目标文件及所有新拆子文件均 < 800 行。
2. **前端验证**：
   - `cd frontend && npm run lint`（0 error / 0 warning）
   - `cd frontend && npm run format:check`
   - `cd frontend && npm run typecheck`
   - `cd frontend && npm test` 与 `npm run test:coverage`（Stage 4 拆分如涉及 `frontend/tests/` 中 22 个使用 `readFileSync` 做单文件源码正则断言的测试，需同步扩展读取父文件与对应新拆子文件，严禁删除或弱化原断言）
   - `cd frontend && npm run build` 与 `npm run build:mobile`（注意还原非刻意修改的自动生成 `.d.ts` 噪音）
   - `cd frontend && npm run test:e2e`
   - 行数门禁验证：确认 `frontend/src/`（排除 `src/db/generated/`）中没有任何 `.ts`/`.vue` 文件 ≥ 1,000 行，且本次拆分的 15 个目标文件及所有新拆子文件均 < 800 行。
3. **CI 验证**：`.github/workflows/ci.yml` 通过 YAML 语法校验，且新增 `lint` 与 `format:check` 步骤。
