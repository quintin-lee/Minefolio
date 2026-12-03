# Backend — C23 / csilk Guidelines

> 全局规则见仓库根 `AGENTS.md`；提交规范见 `CONTRIBUTING.md`；表结构与架构全景见 `docs/architecture.md` 与 `docs/adr/`。

## DDD Four-Layer C Architecture

```
Interfaces Layer   interfaces/http/controllers/  Parse params, call usecase, format response
Application Layer  application/*/{usecases,commands,dtos}.h/.c  Use case orchestration (21 domains)
Domain Layer       domain/*/{entity,repository,rules}.h/.c  Pure business rules, zero dependencies
Infrastructure     infrastructure/repositories/*_repo_impl.c  SQL implementations (28 files)
                   infrastructure/database/  Database abstraction and SQLite/Postgres adapters
                   (Migration engine, CSV parsing, TOTP 2FA, and REST response envelopes downstreamed to csilk framework)
Core Layer         core/financial/  Fixed-point core: money, decimal, quantity, price, rate, pnl
                   core/ledger/     Ledger engine: transaction replay, rebuild, balance/cost basis
Shared             common/  db, jwt, balance, response, ctx, tx_types, ledger_utils
                   config/  db_config, key_manager (RSA keys), secret (Secret Provider)
                   dtos/  request/response struct definitions
                   middlewares/  jwt, cors, csrf, security-headers, rate-limit
```

**Dependency direction is strict and one-way:**
- `main.c` → includes only `interfaces/http/controllers/*_controller.h`
- `interfaces/http/controllers/` → `application/*`, `dtos/`
- `application/*` → `domain/*`, `infrastructure/*`, `core/*`, `common/` (pure orchestration, zero naked SQL)
- `domain/*` → zero external dependencies (pure C domain contracts using `void* pool`, only `core/financial`)
- `infrastructure/repositories/*` → `common/db.h`, `domain/*` (contracts; never depends upwards on `services/` or `application/`)

**All 21 business domains follow DDD architecture:**
tag, category, ledger, daily_expense, transfer, dca, report, file, import_export, auth, ai, market, asset, transaction, portfolio, cashflow, account, mcp, scheduler, skill, task.

**Legacy repos have been completely removed.** All domain business persistence SQL now lives in `infrastructure/repositories/*_repo_impl.c` (specialized replay/checkpoint engines like `core/ledger/` and shared balance/auth helpers retain internal engine operations). The application layer (`application/*`) performs pure orchestration and must never execute naked SQL.

## Data Flow & Invariants

### Transaction Write Path

```
Vue component → api/transactions.ts → http.ts (JWT + CSRF)
  → POST /api/transactions
  → transaction_controller → transaction_write_service
    → transaction_repo INSERT (parent row)
    → apply_position() updates asset quantity/cost_basis/net_value
    → balance_apply_delta() debits linked funding account
    → if fee > 0: raw SQL inserts fee row with parent_tx_id linking to parent
  → respond_ok() returns {code:0, data:{id,...}}
```

### Transaction Delete — Fee Child Rollback

When a transaction is deleted, the service MUST:
1. Query all fee child rows via `tx_child_fee_rows(pool, user_id, parent_tx_id)`
2. Reverse each fee row's balance delta via `balance_apply_delta()`
3. Delete the fee child rows via `tx_delete_fee_children()`
4. Then delete the parent transaction

This prevents orphaned fee rows from leaving incorrect balance state.

### Transfer Delete — Pairing Invariant

A transfer is stored as two rows: a `transfer_out` parent and a `transfer_in` child. Pairing on delete follows a strict precedence (see `application/transaction/usecases.c`):

1. **`parent_tx_id` is the authoritative key.** The create path always writes `transfer_in.parent_tx_id = transfer_out.id` (`application/transfer/usecases.c`). Deletion locates the counterpart via `parent_tx_id` first.
2. **`transfers` auxiliary table explicit foreign keys (V014).** Migration `V014__transfer_explicit_transactions.sql` introduced `from_tx_id` and `to_tx_id` referencing `transactions(id)`. Transfer cleanup deletes deterministically via `from_tx_id = ? OR to_tx_id = ?`.
3. **The `(from_asset_id, to_asset_id, amount)` attribute match is a legacy fallback only** — used solely for legacy rows written before V014 where `from_tx_id <= 0` or before `parent_tx_id` existed. Do not remove this fallback as it prevents orphaned legacy rows.

### Savepoint Scope (db_tx_scope_t)

All multi-step balance/asset mutations in `application/{transaction,transfer,daily_expense,dca}/usecases.c` run inside `db_tx_scope_begin()` / `db_tx_scope_commit()` (csilk native nested-savepoint scope). Rules:

- `balance_apply_delta_m()` (fixed-point variant) opens its **own internal tx scope**, making the balance flip atomic even when called outside a caller scope; do not wrap it in a second explicit scope without understanding nesting (savepoints, not transactions, so nesting is safe but counts against SQLite's depth limit).
- Rollback on any failure path before responding; never partially commit position + balance + fee rows.

### Ledger Snapshots — Checkpoint Rebuild (V020)

Migration `V020__ledger_snapshots_and_tx_fx.sql` adds:
- `ledger_snapshots` table: per (user, asset, snapshot_date) position checkpoint (`quantity`, `cost_basis`, `net_value`, `current_value`, `realized_pnl`, `balance`, `tx_checkpoint_date`, `tx_checkpoint_id`), indexed `(user_id, asset_id, snapshot_date DESC)`. Written by `infrastructure/repositories/ledger_snapshot_repo_impl.c`; consumed by `core/ledger/ledger_rebuild.c` incremental rebuild (`ledger_rebuild_*` starts from the latest checkpoint instead of replaying full history).
- `transactions.fx_rate_to_cny REAL DEFAULT 1.0`: point-in-time exchange rate stamped at transaction create; historical asset-trend evaluation (`exchange_rate_service.c`) reads the stamped rate instead of today's rate. Backfill sets `1.0` for CNY-denominated assets.
- **Cascade invalidation**: editing/deleting a transaction dated on/before a snapshot date calls `ledger_snapshot_invalidate_from(pool, user_id, asset_id, from_date)` (`infrastructure/repositories/ledger_snapshot_repo_impl.c`), deleting that snapshot and all downstream ones; next read rebuilds from the prior valid checkpoint. Never write snapshots from use cases directly — go through the engine.

### AI Confirmation Nonces — Replay Protection (V019)

Migration `V019__ai_consumed_nonces.sql` adds `ai_consumed_nonces` (per-instance HMAC nonce ledger). `services/ai/policy/confirmation.c` persists consumed `draft_token` nonces via `ai_confirmation_verify_and_consume()` — a replayed confirmation token is rejected even across server restarts. Any new confirm-style tool MUST route through the policy verify/consume path, never a local boolean check.

### Financial Precision — 128-bit Decimal at Use-Case Boundary

`application/{asset,market}/usecases.c` MUST perform aggregation/arithmetic in `decimal_t` (128-bit fixed-point, `core/financial/decimal.h`) and convert to double only at the JSON DTO boundary (`mf_round_to_decimals`). `test_financial_precision_edge` pins float-accumulation regressions; do not reintroduce `double` accumulation loops in use cases.

**字符串边界契约（详见 [ADR-006](../docs/adr/ADR-006-fixed-point-boundary-string-contract.md)）**：依据 ADR-006 规范，定点金融链路在 **「DB 列 ↔ 仓储层」与「外部入口 ↔ 命令结构体」两侧边界均已通过十进制字符串与强类型定点数打通**：DB 财务列读取统一使用 `CAST(... AS TEXT)` + `db_get_decimal/money/quantity/price/rate/percentage`，写库统一使用 `*_to_string*` 字符串绑定（零 `mf_sql_bind_f64`），CSV 导入与 AI 工具直接解析十进制文本；`create_tx_cmd_t` / `update_tx_cmd_t` 已移除 `double` 字段并强制使用 `*_str` 十进制字符串入参，其余 6 个业务域 `commands.h` 与 HTTP Controller 均支持 `*_str` 无损入参（`db_get_decimal_str` + `mf_parse_*_str_or_double`）；`exchange_rate_service` 已切换至定点 `rate_dec` / `*_dec` 接口，`holding_daily_pnl.daily_pnl_pct` 已在 `V048` 收口为 `NUMERIC(18,4)` + `percentage_t`，PostgreSQL 金融/汇率列已通过 `V047`/`V048` 收口为精确 `NUMERIC`。新增读写端点须继续严禁 `CAST(... AS REAL)`、禁止 `*_to_double() → snprintf` 写库，并优先使用 `*_str` 命令字段。

### File Upload — mkstemps Temporary Parsing

`services/file_parser.c` writes uploaded bytes to `mkstemps`-created temp files (mode 0600, auto-unlinked) instead of predictable `/tmp` paths — no symlink races. New parsing entry points must follow `file_parser.h` temp-file contract.

### MCP HTTP Endpoint — JSON-RPC Error Protocol

Unauthenticated/rate-limited `POST /mcp` requests respond with JSON-RPC error `-32001` (not HTTP 401/429 bodies), aligned with the MCP spec; `jwt_middleware.c` and `rate_limit.c` special-case the `/mcp` path. `test_mcp_server.sh` pins the protocol.

### Accounts — Account-Dimension Asset Grouping (V017)

Assets group under **account** containers (bank card, Alipay, broker…). Accounts are **pure containers**: they hold no balance; an account's subtotal is always derived as `SUM(assets.current_value)` of its children (`asset_count`/`total_value` aggregates in `account_list`).

- **Schema (V017)**: `accounts` table — `UNIQUE(user_id, ledger_id, name)`, `institution` CHECK enum (`bank_card`/`platform`/`broker`/`fund_platform`/`cash_wallet`/`other`), soft-delete via `archived INTEGER`; `assets.account_id INTEGER REFERENCES accounts(id) ON DELETE RESTRICT` (usecase-level delete protection is the first gate: assets or transactions present → 1004, guide to archive).
- **Migration backfill**: per (user, ledger) creates `默认账户` (institution `cash_wallet`, icon `ph:wallet`) and re-parents all existing assets. **Never rename that literal** — `account_find_default`/`account_create_default`/the V017 backfill SQL all match on `name='默认账户'`.
- **Lazy seed**: `account_usecase_seed_default(pool, user_id, ledger_id)` is idempotent and is invoked at the same call sites as `category_usecase_seed_defaults` (`auth/usecases.c`, `admin_controller.c`, `category_controller.c`).
- **Asset fallback**: `asset_usecase_create/update` accept optional `account_id`; `account_id <= 0` falls back to the ledger's default account (keeps pre-V017 clients and `test_link.sh` asset cases passing). A provided `account_id > 0` is ownership-validated (user + ledger) → 1002 on mismatch.
- **List semantics**: `GET /api/accounts` uses unified `{ list, total, page, page_size }` pagination (`page=1`, `page_size=20` by default, max `500`), ordered by `sort_order, id`; archived accounts are excluded unless `?include_archived=1`. Full-set consumers (dropdowns, chat entity index, SyncEngine) paginate via `fetchAllPages` / paged loops.
- **Frontend**: all 14 asset-picker entry points label options `{account_name} · {asset name}`; offline sql.js schema mirrors `accounts` + `assets.account_id`, and `sync.ts` pulls accounts first (before assets) with `remapAccountRefs()` for offline-created account IDs.
- **Account-Level & Field-Level RBAC (V031)**: `account_permissions` enforces per-account visibility (`permission_level = 'none'` hidden via `MF_RBAC_ASSET_VISIBLE_SQL`), field masking (`mask_balance`, `mask_account_no`), write guards (`MF_ACCOUNT_ACTION_WRITE_TX` → `1004`), and exclusion of masked/hidden accounts from aggregated report, portfolio, and AI summaries via `MF_RBAC_ASSET_UNMASKED_SQL`. Legacy/unlinked assets (`account_id IS NULL`) remain unaffected.

### Tags — Default Tag Seeding (V041/V042)

Daily-expense tags are a per-user, many-to-many label dimension (`tags` + `expense_tags`), orthogonal to the category tree. `GET/POST/PUT/DELETE /api/tags` and `GET /api/tags/suggestions` live in `tag_controller.c`; daily-expense create/update accept a `tags` array (`application/daily_expense/usecases.c` `process_tags()` → `mf_daily_expense_repo_get_or_create_tag()`), and list/monthly/report/CSV/AI paths all carry tags.

- **Default tags (20)**: `tag_usecase_seed_defaults()` (`application/tag/usecases.c`) seeds 20 built-in tags with preset colors. The first 8 are the v1 batch, the remaining 12 the v2 delta. Names are de-duplicated by `UNIQUE(user_id, name)` — an existing user tag with the same name is reused, never overwritten.
- **Seed state (V041/V042)**: `tag_seed_state(user_id, seeded_at, seed_version)` tracks seeding per user (not per ledger). `mf_tag_repo_seed_version()` returns 0 (never seeded), 1 (v1 only), 2 (current); `mf_tag_repo_mark_seeded(pool, user_id, version)` writes it. `V042` adds `seed_version INTEGER NOT NULL DEFAULT 1`, so pre-existing rows are recognised as v1.
- **Incremental seeding**: version 0 → seed all 20; version 1 → seed **only** the 12 v2 tags; version >= 2 → no-op. A user who deleted or renamed a v1 default tag will **not** have it recreated. Never reorder `s_default_tags[]` or change `TAG_SEED_V1_COUNT` — append new batches at the end and bump `TAG_SEED_CURRENT`.
- **Lazy hooks**: `seed_new_user_defaults()` (registration / setup / admin user creation), the OAuth new-user block, `auth_usecase_login()`, `api_tags_list()` and `api_tags_suggestions()`. All are idempotent, so long-lived sessions and mobile sync pulls also receive the delta. `mf_auth_repo_delete_user_cascade()` deletes `tag_seed_state` rows.
- **SQL ownership**: seed SQL lives only in `infrastructure/repositories/tag_repo_impl.c` (`mf_tag_repo_find_or_create()` uses `INSERT OR IGNORE` / `ON CONFLICT DO NOTHING`, `mf_tag_repo_seed_version()` / `mf_tag_repo_mark_seeded()`); the application layer must not execute naked SQL.
- **Frontend**: desktop `views/Categories.vue` has a top-level 分类/标签 section switch with full CRUD + `el-color-picker`; mobile `views-mobile/CategoryManageMobile.vue` + `components/mobile/TagSheet.vue` offer the same; `components/TagPicker.vue` is used in the daily-expense form. Offline sql.js mirrors `tags` + `expense_tags`, and `SyncEngine` remaps offline-created tag IDs.

## Database Migration System

Database schema changes are managed strictly via csilk's native C migration engine (`<csilk/drivers/db/migration.h>`):
- **Versioned scripts**: `backend/sql/migrations/{sqlite,postgres}/` following Flyway naming `V<num>__<name>.sql`. Run `./scripts/check_migration_versions.sh` to enforce unique aligned versions and matching DDL object sets across both dialects.
- **Tracking table**: `schema_migrations` records `version`, `name`, `checksum` (SHA-256 CRLF-normalized), `applied_at`, `execution_time_ms`, `execution_time`.
- **Concurrency lock**: `schema_migration_lock` table acts as a distributed mutex with lease timeout to prevent multi-instance migration races. Under PostgreSQL, csilk provides full native prepared statement support (`?` rewritten to `$N`, `PQprepare`/`PQexecPrepared`), ensuring lock acquisition and statement execution run reliably.
- **Engine lifecycle**: Automatic discovery, version sorting, checksum validation (tamper detection), transactional application, and status reporting.
- **Auto-Baseline**: When booting against a pre-existing legacy database (where `users` table already exists but `schema_migrations` is missing), the engine automatically baselines versions `V001`~`V007` as applied. **Never drop or reinitialize production databases**.

Balance direction is handled centrally: `balance_apply_delta()` flips the sign for liability assets (`loan`, `credit_card`, `other_liability`) so net-worth calculations stay correct. Transaction types are registered in `common/tx_types.c` — always use `tx_type_lookup()` instead of hard-coding type checks.

All asset mutations are **ownership-filtered** (`WHERE id=? AND user_id=?`) as defense-in-depth: `balance_apply_delta()`, `apply_position_fc()`, `rollback_position_fc()`, and the ledger rebuild path each qualify `asset_id` by `user_id`, so a caller can never read or write another user's asset. A non-matching asset is treated as "not found" (position update no-ops). Always pass the transaction's `user_id` into these functions; the invariant `asset.user_id == tx.user_id` is already enforced at create time by `tx_asset_exists()`.

## AI Architecture — Unified AI Runtime

```text
AI Runtime (services/ai/runtime/)
├── Session       Session persistence, auto-title, history retrieval (runtime/session.h)
├── Context       Unified ai_runtime_context_t container (user, session, messages, tools, perm, trace)
├── Model         Model provider abstraction, prompt format, token/cost estimation (model/)
├── Tool          Tool registry & schema definition — tools NEVER manage LLMs directly (tools/)
├── Workflow      High-level workflows delegating execution to Runtime (workflow/)
├── Policy        Pre-execution security evaluation: permissions, risk, confirmation, frequency (policy/)
├── Trace         End-to-end tracing, tool spans, latency & cost accounting (trace/)
└── Memory        Sliding-window context memory & token budget truncation (memory/)
```

**Unified Runtime Execution Rules:**
- Controllers (`ai_controller.c`) and Workflows (`workflow/executor.c`) **MUST NOT** manage LLM calls or build manual conversation loops directly.
- All chat requests and streaming reports execute via `ai_runtime_execute_stream()` or `ai_runtime_execute()`.
- Tools run strictly through the Policy evaluation pipeline (`ai_policy_evaluate()` -> `ai_tool_dispatch_parsed()`).
- Runtime strictly enforces budgets: `max_iterations`, `timeout_ms`, `token_budget`, `tool_budget`, `cost_budget`, and `cancellation`.
- Error taxonomy is strictly differentiated: `AI_RUNTIME_ERR_MODEL`, `AI_RUNTIME_ERR_TOOL`, `AI_RUNTIME_ERR_POLICY`, `AI_RUNTIME_ERR_TIMEOUT`, `AI_RUNTIME_ERR_CONTEXT_OVERFLOW`, `AI_RUNTIME_ERR_VALIDATION`, `AI_RUNTIME_ERR_CANCELLED`.

## C Conventions

### Repository Pattern & Unified SQL Builder (STRICT)

```c
// infrastructure/repositories/<entity>_repo_impl.h
#pragma once
#include "csilk/csilk.h"
#include "common/db.h"

csilk_json_t* entity_list(csilk_db_pool_t* pool, int64_t user_id,
                           int64_t page, int64_t page_size, ...filters..., int64_t* total);
csilk_json_t* entity_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id);
int64_t entity_insert(csilk_db_pool_t* pool, int64_t user_id, ...params...);
int entity_update(csilk_db_pool_t* pool, int64_t user_id, int64_t id, ...params...);
int entity_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id);
// Fee-child helpers (transaction domain):
csilk_json_t* tx_child_fee_rows(csilk_db_pool_t* pool, int64_t user_id, int64_t parent_tx_id);
int           tx_delete_fee_children(csilk_db_pool_t* pool, int64_t user_id, int64_t parent_tx_id);
```
- Return `csilk_json_t*` directly; no model-struct conversion layer
- ALL SQL uses `?` placeholders with `csilk_db_query_param_json(pool, sql, params)`
- Raw SQL via `csilk_db_exec` is only acceptable for self-contained literals (e.g. fee-row insertion)
- **Unified parameterized dynamic SQL (`common/sql_builder.h`)**: Repositories building dynamic `WHERE`, `IN (...)`, or `UPDATE ... SET` clauses MUST use `mf_sql_builder_t` / `mf_sql_clause_t` (`mf_sql_init`, `mf_sql_append*`, `mf_sql_bind_*`, `mf_sql_set_*`, `mf_sql_ok`) so SQL fragments, parameter counts, and overflow checks stay coupled and fail closed.
- **Static DB contract gate (`scripts/check_db_contract.sh`)**: CI rejects legacy dynamic SQL macros/patterns (`strncat(`, `strcat(`, `SQL_APPEND`, `SQL_FMT`) inside `infrastructure/repositories/`, as well as any `csilk_json_get_number(` call across `infrastructure/repositories/`, `services/`, and `core/ledger/`.
- **No legacy `repositories/` directory** — all domain entity persistence SQL lives in `infrastructure/repositories/*_repo_impl.c`. Application use cases must never execute naked SQL; specialized low-level engines (`core/ledger/`, migration) manage internal operations directly.
- **Dynamic SQL fragments MUST use a matching `%s` specifier**: `snprintf(sql, ..., "...%s...", cond)` — a conditional SQL piece passed as an extra argument **without** a corresponding `%s` in the format string is silently dropped by `snprintf` (regression: `account_list` lost its `archived=0` filter and `ORDER BY` this way; guarded by test_link.sh Case 40 assertions).
- **Pre-build `clang-format` hook**: `backend/CMakeLists.txt` runs `clang-format >= 14` (`.clang-format`) over `src/**/*.{c,h}` during builds. Stage intentional formatting on touched files and revert unrelated formatting diffs on untouched files (`git checkout -- ...`) before committing.

### 用例层 `void* pool` 参数是刻意设计

`application/*/usecases.h` 中所有用例函数签名统一使用 `void* pool`（而非 `csilk_db_pool_t*`），这是 DDD 分层刻意的解耦设计——用例层不直接 include 基础设施层（`csilk_db_pool_t` 定义所在）头文件，仅在 `.c` 实现里做一次性强转 `(csilk_db_pool_t*)pool`。

这是**有意为之，不是疏漏**，请勿“修复”为强类型签名（改动面涉及 15 个 `usecases.h` 头文件 + 所有调用点，违背当前分层约束）。如需更强类型检查，可参考未来在 `common/db.h` 引入 `typedef csilk_db_pool_t* mf_db_pool_t` 的方案，但当前暂不实施。

### Service Pattern

- Extract params with `ctx_user_id(c)`, `csilk_get_param()`, `csilk_bind_json()`
- Call repositories; handle `balance_apply_delta()` / `apply_position()` for balance ops
- Build `csilk_json_t*` response; call `respond_ok()` / `respond_error()`
- Keep `BEGIN/COMMIT/ROLLBACK` blocks inside services

### Controller Pattern

```c
#include "interfaces/http/controllers/<domain>_controller.h"
#include "services/<domain>_service.h"

void <action>(csilk_ctx_t* c) {
    <domain>_service_<action>(c);
}

void register_<domain>_routes(csilk_app_t* app) {
    csilk_app_get_ext(app, "/api/<domain>", <action>, ...);
}
```

- Include service header, not repository header
- `main.c` includes only controller headers

### csilk JSON Ownership & DB Column Stringification Contract (STRICT)

`csilk_json_t` 的对象所有权模型具有三种必须严格遵守的隐式语义（详见 `deps/csilk/src/drivers/db/db.c:122`）：

1. **DB 驱动层统一序列化为 String 标量**：
   - `csilk_db_query_param_json` / `csilk_db_query_json_locked` 会将查询结果集中的**所有列值无差别序列化为 `csilk_json_string_new` 字符串标量**，不进行任何底层类型推断。
   - **数值与布尔**：必须通过 `common/db.h` 中的 `db_get_num()`、`db_get_int()`、`db_get_bool()`、`db_get_decimal()` 解析；**严禁**直接调用 `csilk_json_get_number()`（对字符串节点永远返回 `0.0`）。
   - **嵌套 JSON 列**（如 `tags`、`config_json`、`metadata`）：在 DB 返回的 JSON 行对象中是**未解析的 JSON 转义字符串标量**，绝非 JSON 数组或对象！向前端或上层交付前（如 `mf_format_expense_rows_with_tags`），必须显式执行一次 `csilk_json_parse()` 将字符串反序列化为真正的 `csilk_json_array/object`，并挂载回结果集。

2. **所有权转移（Ownership Transfer）**：
   - 将子对象/数组挂载到父节点（如 `csilk_json_array_append(arr, item)`、`csilk_json_add_object(parent, key, child)`）会**转移所有权**。父节点销毁时会级联 `csilk_json_free` 释放其所有子节点。挂载后严禁对子节点单独调用 `csilk_json_free`（会导致 Double-Free 崩溃）。

3. **视图借用 vs 跨文档深拷贝（View vs Deep-Copy）**：
   - `csilk_json_get(obj, key)` 与 `csilk_json_array_get(arr, idx)` 返回的是**借用指针（Borrowed View）**，生命周期与宿主文档绑定，禁止单独释放。
   - 若需将借用指针挂载到另一个独立的 JSON 文档中，**必须先通过 `csilk_json_copy()` 进行跨文档 Deep-Copy**。禁止跨文档直接指针挂载，否则原文档释放后立即引发 Use-After-Free (UAF)。

### Database & Number Parsing (STRICT)

- **NEVER** interpolate user input into SQL strings
- **ALWAYS** use `db_get_num(obj, "key")` and `db_get_int(obj, "key")` from `db.h`
- **NEVER** call `csilk_json_get_number()` directly — it returns `0.0` for string nodes
- **ALWAYS** use `parse_query_int_strict()` from `common/response.h` to parse HTTP query/path integer parameters; **NEVER** use `atoll()` which silently coerces invalid input to `0`. On failure, return HTTP 1002 (`respond_bad_request`).
- **ALWAYS** wrap multi-step balance/asset mutations in `db_tx_scope_begin()` / `db_tx_scope_commit()`, check `balance_apply_delta()` return codes, and rollback on failure.
- **Standalone CLI / shared DB modules** (`backend/tools/*.c`, `common/user_purge*.c`): keep standalone binaries decoupled from `minefolio_core`; set `PRAGMA foreign_keys = ON; PRAGMA busy_timeout = 5000;` on SQLite CLI pools; wrap multi-statement DB work calling `csilk_db_tx_scope_*` directly in `csilk_db_with_conn()` so multi-connection PostgreSQL pools pin a single connection slot cleanly (reentrant with outer `db_tx_scope_begin()`); never use `csilk_json_get_number()` on DB results (use `csilk_json_as_int64()` / `db_get_*`); clean up self-referencing trees (e.g., `categories`) leaf-first bottom-up rather than collapsing `parent_id = NULL` (which violates `V036` unique indexes).

### Response Envelope

All responses are HTTP 200 with JSON `{code, message, data}`:

| code | meaning |
|------|---------|
| 0 | OK |
| 1001 | Unauthorized (JWT missing/expired) |
| 1002 | Bad request / Validation failed |
| 1003 | Not found |
| 1004 | Conflict / Forbidden |

Use `respond_ok` / `respond_error` / `respond_bad_request` / `respond_unauthorized` / `respond_page_ok` from `common/response.h`. These functions are thin wrappers that delegate directly to csilk's core response envelope functions (`csilk_respond_ok`, `csilk_respond_fail`, `csilk_respond_page_ex`, `csilk_parse_pagination`), maintaining the legacy HTTP 200 contract and `"list"` pagination key for the Vue 3 frontend. On multi-step balance updates with `BEGIN TRANSACTION`, always `ROLLBACK` on failure before returning an error.

### Net Value PUT Gotcha

When updating an investment asset's `net_value` via `PUT /api/assets/:id`, declare `char nv_str[64]` **before** the `upd_params[]` array on the stack. Declaring it after can cause the compiler to reuse stack space and produce wrong values.

### Naming

- C repo functions: `<entity>_<action>` (e.g., `tx_list`, `tx_insert`)
- C service functions: keep existing names (e.g., `transactions_list`, `transactions_create`)
- C headers: `#pragma once`

## Building & Testing

- 构建目录必须是 `backend/build/`（`cmake -B build`）；禁止在 `backend/` 源码目录运行 in-source `cmake .`。
- Build system: CMake with **Makefiles** — never Ninja（csilk 存在 stale-dependency bug）。
- SQLite 3.35+ is required（21 个 repository 实现依赖 `RETURNING`）。
- CTest targets 与集成脚本清单、隔离运行方式详见 [`tests/README.md`](tests/README.md)。
