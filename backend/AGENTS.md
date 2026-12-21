# Backend — C23 / csilk Guidelines

> Global build/isolation/commit rules: [`../AGENTS.md`](../AGENTS.md) · Architecture & schema: [`../docs/architecture.md`](../docs/architecture.md) · Tests: [`tests/README.md`](tests/README.md)

## Architecture & Layering (STRICT)

One-way dependencies across all business domains (25 `domain/` dirs, 26 `application/` dirs: `account`, `ai`, `asset`, `auth`, `budget`, `cashflow`, `category`, `daily_expense`, `dca`, `file`, `holding_import`, `import_export`, `insight`, `ledger`, `market`, `mcp`, `notification`, `portfolio`, `recurring`, `report`, `scheduler`, `skill`, `sync`, `tag`, `task`, `transaction`, `transfer`):

- `main.c` → includes **only** `interfaces/http/controllers/*_controller.h`
- `interfaces/http/controllers/*` → `application/*`, `dtos/` (never include repo headers directly)
- `application/*` → `domain/*`, `infrastructure/*`, `core/*`, `common/` (pure orchestration, **zero naked SQL**)
- `domain/*` → pure C contracts + `core/financial/` (**zero** csilk/HTTP/JSON/DB deps)
- `infrastructure/repositories/*_repo_impl.c` → `common/db.h`, `domain/*`, `core/financial/` (legacy `repositories/` is gone)
- **Typed opaque pool (`common/pool_fwd.h`)**: `domain/` and `application/` headers include `common/pool_fwd.h` (zero-dependency forward declaration `typedef struct csilk_db_pool_s csilk_db_pool_t;`) and take `csilk_db_pool_t* pool` — never `void* pool`.

## Database, SQL & `csilk_json_t` Contract

- **Parameterized SQL**: repos return `csilk_json_t*`; all SQL uses `?` with `csilk_db_query_param_json_typed()` / `csilk_db_exec_param_typed()` and `db_param_*()` (`common/db_params.h`) for native typed bindings. Dynamic `WHERE`/`IN`/`UPDATE` MUST use `mf_sql_builder_t` (`common/sql_builder.h`). Verify with `./scripts/check_db_contract.sh` (bans `strncat`, `strcat`, `SQL_APPEND`, `SQL_FMT`, `csilk_json_get_number`, `csilk_json_get_int` across all of `backend/src/`).
- **Dynamic `%s` guard**: conditional fragments passed to `snprintf(sql, ..., cond)` are silently dropped if `%s` is missing in the format string.
- **Stringified DB columns**: `csilk_db_query_param_json` serializes **every** column as `csilk_json_string_new`.
  - Numbers/bools: **MUST** use `db_get_num/int/bool/decimal` (`common/db.h`); **NEVER** `csilk_json_get_number()` or `csilk_json_get_int()` (compiler-poisoned in `minefolio_core` via `MINEFOLIO_STRICT_DB_JSON=1`).
  - Nested JSON columns (`tags`, `config_json`, `metadata`): returned as escaped strings — deserialize with `csilk_json_parse()` before returning to callers.
- **JSON ownership**: attaching (`csilk_json_array_append`, `csilk_json_add_object`) transfers ownership (never free child after). `csilk_json_get` / `array_get` returns a **borrowed view** — use `csilk_json_copy()` before attaching to another document.
- **Query/path ints**: parse with `parse_query_int_strict()` (`common/response.h`), never `atoll()`; fail with `1002`.
- **Standalone CLIs** (`backend/tools/*.c`, `common/user_purge*.c`): keep decoupled from `minefolio_core`; set `PRAGMA foreign_keys = ON; PRAGMA busy_timeout = 5000;` on SQLite; wrap direct `csilk_db_tx_scope_*` multi-statement work in `csilk_db_with_conn()`; delete self-referencing trees (e.g. `categories`) bottom-up leaf-first.

## Financial, Ledger & Transaction Invariants

- **Fixed-point precision ([ADR-006](../docs/adr/ADR-006-fixed-point-boundary-string-contract.md))**: aggregate in `decimal_t` (`core/financial/decimal.h`), convert to `double` only at DTO boundary (`mf_round_to_decimals`). DB reads/writes use `CAST(... AS TEXT)` + `db_get_decimal/*_to_string*` and `*_str` command fields; **ban** `CAST(... AS REAL)` and `double → snprintf` DB writes.
- **Tx scope & savepoints**: wrap multi-step balance/position mutations in `db_tx_scope_begin()/commit()` and rollback on any error. `balance_apply_delta_m()` opens its **own internal savepoint** (nesting is safe but mind SQLite depth).
- **Balance & ownership**: `balance_apply_delta()` (`common/balance.h`) flips sign for liabilities (`loan`, `credit_card`, `other_liability`); use `tx_type_lookup()` (`common/tx_types.c`). All asset mutations (`balance_apply_delta`, `apply_position_fc`, `rollback_position_fc`, rebuild) MUST filter `WHERE id=? AND user_id=?`.
- **Fee child rollback**: deleting a transaction MUST `tx_child_fee_rows()` → reverse each via `balance_apply_delta()` → `tx_delete_fee_children()` → delete parent. Fee row `note` must be non-empty (fallback `"fee"`).
- **Transfer pairing on delete**: precedence is `parent_tx_id` > V014 (`from_tx_id`/`to_tx_id`) > `(from_asset_id, to_asset_id, amount)` legacy fallback (**keep fallback** for pre-V014 rows).
- **Investment positions**: sell reduces `cost_basis` proportionally; PnL report uses `total_cost_for_pnl` (excl. fee) — never mix them. Switching investment ↔ non-investment tx types MUST rollback old position & balance before applying new tx.
- **Ledger snapshots (V020)**: only `core/ledger/` writes `ledger_snapshots`. Editing/deleting a tx on/before a snapshot date MUST call `ledger_snapshot_invalidate_from(pool, user_id, asset_id, from_date)`.
- **Net Value `PUT` stack gotcha**: in `PUT /api/assets/:id`, declare `char nv_str[64]` **before** `upd_params[]` on the stack to avoid stack-slot reuse corruption.

## Domain, Security & Runtime Guardrails

- **Migrations**: `backend/sql/migrations/{sqlite,postgres}/V<num>__<name>.sql`; SQLite 3.35+ (`RETURNING`). Run `./scripts/check_migration_versions.sh` to verify dual-dialect alignment. Engine auto-baselines `V001~V007`; **never drop production DBs**.
- **Accounts & RBAC (V017/V031)**: accounts are pure containers (`SUM(assets.current_value)`); **never rename `'默认账户'` literal**; `account_id <= 0` falls back to default account. Enforce visibility/masking/write guards via `MF_RBAC_ASSET_VISIBLE_SQL`, `MF_RBAC_ASSET_UNMASKED_SQL`, and `MF_ACCOUNT_ACTION_WRITE_TX`.
- **Tags (V041/V042)**: `tag_seed_state.seed_version` drives incremental seeding (`0`→all, `1`→v2 delta, `≥2`→no-op). **Never reorder `s_default_tags[]` or change `TAG_SEED_V1_COUNT`** — append new batches and bump `TAG_SEED_CURRENT`.
- **AI Runtime ([docs/ai-runtime-architecture.md](../docs/ai-runtime-architecture.md))**: controllers/workflows MUST run via `ai_runtime_execute(_stream)()` + `ai_policy_evaluate()` (never hand-roll LLM loops). Any confirmation-style tool MUST consume nonces via `ai_confirmation_verify_and_consume()`.
- **File uploads**: parse via `file_parser.h` (`mkstemps` 0600 temp files, auto-unlinked).
- **`/mcp` protocol**: unauthenticated/rate-limited `POST /mcp` returns JSON-RPC `-32001` (`jwt_middleware.c`, `rate_limit.c`).
- **HTTP response envelope**: always HTTP 200 JSON `{code, message, data}` (`0` OK, `1001` Unauthorized, `1002` Bad request, `1003` Not found, `1004` Conflict/Forbidden) via `common/response.h`.
- **Naming**: C headers `#pragma once`; repos `<entity>_<action>`; services keep existing `<domain>_<action>` names.
