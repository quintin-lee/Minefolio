# AI Memory Decay and Auto-Merge Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Implement continuous time-decay scoring, automatic archival of decayed AI memories and stale candidates, dual-channel similarity clustering and tiered auto-merge, 24h background maintenance, HTTP trigger API, and frontend visibility/controls.

**Architecture:** Extend `ai_user_memories` via dual-dialect migration `V055` (`archive_reason`, `merged_into_id`). Add continuous half-life decay helpers in `memory_ranker.c` / `user_memory.c`, implement decay + dual-channel merge orchestration in `memory_consolidation_usecases.c` + `memory_merge.c`, expose `POST /api/ai/memories/consolidate` and wire 24h sweeps in `memory_sync.c`, and surface consolidate + archive-reason badges in `AiMemoryManager.vue` and `AiMemoryCard.vue`.

**Tech Stack:** C23 (`csilk`), SQLite 3.35+ & PostgreSQL migrations, Vue 3 + TypeScript + Element Plus + Vitest.

**Spec:** [2026-12-04-ai-memory-decay-and-merge-design.md](file:///data/home/quintin/workspace/source/c/Minefolio/docs/superpowers/specs/2026-12-04-ai-memory-decay-and-merge-design.md)

## Global Constraints

- Every handwritten `.c`, `.h`, `.ts`, and `.vue` file must remain strictly `< 800` lines (`./scripts/check_line_limits.sh`).
- Dual-dialect SQLite/PostgreSQL migrations must stay version-aligned (`./scripts/check_migration_versions.sh`).
- All repo SQL must use `?` placeholders with `csilk_db_query_param_json()` / `mf_sql_builder_t` and `db_get_*()` helpers (`./scripts/check_db_contract.sh`).
- Backend builds and unit tests must run through `./backend/tests/run_isolated.sh` (never bare `cmake --build --parallel` or bare `ctest`).
- `pinned = 1`, `locked = 1`, and `source = 'user'` memories must never be auto-archived or content-overwritten.
- Every archive/merge mutation must enqueue vector outbox `delete`/`upsert` inside the same `db_tx_scope` transaction.

## Review Focus

1. Reactivating an archived row via `mf_ai_memory_repo_upsert_ex` (`ON CONFLICT DO UPDATE`) must clear `archive_reason = ''` and `merged_into_id = 0` so stale merge/decay badges do not persist (pinned in Task 1).
2. Empty, malformed, or future timestamps (`last_hit_at`, `updated_at`, `created_at`) and negative `hit_count` must clamp safely to `0` days / `0` hits without NaN or premature archival (pinned in Task 2).
3. Similarity clusters containing two or more `source = 'user'` memories must be skipped completely rather than merging user-authored records together (pinned in Task 4).
4. Under `AI_PRIVACY_QUANTIZED` / `AI_PRIVACY_RATIO_ONLY` (cloud LLM) or when `ai_embedding_generate_batch` fails, consolidation must gracefully fall back to lexical clustering and `merged_duplicate` rule merge without leaking figures or failing the request (pinned in Task 4).
5. `POST /api/ai/memories/consolidate` with `{"dry_run": true}` must perform zero DB writes, zero outbox enqueues, and zero `csilk_ai_chat` calls (pinned in Task 5).

---

### Task 1: Dual-Dialect Schema (`V055`) & Lifecycle Repository Extensions

**Files:**
- Create: `backend/sql/migrations/sqlite/V055__ai_memory_decay_and_merge.sql`
- Create: `backend/sql/migrations/postgres/V055__ai_memory_decay_and_merge.sql`
- Modify: `backend/src/infrastructure/repositories/ai_memory_repo_impl.h`
- Modify: `backend/src/infrastructure/repositories/ai_memory_repo_internal.h`
- Modify: `backend/src/infrastructure/repositories/ai_memory_repo_impl.c`
- Modify: `backend/src/infrastructure/repositories/ai_memory_lifecycle_repo_impl.c`
- Modify: `backend/src/application/ai/memory_lifecycle_usecases.c:118-158`
- Test: `backend/tests/unit/test_ai_memory_decay_merge.c` (bootstrap + `test_repo_archive_meta_and_restore`)

**Interfaces:**
- Produces (in `ai_memory_repo_impl.h` / `ai_memory_lifecycle_repo_impl.c`):
  - `int mf_ai_memory_repo_archive_with_meta(void* pool, int64_t user_id, int64_t id, const char* archive_reason, int64_t merged_into_id);`
  - `int mf_ai_memory_repo_clear_archive_meta(void* pool, int64_t user_id, int64_t id);`
  - `int mf_ai_memory_repo_add_hits(void* pool, int64_t user_id, int64_t id, int64_t delta_hits);`
  - `csilk_json_t* mf_ai_memory_repo_list_consolidation_users(void* pool, int limit);`

- [ ] **Step 1: Add migration `V055__ai_memory_decay_and_merge.sql` (SQLite + PostgreSQL)**

  SQLite adds `archive_reason TEXT NOT NULL DEFAULT ''` and `merged_into_id INTEGER NOT NULL DEFAULT 0` to `ai_user_memories`; PostgreSQL uses `ADD COLUMN IF NOT EXISTS` and `BIGINT NOT NULL DEFAULT 0`. Run `./scripts/check_migration_versions.sh` to verify dual-dialect parity.

- [ ] **Step 2: Write failing unit test `test_repo_archive_meta_and_restore` in `backend/tests/unit/test_ai_memory_decay_merge.c` and register in `backend/CMakeLists.txt`**

  Test assertions:
  - `mf_ai_memory_repo_archive_with_meta(pool, 1, mid, "merged_duplicate", primary_id)` sets `status == "archived"`, `archive_reason == "merged_duplicate"`, `merged_into_id == primary_id`.
  - `mf_ai_memory_repo_add_hits(pool, 1, primary_id, 5)` increments `hit_count` by `5` (ignores `delta_hits <= 0`).
  - `mf_memory_usecase_restore(pool, 1, mid, ...)` clears `archive_reason == ""` and `merged_into_id == 0`.
  - `mf_ai_memory_repo_upsert_ex(...)` on an archived key reactivates it with `archive_reason == ""` and `merged_into_id == 0` (Review Focus #1).
  - `mf_ai_memory_repo_list_consolidation_users(pool, 16)` returns user IDs with `active` or `candidate` memories.

- [ ] **Step 3: Reconfigure CMake and run `test_ai_memory_decay_merge` to verify it fails**

  Run: `cmake -S backend -B backend/build-asan -G "Unix Makefiles" && ./backend/tests/run_isolated.sh build backend/build-asan`
  Expected: FAIL with undefined reference to `mf_ai_memory_repo_archive_with_meta` / `mf_ai_memory_repo_add_hits`.

- [ ] **Step 4: Implement repo functions, `MEMORY_SELECT_COLS`, `upsert_ex` reset, and `mf_memory_usecase_restore` cleanup**

  - Update `MEMORY_SELECT_COLS` in `ai_memory_repo_internal.h` to select `archive_reason, merged_into_id`.
  - Update `mf_ai_memory_repo_upsert_ex` `ON CONFLICT DO UPDATE` in `ai_memory_repo_impl.c` to reset `archive_reason = '', merged_into_id = 0`.
  - Implement the 4 new repo functions in `ai_memory_lifecycle_repo_impl.c`.
  - Call `mf_ai_memory_repo_clear_archive_meta(pool, user_id, id)` inside `transition_status()` in `memory_lifecycle_usecases.c`.

- [ ] **Step 5: Run tests and DB/line checks**

  Run: `./backend/tests/run_isolated.sh build backend/build-asan && ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_memory_decay_merge` and `./scripts/check_db_contract.sh && ./scripts/check_migration_versions.sh`
  Expected: PASS (exit 0).

- [ ] **Step 6: Commit**

  ```bash
  git add backend/sql/migrations/sqlite/V055__ai_memory_decay_and_merge.sql backend/sql/migrations/postgres/V055__ai_memory_decay_and_merge.sql backend/src/infrastructure/repositories/ai_memory_repo_impl.h backend/src/infrastructure/repositories/ai_memory_repo_internal.h backend/src/infrastructure/repositories/ai_memory_repo_impl.c backend/src/infrastructure/repositories/ai_memory_lifecycle_repo_impl.c backend/src/application/ai/memory_lifecycle_usecases.c backend/tests/unit/test_ai_memory_decay_merge.c backend/CMakeLists.txt
  git commit -m "feat(db): ✨ add archive_reason and merged_into_id for memory decay and merge"
  ```

---

### Task 2: Continuous Time Decay Scoring (`memory_ranker` + `user_memory`)

**Files:**
- Modify: `backend/src/services/ai/memory/memory_ranker.h`
- Modify: `backend/src/services/ai/memory/memory_ranker.c:288-330`
- Modify: `backend/src/services/ai/memory/user_memory.c:309-355`
- Test: `backend/tests/unit/test_ai_memory_decay_merge.c` (`test_continuous_decay_scoring`)

**Interfaces:**
- Produces (in `memory_ranker.h` / `memory_ranker.c`):
  - `int ai_memory_days_since_activity(const char* last_hit_at, const char* updated_at, const char* created_at);`
  - `double ai_memory_effective_age_days(int raw_days, int64_t hit_count);`
  - `int ai_memory_decay_prior(const char* kind, int raw_days, int64_t hit_count);`

- [ ] **Step 1: Write failing test `test_continuous_decay_scoring` in `backend/tests/unit/test_ai_memory_decay_merge.c`**

  Test assertions:
  - `ai_memory_days_since_activity(recent_hit, old_updated, old_created)` returns days from `recent_hit` (latest timestamp wins); empty/malformed/future timestamps return `0` (Review Focus #2).
  - `ai_memory_effective_age_days(90, -5)` clamps negative hits to `0` (`90.0`), while `ai_memory_effective_age_days(90, 20)` is strictly less than `ai_memory_effective_age_days(90, 0)`.
  - `ai_memory_decay_prior("fact", 0, 0) == 8`, `ai_memory_decay_prior("fact", 30, 0) == -3`, `ai_memory_decay_prior("fact", 120, 0) <= -12`.
  - `ai_memory_decay_prior("preference", 0, 0) == 4`, `ai_memory_decay_prior("preference", 180, 0) <= -6`.
  - `ai_memory_decay_prior("rule", 365, 0) >= -4` and `ai_memory_decay_prior("rule", 365, 0) <= 2`.
  - End-to-end `ai_user_memory_retrieve_prompt` ranks a recently hit (`last_hit_at` today) `fact` ahead of an unhit 100-day-old `fact` with equal lexical score, while `pinned = 1` stays first.

- [ ] **Step 2: Run test to verify it fails**

  Run: `./backend/tests/run_isolated.sh build backend/build-asan`
  Expected: FAIL with implicit declaration / undefined reference to `ai_memory_days_since_activity` & `ai_memory_decay_prior`.

- [ ] **Step 3: Implement continuous decay functions in `memory_ranker.c` and integrate in `user_memory.c`**

  - `ai_memory_days_since_activity`: parse each non-empty `YYYY-MM-DD` timestamp via `mktime`, take the maximum valid timestamp, return `max(0, floor(difftime(now, max_ts) / 86400.0))` (return `0` if none valid or in future).
  - `ai_memory_effective_age_days`: `double hits = hit_count > 0 ? (double)hit_count : 0.0; return raw_days <= 0 ? 0.0 : (double)raw_days / (1.0 + 0.35 * log1p(hits));`
  - `ai_memory_decay_prior`: compute `d = pow(0.5, eff_age / H)` (`fact`: `H=30`, `round(22*d - 14)`; `preference`: `H=60`, `round(12*d - 8)`; `rule`/`profile`: `H=180`, `round(6*d - 4)`).
  - In `user_memory.c`, apply `ai_memory_decay_prior(kind, raw_days, hits)` for both query and non-query prior scoring (keeping `pinned` absolute priority and `is_stale` `-35` penalty).

- [ ] **Step 4: Run `test_ai_memory_decay_merge`, `test_ai_memory`, and `test_ai_memory_retrieval_eval`**

  Run: `./backend/tests/run_isolated.sh build backend/build-asan && ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_memory_decay_merge && ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_memory_retrieval_eval`
  Expected: PASS (exit 0).

- [ ] **Step 5: Commit**

  ```bash
  git add backend/src/services/ai/memory/memory_ranker.h backend/src/services/ai/memory/memory_ranker.c backend/src/services/ai/memory/user_memory.c backend/tests/unit/test_ai_memory_decay_merge.c
  git commit -m "feat(ai): ✨ add continuous half-life decay scoring for memory retrieval"
  ```

---

### Task 3: Automatic Decay Archival & Stale Candidate Cleanup (`memory_consolidation_usecases.c`)

**Files:**
- Modify: `backend/src/application/ai/memory_usecases.h`
- Create: `backend/src/application/ai/memory_consolidation_usecases.c`
- Test: `backend/tests/unit/test_ai_memory_decay_merge.c` (`test_decay_and_candidate_archival`)

**Interfaces:**
- Consumes: `mf_ai_memory_repo_archive_expired`, `mf_ai_memory_repo_list_ex`, `mf_ai_memory_repo_archive_with_meta`, `mf_memory_usecase_enqueue_sync_in_tx`, `ai_memory_days_since_activity`, `ai_memory_effective_age_days`
- Produces (in `memory_usecases.h`):
  - `int mf_memory_usecase_consolidate(void* pool, int64_t user_id, bool dry_run, csilk_json_t** out_data, int* out_code, char* out_msg, size_t msg_sz);`

- [ ] **Step 1: Write failing test `test_decay_and_candidate_archival` in `backend/tests/unit/test_ai_memory_decay_merge.c`**

  Test assertions (for a test user):
  - AI `fact` (`updated_at` 100 days ago, `hit_count = 0`, `pinned = 0`, `locked = 0`) -> archived with `archive_reason == "decay_unused"`; outbox has `"delete"`.
  - AI `fact` (`updated_at` 100 days ago, `hit_count = 20` -> `effective_age ~ 48d <= 90d`) -> stays `active`.
  - AI `preference` (`updated_at` 200 days ago, `hit_count = 0`) -> archived with `archive_reason == "decay_unused"`.
  - AI `rule` and `profile` (`updated_at` 365 days ago, `hit_count = 0`) -> stay `active`.
  - `source = "user"` `fact`, `pinned = 1` AI `fact`, and `locked = 1` AI `fact` (all 200 days old, 0 hits) -> stay `active`.
  - AI `candidate` (`updated_at` 35 days ago) -> archived with `archive_reason == "candidate_expired"`; `source = "user"` `candidate` (35 days old) and AI `candidate` (10 days old) -> stay `candidate`.
  - `dry_run = true` returns expected counts without mutating DB or outbox.

- [ ] **Step 2: Run test to verify it fails**

  Run: `./backend/tests/run_isolated.sh build backend/build-asan`
  Expected: FAIL with undefined reference to `mf_memory_usecase_consolidate`.

- [ ] **Step 3: Implement decay & candidate archival in `backend/src/application/ai/memory_consolidation_usecases.c`**

  Execution order per spec Section 5.4:
  1. Flush pending completions/distill; run `mf_ai_memory_repo_archive_expired` (when `!dry_run`, enqueue outbox `delete` for expired rows).
  2. List `active` memories (`include_disabled=false, include_expired=false`) and evaluate decay thresholds on `source='ai'`, `pinned=0`, `locked=0` (`fact`: `eff_age > 90.0`; `preference`: `eff_age > 180.0`). When `!dry_run`, wrap updates + outbox `delete` in `db_tx_scope`.
  3. List `candidate` memories and evaluate `source='ai'`, `pinned=0`, `locked=0`, `raw_days > 30` -> archive as `candidate_expired`.
  4. Return JSON summary (`checked_count`, `decayed_count`, `candidate_expired_count`, `merged_clusters: 0`, `merged_archived_count: 0`, `archived_ids`, `merges: []`).

- [ ] **Step 4: Reconfigure CMake and run `test_ai_memory_decay_merge`**

  Run: `cmake -S backend -B backend/build-asan -G "Unix Makefiles" && ./backend/tests/run_isolated.sh build backend/build-asan && ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_memory_decay_merge`
  Expected: PASS (exit 0).

- [ ] **Step 5: Commit**

  ```bash
  git add backend/src/application/ai/memory_usecases.h backend/src/application/ai/memory_consolidation_usecases.c backend/tests/unit/test_ai_memory_decay_merge.c
  git commit -m "feat(ai): ✨ implement memory time-decay archival and stale candidate cleanup"
  ```

---

### Task 4: Dual-Channel Similarity Clustering & Tiered Auto-Merge (`memory_merge.c`)

**Files:**
- Create: `backend/src/services/ai/memory/memory_merge.h`
- Create: `backend/src/services/ai/memory/memory_merge.c`
- Modify: `backend/src/application/ai/memory_consolidation_usecases.c`
- Test: `backend/tests/unit/test_ai_memory_decay_merge.c` (`test_dual_channel_auto_merge`)

**Interfaces:**
- Consumes: `ai_embedding_generate_batch`, `ai_embedding_allowed_for_privacy`, `ai_memory_lexical_overlap`, `ai_mask_pii_text`, `ai_user_memory_sanitize_text`, `mf_ai_memory_repo_add_hits`, `mf_ai_memory_repo_archive_with_meta`, `mf_ai_memory_repo_update_ex`, `mf_memory_usecase_enqueue_sync_in_tx`
- Produces (in `memory_merge.h` / `memory_merge.c`):
  - `int mf_memory_merge_run_for_user(void* pool, int64_t user_id, bool dry_run, int* out_clusters, int* out_archived_cnt, csilk_json_t* archived_ids, csilk_json_t* merges_arr);`

- [ ] **Step 1: Write failing test `test_dual_channel_auto_merge` in `backend/tests/unit/test_ai_memory_decay_merge.c`**

  Test assertions:
  - **Lexical rule merge (`ai + ai`)**: two near-duplicate AI memories in same `(ledger_id, kind, entity, has_expiry)` (`overlap >= 0.88`) merge -> primary keeps richer text and accumulates secondary's `hit_count`, secondary archived with `archive_reason == "merged_duplicate"`, `merged_into_id == primary.id`, outbox has `"delete"`.
  - **`user + ai` merge**: AI duplicate of a `source = "user"` memory is archived as `merged_duplicate` pointing to user memory ID, while user memory's title/content remain completely untouched and `hit_count` increases.
  - **`user + user` protection**: two similar `source = "user"` memories are NOT merged (Review Focus #3).
  - **Isolation invariants**: memories with different `ledger_id`, different `linked_entity_id`, `pinned = 1`, `locked = 1`, or permanent vs temporary (`expires_at`) are NEVER merged together; two temporary memories (`has_expiry = 1`) keep the later `expires_at`.
  - **Vector channel**: using `ai_embedding_set_test_fn` mock returning collinear vectors (`cos_sim >= 0.88`) for two lexically distinct paraphrased AI memories triggers clustering and merge; when embedding hook fails or `MINEFOLIO_AI_PRIVACY_MODE=quantized` with cloud provider, falls back to lexical + `merged_duplicate` without failing (Review Focus #4).

- [ ] **Step 2: Run test to verify it fails**

  Run: `./backend/tests/run_isolated.sh build backend/build-asan`
  Expected: FAIL with missing `memory_merge.h` / undefined `mf_memory_merge_run_for_user`.

- [ ] **Step 3: Implement `memory_merge.h` / `memory_merge.c` and wire into `mf_memory_usecase_consolidate`**

  - Bucket active eligible rows (`enabled = 1`, `pinned = 0`, `locked = 0`, unexpired) by `(ledger_id, kind, linked_entity_type, linked_entity_id, has_expiry)`.
  - Inside each bucket with `>= 2` items: try batch embedding (`ai_embedding_generate_batch` when `ep.configured && ai_embedding_allowed_for_privacy(pm, &ep)`) and compute cosine similarity (`>= 0.88`); on failure/unavailable, use `ai_memory_lexical_overlap >= 0.75`.
  - Build connected components via union-find; cap at 10 clusters per run. Skip clusters containing `>= 2` `source='user'` entries.
  - Elect primary (`user` > `hit_count` > content len > `updated_at` > `id`).
  - If primary is `user` or lexical containment/overlap `>= 0.88`: rule-only (`merged_duplicate`). Otherwise if LLM available (`AI_PRIVACY_FULL` or local `ollama`), when `!dry_run` sanitize input with `ai_mask_pii_text()`, invoke `csilk_ai_chat` (`temperature=0.1`), parse JSON `{title, content}`, sanitize with `ai_user_memory_sanitize_text()`, update primary (`merged_llm`, reconciling max `expires_at` if `has_expiry`), fallback to `merged_duplicate` on any LLM error.
  - Commit per-cluster transaction with `mf_ai_memory_repo_add_hits`, `mf_ai_memory_repo_archive_with_meta`, and `mf_memory_usecase_enqueue_sync_in_tx`; kick `ai_memory_sync_kick(pool)` when `!dry_run`.
  - Call `mf_memory_merge_run_for_user` as step 3 of `mf_memory_usecase_consolidate`.

- [ ] **Step 4: Reconfigure CMake and run `test_ai_memory_decay_merge` and full backend unit tests**

  Run: `cmake -S backend -B backend/build-asan -G "Unix Makefiles" && ./backend/tests/run_isolated.sh build backend/build-asan && ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_memory_decay_merge`
  Expected: PASS (exit 0).

- [ ] **Step 5: Commit**

  ```bash
  git add backend/src/services/ai/memory/memory_merge.h backend/src/services/ai/memory/memory_merge.c backend/src/application/ai/memory_consolidation_usecases.c backend/tests/unit/test_ai_memory_decay_merge.c
  git commit -m "feat(ai): ✨ implement dual-channel clustering and tiered auto-merge"
  ```

---

### Task 5: HTTP Endpoint, 24h Background Maintenance Sweep & Full Backend Verification

**Files:**
- Modify: `backend/src/interfaces/http/controllers/ai_memory_controller_internal.h`
- Modify: `backend/src/interfaces/http/controllers/ai_memory_lifecycle_controller.c`
- Modify: `backend/src/interfaces/http/controllers/ai_memory_controller.c`
- Modify: `backend/src/services/ai/memory/memory_sync.c:723-772`
- Test: `backend/tests/unit/test_ai_memory_decay_merge.c` (`test_maintenance_consolidation_and_dry_run`)

**Interfaces:**
- Consumes: `mf_memory_usecase_consolidate`, `mf_ai_memory_repo_list_consolidation_users`
- Produces: HTTP route `POST /api/ai/memories/consolidate` -> `api_ai_memories_consolidate_handler`

- [ ] **Step 1: Add test `test_maintenance_consolidation_and_dry_run` in `backend/tests/unit/test_ai_memory_decay_merge.c`**

  Test assertions:
  - Calling `mf_memory_usecase_consolidate(pool, 1, true, &dry_resp, ...)` leaves all DB rows and outbox untouched (`dry_run` Review Focus #5).
  - Calling `ai_memory_sync_maintenance(pool)` processes users from `mf_ai_memory_repo_list_consolidation_users` and archives decayed/duplicate items cleanly without crashing when no vector/LLM is configured.

- [ ] **Step 2: Run test to verify current maintenance does not consolidate**

  Run: `./backend/tests/run_isolated.sh build backend/build-asan && ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_memory_decay_merge`
  Expected: FAIL on assertions checking `ai_memory_sync_maintenance` decayed/merged counts.

- [ ] **Step 3: Wire `POST /api/ai/memories/consolidate` and 24h maintenance sweep**

  - Add `api_ai_memories_consolidate_handler` in `ai_memory_lifecycle_controller.c` (reads optional JSON body `{"dry_run": bool}`, calls `mf_memory_usecase_consolidate`), declare in `ai_memory_controller_internal.h`, register `POST /api/ai/memories/consolidate` in `ai_memory_controller.c`.
  - In `ai_memory_sync_maintenance` (`memory_sync.c`), add a 24-hour (`86400s`) throttled sweep over `mf_ai_memory_repo_list_consolidation_users(pool, 32)` calling `mf_memory_usecase_consolidate(pool, uid, false, ...)`.

- [ ] **Step 4: Run full backend build, unit suite, line limits, and DB checks**

  Run:
  `./backend/tests/run_isolated.sh build backend/build-asan`
  `./backend/tests/run_isolated.sh unit backend/build-asan`
  `./scripts/check_line_limits.sh && ./scripts/check_db_contract.sh && ./scripts/check_migration_versions.sh`
  Expected: 100% tests passed, all checks PASS.

- [ ] **Step 5: Commit**

  ```bash
  git add backend/src/interfaces/http/controllers/ai_memory_controller_internal.h backend/src/interfaces/http/controllers/ai_memory_lifecycle_controller.c backend/src/interfaces/http/controllers/ai_memory_controller.c backend/src/services/ai/memory/memory_sync.c backend/tests/unit/test_ai_memory_decay_merge.c
  git commit -m "feat(ai): ✨ expose consolidate endpoint and 24h background decay/merge sweep"
  ```

---

### Task 6: Frontend API, Consolidate Trigger & Archive Reason Badges

**Files:**
- Modify: `frontend/src/api/ai-memory.ts`
- Create: `frontend/src/components/settings/AiMemoryHealthBanners.vue` (keep `AiMemoryManager.vue` `< 800` lines by extracting the stale + consolidate result banners)
- Modify: `frontend/src/components/settings/AiMemoryManager.vue`
- Modify: `frontend/src/components/settings/AiMemoryCard.vue`
- Test: `frontend/tests/ai-memory-and-action-card.spec.ts`

**Interfaces:**
- Consumes: `POST /api/ai/memories/consolidate` (`aiMemoryApi.consolidateMemories`)
- Produces: `AiUserMemory.archive_reason`, `AiUserMemory.merged_into_id`, `AiMemoryConsolidateResult`, `AiMemoryManager.vue` 「记忆整理」button, `AiMemoryCard.vue` archive-reason tags.

- [ ] **Step 1: Add failing frontend Vitest cases in `frontend/tests/ai-memory-and-action-card.spec.ts`**

  Test assertions:
  - Mock `consolidateMemoriesMock` on `aiMemoryApi`; mount `AiMemoryManager`, click「记忆整理」button, verify `consolidateMemories()` is called, result banner displays `衰减归档 X 条，超龄候选 Y 条，合并归档 Z 条`, and `listMemories()` refreshes.
  - Mount `AiMemoryCard` with `status: 'archived'` and `archive_reason: 'decay_unused'` -> renders `长期未命中自动衰减`; with `archive_reason: 'merged_llm'`, `merged_into_id: 42` -> renders `已合并至 #42`; with `archive_reason: 'candidate_expired'` -> renders `待审核超时归档`.

- [ ] **Step 2: Run Vitest to verify tests fail**

  Run: `npm --prefix frontend run test:desktop -- tests/ai-memory-and-action-card.spec.ts`
  Expected: FAIL (missing button/banner/badges).

- [ ] **Step 3: Implement frontend API types, `AiMemoryHealthBanners.vue`, `AiMemoryManager.vue`, and `AiMemoryCard.vue`**

  - Add `archive_reason?: string`, `merged_into_id?: number` to `AiUserMemory`, `AiMemoryConsolidateResult`, and `consolidateMemories(dryRun?: boolean)` in `frontend/src/api/ai-memory.ts`.
  - Extract stale + consolidate banners into `AiMemoryHealthBanners.vue` so `AiMemoryManager.vue` shrinks well below 800 lines; add「记忆整理」button next to「健康检查」.
  - Render archive-reason tag in `AiMemoryCard.vue` when `memory.status === 'archived' && memory.archive_reason`.
  - Run `npm --prefix frontend run format` and verify `wc -l` `< 800` on all modified/created files.

- [ ] **Step 4: Run all frontend & repo checks**

  Run:
  `npm --prefix frontend run typecheck && npm --prefix frontend run lint && npm --prefix frontend run format:check`
  `npm --prefix frontend run test:desktop && npm --prefix frontend run test:isolated`
  `./scripts/check_line_limits.sh`
  Expected: PASS (exit 0).

- [ ] **Step 5: Commit**

  ```bash
  git add frontend/src/api/ai-memory.ts frontend/src/components/settings/AiMemoryHealthBanners.vue frontend/src/components/settings/AiMemoryManager.vue frontend/src/components/settings/AiMemoryCard.vue frontend/tests/ai-memory-and-action-card.spec.ts
  git commit -m "feat(frontend): ✨ add memory consolidation trigger and archive reason badges"
  ```
