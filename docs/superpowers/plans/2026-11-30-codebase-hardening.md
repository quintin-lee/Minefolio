# Codebase Hardening Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Unify dynamic SQL construction across all 31 backend repositories (`mf_sql_builder_t`), establish an ESLint 9 + Prettier toolchain and CI gate across the frontend, and split all 26 non-generated source files >= 1,000 lines (11 backend + 15 frontend) so every split target and child file is strictly < 800 lines and zero non-generated source files >= 1,000 lines remain.

**Architecture:** Execute in four strictly ordered phases: (1) build and test `mf_sql_builder_t` / `mf_sql_clause_t` in `backend/src/common/` and migrate all 31 repositories while removing legacy `SQL_APPEND`/`SQL_FMT`; (2) install ESLint 9 Flat Config + Prettier in `frontend/`, format and clean the baseline to 0 errors/warnings, and gate `.github/workflows/ci.yml`; (3) decompose all 11 backend files >= 1,000 lines into cohesive same-directory submodules preserving public headers; (4) decompose all 15 frontend files >= 1,000 lines into composables, utils, and child SFCs while updating `readFileSync` source-inspection tests without weakening assertions.

**Tech Stack:** C23 (GCC 14, CMake Makefiles, csilk DB driver, CTest), Bash integration suites, Vue 3 + TypeScript (`vue-tsc`), Pinia, Vitest, Playwright, ESLint 9 (`typescript-eslint`, `eslint-plugin-vue`, `vue-eslint-parser`), Prettier, GitHub Actions.

**Spec:** [2026-11-30-codebase-hardening-design.md](file:///data/home/quintin/workspace/source/c/Minefolio/docs/superpowers/specs/2026-11-30-codebase-hardening-design.md)

## Global Constraints

- **Backend build & test isolation**: Always use `Unix Makefiles` (never Ninja) and run builds/CTest via `backend/tests/run_isolated.sh` (cgroups v2 memory cap); re-run `cmake -B build` whenever new `.c` files are added so `file(GLOB_RECURSE SOURCES "src/*.c")` and `clang-format` pick them up.
- **C compiler & formatting**: Code must compile cleanly with `-Wall -Wextra -Wpedantic -Wno-unused-parameter` (C23) and conform to `backend/.clang-format`.
- **Dual-DB compatibility**: All repository SQL must stay valid on both SQLite 3.35+ and PostgreSQL (`?` placeholders, `CAST(... AS TEXT)`, existing `MF_RBAC_*` / `MF_LEDGER_*` macros); zero `csilk_json_get_number()` calls on DB rows (`scripts/check_db_contract.sh`).
- **Frontend exclusions & rules**: Exclude `src/db/generated/**`, `dist/`, `dist-mobile/`, `coverage/`, `android/`, `src/auto-imports*.d.ts`, `src/components*.d.ts`; keep `@typescript-eslint/no-explicit-any: 'off'` for legacy compatibility, `no-undef: 'off'` (`vue-tsc` checks symbols), and ban only `.toISOString().slice(...)` via `no-restricted-syntax` (allow `.toISOString()` for UTC timestamps).
- **Line-count gate**: After all phases, **0 non-generated source files >= 1,000 lines** across `backend/src/` and `frontend/src/`, and **all 26 split targets + newly created child files < 800 lines**.
- **Commits**: One local commit per task, English Conventional Commits + matching gitmoji per `AGENTS.md`, explicit `git add <paths>`, never `git add -A`.

## Review Focus

- **Silent truncation / param overflow in `mf_sql_builder_t`**: If SQL buffer, `params[]` (> 64), or integer-formatting arena overflows, `overflow` must become sticky `true` and `mf_sql_ok()` must return `false` so callers abort before executing truncated SQL -> pinned by overflow unit tests in Task 1.
- **`COUNT(*)` vs `SELECT` param parity with leading RBAC args**: Queries like `asset_repo_impl.c` bind 4 leading `ruid` params in `SELECT` columns that `COUNT(*)` lacks; `mf_sql_clause_t` must append only the shared `WHERE` text and `WHERE` params without clobbering leading `SELECT` params -> pinned by clause-reuse tests in Task 1 and `test_link.sh` / `test_account_rbac` in Task 2.
- **Stack-buffer pointer dangling in loop bindings**: Calling `mf_sql_bind_str` on a stack buffer overwritten per loop iteration corrupts earlier bound values; `mf_sql_bind_str_copy` must copy into the builder/clause arena -> pinned by `mf_sql_bind_str_copy` test in Task 1.
- **ESLint breaking `unplugin-auto-import` or full-timestamp `toISOString()`**: Auto-imported `ref`/`computed`/`ElMessage` and `new Date().toISOString()` in `chat.ts`/`SyncEngine.ts`/`local.ts` must pass `npm run lint` with `--max-warnings 0`, while `.toISOString().slice(0, 10)` fails lint -> pinned in Task 5 & Task 6.
- **Split-induced regressions in `useChatStore` race guards & `readFileSync` Vitest specs**: Splitting `stores/chat.ts`, `Chat.vue`, `AiTraceDetail.vue`, `Assets.vue`, `mermaid.ts` must preserve `sessionSwitchSeq` / abort-controller identity guards and update all 22 `readFileSync` specs to scan parent + extracted child files without dropping assertions -> pinned in Tasks 10–13.

---

## Phase 1: Unified Dynamic SQL Builder (All 31 Repositories)

### Task 1: Implement `mf_sql_builder_t` & `mf_sql_clause_t` + Unit Tests

**Files:**
- Create: `backend/src/common/sql_builder.h`
- Create: `backend/src/common/sql_builder.c`
- Create: `backend/tests/unit/test_sql_builder.c`
- Modify: `backend/CMakeLists.txt` (register `test_sql_builder`)

**Interfaces:**
- Produces:
  - `mf_sql_builder_t`, `mf_sql_clause_t` (`MF_SQL_MAX_PARAMS 64`, `MF_SQL_ARENA_CAP 1024`, `MF_SQL_CLAUSE_CAP 2048`)
  - `void mf_sql_init(mf_sql_builder_t* b, char* buf, size_t cap)`
  - `bool mf_sql_ok(const mf_sql_builder_t* b)`
  - `const char* mf_sql_str(const mf_sql_builder_t* b)`
  - `const char* const* mf_sql_params(mf_sql_builder_t* b)`
  - `int mf_sql_param_count(const mf_sql_builder_t* b)`
  - `void mf_sql_append(mf_sql_builder_t* b, const char* literal)`
  - `void mf_sql_appendf(mf_sql_builder_t* b, const char* fmt, ...) __attribute__((format(printf, 2, 3)))`
  - `void mf_sql_bind_str(mf_sql_builder_t* b, const char* val)`
  - `void mf_sql_bind_str_copy(mf_sql_builder_t* b, const char* val)`
  - `void mf_sql_bind_i64(mf_sql_builder_t* b, int64_t val)`
  - `void mf_sql_bind_int(mf_sql_builder_t* b, int val)`
  - `void mf_sql_bind_f64(mf_sql_builder_t* b, const char* fmt, double val)`
  - `void mf_sql_append_in_i64(mf_sql_builder_t* b, const int64_t* ids, int count)`
  - `void mf_sql_append_in_str(mf_sql_builder_t* b, const char* const* vals, int count)`
  - `void mf_sql_set_str(mf_sql_builder_t* b, bool* has_set, const char* col, const char* val)`
  - `void mf_sql_set_i64(mf_sql_builder_t* b, bool* has_set, const char* col, int64_t val)`
  - `void mf_sql_set_raw(mf_sql_builder_t* b, bool* has_set, const char* assignment)`
  - `void mf_sql_clause_init(mf_sql_clause_t* c)`
  - `bool mf_sql_clause_ok(const mf_sql_clause_t* c)`
  - `void mf_sql_clause_append(mf_sql_clause_t* c, const char* literal)`
  - `void mf_sql_clause_appendf(mf_sql_clause_t* c, const char* fmt, ...) __attribute__((format(printf, 2, 3)))`
  - `void mf_sql_clause_bind_str(mf_sql_clause_t* c, const char* val)`
  - `void mf_sql_clause_bind_str_copy(mf_sql_clause_t* c, const char* val)`
  - `void mf_sql_clause_bind_i64(mf_sql_clause_t* c, int64_t val)`
  - `void mf_sql_clause_bind_int(mf_sql_clause_t* c, int val)`
  - `void mf_sql_clause_bind_f64(mf_sql_clause_t* c, const char* fmt, double val)`
  - `void mf_sql_clause_append_in_i64(mf_sql_clause_t* c, const int64_t* ids, int count)`
  - `void mf_sql_clause_append_in_str(mf_sql_clause_t* c, const char* const* vals, int count)`
  - `void mf_sql_append_clause(mf_sql_builder_t* b, const mf_sql_clause_t* c)`

- [ ] **Step 1: Write failing unit test `backend/tests/unit/test_sql_builder.c` and register in `backend/CMakeLists.txt`**
  Test cases in `test_sql_builder.c`:
  - `test_basic_build_and_types`: append SQL + `bind_i64` + `bind_f64("%.2f", 12.34)` + `bind_str` + `mf_sql_params()` NULL-terminated.
  - `test_clause_reuse_with_leading_select_params`: build `mf_sql_clause_t` with `AND a.category_id=?` and `IN (?,?)`; prepend 2 leading `SELECT` params on `list_qb` before `mf_sql_append_clause(&list_qb, &where)` and 0 leading params on `cnt_qb` before `mf_sql_append_clause(&cnt_qb, &where)`; verify both SQL strings and exact param order/counts.
  - `test_bind_str_copy_loop_isolation`: overwrite a local `char tmp[16]` in a loop calling `mf_sql_bind_str_copy`; verify each param slot retains its distinct value.
  - `test_update_set_helpers`: verify `mf_sql_set_str`, `mf_sql_set_i64`, `mf_sql_set_raw` omit comma on first column and prepend `, ` on subsequent columns.
  - `test_sticky_overflow_sql_params_arena`: verify SQL buffer overflow (small 16-byte buffer), param count > `MF_SQL_MAX_PARAMS`, and arena exhaustion each set `mf_sql_ok() == false` permanently even if small appends follow, and never write past buffer bounds.
  Register `add_minefolio_unit_test(test_sql_builder tests/unit/test_sql_builder.c)` in `backend/CMakeLists.txt`.

- [ ] **Step 2: Run build/test to verify it fails before implementation**
  Run: `cmake -S backend -B backend/build -G "Unix Makefiles" && ./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build`
  Expected: FAIL (`common/sql_builder.h: No such file or directory`).

- [ ] **Step 3: Implement `backend/src/common/sql_builder.h` and `backend/src/common/sql_builder.c`**
  Implement `mf_sql_builder_t` and `mf_sql_clause_t` sharing one internal core helper (`sql_buf_state_t`) so append/format/bind/arena logic is never duplicated between `builder` and `clause`. On `mf_sql_append_clause(b, c)`, propagate `c->overflow` into `b->overflow`, copy `c->sql`, and copy `c->params[]` (re-pointing any param whose pointer falls inside `c->arena` into `b->arena` via `arena_alloc_copy` so `b` remains self-contained even if `c` goes out of scope!).

- [ ] **Step 4: Reconfigure CMake, build, and run `test_sql_builder`**
  Run: `cmake -S backend -B backend/build -G "Unix Makefiles" && ./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build && ./backend/tests/run_isolated.sh -- ./backend/build/test_sql_builder`
  Expected: PASS (`test_sql_builder` exits 0 with all assertions green).

- [ ] **Step 5: Commit**
  ```bash
  git add backend/src/common/sql_builder.h backend/src/common/sql_builder.c backend/tests/unit/test_sql_builder.c backend/CMakeLists.txt
  git commit -m "feat(db): ✨ add unified mf_sql_builder for parameterized dynamic SQL"
  ```

---

### Task 2: Migrate Heavy Dynamic-Filter & RBAC Repositories

**Files:**
- Modify: `backend/src/infrastructure/repositories/asset_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/transaction_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/daily_expense_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/auth_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/account_repo_impl.c`

**Interfaces:**
- Consumes: `common/sql_builder.h` (`mf_sql_builder_t`, `mf_sql_clause_t`, `mf_sql_append_clause`, `mf_sql_bind_i64`, `mf_sql_bind_str`, `mf_sql_bind_str_copy`, `mf_sql_append_in_str`)

- [ ] **Step 1: Refactor `asset_repo_impl.c` and `account_repo_impl.c` to `mf_sql_builder_t` / `mf_sql_clause_t`**
  Replace all `where_scope` / `buf` / `cbuf` / `snprintf` / `params[]` / `cnt_params[]` / `char uid[32]` boilerplate with `mf_sql_builder_t` and `mf_sql_clause_t`; check `if (!mf_sql_ok(&qb)) return -1;` before DB execution. Preserve exact SQL semantics, RBAC macros (`MF_RBAC_*`), and `CAST(... AS TEXT)` compatibility.

- [ ] **Step 2: Refactor `transaction_repo_impl.c`, `daily_expense_repo_impl.c`, and `auth_repo_impl.c`**
  Replace all `strncat` / `snprintf` / `where_clause` / `in_clause` / `params[]` / `cnt_params[]` in list, count, tag `IN (...)` filter, and admin user list queries with `mf_sql_builder_t` and `mf_sql_clause_t`.

- [ ] **Step 3: Build & run unit + core integration tests**
  Run: `./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build && ./backend/tests/run_isolated.sh -m 4G -j 4 unit backend/build`
  Run: `cd backend && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_link.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_ledgers.sh`
  Expected: All CTest targets and `test_link.sh` + `test_ledgers.sh` pass with 0 failures.

- [ ] **Step 4: Commit**
  ```bash
  git add backend/src/infrastructure/repositories/asset_repo_impl.c backend/src/infrastructure/repositories/transaction_repo_impl.c backend/src/infrastructure/repositories/daily_expense_repo_impl.c backend/src/infrastructure/repositories/auth_repo_impl.c backend/src/infrastructure/repositories/account_repo_impl.c
  git commit -m "refactor(db): ♻️ migrate core finance and auth repositories to mf_sql_builder"
  ```

---

### Task 3: Migrate AI, Ledger, DCA, Cashflow, Portfolio & IM Repositories

**Files:**
- Modify: `backend/src/infrastructure/repositories/ai_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/ai_memory_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/ai_session_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/ai_trace_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/async_task_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/category_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/cashflow_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/dca_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/im_bot_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/portfolio_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/skill_repo_impl.c`

**Interfaces:**
- Consumes: `common/sql_builder.h` (`mf_sql_builder_t`, `mf_sql_clause_t`, `mf_sql_set_*`)

- [ ] **Step 1: Migrate `category_repo_impl.c`, `ai_repo_impl.c`, `ai_memory_repo_impl.c`, `ai_session_repo_impl.c`, `ai_trace_repo_impl.c`, `async_task_repo_impl.c`, `skill_repo_impl.c`**
  Replace all `SQL_APPEND`, `strncat`, `snprintf(sql+off)`, dynamic `UPDATE SET`, and `params[]` / `cnt_params[]` duplication with `mf_sql_builder_t` / `mf_sql_clause_t` / `mf_sql_set_*`.

- [ ] **Step 2: Migrate `cashflow_repo_impl.c`, `dca_repo_impl.c`, `portfolio_repo_impl.c`, `im_bot_repo_impl.c`**
  Unify `ledger_id > 0` vs `user_id = ?` conditional queries and dynamic status/scope queries using `mf_sql_builder_t` and `mf_sql_bind_i64` / `mf_sql_bind_f64`.

- [ ] **Step 3: Build & run unit + relevant integration tests**
  Run: `./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build && ./backend/tests/run_isolated.sh -m 4G -j 4 unit backend/build`
  Run: `cd backend && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_dca_cashflow.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_ai_trace.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_im_bot.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_im_bot_instance.sh`
  Expected: All CTest and integration tests pass.

- [ ] **Step 4: Commit**
  ```bash
  git add backend/src/infrastructure/repositories/ai_repo_impl.c backend/src/infrastructure/repositories/ai_memory_repo_impl.c backend/src/infrastructure/repositories/ai_session_repo_impl.c backend/src/infrastructure/repositories/ai_trace_repo_impl.c backend/src/infrastructure/repositories/async_task_repo_impl.c backend/src/infrastructure/repositories/category_repo_impl.c backend/src/infrastructure/repositories/cashflow_repo_impl.c backend/src/infrastructure/repositories/dca_repo_impl.c backend/src/infrastructure/repositories/im_bot_repo_impl.c backend/src/infrastructure/repositories/portfolio_repo_impl.c backend/src/infrastructure/repositories/skill_repo_impl.c
  git commit -m "refactor(db): ♻️ migrate AI, DCA, portfolio, and IM repositories to mf_sql_builder"
  ```

---

### Task 4: Audit & Unify Remaining 15 Repositories, Remove Legacy Macros & Enforce Contract

**Files:**
- Modify (as needed after audit): `backend/src/infrastructure/repositories/account_permission_repo_impl.c`, `ai_settings_repo_impl.c`, `budget_repo_impl.c`, `file_repo_impl.c`, `im_push_outbox_repo_impl.c`, `import_rule_repo_impl.c`, `insight_repo_impl.c`, `ledger_repo_impl.c`, `ledger_snapshot_repo_impl.c`, `market_repo_impl.c`, `mcp_server_repo_impl.c`, `scheduler_repo_impl.c`, `tag_repo_impl.c`, `transaction_lot_repo_impl.c`, `transfer_repo_impl.c`
- Modify: `backend/src/common/db.h` (remove `SQL_APPEND` and `SQL_FMT`)
- Modify: `scripts/check_db_contract.sh` (add check forbidding `strncat(` / `strcat(` and raw `SQL_APPEND` / `SQL_FMT` in `backend/src/infrastructure/repositories/`)

- [ ] **Step 1: Unify remaining 15 repositories**
  Replace all remaining `snprintf` integer/float param boilerplate (`char uid_str[32]; snprintf(...)`), dynamic SQL fragments, and `LIKE` pattern construction across the 15 repositories using `mf_sql_builder_t` (for pure static queries with `i64`/`f64` params, either use `mf_sql_builder_t` param binding `mf_sql_init` + `mf_sql_append` + `mf_sql_bind_*` to eliminate `char *_str[32]` boilerplate consistently across all 31 repos).

- [ ] **Step 2: Remove `SQL_APPEND` & `SQL_FMT` from `backend/src/common/db.h` and harden `scripts/check_db_contract.sh`**
  Verify zero occurrences of `SQL_APPEND` or `SQL_FMT` anywhere in `backend/src/`, remove both macros from `common/db.h`, and add static checks in `scripts/check_db_contract.sh` rejecting `strncat(`, `strcat(`, `SQL_APPEND`, `SQL_FMT` inside `backend/src/infrastructure/repositories/`.

- [ ] **Step 3: Run full backend build, contract check, CTest, and remaining repo integration suites**
  Run: `./scripts/check_db_contract.sh && ./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build && ./backend/tests/run_isolated.sh -m 4G -j 4 unit backend/build`
  Run: `cd backend && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_scheduler.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_market_sync.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_mcp.sh`
  Expected: Contract check, all CTest suites, and integration suites pass.

- [ ] **Step 4: Commit**
  ```bash
  git add backend/src/common/db.h scripts/check_db_contract.sh backend/src/infrastructure/repositories/
  git commit -m "refactor(db): ♻️ complete 31-repo SQL builder unification and enforce static contract"
  ```

---

## Phase 2: Frontend ESLint 9 + Prettier Toolchain & CI Gate

### Task 5: Configure ESLint 9 Flat Config & Prettier in `frontend/`

**Files:**
- Modify: `frontend/package.json` (`devDependencies` + `lint`, `lint:fix`, `format`, `format:check` scripts)
- Modify: `frontend/package-lock.json`
- Create: `frontend/eslint.config.js`
- Create: `frontend/.prettierrc.json`
- Create: `frontend/.prettierignore`

- [ ] **Step 1: Install ESLint 9 + Prettier devDependencies**
  Run (with `BypassSandbox: true` only for `npm install`):
  `cd frontend && npm install -D eslint @eslint/js typescript-eslint eslint-plugin-vue vue-eslint-parser prettier eslint-config-prettier globals`

- [ ] **Step 2: Create `.prettierrc.json` and `.prettierignore`**
  `.prettierrc.json`:
  ```json
  {
    "semi": false,
    "singleQuote": true,
    "trailingComma": "all",
    "printWidth": 100,
    "tabWidth": 2,
    "endOfLine": "lf"
  }
  ```
  `.prettierignore`: `dist/`, `dist-mobile/`, `coverage/`, `android/`, `node_modules/`, `src/db/generated/`, `src/auto-imports*.d.ts`, `src/components*.d.ts`, `test-results/`, `playwright-report/`.

- [ ] **Step 3: Create `frontend/eslint.config.js` (Flat Config)**
  - Ignores matching `.prettierignore`.
  - Spread `js.configs.recommended`, `...tseslint.configs.recommended`, `...pluginVue.configs['flat/recommended']`.
  - Configure `**/*.vue` with `vue-eslint-parser` + `tseslint.parser`, `extraFileExtensions: ['.vue']`.
  - Browser + Vite compile-time globals (`__APP_VERSION__`, `__IS_MOBILE__`); Node globals for `tests/**`, `e2e/**`, `*.config*.ts`, `scripts/**`.
  - Rules: `no-undef: 'off'`, `vue/multi-word-component-names: 'off'`, `vue/require-default-prop: 'off'`, `@typescript-eslint/no-explicit-any: 'off'` (comment noting 461+ legacy occurrences), `@typescript-eslint/no-unused-vars: ['error', { argsIgnorePattern: '^_', varsIgnorePattern: '^_', caughtErrorsIgnorePattern: '^_' }]`, and `no-restricted-syntax` error targeting `CallExpression[callee.property.name='slice'][callee.object.callee.property.name='toISOString']` (banning `.toISOString().slice(...)` UTC date drift while permitting `.toISOString()`).
  - Append `eslintConfigPrettier` at the end.

- [ ] **Step 4: Add scripts to `frontend/package.json` and verify config parses**
  Add `"lint": "eslint . --max-warnings 0"`, `"lint:fix": "eslint . --fix"`, `"format": "prettier --write ."`, `"format:check": "prettier --check ."`.
  Run: `cd frontend && npx eslint --print-config src/main.ts >/dev/null`
  Expected: Exit 0 (config resolves cleanly).

- [ ] **Step 5: Commit tooling setup**
  ```bash
  git add frontend/package.json frontend/package-lock.json frontend/eslint.config.js frontend/.prettierrc.json frontend/.prettierignore
  git commit -m "build(frontend): 📦 add ESLint 9 flat config and Prettier toolchain"
  ```

---

### Task 6: Baseline Format & Lint Clean-Up + Wire CI Gate

**Files:**
- Modify: `frontend/src/**`, `frontend/tests/**`, `frontend/e2e/**`, `frontend/*.ts` (formatting + lint fixes)
- Modify: `.github/workflows/ci.yml` (add `npm run lint` and `npm run format:check` to `frontend` job)

- [ ] **Step 1: Run Prettier baseline formatting**
  Run: `cd frontend && npm run format`

- [ ] **Step 2: Run ESLint and fix all reported errors/warnings**
  Run: `cd frontend && npm run lint:fix && npm run lint`
  Inspect every remaining error (e.g., unused vars, Vue template issues, `no-empty`, `prefer-const`, `no-useless-escape`, `.toISOString().slice(...)` if any) and fix cleanly in source/test files without weakening rules. Re-run `npm run format` if manual edits touched formatting.

- [ ] **Step 3: Wire `lint` and `format:check` into `.github/workflows/ci.yml`**
  In the `frontend` job after `npm ci`, add:
  ```yaml
      - name: Lint frontend
        run: npm run lint

      - name: Check frontend formatting
        run: npm run format:check
  ```
  Validate YAML: `python3 -c "import yaml; yaml.safe_load(open('.github/workflows/ci.yml'))"`

- [ ] **Step 4: Run full frontend verification gate**
  Run: `cd frontend && npm run lint && npm run format:check && npm run typecheck && npm run test:coverage && npm run build && npm run build:mobile`
  Revert any unintended churn in `src/components.d.ts` / `src/components.mobile.d.ts` / `src/auto-imports*.d.ts` if unchanged functionally.
  Expected: All 6 commands exit 0.

- [ ] **Step 5: Commit baseline format/lint cleanup & CI gate**
  ```bash
  git add .github/workflows/ci.yml frontend/
  git commit -m "style(frontend): 🎨 apply Prettier baseline, fix ESLint issues, and enforce CI gate"
  ```

---

## Phase 3: Backend Giant File Splitting (11 Files >= 1,000 Lines -> < 800 Lines Each)

### Task 7: Split `application/auth/usecases.c` (2,969 Lines)

**Files:**
- Create: `backend/src/application/auth/auth_internal.h`
- Modify: `backend/src/application/auth/usecases.c` (core auth: register/login/me/change_password/logout)
- Create: `backend/src/application/auth/usecases_2fa.c`
- Create: `backend/src/application/auth/usecases_oauth.c`
- Create: `backend/src/application/auth/usecases_admin.c`
- Preserve unchanged: `backend/src/application/auth/usecases.h`

- [ ] **Step 1: Extract `auth_internal.h` and split 2FA, OAuth/OIDC, and Admin use cases**
  Keep `usecases.h` signatures 100% intact. If `usecases_oauth.c` approaches >= 800 lines, split OIDC JWK/RSA/ECDSA verification into `oidc_verify.c`.

- [ ] **Step 2: Reconfigure CMake, check line counts, build, and run auth unit + integration tests**
  Run: `cmake -S backend -B backend/build -G "Unix Makefiles" && ./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build`
  Run: `./backend/tests/run_isolated.sh -- ./backend/build/test_auth_2fa_lifecycle && ./backend/tests/run_isolated.sh -- ./backend/build/test_oauth_security && ./backend/tests/run_isolated.sh -- ./backend/build/test_legacy_bcrypt_compat`
  Run: `cd backend && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_2fa.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_fx_oauth.sh`
  Check line counts: `wc -l backend/src/application/auth/*.{c,h}` -> every file < 800 lines.

- [ ] **Step 3: Commit**
  ```bash
  git add backend/src/application/auth/
  git commit -m "refactor(auth): ♻️ split auth usecases into core, 2FA, OAuth, and admin modules"
  ```

---

### Task 8: Split AI, MCP & Insight Giant Files (5 Files)

**Files:**
- `backend/src/services/ai/tools/mcp/`: `mcp_client_internal.h`, `mcp_client.c`, `mcp_http_transport.c`, `mcp_stdio_transport.c`
- `backend/src/services/ai/tools/`: `budget_tool_internal.h`, `budget_tool.c`, `savings_goal_tool.c`
- `backend/src/services/ai/tools/`: `web_search_tool.c`, `web_fetch_http.c`
- `backend/src/services/`: `ai_service.c`, `ai_sse_bridge.c`
- `backend/src/application/insight/`: `insight_internal.h`, `usecases.c`, `insight_collector.c`

- [ ] **Step 1: Split `mcp_client.c` (1,430 lines) into lifecycle + HTTP transport + stdio transport**
  Preserve `mcp_client.h` completely.

- [ ] **Step 2: Split `budget_tool.c` (1,107 lines) and `web_search_tool.c` (1,085 lines)**
  Preserve `ai_tool_budget_register_all()` and `ai_tool_web_search_register_all()` symbols and internal SSRF/confirmation invariants.

- [ ] **Step 3: Split `ai_service.c` (1,022 lines) and `application/insight/usecases.c` (1,022 lines)**
  Preserve `ai_service.h` and `application/insight/usecases.h` completely.

- [ ] **Step 4: Reconfigure CMake, check line counts (< 800 each), build, and run AI/MCP/Insight tests**
  Run: `cmake -S backend -B backend/build -G "Unix Makefiles" && ./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build && ./backend/tests/run_isolated.sh -m 4G -j 4 unit backend/build`
  Run: `cd backend && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_ai_tool_call.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_mcp.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_mcp_server.sh`
  Check line counts of all 5 split targets and new files -> all < 800 lines.

- [ ] **Step 5: Commit**
  ```bash
  git add backend/src/services/ai/tools/mcp/ backend/src/services/ai/tools/ backend/src/services/ai_service.c backend/src/services/ai_sse_bridge.c backend/src/application/insight/
  git commit -m "refactor(ai): ♻️ split MCP client, AI tools, ai_service, and insight usecases under 800 lines"
  ```

---

### Task 9: Split Core, Market & Remaining Giant Repository Files (Up to 5 Files)

**Files:**
- `backend/src/core/scheduler/`: `scheduler_engine_internal.h`, `scheduler_engine.c`, `scheduler_job_runner.c`
- `backend/src/core/ledger/`: `ledger_engine.c`, `ledger_engine_ops.c`
- `backend/src/services/market/`: `quote_engine.c`, `quote_indices.c`
- `backend/src/infrastructure/repositories/` (if still >= 800 lines after Tasks 2–3): `asset_repo_impl.c` + `asset_repo_write.c`; `im_bot_repo_impl.c` + `im_bot_instance_repo_impl.c`

- [ ] **Step 1: Split `scheduler_engine.c` (1,202 lines), `ledger_engine.c` (1,187 lines), and `quote_engine.c` (1,132 lines)**
  Preserve `scheduler_engine.h`, `ledger_engine.h`, `quote_engine.h` and internal static/mutex invariants (`g_indices_cache` lock discipline, `ledger_register_balance_hooks`).

- [ ] **Step 2: Check `asset_repo_impl.c` & `im_bot_repo_impl.c` line counts and split any >= 800 lines**
  Split `asset_repo_impl.c` into read/RBAC query (`asset_repo_impl.c`) + write/position (`asset_repo_write.c`) and `im_bot_repo_impl.c` into bindings (`im_bot_repo_impl.c`) + instances (`im_bot_instance_repo_impl.c`).

- [ ] **Step 3: Reconfigure CMake, verify line counts across all `backend/src/`, and run full backend tests**
  Line-count audit: `find backend/src -type f \( -name "*.c" -o -name "*.h" \) -exec wc -l {} + | awk '$1 >= 1000 && $2 != "total"'` -> MUST output 0 lines; all Phase 3 split targets & new files MUST be < 800 lines.
  Run: `cmake -S backend -B backend/build -G "Unix Makefiles" && ./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build && ./backend/tests/run_isolated.sh -m 4G -j 4 unit backend/build`
  Run: `cd backend && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_link.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_scheduler.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_market_sync.sh && ../backend/tests/run_isolated.sh -m 2G -- bash tests/test_im_bot_instance.sh`

- [ ] **Step 4: Commit**
  ```bash
  git add backend/src/core/scheduler/ backend/src/core/ledger/ backend/src/services/market/ backend/src/infrastructure/repositories/
  git commit -m "refactor(core): ♻️ split scheduler, ledger, quote engines, and remaining large repositories"
  ```

---

## Phase 4: Frontend Giant File Splitting (15 Files >= 1,000 Lines -> < 800 Lines Each)

### Task 10: Split Chat Subsystem (`chat.ts`, `ChatMessageContent.vue`, `ActionCard.vue`, `Chat.vue`)

**Files:**
- Split `frontend/src/stores/chat.ts` (1,327 lines) -> `src/stores/chat.ts`, `src/stores/chat-stream.ts`, `src/composables/chat/useChatSessionActions.ts`
- Split `frontend/src/components/ChatMessageContent.vue` (2,074 lines) -> `src/components/ChatMessageContent.vue`, `src/utils/chat-segments.ts`, `src/components/chat/MessageThinkingPanel.vue`, `src/components/chat/MessageActionSegments.vue`
- Split `frontend/src/components/ActionCard.vue` (1,128 lines) -> `src/components/ActionCard.vue`, `src/components/chat/ActionCardDiffSection.vue`, `src/components/chat/ActionCardParamsEditor.vue`
- Split `frontend/src/views/Chat.vue` (1,749 lines) -> `src/views/Chat.vue`, `src/composables/chat/useChatInputController.ts`, `src/components/chat/ChatHeaderBar.vue`, `src/components/chat/ChatComposer.vue`
- Update `readFileSync` Vitest specs touching `Chat.vue` / `ChatMessageContent.vue` / `chat.ts` (e.g., `chat-toolbar.spec.ts`, `chat-input-layout.spec.ts`, `chat-auto-scroll.spec.ts`, `chat-session-pin.spec.ts`, `chat-draft.spec.ts`, `frontend-audit-phase*.spec.ts`) to aggregate parent + extracted child files without dropping assertions.

- [ ] **Step 1: Split `stores/chat.ts` preserving `useChatStore` API, `sessionSwitchSeq` guard, and abort-controller identity checks**
- [ ] **Step 2: Split `ChatMessageContent.vue` and `ActionCard.vue` (moving template + script + scoped CSS)**
- [ ] **Step 3: Split `Chat.vue` and update affected `readFileSync` specs in `frontend/tests/`**
- [ ] **Step 4: Run `lint`, `format:check`, `typecheck`, `test`, and verify line counts (< 800 each)**
  Run: `cd frontend && npm run lint && npm run format:check && npm run typecheck && npm test`
  Verify all 4 target files and all newly created files < 800 lines.
- [ ] **Step 5: Commit**
  ```bash
  git add frontend/src/ frontend/tests/
  git commit -m "refactor(frontend): ♻️ split chat store, Chat view, ChatMessageContent, and ActionCard"
  ```

---

### Task 11: Split Mermaid & AI Trace (`mermaid.ts`, `MermaidBlock.vue`, `AiTraceDetail.vue`)

**Files:**
- Split `frontend/src/utils/mermaid.ts` (1,033 lines) -> `src/utils/mermaid-themes.ts`, `src/utils/mermaid.ts` (re-exporting theme helpers)
- Split `frontend/src/components/MermaidBlock.vue` (1,000 lines) -> `src/components/mermaid/MermaidZoomModal.vue`, `src/components/MermaidBlock.vue`
- Split `frontend/src/views/AiTraceDetail.vue` (1,063 lines) -> `src/components/ai/TraceSpanList.vue`, `src/components/ai/TracePromptViewer.vue`, `src/views/AiTraceDetail.vue`
- Update affected `readFileSync` specs (e.g., `frontend/tests/ai-trace-detail.spec.ts`, `mermaid*.spec.ts` if any).

- [ ] **Step 1: Split `utils/mermaid.ts` and `components/MermaidBlock.vue`**
- [ ] **Step 2: Split `views/AiTraceDetail.vue` and update `frontend/tests/ai-trace-detail.spec.ts`**
- [ ] **Step 3: Run `lint`, `format:check`, `typecheck`, `test`, and verify line counts (< 800 each)**
  Run: `cd frontend && npm run lint && npm run format:check && npm run typecheck && npm test`
- [ ] **Step 4: Commit**
  ```bash
  git add frontend/src/ frontend/tests/
  git commit -m "refactor(frontend): ♻️ split mermaid utilities, MermaidBlock, and AiTraceDetail"
  ```

---

### Task 12: Split Core Finance Views (`Transactions.vue`, `Categories.vue`, `Assets.vue`, `DailyExpenses.vue`)

**Files:**
- Split `frontend/src/views/Transactions.vue` (1,484 lines) -> `src/composables/useTransactionsPage.ts`, `src/components/transactions/TransactionFormDialog.vue`, `src/components/transactions/TransactionImportDialog.vue`, `src/views/Transactions.vue`
- Split `frontend/src/views/Categories.vue` (1,313 lines) -> `src/components/categories/TagManagerSection.vue`, `src/components/categories/CategoryEditDialog.vue`, `src/views/Categories.vue`
- Split `frontend/src/views/Assets.vue` (1,169 lines) -> `src/composables/useAssetsPage.ts`, `src/components/assets/AssetFormDialog.vue`, `src/views/Assets.vue`
- Split `frontend/src/views/DailyExpenses.vue` (1,073 lines) -> `src/composables/useDailyExpensesPage.ts`, `src/components/expenses/DailyExpenseFormDialog.vue`, `src/views/DailyExpenses.vue`
- Update affected `readFileSync` specs (e.g., `frontend/tests/assets.layout.spec.ts`, `amount-masking.spec.ts`, `ui-consistency-fixes.spec.ts`, etc.).

- [ ] **Step 1: Split `Transactions.vue` (preserving `form.fee` reset & type-switch guards per `AGENTS.md`)**
- [ ] **Step 2: Split `Categories.vue` (preserving category/tag section switch & CRUD)**
- [ ] **Step 3: Split `Assets.vue` and `DailyExpenses.vue`**
- [ ] **Step 4: Update any affected `readFileSync` specs and run `lint`, `format:check`, `typecheck`, `test`, line-count check (< 800 each)**
  Run: `cd frontend && npm run lint && npm run format:check && npm run typecheck && npm test`
- [ ] **Step 5: Commit**
  ```bash
  git add frontend/src/ frontend/tests/
  git commit -m "refactor(frontend): ♻️ split Transactions, Categories, Assets, and DailyExpenses views"
  ```

---

### Task 13: Split Analytics, Scheduler & IM Settings + Final Whole-Repo Verification Gate

**Files:**
- Split `frontend/src/views/Dashboard.vue` (1,117 lines) -> `src/composables/useDashboardData.ts`, `src/components/dashboard/DashboardChartsGrid.vue`, `src/views/Dashboard.vue`
- Split `frontend/src/views/Reports.vue` (1,045 lines) -> `src/components/reports/ExpenseReportsSection.vue`, `src/components/reports/InvestmentReportsSection.vue`, `src/views/Reports.vue`
- Split `frontend/src/views/Scheduler.vue` (1,210 lines) -> `src/composables/useSchedulerJobs.ts`, `src/components/scheduler/SchedulerJobDialog.vue`, `src/components/scheduler/SchedulerRunLogsDrawer.vue`, `src/views/Scheduler.vue`
- Split `frontend/src/components/settings/ImBotSettings.vue` (1,048 lines) -> `src/components/settings/ImBotInstanceCard.vue`, `src/components/settings/ImBotBindingsCard.vue`, `src/components/settings/ImBotSettings.vue`
- Update affected `readFileSync` specs (e.g., `frontend/tests/settings.layout.spec.ts`, `ui-audit-fixes.spec.ts`, etc.).

- [ ] **Step 1: Split `Dashboard.vue` and `Reports.vue`**
- [ ] **Step 2: Split `Scheduler.vue` and `ImBotSettings.vue`**
- [ ] **Step 3: Update any affected `readFileSync` specs**
- [ ] **Step 4: Run final whole-repo verification gate**
  - Line-count check:
    `find backend/src frontend/src -type f \( -name "*.c" -o -name "*.h" -o -name "*.vue" -o -name "*.ts" \) -exec wc -l {} + | awk '$1 >= 1000 && $2 != "total" && $2 !~ /sql-wasm-base64\.ts$/'` -> MUST output 0 lines.
    Check all 26 split targets + all newly created files are `< 800` lines.
  - Frontend full suite:
    `cd frontend && npm run lint && npm run format:check && npm run typecheck && npm run test:coverage && npm run build && npm run build:mobile && npm run test:e2e`
  - Backend full suite:
    `./scripts/check_db_contract.sh && ./scripts/check_migration_versions.sh`
    `./backend/tests/run_isolated.sh -m 4G -j 4 build backend/build && ./backend/tests/run_isolated.sh -m 4G -j 4 unit backend/build`
  - Check `git diff --check` and revert unintended generated `.d.ts` churn.

- [ ] **Step 5: Commit**
  ```bash
  git add frontend/src/ frontend/tests/
  git commit -m "refactor(frontend): ♻️ split Dashboard, Reports, Scheduler, and ImBotSettings"
  ```
