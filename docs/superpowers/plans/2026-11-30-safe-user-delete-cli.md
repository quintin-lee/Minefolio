# Minefolio CLI 安全删除用户及相关数据 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Implement a safe, transactional user deletion CLI tool (`delete-user`) backed by a shared C purge engine (`user_purge`) that fixes all cascade/FK gaps, handles shared-ledger ownership reassignment (Option 1), enforces pre-delete backup/confirmation gates, and keeps Web Admin deletion aligned.

**Architecture:** Extract a zero-heavy-dependency C23 module `backend/src/common/user_purge.{h,c}` + `backend/src/common/user_purge_transfer.c` compiled into both `minefolio_core` and the standalone `backend/tools/delete-user.c` binary (modeled on `reset-password.c`, linking only `csilk`, `crypto`, `pthread`, `sqlite3`, and `${PQ_LIBRARIES}`). Wire `mf_auth_repo_delete_user_cascade_ex()` through the repository/usecase layer so Web Admin receives `1004` on shared-ledger conflicts, add `/app/delete-user` to `Dockerfile`, and expose `scripts/delete-user.sh` under `scripts/minefolio.sh delete-user`.

**Tech Stack:** C23, csilk DB pool & `csilk_db_tx_scope_t`, SQLite3 (`PRAGMA foreign_keys=ON`, Online Backup API), PostgreSQL (`libpq`), CMake, CTest, Bash.

**Spec:** `docs/superpowers/specs/2026-11-30-safe-user-delete-cli-design.md`

## Global Constraints

- Standalone `delete-user` binary MUST NOT link `minefolio_core`, `CURL::libcurl`, or `config_secret_get`; link only `csilk crypto pthread sqlite3 ${PQ_LIBRARIES}`.
- All new/modified `.c`/`.h` source files MUST stay strictly `< 800` lines (`backend/src/common/user_purge.c` and `user_purge_transfer.c` split cleanly by responsibility).
- Database result extraction in `src/` MUST use `csilk_json_as_int64()` / `csilk_json_get_string()` (never `csilk_json_get_number()`, enforced by `scripts/check_db_contract.sh`).
- Global/system tables (`ai_settings`, `exchange_rates`, `exchange_rate_history`, `market_indices`, `market_news_digests`, `schema_migrations`, `schema_migration_lock`) MUST NEVER be modified or deleted.
- Every mutating query step (`csilk_db_exec_param`) MUST check its return value and roll back the entire `csilk_db_tx_scope_t` immediately on non-zero return.
- SQLite connections opened outside `db_init()` MUST execute `PRAGMA foreign_keys=ON; PRAGMA busy_timeout=5000;` before any inspection or deletion.

## Review Focus

- Shared-ledger transfer (`--transfer-ledgers-to`) when the recipient already has same-name categories, accounts (`UNIQUE(user_id, ledger_id, name)`), budgets (`UNIQUE(user_id, ledger_id, category_id)`), or seed/insight state rows inside the same ledger — must merge/disambiguate without hitting unique-index constraint errors while leaving the target's private default ledger deleted.
- Non-owner member (`editor`) deletion when other ledger members reference the target's `categories` (`ON DELETE RESTRICT`), `accounts` (`ON DELETE RESTRICT`), or `assets` (`ON DELETE CASCADE`) — default MUST block with exact ledger conflict details; `--reassign-member-refs` MUST hand referenced rows over to that ledger's `owner_id`.
- Last active admin guard when only disabled admins (`role='admin' AND disabled=1`) remain — must treat disabled admins as inactive (`active_admin_count` excludes disabled admins) and block unless `--force-last-admin` is explicitly passed.
- Non-interactive execution guard (`stdin` not a TTY or piped EOF): omitting `--yes` or `--confirm <username>` (or passing a mismatched/blank confirmation) MUST exit with `71` or `2` without mutating any table.
- Backup hard gates: SQLite with an unwritable/invalid `--backup-dir` (or file collision) MUST fail with exit code `1` before starting any delete transaction; PostgreSQL without `--no-backup` MUST fail with exit code `1`.

---

### Task 1: Shared User Purge Engine (`inspect`, `transfer`, `execute`)

**Files:**
- Create: `backend/src/common/user_purge.h`
- Create: `backend/src/common/user_purge.c`
- Create: `backend/src/common/user_purge_transfer.c`
- Create: `backend/src/common/user_purge_internal.h`
- Test: `backend/tests/unit/test_user_purge.c`
- Modify: `backend/CMakeLists.txt` (register `test_user_purge`)

**Interfaces:**
- Produces:
  - `mf_user_purge_table_stat_t`, `mf_user_purge_ledger_conflict_t`, `mf_user_purge_report_t`, `mf_user_purge_options_t`
  - `int mf_user_purge_find_user(csilk_db_pool_t* pool, const char* username_or_null, int64_t user_id, int64_t* out_id, char* out_username, size_t uname_sz, char* out_role, size_t role_sz, bool* out_disabled);`
  - `int mf_user_purge_inspect(csilk_db_pool_t* pool, int64_t target_uid, mf_user_purge_report_t* out_report, char* err_buf, size_t err_sz);`
  - `void mf_user_purge_report_free(mf_user_purge_report_t* report);`
  - `int mf_user_purge_execute(csilk_db_pool_t* pool, int64_t target_uid, const mf_user_purge_options_t* opts, mf_user_purge_report_t* out_before_opt, char* err_buf, size_t err_sz);`
    (Return codes: `0` success, `-2` policy/conflict rejection with explanation in `err_buf`, `-3` user or recipient not found, `-1` DB/transaction error)
  - Internal helper declared in `user_purge_internal.h` (included only by `user_purge.c` & `user_purge_transfer.c`):
    `int mf_user_purge_transfer_ledger_data(csilk_db_pool_t* pool, int64_t ledger_id, int64_t from_uid, const char* from_username, int64_t to_uid, bool only_cross_referenced_root_entities, char* err_buf, size_t err_sz);`

- [ ] **Step 1: Write the failing unit test `backend/tests/unit/test_user_purge.c` and register it in `backend/CMakeLists.txt`**

Cover all of the following test functions:
1. `test_purge_inspect_and_execute_full_42_tables`: seed `users` (target user `alice` + untouched user `bob` + global `ai_settings(id=1)` + `admin` user `root_admin`), insert at least 1 row for `alice` into all 42 user-scoped tables (explicitly verifying previously missed `savings_goals`, `mcp_server`, `mcp_server_tool`, `im_bot_instances`, `im_push_outbox`, `im_pending_actions`), assert `mf_user_purge_inspect` reports `total_related_rows >= 42` without modifying DB (`users` count unchanged), then assert `mf_user_purge_execute` returns `0` and leaves `0` rows for `alice` across all 42 tables while preserving `ai_settings(id=1)` and all `bob` rows.
2. `test_purge_last_active_admin_guard_with_disabled_admin`: make only 1 enabled admin and 1 disabled admin (`disabled=1, role='admin'`); assert `mf_user_purge_execute(..., force_last_admin=false)` returns `-2`, and with `force_last_admin=true` returns `0`.
3. `test_purge_shared_ledger_transfer_option1_collision_safe`: owner `alice` owns shared ledger `L_shared` with member `bob` + private ledger `L_priv`; both `alice` and `bob` have categories named `"餐饮"` and accounts named `"招行卡"` and budgets for `"餐饮"` inside `L_shared`, while `bob` also has an asset linked to `alice`'s account/category and `alice` has tags on transferred `daily_expenses`. Verify:
   - Default `mf_user_purge_execute` (`transfer_ledgers_to_uid=0`) returns `-2` mentioning `L_shared` and preserves everything rolled back cleanly;
   - With `transfer_ledgers_to_uid=bob.id`, returns `0`: `L_shared` now has `owner_id=bob.id, is_default=0`, `bob` remains `'owner'` in `ledger_members`, `alice`'s `L_priv` is deleted, `bob`'s existing `"招行卡"` and `alice`'s disambiguated account both survive cleanly with `bob` owning both, `alice`'s duplicate `"餐饮"` merged into `bob`'s canonical category and all `assets`/`transactions`/`daily_expenses`/`budgets` stay valid under `PRAGMA foreign_keys=ON`.
4. `test_purge_non_owner_member_cross_user_refs`: owner `carol` owns `L_c`, editor `alice` created an account/category/asset in `L_c` referenced by `carol`'s asset/transaction; default execute returns `-2` mentioning `L_c`; `opts.reassign_member_refs = true` returns `0`, transferring referenced rows to `carol` cleanly and deleting `alice`.
5. `test_purge_empty_shared_ledger_guard`: owner `alice` has shared ledger with member `bob` who has 0 data; default returns `-2`, `opts.force_shared_ledgers = true` returns `0`.

Add to `backend/CMakeLists.txt`:
```cmake
add_executable(test_user_purge tests/unit/test_user_purge.c src/common/user_purge.c src/common/user_purge_transfer.c)
target_include_directories(test_user_purge PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(PQ_INCLUDE_DIRS)
    target_include_directories(test_user_purge PRIVATE ${PQ_INCLUDE_DIRS})
endif()
target_compile_definitions(test_user_purge PRIVATE _GNU_SOURCE)
target_compile_options(test_user_purge PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-parameter -UNDEBUG)
target_link_libraries(test_user_purge PRIVATE csilk crypto pthread sqlite3 ${PQ_LIBRARIES} m)
add_test(NAME test_user_purge COMMAND test_user_purge)
```
Note: `test_user_purge` uses SQL schema from `backend/sql/migration.sql` (via `copy_assets` or reading `sql/migration.sql`, add `add_dependencies(test_user_purge copy_assets)` and run via `csilk` DB migration or executing `sql/migration.sql` inside test helper with `PRAGMA foreign_keys=ON`). Wait — using `csilk_migration` (`sql/migrations/sqlite`) or reading `sql/migration.sql` avoids pulling `minefolio_core`! Let `test_user_purge` initialize schema directly via `sqlite3` / `csilk_db_pool_new_ex` + running `sql/migrations/sqlite/V*.sql` or `sql/migration.sql`, asserting strict compile independence from `minefolio_core`!

- [ ] **Step 2: Run build to verify fail**

Run: `cmake --build backend/build --target test_user_purge`
Expected: FAIL (`user_purge.h` not found).

- [ ] **Step 3: Implement `backend/src/common/user_purge.h`, `user_purge_internal.h`, `user_purge_transfer.c`, and `user_purge.c`**

Key details to implement cleanly:
- Query all 42 user tables via a unified table-spec descriptor array (no duplicated 42-way boilerplate: table name, `WHERE` count SQL, `WHERE` delete order, matching parameter count).
- Ensure strict `csilk_db_exec_param` / `csilk_db_query_param_json` error checking at every statement — fail fast & rollback `csilk_db_tx_scope_t` cleanly with `err_buf` identifying the failing step/table.
- Reassign transferred shared ledgers & cross-user referenced rows BEFORE running user-scoped `DELETE` queries, handling:
  - `categories` canonical merge (top-down roots first, then children, remapping `categories.parent_id`, `assets.category_id`, `transactions.category_id`, `daily_expenses.category_id`, `import_rules.category_id`, `budgets.category_id`, then deleting merged source categories and reassigning remaining ones).
  - `accounts` unique name disambiguation (`<name>` -> `<name> (<from_username>)` / `<name> (<from_username> #N)` if collision exists on `(to_uid, ledger_id)`).
  - `budgets` collision cleanup (`DELETE` duplicate `(to_uid, ledger_id, category_id)` before `UPDATE budgets SET user_id = ?`).
  - `tags` / `expense_tags` preservation for transferred `daily_expenses` (re-point or copy tag for recipient if collision, else reassign referenced tags before personal tags cleanup).
  - Ledger-scoped AI/seed tables (`category_seed_state`, `ai_news_reports`, `ai_insight_dismissals`, `ai_insight_push_prefs`, `ai_user_memories`) deduplicated before reassigning to `to_uid`.
  - When `only_cross_referenced_root_entities == true` (non-owner member cleanup with `--reassign-member-refs`): reassign ONLY the `categories`, `accounts`, and `assets` rows in `ledger_id` that have references from other users (`user_id != from_uid` in `assets`/`transactions`/`daily_expenses`/`budgets`/`categories`), plus clear `account_permissions` for `from_uid`.
- Keep every file `< 700` lines and clean under `-Wall -Wextra -Wpedantic`.

- [ ] **Step 4: Run `test_user_purge` to verify pass**

Run: `cmake --build backend/build --target test_user_purge -j4 && ctest --test-dir backend/build -R test_user_purge --output-on-failure`
Expected: PASS (`test_user_purge` 100% passed).

- [ ] **Step 5: Commit Task 1**

```bash
git add backend/src/common/user_purge.h backend/src/common/user_purge_internal.h backend/src/common/user_purge.c backend/src/common/user_purge_transfer.c backend/tests/unit/test_user_purge.c backend/CMakeLists.txt
git commit -m "feat(db): ✨ add unified mf_user_purge inspect, transfer, and cascade engine"
```

---

### Task 2: Wire `user_purge` into Auth Repository & Admin Usecase

**Files:**
- Modify: `backend/src/domain/auth/repository.h:100-108`
- Modify: `backend/src/infrastructure/repositories/auth_repo_impl.c:720-816`
- Modify: `backend/src/application/auth/usecases_admin.c:568-635`
- Test: `backend/tests/unit/test_admin_user_management.c`

**Interfaces:**
- Consumes: `mf_user_purge_execute`, `mf_user_purge_options_t` from `common/user_purge.h`
- Produces: `int mf_auth_repo_delete_user_cascade_ex(void* pool, int64_t user_id, char* out_err, size_t out_err_sz);` (returns `0` ok, `-2` policy/shared-ledger conflict, `-1` DB error)

- [ ] **Step 1: Add regression test case in `backend/tests/unit/test_admin_user_management.c`**

Add assertion verifying that deleting a shared-ledger owner whose shared ledger holds another member's asset returns failure with `res.code == 1004` (conflict message non-empty) and preserves both users and the shared ledger intact, while deleting a normal user continues returning `0` cleanly.

- [ ] **Step 2: Run `test_admin_user_management` to verify new assertion fails**

Run: `cmake --build backend/build --target test_admin_user_management -j4 && ctest --test-dir backend/build -R test_admin_user_management --output-on-failure`
Expected: FAIL (`res.code` is `500` / wrong behavior before wiring `_ex`).

- [ ] **Step 3: Update `repository.h`, `auth_repo_impl.c`, and `usecases_admin.c`**

- Declare `mf_auth_repo_delete_user_cascade_ex(void* pool, int64_t user_id, char* out_err, size_t out_err_sz)` in `domain/auth/repository.h`.
- Implement `mf_auth_repo_delete_user_cascade_ex` in `auth_repo_impl.c` delegating directly to `mf_user_purge_execute((csilk_db_pool_t*)pool, user_id, &opts, NULL, out_err, out_err_sz)` with `opts.skip_admin_guard = true` (since `usecases_admin.c` already checked `mf_auth_rule_can_delete_user`). Keep `mf_auth_repo_delete_user_cascade(pool, user_id)` returning `rc == 0 ? 0 : -1`.
- Update `auth_usecase_admin_delete_user` in `usecases_admin.c` to call `mf_auth_repo_delete_user_cascade_ex` and map `rc == -2` to `out_res->code = 1004` with `out_res->message = err` (`rc != 0` otherwise maps to `500`).

- [ ] **Step 4: Run `test_admin_user_management` and `scripts/check_db_contract.sh`**

Run: `cmake --build backend/build --target test_admin_user_management -j4 && ctest --test-dir backend/build -R test_admin_user_management --output-on-failure && ./scripts/check_db_contract.sh`
Expected: PASS.

- [ ] **Step 5: Commit Task 2**

```bash
git add backend/src/domain/auth/repository.h backend/src/infrastructure/repositories/auth_repo_impl.c backend/src/application/auth/usecases_admin.c backend/tests/unit/test_admin_user_management.c
git commit -m "refactor(auth): ♻️ route admin user cascade delete through mf_user_purge_execute"
```

---

### Task 3: Standalone CLI Tool (`delete-user`) & CLI Verification Suite

**Files:**
- Create: `backend/tools/delete-user.c`
- Modify: `backend/CMakeLists.txt` (add `delete-user` executable + `test_delete_user_cli` CTest)
- Create: `backend/tests/test_delete_user_cli.sh`

**Interfaces:**
- Consumes: `common/user_purge.h`, `csilk`, `sqlite3`, `libpq`
- Produces: standalone CLI executable `backend/build/delete-user` supporting:
  - `delete-user list [--json] [--driver <sqlite|postgres>] [--dsn <dsn>]`
  - `delete-user inspect (<username> | --id <id>) [--json] [--driver ...] [--dsn ...]`
  - `delete-user delete (<username> | --id <id>) [--dry-run] [--backup-dir <dir> | --no-backup] [--confirm <username>] [--yes] [--force-last-admin] [--force-shared-ledgers] [--transfer-ledgers-to <username>] [--reassign-member-refs] [--json] [--driver ...] [--dsn ...]`
  - `delete-user help`

- [ ] **Step 1: Write failing CLI test script `backend/tests/test_delete_user_cli.sh` and register `test_delete_user_cli` in `backend/CMakeLists.txt`**

Assert:
1. `delete-user list --json` lists seeded users.
2. `delete-user inspect alice --json` reports JSON `user`, `is_last_active_admin`, `total_related_rows`, `shared_ledgers`, and `tables[]` cleanly without mutating DB.
3. Non-interactive `delete-user delete alice --no-backup` via piped stdin exits `71`; `--yes` without `--confirm` exits `71`; `--yes --confirm wrong` exits `2` — leaving DB untouched.
4. `delete-user delete alice --dry-run --yes --confirm alice` exits `0` without deleting `alice`.
5. Unwritable `--backup-dir /dev/null/bad` fails with exit `1` before starting deletion; default/valid SQLite `--backup-dir` creates `pre-delete-alice-*.db` whose `sqlite3 ... "PRAGMA integrity_check;"` returns `ok` and `SELECT COUNT(*) FROM users WHERE username='alice'` is `1` inside the backup and `0` in the live DB after deletion, while `ai_settings(id=1)` stays `1`.
6. Simulated PG backup hard gate (`--driver postgres` pointing to unreachable/dry check, or testing flag logic before exec) rejects `delete` without `--no-backup` (`exit 1`) cleanly. Wait — ensure test validates `--driver postgres` backup gate without requiring live PG if none is running, cleanly checking exit `1` with backup hint before DB mutation!
7. Shared-ledger `--transfer-ledgers-to bob` & `--reassign-member-refs` flags work end-to-end via CLI.

- [ ] **Step 2: Run `ctest -R test_delete_user_cli` to confirm failure before implementing `delete-user.c`**

Run: `ctest --test-dir backend/build -R test_delete_user_cli --output-on-failure`
Expected: FAIL (`delete-user` target missing).

- [ ] **Step 3: Implement `backend/tools/delete-user.c` and register target in `backend/CMakeLists.txt`**

Follow `backend/tools/reset-password.c` patterns carefully:
- `resolve_db_config`: `CLI > MINEFOLIO_DB_* / DB_* > defaults` (`env-only`).
- Immediately after `csilk_db_pool_new_ex(driver, dsn, 1)`: for SQLite, execute `PRAGMA foreign_keys=ON; PRAGMA busy_timeout=5000;` so FK checks match production backend.
- Reject non-writable backup dirs cleanly before DB mutations; write SQLite backup atomically to temp `.db.tmp` via `sqlite3_backup_init`/`step(-1)`/`finish`, `chmod 0600`, `rename`.
- Keep `delete-user.c` `< 750` lines (split SQLite backup / JSON printer helpers cleanly if approaching 700 lines).
- Add `delete-user` build target linking ONLY `csilk crypto pthread sqlite3 ${PQ_LIBRARIES}`.

- [ ] **Step 4: Build & run `test_delete_user_cli` and `test_user_purge`**

Run: `cmake --build backend/build --target delete-user minefolio -j4 && ctest --test-dir backend/build -R "test_user_purge|test_admin_user_management|test_delete_user_cli" --output-on-failure`
Expected: ALL PASS.

- [ ] **Step 5: Commit Task 3**

```bash
git add backend/tools/delete-user.c backend/CMakeLists.txt backend/tests/test_delete_user_cli.sh
git commit -m "feat(cli): ✨ add standalone delete-user CLI with dry-run, backup, and ledger transfer"
```

---

### Task 4: Dockerfile, `scripts/delete-user.sh`, `scripts/minefolio.sh` & Full Verification

**Files:**
- Modify: `Dockerfile:154-160,324-332`
- Create: `scripts/delete-user.sh`
- Modify: `scripts/minefolio.sh:23-85`

- [ ] **Step 1: Inspect exact packaging lines in `Dockerfile` and update it**

Add `strip backend/build/delete-user` and `COPY` `/app/delete-user` right beside `reset-password`.

- [ ] **Step 2: Create `scripts/delete-user.sh` and wire `delete-user` into `scripts/minefolio.sh`**

`scripts/delete-user.sh` behavior:
- Supports `-h`/`--help`, `--dry-run`, `--no-backup`, `--yes`, `--confirm <user>`, `--transfer-ledgers-to <user>`, `--reassign-member-refs`, `--force-last-admin`, `--force-shared-ledgers`, `--id <uid>`, `--json`.
- Verifies `docker` & running `minefolio` container.
- For real deletions (when NOT `--dry-run`, NOT `list`/`inspect`, and NOT `--no-backup`): runs `bash "$SCRIPT_DIR/backup.sh"` first, aborts on backup failure, and then invokes `docker exec` on `/app/delete-user` with `--no-backup` appended safely via argument array (using `-it` when stdin+stdout are TTYs).
- Wire `delete-user` subcommand in `scripts/minefolio.sh` (`usage()` + `case "$CMD"`).

- [ ] **Step 3: Syntax & help verification for scripts and full backend/contract checks**

Run:
```bash
bash -n scripts/delete-user.sh scripts/minefolio.sh
./scripts/minefolio.sh delete-user --help
./scripts/check_db_contract.sh
./scripts/check_migration_versions.sh
./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build
./backend/tests/run_isolated.sh -m 4G -j 1 unit backend/build
./backend/tests/test_link.sh
```
Verify:
- `find backend/src backend/tools -type f \( -name "*.c" -o -name "*.h" \) -exec wc -l {} +` confirms all new/modified C files are `< 800` lines.
- Check `git status --short` (discard any automatic build `clang-format` churn on unrelated untouched files).

- [ ] **Step 4: Commit Task 4**

```bash
git add Dockerfile scripts/delete-user.sh scripts/minefolio.sh
git commit -m "chore(ops): 📦 package delete-user binary and integrate into minefolio CLI"
```
