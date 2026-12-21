# Backend Tests

## Dual-Engine Integration Testing (`db_helper.sh`)

所有集成脚本都 source `db_helper.sh` 并同时支持 SQLite 与 PostgreSQL（`test_link.sh`、`test_2fa.sh`、`test_dca_cashflow.sh`、`test_ai_trace.sh`、`test_ai_tool_call.sh`、`test_market_sync.sh`、`test_ledgers.sh`、`test_fx_oauth.sh`、`test_scheduler.sh`、`test_ilink_scheduler_push.sh`、`test_im_bot.sh`、`test_im_bot_instance.sh`、`test_im_bind_auth.sh`、`test_gateway.sh`、`test_notifications.sh`、`test_db_helper.sh`）。

To run tests against PostgreSQL locally:

```bash
export MINEFOLIO_DB_DRIVER=postgres
export MINEFOLIO_DB_DSN="host=localhost port=5432 user=postgres password=postgres_password dbname=minefolio_test sslmode=disable"
export PGHOST=localhost PGPORT=5432 PGUSER=postgres PGPASSWORD=postgres_password PGDATABASE=minefolio_test
./tests/test_db_helper.sh            # helper self-test
./tests/test_link.sh                 # core integration test suite
```

CI runs dual-engine verification automatically: `.github/workflows/ci.yml` executes `backend` (SQLite) and `backend-postgres` (PostgreSQL 16 Alpine container) in parallel.

## Integration Scripts

```bash
cd backend
./tests/test_link.sh             # auth, accounts dimension, CRUD, balance联动, PnL, CSV, pagination, ledger rebuild, backup, AI trace/workflow/skills
./tests/test_ledgers.sh          # multi-ledger spaces, member & account/field RBAC
./tests/test_2fa.sh              # TOTP 2FA secret gen, QR code, enable/disable, login verification
./tests/test_dca_cashflow.sh     # DCA periodic purchase execution, cashflow calendar projection
./tests/test_ai_trace.sh         # AI conversation traces, token usage, tool spans
./tests/test_ai_tool_call.sh     # AI tool-call loop vs mock OpenAI server
./tests/test_ai_truncate.sh      # edit-resend server history truncation, SSE message-id events, regenerate semantics
./tests/test_ai_loop_hardening.sh # transient retry, budget wrap-up, duplicate-call guard, timeout, confirmation enforcement
./tests/test_market_sync.sh      # Multi-source market quotes, caching, bulk sync
./tests/test_fx_oauth.sh         # Exchange rates, FX gain/loss PnL, receipt OCR, OAuth2/OIDC SSO
./tests/test_mcp.sh              # MCP stdio/HTTP server config + chat tool-call dispatch routing
./tests/test_mcp_server.sh       # external POST /mcp JSON-RPC protocol & unauth/internal_only guards
./tests/test_report_isolation.sh # Expense monthly/report isolation regression (user_id + ledger_id)
./tests/test_ai_news_isolation.sh # AI news digest isolation & holdings snapshot privacy masking
./tests/test_scheduler.sh        # Scheduled jobs CRUD, built-in tasks, toggle, run logs, notification channels
./tests/test_im_bot.sh           # IM bot bindings, bind tokens, /im/*/chat & path whitelist
./tests/test_im_bind_auth.sh     # IM credential bind-auth endpoint & hijack protection
./tests/test_gateway.sh          # End-to-end IM gateway CLI -> backend read-only query & write convergence
./tests/test_ilink_scheduler_push.sh # iLink scheduler push/outbox lifecycle
./tests/test_im_bot_instance.sh  # IM bot instance relogin/epoch and binding lifecycle
./tests/test_notifications.sh    # Notification center REST API, producers, user/ledger isolation
```

Additional scripts: `test_db_helper.sh` (helper self-test), `test_full.sh`, and `test_link_nocleanup.sh`. For gateway tests run `npm --prefix gateway test` (adapters + iLink).

Tests start real servers with temp SQLite DBs, exercise all API endpoints via curl/JSON, and verify database state directly with `sqlite3`. `test_ai_tool_call.sh`, `test_ai_truncate.sh` and `test_ai_loop_hardening.sh` also start `mock_ai_tool_server.js` (node) as their AI provider. Run before committing any changes.

## Test Layers — Which One to Add

| Layer | Where | Use when | Example |
|-------|-------|----------|---------|
| Unit (CTest) | `tests/unit/test_*.c` | Pure business rules, financial arithmetic, a single use case with mocked infra; no HTTP or DB server needed | `test_money.c`, `test_ai_policy.c` |
| Integration | `tests/test_*.sh` | Cross-layer behavior: HTTP endpoints, persistence, auth/RBAC, background jobs, dual-engine (SQLite + PostgreSQL) semantics | `test_link.sh`, `test_ledgers.sh` |
| Frontend unit | `frontend/tests/*.spec.ts` | Component/store/composable behavior, offline sync and WASM DB paths | `sync.engine.spec.ts`, `mobile-memory-drawer.spec.ts` |
| E2E | `frontend/e2e/*.spec.ts` | Full user journeys in a browser (mobile + fullstack projects run in CI; desktop needs a deployed service) | `mobile-offline-sync.spec.ts` |

Prefer the lowest layer that proves the behavior. Add an integration test only when the bug depends on HTTP, SQL, or process boundaries — and remember it runs twice (SQLite + PostgreSQL). Keep integration scripts deterministic: isolated temp DB, fixed ports/mocks, no reliance on wall-clock ordering.

**E2E manifest**: `scripts/check_e2e_manifest.sh` parses the `testMatch` / `testIgnore` rules from both Playwright configs and fails when a spec matches no project, matches several, or belongs to a project that CI never runs (unless it is in `CI_SKIPPED_PROJECTS`). It runs in CI preflight and in both `verify.sh` modes.

**Flaky tests**: Vitest retries once in CI only (`retry: process.env.CI ? 1 : 0` in both configs); local runs stay strict. Every retry is logged to the CI step summary (`frontend/tests/setup.ts`). A flaky test must be registered in `frontend/tests/flaky-registry.json` with a reason and a `removeBy` deadline; `scripts/check_flaky_registry.sh` runs in CI preflight and fails on expired entries. Prefer fixing the timing/root cause (deterministic waits over fixed sleeps, explicit mocks over `mock*Once` queues) over relying on the retry.

## Unified Runners

```bash
./scripts/test.sh list fast | sed -E 's/^[[:space:]]*[0-9]+[[:space:]]+//'  # canonical fast suite names
./scripts/test.sh fast                       # run all fast integration suites locally
./scripts/test.sh test_2fa.sh                # run a single suite (log written under backend/build/test-logs)
./scripts/verify.sh                          # staged-change pre-commit checks (lint/format/typecheck/unit + contracts)
./scripts/verify.sh --all                    # full local verification: isolated build/CTest, coverage gates, canonical integration suites, E2E, both builds
./scripts/verify.sh --print-gates            # list the repo-wide contract gates verify.sh enforces
./scripts/backend_coverage.sh                # backend unit coverage gate (local mirror of the CI backend-coverage job)
./scripts/check_test_manifest.sh --self-test # prove the manifest guard catches an orphan test script
./scripts/check_verify_ci_parity.sh --self-test  # prove the parity guard catches a gate missing from verify.sh
```

`scripts/test.sh` owns the canonical `fast` list; `slow` (`test_full.sh`, `test_ai_loop_hardening.sh`, `test_link_nocleanup.sh`) and helper self-tests are excluded. CI consumes `scripts/test.sh list fast` instead of a hardcoded copy, so a newly added suite runs in CI as soon as it is classified here. `run_isolated.sh integration` (used by `verify.sh --all`) derives its suites from the same canonical list and appends only `test_ai_loop_hardening.sh` to mirror CI; `scripts/check_test_manifest.sh` guards both consumers against drift.

## Repo-Wide Contract Gates

`scripts/verify.sh` enforces a `CONTRACT_GATES` list in **both** `--staged` and `--all` (`./scripts/verify.sh --print-gates` is the canonical source of truth). These are sub-second, python3-only checks over invariants that no amount of local testing re-derives, so they must never be CI-only — a gate that cannot fail locally is exactly how CI ends up catching what the pre-commit check should have:

| Gate | Guards |
|---|---|
| `check_db_contract.sh` | DB JSON contract |
| `check_layering_contract.sh` | backend unidirectional layering & `#pragma once` header guard |
| `check_migration_versions.sh` | migration version contract |
| `check_test_manifest.sh` | integration suite list ⇄ CI parity |
| `check_flaky_registry.sh` | flaky entries well-formed, not expired |
| `check_e2e_manifest.sh` | every Playwright spec owned by a CI-executed project |
| `check_e2e_route_coverage.sh` | primary desktop routes covered by fullstack E2E |
| `check_line_limits.sh` | `< 800` line ratchet (baseline files may shrink, never grow) |
| `check_i18n_hardcoded_cn.sh` | incremental ratchet against hardcoded CJK strings in Vue views/components |
| `check_openapi_contract.sh` | OpenAPI 3.1.0 spec validity, route coverage & generated types sync |
| `check_verify_ci_parity.sh` | `CONTRACT_GATES` ⇄ CI preflight parity |

**Adding a gate**: before adding a new `check_*.sh` script, first evaluate whether the check can be folded into an existing gate (to avoid bloating the 11-script `CONTRACT_GATES` / CI `preflight` mirror). Only add a standalone script for a genuinely distinct domain, then register it in `CONTRACT_GATES` in `scripts/verify.sh` **and** add a step to the CI `preflight` job, and run `./scripts/check_verify_ci_parity.sh`. The parity guard fails when a gate is enforced on only one side — either it cannot fail locally, or CI does not enforce it at all. `--self-test` proves the guard rejects a drifted `verify.sh`.

Note that line limits are enforced by `check_line_limits.sh` (ratchet baseline), not by an inline `< 800` threshold: the inline version flagged all 52 legacy baseline files and made `verify.sh --all` fail unconditionally.

## Backend Coverage Gate

`scripts/backend_coverage.sh` mirrors the CI `backend-coverage` job so the thresholds are reachable from `verify.sh --all` instead of only from CI:

- overall `src/**`: lines ≥ 40 / functions ≥ 50 / branches ≥ 29;
- financial + ledger core (`src/core/financial/`, `src/core/ledger/`): lines ≥ 75 / functions ≥ 90 / branches ≥ 60;
- diff coverage on changed lines via `scripts/diff_coverage_gate.sh backend/coverage.xml`.

It configures `backend/build-cov` with `-DMINEFOLIO_COVERAGE=ON` when absent, builds and runs CTest through `run_isolated.sh` (never bare), deletes stale `.gcda` first (clean-run guarantee), and stamps `coverage/coverage-run.json` so the diff gate cannot accept a stale report. `gcov` is auto-detected to match the build's compiler — CI pins `gcov-14` for `gcc-14` because an older default `gcov` rejects the `.gcda` format and exits 3. Env: `MINEFOLIO_COVERAGE_BUILD_DIR`, `MINEFOLIO_GCOVR`, `MINEFOLIO_GCOV`, `MINEFOLIO_SKIP_DIFF_COVER=1` (report-only). Raise thresholds together with new tests; never lower them to turn a red build green.

## Integration Test Manifest Contract

`scripts/check_test_manifest.sh` runs in the CI preflight job and fails when:

- a `test_*.sh` exists on disk but is neither in the canonical `fast` list nor classified as slow/excluded in `scripts/test.sh`;
- a canonical script is missing on disk;
- a workflow hardcodes a non-slow test script, or stops consuming the canonical list.

When adding a suite, decide its group in `scripts/test.sh`, then run `./scripts/check_test_manifest.sh` before committing. Deliberately slow suites may stay explicit in workflows (they are allowlisted via `SLOW_LIST`).

## Unit Tests (CTest)

Unit/CLI targets are declared in `backend/CMakeLists.txt` and cover financial core, ledger engine + checkpoint rebuild, domain rules, SQL builder, user purge, CLI, migration engine, AI runtime/policy/nonces/batch confirmation, MCP client/pool/risk, FX semantics, portfolio PnL alignment, scheduler, RBAC, async tasks, and backup. Always run them through the isolated runner (see below), never bare `ctest`.

### cmocka-backed unit tests

New unit tests — and existing tests being migrated, starting with `infrastructure/repositories/` coverage — use the lightweight [cmocka](https://cmocka.org/) framework (Apache-2.0; CI installs `libcmocka-dev`). Include `tests/unit/cmocka_compat.h` for the named assertions (`CHECK`, `CHECK_INT_EQUALS`, `CHECK_STRING_EQUAL`, `CHECK_NOT_NULL`, …) and register the target with `add_cmocka_test()` instead of a bare `add_test()`. A failing assertion prints the case name, file and line, unwinds only the current case, and still runs the rest of the group; CTest sees a non-zero exit code.

`MINEFOLIO_CMOCKA` controls discovery: `AUTO` (default) enables cmocka tests when pkg-config finds the library and skips them otherwise; `ON` makes it a hard requirement; `OFF` skips them. The fallback keeps builds without the dev package unchanged. `add_cmocka_test()` is ASan-compatible — the same targets run in the sanitizer workflow.

### Shared test DB bootstrap

`tests/util/test_db_setup.c` exposes `mf_test_db_setup(db_path)`. Every unit test that needs a real database should call it instead of reading `sql/migration.sql` and hardcoding individual migration versions (e.g. the old `V036__...` in `test_user_purge.c`). It globs `sql/migrations/<dialect>/V*.sql`, applies them in version order via `csilk_db_exec`, and returns the initialized pool (also available through `db_get_pool()`). The dialect follows `MINEFOLIO_DB_DRIVER`; SQLite databases are unlinked first. Do **not** apply `sql/migration.sql` before the migrations — it is a full schema snapshot and re-applying early `ALTER TABLE ... ADD COLUMN` migrations will fail with duplicate columns.

## Memory-Isolated Build & Testing (MANDATORY Locally)

**Rule: 本机编译与测试必须通过 `backend/tests/run_isolated.sh` 执行（cgroups v2 `systemd-run` 内存隔离 + ASan RSS 上限），禁止裸跑 `cmake --build ... --parallel` / `ctest` 不限并行、不限内存**——本机构建/ASan 测试曾导致主机内存不足。若环境不支持 cgroups v2（helper 自动降级为 `none`），至少显式限制并行度（`-j 4`）。

To prevent ASan/UBSan builds or runaway allocations in tests from exhausting host RAM or swap:

- **CMake Sanitizer Build**: `-DMINEFOLIO_SANITIZE=ON` enables `-fsanitize=address,undefined -fno-omit-frame-pointer -g` and generates `CTestCustom.cmake` with default `ASAN_OPTIONS="hard_rss_limit_mb=2048:detect_leaks=1:abort_on_error=1"`, `UBSAN_OPTIONS`, and `LSAN_OPTIONS` (`.lsan-suppressions`).
- **cgroups v2 Isolation (`systemd-run`)**: `backend/tests/cgroup_helper.sh` wraps `./minefolio` test server launches via `systemd-run --user --scope -p MemoryMax=2G -p MemorySwapMax=0` (when systemd cgroups v2 is available; disabled via `MINEFOLIO_ISOLATE_CGROUP=0`). Use `backend/tests/run_isolated.sh` for safe builds and test runs:

  ```bash
  ./backend/tests/run_isolated.sh build backend/build-asan     # capped parallel jobs & memory
  ./backend/tests/run_isolated.sh unit backend/build-asan      # ctest inside MemoryMax=4G, MemorySwapMax=0
  ./backend/tests/run_isolated.sh integration backend/build-asan
  ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_tools
  ```

  Tunables: `-m/--mem <limit>` (cgroups MemoryMax, e.g. `2G`/`4G`), `-j/--jobs <N>` (default 4 on 32-core hosts), `--rss <MB>` (ASan `hard_rss_limit_mb`, default 2048); env `MINEFOLIO_TEST_MEM_MAX` / `MINEFOLIO_TEST_SWAP_MAX` override the scope limits.
  `integration` mode wraps every suite in `timeout -k 10s $SINGLE_SUITE_TIMEOUT_SECS` (default `180`s). A timed-out or failed suite is marked `TIMEOUT`/`FAIL`, the remaining suites still run, and the command exits 1 if any suite failed — one hung script cannot block the whole mode.
