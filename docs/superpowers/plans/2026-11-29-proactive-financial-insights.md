# Proactive Financial Insights Engine Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build Minefolio's zero-token deterministic Proactive Financial Insights Engine (`insight` DDD domain, V043 SQLite/PostgreSQL state tables, 5 financial detectors with V031 RBAC isolation, Dashboard `ProactiveInsightsCard.vue` + Copilot/deep-link/auto-refresh loop, and Scheduler daily high-priority IM digest push).

**Architecture:** The C23 backend adds a clean 4-layer `insight` domain (`domain/insight` pure rules, `infrastructure/repositories/insight_repo_impl.c` RBAC-filtered aggregations + V043 persistence, `application/insight` orchestration + daily digest anti-spam, `interfaces/http/controllers/insight_controller.c` endpoints) and wires a `run_insight_digest` hook into `scheduler_engine`. On the frontend, `Dashboard.vue` mounts `ProactiveInsightsCard.vue`, which renders a 3-state card (expanded top-3 / compact single-line health bar / silent fallback), hands off directly to `CopilotSidebar` (`useCopilotStore`) or `resolveInternalLink()`, respects `AmountMaskToggle` (`.mf-amount-mask`), and auto-recomputes via `useDataRefresh` on `minefolio:data-updated`.

**Tech Stack:** C23 (`csilk`, `yyjson`, SQLite 3 / PostgreSQL, CMake + CTest), Vue 3 (`<script setup lang="ts">`), TypeScript, Pinia, Element Plus, Vitest.

**Spec:** [`docs/superpowers/specs/2026-11-29-proactive-financial-insights-design.md`](../specs/2026-11-29-proactive-financial-insights-design.md)

---

## File Structure

### Created Files
- `backend/sql/migrations/sqlite/V043__ai_insight_state.sql` — SQLite DDL for `ai_insight_dismissals` and `ai_insight_push_prefs`.
- `backend/sql/migrations/postgres/V043__ai_insight_state.sql` — PostgreSQL DDL for `ai_insight_dismissals` and `ai_insight_push_prefs`.
- `backend/src/domain/insight/entity.h` — Pure C structs & enums (`mf_insight_severity_t`, `mf_insight_item_t`, `mf_insight_push_pref_t`, etc.).
- `backend/src/domain/insight/rules.h` & `rules.c` — Pure domain rules: fingerprint validation, budget/anomaly/duplicate/concentration/drawdown/upcoming/unorganized evaluation helpers, severity/weight sorting, Top-6 truncation, FNV-1a64 fingerprint hash.
- `backend/src/domain/insight/repository.h` — Repository contract declarations (SQL-free).
- `backend/src/infrastructure/repositories/insight_repo_impl.h` & `insight_repo_impl.c` — Dual-engine SQL aggregations with `MF_RBAC_ASSET_UNMASKED_SQL("a")` + dismissal/push-pref CRUD + lazy expired-snooze cleanup.
- `backend/src/application/insight/commands.h`, `usecases.h`, `usecases.c` — Orchestration for real-time 5-detector evaluation, dismissal/restore, push-pref management, and daily IM digest anti-spam (`last_push_date` + 3-day `fp_hash` cooldown).
- `backend/src/interfaces/http/controllers/insight_controller.h` & `insight_controller.c` — Thin HTTP handlers for `/api/ai/insights*` (`GET`, `POST/DELETE /dismiss`, `GET/PUT /push-pref`).
- `backend/tests/unit/test_domain_insight.c` — Pure domain CTest unit suite covering all 5 rules' boundaries, sorting, Top-6 cap, and fingerprint validation.
- `backend/tests/unit/test_insight_usecases.c` — Full-migration SQLite CTest covering 5-detector end-to-end evaluation, dismissals/expiry, V031 RBAC (`none` / `mask_balance=1`) zero-leakage, and daily digest anti-spam.
- `backend/tests/test_insights.sh` — Dual-engine (`db_helper.sh`) integration regression test for `/api/ai/insights*` endpoints and ledger access control.
- `frontend/src/api/insights.ts` — Typed HTTP client for `/api/ai/insights*`.
- `frontend/src/components/dashboard/ProactiveInsightsCard.vue` — Dashboard 3-state proactive insights panel with Copilot handoff, deep-links, dismiss/restore, `.mf-amount-mask`, IM push popover, and `useDataRefresh`.
- `frontend/tests/proactive-insights.spec.ts` — Vitest suite for `ProactiveInsightsCard.vue`.

### Modified Files
- `backend/sql/migration.sql` & `backend/sql/migration_postgres.sql` — Add `ai_insight_dismissals` and `ai_insight_push_prefs` to full-schema baselines.
- `backend/src/infrastructure/repositories/auth_repo_impl.c` — Delete `ai_insight_dismissals` & `ai_insight_push_prefs` rows in `mf_auth_repo_delete_user_cascade()`.
- `backend/CMakeLists.txt` — Register `test_domain_insight` and `test_insight_usecases`.
- `backend/src/main.c` — Include `insight_controller.h` and call `register_insight_routes(app)`.
- `backend/src/core/scheduler/scheduler_engine.h` & `scheduler_engine.c` — Add `run_insight_digest` hook to `scheduler_push_hooks_t` and dispatch `handler == "proactive_insights_digest"`.
- `backend/src/application/scheduler/usecases.c` — Seed builtin `proactive_insights_digest` (`0 20 * * *`, `silent_db`) and register `run_insight_digest` hook delegating to `insight_usecase_run_daily_digest()`.
- `frontend/src/views/Dashboard.vue` — Mount `<ProactiveInsightsCard />` right below the floating DCA alert / above Bento grid.
- `frontend/src/components.d.ts` & `frontend/src/components.mobile.d.ts` — Updated auto-generated component declarations (`ProactiveInsightsCard`).

---

## Task 1: V043 Dual-Engine Migrations, Baseline Parity & Cascade Delete

**Files:**
- Create: `backend/sql/migrations/sqlite/V043__ai_insight_state.sql`
- Create: `backend/sql/migrations/postgres/V043__ai_insight_state.sql`
- Modify: `backend/sql/migration.sql:825-838`
- Modify: `backend/sql/migration_postgres.sql:811-825`
- Modify: `backend/src/infrastructure/repositories/auth_repo_impl.c:775-790`

- [ ] **Step 1: Create SQLite and PostgreSQL `V043__ai_insight_state.sql` migrations**

`backend/sql/migrations/sqlite/V043__ai_insight_state.sql`:
```sql
-- V043: 主动式财务洞察忽略状态与每日高优推送偏好
CREATE TABLE IF NOT EXISTS ai_insight_dismissals (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id      INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id    INTEGER NOT NULL DEFAULT 0,
    fingerprint  TEXT NOT NULL,
    snooze_until TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, fingerprint)
);

CREATE INDEX IF NOT EXISTS idx_ai_insight_dismissals_lookup
    ON ai_insight_dismissals(user_id, ledger_id, snooze_until);

CREATE TABLE IF NOT EXISTS ai_insight_push_prefs (
    user_id                INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id              INTEGER NOT NULL DEFAULT 0,
    enabled                INTEGER NOT NULL DEFAULT 0,
    min_severity           TEXT NOT NULL DEFAULT 'warning' CHECK (min_severity IN ('warning', 'critical')),
    last_push_date         TEXT NOT NULL DEFAULT '',
    last_fingerprints_hash TEXT NOT NULL DEFAULT '',
    updated_at             TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY(user_id, ledger_id)
);
```

`backend/sql/migrations/postgres/V043__ai_insight_state.sql`:
```sql
-- V043: 主动式财务洞察忽略状态与每日高优推送偏好 (PostgreSQL)
CREATE TABLE IF NOT EXISTS ai_insight_dismissals (
    id           BIGSERIAL PRIMARY KEY,
    user_id      BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id    BIGINT NOT NULL DEFAULT 0,
    fingerprint  TEXT NOT NULL,
    snooze_until TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, fingerprint)
);

CREATE INDEX IF NOT EXISTS idx_ai_insight_dismissals_lookup
    ON ai_insight_dismissals(user_id, ledger_id, snooze_until);

CREATE TABLE IF NOT EXISTS ai_insight_push_prefs (
    user_id                BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id              BIGINT NOT NULL DEFAULT 0,
    enabled                INTEGER NOT NULL DEFAULT 0,
    min_severity           TEXT NOT NULL DEFAULT 'warning' CHECK (min_severity IN ('warning', 'critical')),
    last_push_date         TEXT NOT NULL DEFAULT '',
    last_fingerprints_hash TEXT NOT NULL DEFAULT '',
    updated_at             TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY(user_id, ledger_id)
);
```

- [ ] **Step 2: Append identical `V043` tables to `backend/sql/migration.sql` and `backend/sql/migration_postgres.sql`, and add cascade delete in `auth_repo_impl.c`**

Append the SQLite DDL to the end of `backend/sql/migration.sql` and the PostgreSQL DDL to the end of `backend/sql/migration_postgres.sql`.

In `backend/src/infrastructure/repositories/auth_repo_impl.c` right after line 789 (`DELETE FROM ai_news_reports WHERE user_id = ?`):
```c
    csilk_db_exec_param(db_pool, "DELETE FROM ai_insight_dismissals WHERE user_id = ?", p1);
    csilk_db_exec_param(db_pool, "DELETE FROM ai_insight_push_prefs WHERE user_id = ?", p1);
```

- [ ] **Step 3: Build & run `test_migration_engine` and `test_admin_user_management` to verify V043 migration and user delete cascade**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake --build build --parallel && ctest --test-dir build -R "test_migration_engine|test_admin_user_management" --output-on-failure
```
Expected: `2/2` tests PASS.

- [ ] **Step 4: Commit**

```bash
git add backend/sql/migrations/sqlite/V043__ai_insight_state.sql backend/sql/migrations/postgres/V043__ai_insight_state.sql backend/sql/migration.sql backend/sql/migration_postgres.sql backend/src/infrastructure/repositories/auth_repo_impl.c
git commit -m "feat(db): ✨ add V043 ai_insight_dismissals and ai_insight_push_prefs tables"
```

---

## Task 2: Domain Layer (`domain/insight`) & `test_domain_insight`

**Files:**
- Create: `backend/src/domain/insight/entity.h`
- Create: `backend/src/domain/insight/rules.h`
- Create: `backend/src/domain/insight/rules.c`
- Create: `backend/src/domain/insight/repository.h`
- Create: `backend/tests/unit/test_domain_insight.c`
- Modify: `backend/CMakeLists.txt:377-385`

- [ ] **Step 1: Write failing unit test `backend/tests/unit/test_domain_insight.c`**

```c
#include "domain/insight/entity.h"
#include "domain/insight/rules.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void
test_fingerprint_and_severity_validation(void)
{
    assert(mf_insight_validate_fingerprint("budget_pace:total:2026-11") == true);
    assert(mf_insight_validate_fingerprint("holding_conc:asset:42") == true);
    assert(mf_insight_validate_fingerprint("dup_exp:10:12") == true);
    assert(mf_insight_validate_fingerprint("") == false);
    assert(mf_insight_validate_fingerprint("bad space") == false);
    assert(mf_insight_validate_fingerprint("bad;sql") == false);
    assert(mf_insight_validate_fingerprint("../etc/passwd") == false);

    assert(mf_insight_parse_severity("critical") == MF_INSIGHT_SEV_CRITICAL);
    assert(mf_insight_parse_severity("warning") == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_parse_severity("info") == MF_INSIGHT_SEV_INFO);
    assert(mf_insight_severity_str(MF_INSIGHT_SEV_CRITICAL)[0] == 'c');

    assert(mf_insight_validate_dismiss_days(0) == true);
    assert(mf_insight_validate_dismiss_days(7) == true);
    assert(mf_insight_validate_dismiss_days(90) == true);
    assert(mf_insight_validate_dismiss_days(-1) == false);
    assert(mf_insight_validate_dismiss_days(91) == false);
    printf("PASS: test_fingerprint_and_severity_validation\n");
}

static void
test_budget_and_expense_rules(void)
{
    /* Budget pace: < 1 historical month skipped */
    assert(mf_insight_eval_budget_severity(5000.0, 4000.0, 0.5, 0) == MF_INSIGHT_SEV_NONE);
    /* 84% < 85% and projected 84% < 100% -> none */
    assert(mf_insight_eval_budget_severity(840.0, 1000.0, 0.9, 3) == MF_INSIGHT_SEV_NONE);
    /* 85% -> warning */
    assert(mf_insight_eval_budget_severity(850.0, 1000.0, 0.9, 3) == MF_INSIGHT_SEV_WARNING);
    /* 50% at 30% month progress -> projected 166% -> warning */
    assert(mf_insight_eval_budget_severity(500.0, 1000.0, 0.3, 3) == MF_INSIGHT_SEV_WARNING);
    /* 100% actual -> critical */
    assert(mf_insight_eval_budget_severity(1000.0, 1000.0, 0.5, 3) == MF_INSIGHT_SEV_CRITICAL);

    /* Anomaly expense */
    assert(mf_insight_eval_anomaly_severity(199.0, 50.0, 5) == MF_INSIGHT_SEV_NONE);   /* < 200 */
    assert(mf_insight_eval_anomaly_severity(300.0, 100.0, 2) == MF_INSIGHT_SEV_NONE);  /* samples < 3 */
    assert(mf_insight_eval_anomaly_severity(240.0, 100.0, 5) == MF_INSIGHT_SEV_NONE);  /* 2.4x < 2.5x */
    assert(mf_insight_eval_anomaly_severity(250.0, 100.0, 5) == MF_INSIGHT_SEV_WARNING); /* 2.5x */
    assert(mf_insight_eval_anomaly_severity(400.0, 100.0, 5) == MF_INSIGHT_SEV_CRITICAL);/* 4.0x */

    /* Duplicate expense */
    assert(mf_insight_eval_duplicate_severity(100.0) == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_eval_duplicate_severity(500.0) == MF_INSIGHT_SEV_CRITICAL);
    printf("PASS: test_budget_and_expense_rules\n");
}

static void
test_holding_and_sorting_top6(void)
{
    /* Single holding 100% must NOT warn concentration */
    assert(mf_insight_eval_concentration_severity(1.0, 1) == MF_INSIGHT_SEV_NONE);
    assert(mf_insight_eval_concentration_severity(0.35, 2) == MF_INSIGHT_SEV_NONE);
    assert(mf_insight_eval_concentration_severity(0.36, 2) == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_eval_concentration_severity(0.51, 2) == MF_INSIGHT_SEV_CRITICAL);

    /* Drawdown */
    assert(mf_insight_eval_drawdown_severity(-0.149) == MF_INSIGHT_SEV_NONE);
    assert(mf_insight_eval_drawdown_severity(-0.15) == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_eval_drawdown_severity(-0.25) == MF_INSIGHT_SEV_CRITICAL);

    /* Sorting + Top 6 truncation */
    mf_insight_item_t items[8];
    memset(items, 0, sizeof(items));
    for (int i = 0; i < 8; i++) {
        snprintf(items[i].fingerprint, sizeof(items[i].fingerprint), "item_%d", i);
        items[i].severity = (i == 7) ? MF_INSIGHT_SEV_CRITICAL
                          : (i >= 4) ? MF_INSIGHT_SEV_WARNING
                                     : MF_INSIGHT_SEV_INFO;
        items[i].rule_priority = (i % 3) + 1;
        items[i].deviation_score = (double)i;
    }
    size_t count = mf_insight_sort_and_cap(items, 8, MF_INSIGHT_MAX_RETURNED);
    assert(count == 6);
    assert(strcmp(items[0].fingerprint, "item_7") == 0); /* critical first */
    assert(items[1].severity == MF_INSIGHT_SEV_WARNING);

    /* FNV-1a64 hash determinism regardless of input order */
    const char* a[2] = {"b:2", "a:1"};
    const char* b[2] = {"a:1", "b:2"};
    char        ha[32], hb[32];
    mf_insight_hash_fingerprints(a, 2, ha, sizeof(ha));
    mf_insight_hash_fingerprints(b, 2, hb, sizeof(hb));
    assert(strcmp(ha, hb) == 0);
    assert(strlen(ha) == 16);
    printf("PASS: test_holding_and_sorting_top6\n");
}

int
main(void)
{
    test_fingerprint_and_severity_validation();
    test_budget_and_expense_rules();
    test_holding_and_sorting_top6();
    return 0;
}
```

- [ ] **Step 2: Register `test_domain_insight` in `backend/CMakeLists.txt` and verify failure**

Add right after line 381 (`add_test(NAME test_domain_dca ...)`):
```cmake
add_executable(test_domain_insight tests/unit/test_domain_insight.c src/domain/insight/rules.c)
target_include_directories(test_domain_insight PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(test_domain_insight PRIVATE -UNDEBUG)
target_link_libraries(test_domain_insight PRIVATE m)
add_test(NAME test_domain_insight COMMAND test_domain_insight)
```

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake -B build -G "Unix Makefiles" && cmake --build build --target test_domain_insight
```
Expected: FAIL (missing `domain/insight/entity.h` and `rules.c`).

- [ ] **Step 3: Implement `domain/insight/entity.h`, `rules.h`, `rules.c`, and `repository.h`**

`backend/src/domain/insight/entity.h`:
```c
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MF_INSIGHT_MAX_RETURNED 6
#define MF_INSIGHT_MAX_CANDIDATES 32

typedef enum {
    MF_INSIGHT_SEV_NONE     = 0,
    MF_INSIGHT_SEV_INFO     = 1,
    MF_INSIGHT_SEV_WARNING  = 2,
    MF_INSIGHT_SEV_CRITICAL = 3,
} mf_insight_severity_t;

typedef enum {
    MF_INSIGHT_COPILOT_SEND     = 0,
    MF_INSIGHT_COPILOT_WORKFLOW = 1,
} mf_insight_copilot_mode_t;

typedef struct {
    char                      fingerprint[97];
    char                      rule_code[48];
    mf_insight_severity_t     severity;
    int                       rule_priority;   /* higher = higher priority */
    double                    deviation_score; /* tie-breaker within same severity & rule */
    char                      category[32];    /* budget / spending / portfolio / schedule / hygiene */
    char                      title[128];
    char                      summary[384];
    char                      metric_label[64];
    char                      metric_value[64];
    bool                      is_amount_sensitive;
    char                      action_link[128];
    mf_insight_copilot_mode_t copilot_mode;
    char                      copilot_label[64];
    char                      copilot_prompt[256];
    char                      copilot_workflow_id[64];
    char                      copilot_month[16];
    char                      copilot_page_key[32];
    char                      copilot_entity_type[16];
    int64_t                   copilot_entity_id;
} mf_insight_item_t;

typedef struct {
    int64_t id;
    int64_t user_id;
    int64_t ledger_id;
    char    fingerprint[97];
    char    snooze_until[16];
} mf_insight_dismissal_t;

typedef struct {
    int64_t               user_id;
    int64_t               ledger_id;
    bool                  enabled;
    mf_insight_severity_t min_severity;
    char                  last_push_date[16];
    char                  last_fingerprints_hash[32];
} mf_insight_push_pref_t;
```

`backend/src/domain/insight/rules.h`:
```c
#pragma once

#include "domain/insight/entity.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

bool                  mf_insight_validate_fingerprint(const char* fp);
bool                  mf_insight_validate_dismiss_days(int days);
mf_insight_severity_t mf_insight_parse_severity(const char* s);
const char*           mf_insight_severity_str(mf_insight_severity_t sev);

mf_insight_severity_t mf_insight_eval_budget_severity(double actual,
                                                      double baseline,
                                                      double month_progress,
                                                      int    hist_months);
mf_insight_severity_t mf_insight_eval_anomaly_severity(double amount, double avg_90d, int samples);
mf_insight_severity_t mf_insight_eval_duplicate_severity(double amount);
mf_insight_severity_t mf_insight_eval_concentration_severity(double weight, int holding_count);
mf_insight_severity_t mf_insight_eval_drawdown_severity(double return_rate);

size_t mf_insight_sort_and_cap(mf_insight_item_t* items, size_t count, size_t max_out);
void   mf_insight_hash_fingerprints(const char** fps, size_t count, char* out_hex, size_t out_cap);

#ifdef __cplusplus
}
#endif
```

`backend/src/domain/insight/rules.c`:
```c
#include "domain/insight/rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool
mf_insight_validate_fingerprint(const char* fp)
{
    if (!fp || !fp[0]) {
        return false;
    }
    size_t len = strlen(fp);
    if (len == 0 || len > 96) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)fp[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == ':' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool
mf_insight_validate_dismiss_days(int days)
{
    return days == 0 || (days >= 1 && days <= 90);
}

mf_insight_severity_t
mf_insight_parse_severity(const char* s)
{
    if (!s) {
        return MF_INSIGHT_SEV_NONE;
    }
    if (strcmp(s, "critical") == 0) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (strcmp(s, "warning") == 0) {
        return MF_INSIGHT_SEV_WARNING;
    }
    if (strcmp(s, "info") == 0) {
        return MF_INSIGHT_SEV_INFO;
    }
    return MF_INSIGHT_SEV_NONE;
}

const char*
mf_insight_severity_str(mf_insight_severity_t sev)
{
    switch (sev) {
    case MF_INSIGHT_SEV_CRITICAL:
        return "critical";
    case MF_INSIGHT_SEV_WARNING:
        return "warning";
    case MF_INSIGHT_SEV_INFO:
        return "info";
    default:
        return "none";
    }
}

mf_insight_severity_t
mf_insight_eval_budget_severity(double actual, double baseline, double month_progress, int hist_months)
{
    if (hist_months < 1 || baseline <= 0.0 || actual <= 0.0) {
        return MF_INSIGHT_SEV_NONE;
    }
    double usage = actual / baseline;
    if (usage >= 1.0) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (usage >= 0.85) {
        return MF_INSIGHT_SEV_WARNING;
    }
    if (month_progress >= 0.20) {
        double projected = actual / month_progress;
        if (projected >= baseline) {
            return MF_INSIGHT_SEV_WARNING;
        }
    }
    return MF_INSIGHT_SEV_NONE;
}

mf_insight_severity_t
mf_insight_eval_anomaly_severity(double amount, double avg_90d, int samples)
{
    if (samples < 3 || avg_90d <= 0.0 || amount < 200.0) {
        return MF_INSIGHT_SEV_NONE;
    }
    double ratio = amount / avg_90d;
    if (ratio >= 4.0) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (ratio >= 2.5) {
        return MF_INSIGHT_SEV_WARNING;
    }
    return MF_INSIGHT_SEV_NONE;
}

mf_insight_severity_t
mf_insight_eval_duplicate_severity(double amount)
{
    if (amount <= 0.0) {
        return MF_INSIGHT_SEV_NONE;
    }
    return (amount >= 500.0) ? MF_INSIGHT_SEV_CRITICAL : MF_INSIGHT_SEV_WARNING;
}

mf_insight_severity_t
mf_insight_eval_concentration_severity(double weight, int holding_count)
{
    if (holding_count < 2) {
        return MF_INSIGHT_SEV_NONE;
    }
    if (weight > 0.50) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (weight > 0.35) {
        return MF_INSIGHT_SEV_WARNING;
    }
    return MF_INSIGHT_SEV_NONE;
}

mf_insight_severity_t
mf_insight_eval_drawdown_severity(double return_rate)
{
    if (return_rate <= -0.25) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (return_rate <= -0.15) {
        return MF_INSIGHT_SEV_WARNING;
    }
    return MF_INSIGHT_SEV_NONE;
}

static int
cmp_insight_item(const void* pa, const void* pb)
{
    const mf_insight_item_t* a = (const mf_insight_item_t*)pa;
    const mf_insight_item_t* b = (const mf_insight_item_t*)pb;
    if (a->severity != b->severity) {
        return (b->severity > a->severity) ? 1 : -1;
    }
    if (a->rule_priority != b->rule_priority) {
        return (b->rule_priority > a->rule_priority) ? 1 : -1;
    }
    if (a->deviation_score != b->deviation_score) {
        return (b->deviation_score > a->deviation_score) ? 1 : -1;
    }
    return strcmp(a->fingerprint, b->fingerprint);
}

size_t
mf_insight_sort_and_cap(mf_insight_item_t* items, size_t count, size_t max_out)
{
    if (!items || count == 0 || max_out == 0) {
        return 0;
    }
    qsort(items, count, sizeof(mf_insight_item_t), cmp_insight_item);
    return count < max_out ? count : max_out;
}

static int
cmp_str_ptr(const void* pa, const void* pb)
{
    const char* const* a = (const char* const*)pa;
    const char* const* b = (const char* const*)pb;
    return strcmp(*a ? *a : "", *b ? *b : "");
}

void
mf_insight_hash_fingerprints(const char** fps, size_t count, char* out_hex, size_t out_cap)
{
    if (!out_hex || out_cap == 0) {
        return;
    }
    out_hex[0] = '\0';
    if (!fps || count == 0) {
        snprintf(out_hex, out_cap, "0000000000000000");
        return;
    }

    const char* sorted[MF_INSIGHT_MAX_CANDIDATES];
    size_t      n = count < MF_INSIGHT_MAX_CANDIDATES ? count : MF_INSIGHT_MAX_CANDIDATES;
    for (size_t i = 0; i < n; i++) {
        sorted[i] = fps[i] ? fps[i] : "";
    }
    qsort(sorted, n, sizeof(const char*), cmp_str_ptr);

    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < n; i++) {
        const char* s = sorted[i];
        for (size_t j = 0; s[j] != '\0'; j++) {
            h ^= (uint64_t)(unsigned char)s[j];
            h *= 1099511628211ULL;
        }
        h ^= (uint64_t)'|';
        h *= 1099511628211ULL;
    }
    snprintf(out_hex, out_cap, "%016llx", (unsigned long long)h);
}
```

`backend/src/domain/insight/repository.h`:
```c
#pragma once

#include "domain/insight/entity.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t category_id;
    char    category_name[64];
    double  current_amount;
    double  hist_avg_amount;
    int     hist_months;
} mf_insight_cat_budget_row_t;

typedef struct {
    int64_t expense_id;
    int64_t category_id;
    char    category_name[64];
    double  amount;
    char    expense_date[16];
    char    note[128];
    double  cat_avg_90d;
    int     cat_samples_90d;
} mf_insight_expense_row_t;

typedef struct {
    int64_t asset_id;
    char    name[128];
    char    currency[8];
    double  current_value_cny;
    double  cost_basis_cny;
} mf_insight_holding_row_t;

typedef struct {
    char   name[128];
    char   frequency[24];
    char   start_date[16];
    char   end_date[16];
    double expected_amount;
    char   flow_type[24];
} mf_insight_cashflow_row_t;

typedef struct {
    int64_t total_count;
    int64_t untagged_count;
    int64_t uncategorized_count;
} mf_insight_hygiene_stats_t;

int mf_insight_repo_purge_expired_dismissals(void*       pool,
                                             int64_t     user_id,
                                             int64_t     ledger_id,
                                             const char* today_str);
int mf_insight_repo_is_dismissed(void*       pool,
                                 int64_t     user_id,
                                 int64_t     ledger_id,
                                 const char* fingerprint,
                                 const char* today_str,
                                 bool*       out_dismissed);
int mf_insight_repo_upsert_dismissal(void*       pool,
                                     int64_t     user_id,
                                     int64_t     ledger_id,
                                     const char* fingerprint,
                                     const char* snooze_until);
int mf_insight_repo_delete_dismissals(void*       pool,
                                      int64_t     user_id,
                                      int64_t     ledger_id,
                                      const char* fingerprint,
                                      int64_t*    out_deleted);

int mf_insight_repo_get_push_pref(void*                   pool,
                                  int64_t                 user_id,
                                  int64_t                 ledger_id,
                                  mf_insight_push_pref_t* out_pref);
int mf_insight_repo_upsert_push_pref(void*                 pool,
                                     int64_t               user_id,
                                     int64_t               ledger_id,
                                     bool                  enabled,
                                     mf_insight_severity_t min_severity);
int mf_insight_repo_list_enabled_push_prefs(void*                    pool,
                                            mf_insight_push_pref_t** out_list,
                                            size_t*                  out_count);
int mf_insight_repo_mark_pushed(void*       pool,
                                int64_t     user_id,
                                int64_t     ledger_id,
                                const char* push_date,
                                const char* fp_hash);

int mf_insight_repo_budget_stats(void*                         pool,
                                 int64_t                       user_id,
                                 int64_t                       ledger_id,
                                 const char*                   cur_month_prefix,
                                 const char*                   hist_start_date,
                                 const char*                   cur_month_start,
                                 double*                       out_cur_total,
                                 double*                       out_hist_avg_total,
                                 int*                          out_hist_months,
                                 mf_insight_cat_budget_row_t** out_cats,
                                 size_t*                       out_cat_count);

int mf_insight_repo_recent_expenses(void*                      pool,
                                    int64_t                    user_id,
                                    int64_t                    ledger_id,
                                    const char*                date_7d_ago,
                                    const char*                date_90d_ago,
                                    mf_insight_expense_row_t** out_rows,
                                    size_t*                    out_count);

int mf_insight_repo_investment_holdings(void*                      pool,
                                        int64_t                    user_id,
                                        int64_t                    ledger_id,
                                        mf_insight_holding_row_t** out_rows,
                                        size_t*                    out_count);

int mf_insight_repo_upcoming_schedules(void*                       pool,
                                       int64_t                     user_id,
                                       int64_t                     ledger_id,
                                       mf_insight_cashflow_row_t** out_schedules,
                                       size_t*                     out_schedule_count,
                                       int64_t*                    out_pending_dca_count,
                                       double*                     out_pending_dca_amount);

int mf_insight_repo_monthly_hygiene(void*                       pool,
                                    int64_t                     user_id,
                                    int64_t                     ledger_id,
                                    const char*                 month_prefix,
                                    mf_insight_hygiene_stats_t* out_stats);

#ifdef __cplusplus
}
#endif
```

- [ ] **Step 4: Build & run `test_domain_insight`**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake -B build -G "Unix Makefiles" && cmake --build build --target test_domain_insight && ctest --test-dir build -R test_domain_insight --output-on-failure
```
Expected: `1/1 Test ...: test_domain_insight ............. Passed`.

- [ ] **Step 5: Commit**

```bash
git add backend/CMakeLists.txt backend/src/domain/insight/ backend/tests/unit/test_domain_insight.c
git commit -m "feat(insight): ✨ add insight domain entities, rules, and unit tests"
```

---

## Task 3: Infrastructure SQL Repository (`insight_repo_impl`)

**Files:**
- Create: `backend/src/infrastructure/repositories/insight_repo_impl.h`
- Create: `backend/src/infrastructure/repositories/insight_repo_impl.c`

- [ ] **Step 1: Create `backend/src/infrastructure/repositories/insight_repo_impl.h`**

```c
#pragma once

#include "domain/insight/repository.h"
```

- [ ] **Step 2: Create `backend/src/infrastructure/repositories/insight_repo_impl.c`**

Implement all repository functions in `backend/src/infrastructure/repositories/insight_repo_impl.c` following Minefolio's parameterized SQL + `MF_RBAC_ASSET_UNMASKED_SQL("a")` + SQLite/PostgreSQL compatible syntax (`LIKE ?`, `ON CONFLICT (...) DO UPDATE SET ...`):

```c
#include "infrastructure/repositories/insight_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
copy_str(char* dst, size_t cap, const char* src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

int
mf_insight_repo_purge_expired_dismissals(void*       pool,
                                         int64_t     user_id,
                                         int64_t     ledger_id,
                                         const char* today_str)
{
    if (!pool || user_id <= 0 || !today_str) {
        return -1;
    }
    csilk_db_param_t params[3] = {
        db_param_int(user_id),
        db_param_int(ledger_id),
        db_param_str(today_str),
    };
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "DELETE FROM ai_insight_dismissals "
        "WHERE user_id = ? AND ledger_id = ? AND snooze_until < ? AND snooze_until != '9999-12-31'",
        params);
}

int
mf_insight_repo_is_dismissed(void*       pool,
                             int64_t     user_id,
                             int64_t     ledger_id,
                             const char* fingerprint,
                             const char* today_str,
                             bool*       out_dismissed)
{
    if (!pool || user_id <= 0 || !fingerprint || !today_str || !out_dismissed) {
        return -1;
    }
    *out_dismissed = false;
    csilk_db_param_t params[4] = {
        db_param_int(user_id),
        db_param_int(ledger_id),
        db_param_str(fingerprint),
        db_param_str(today_str),
    };
    csilk_json_t* rows = csilk_db_query_param(
        (csilk_db_pool_t*)pool,
        "SELECT 1 AS hit FROM ai_insight_dismissals "
        "WHERE user_id = ? AND ledger_id = ? AND fingerprint = ? AND snooze_until >= ? LIMIT 1",
        params);
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        *out_dismissed = true;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_upsert_dismissal(void*       pool,
                                 int64_t     user_id,
                                 int64_t     ledger_id,
                                 const char* fingerprint,
                                 const char* snooze_until)
{
    if (!pool || user_id <= 0 || !fingerprint || !snooze_until) {
        return -1;
    }
    csilk_db_param_t params[4] = {
        db_param_int(user_id),
        db_param_int(ledger_id),
        db_param_str(fingerprint),
        db_param_str(snooze_until),
    };
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "INSERT INTO ai_insight_dismissals (user_id, ledger_id, fingerprint, snooze_until) "
        "VALUES (?, ?, ?, ?) "
        "ON CONFLICT(user_id, ledger_id, fingerprint) DO UPDATE SET "
        "snooze_until = excluded.snooze_until",
        params);
}

int
mf_insight_repo_delete_dismissals(void*       pool,
                                  int64_t     user_id,
                                  int64_t     ledger_id,
                                  const char* fingerprint,
                                  int64_t*    out_deleted)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    int64_t          before_cnt = 0;
    {
        csilk_db_param_t p[2] = {db_param_int(user_id), db_param_int(ledger_id)};
        csilk_json_t*    r = csilk_db_query_param(
            db,
            "SELECT COUNT(*) AS cnt FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ?",
            p);
        if (r) {
            if (csilk_json_array_size(r) > 0) {
                before_cnt = db_get_int(csilk_json_array_get(r, 0), "cnt");
            }
            csilk_json_free(r);
        }
    }

    int rc = 0;
    if (fingerprint && fingerprint[0]) {
        csilk_db_param_t p[3] = {
            db_param_int(user_id), db_param_int(ledger_id), db_param_str(fingerprint)};
        rc = csilk_db_exec_param(
            db,
            "DELETE FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ? AND fingerprint = ?",
            p);
    } else {
        csilk_db_param_t p[2] = {db_param_int(user_id), db_param_int(ledger_id)};
        rc = csilk_db_exec_param(
            db, "DELETE FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ?", p);
    }
    if (rc != 0) {
        return -1;
    }

    if (out_deleted) {
        int64_t          after_cnt = 0;
        csilk_db_param_t p[2] = {db_param_int(user_id), db_param_int(ledger_id)};
        csilk_json_t*    r = csilk_db_query_param(
            db,
            "SELECT COUNT(*) AS cnt FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ?",
            p);
        if (r) {
            if (csilk_json_array_size(r) > 0) {
                after_cnt = db_get_int(csilk_json_array_get(r, 0), "cnt");
            }
            csilk_json_free(r);
        }
        *out_deleted = before_cnt > after_cnt ? (before_cnt - after_cnt) : 0;
    }
    return 0;
}

int
mf_insight_repo_get_push_pref(void*                   pool,
                              int64_t                 user_id,
                              int64_t                 ledger_id,
                              mf_insight_push_pref_t* out_pref)
{
    if (!pool || user_id <= 0 || !out_pref) {
        return -1;
    }
    memset(out_pref, 0, sizeof(*out_pref));
    out_pref->user_id = user_id;
    out_pref->ledger_id = ledger_id;
    out_pref->enabled = false;
    out_pref->min_severity = MF_INSIGHT_SEV_WARNING;

    csilk_db_param_t p[2] = {db_param_int(user_id), db_param_int(ledger_id)};
    csilk_json_t*    rows = csilk_db_query_param(
        (csilk_db_pool_t*)pool,
        "SELECT enabled, min_severity, last_push_date, last_fingerprints_hash "
        "FROM ai_insight_push_prefs WHERE user_id = ? AND ledger_id = ?",
        p);
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        csilk_json_t* r = csilk_json_array_get(rows, 0);
        out_pref->enabled = db_get_int(r, "enabled") != 0;
        const char* sev = csilk_json_get_string(r, "min_severity");
        out_pref->min_severity = (sev && strcmp(sev, "critical") == 0)
                                     ? MF_INSIGHT_SEV_CRITICAL
                                     : MF_INSIGHT_SEV_WARNING;
        copy_str(out_pref->last_push_date,
                 sizeof(out_pref->last_push_date),
                 csilk_json_get_string(r, "last_push_date"));
        copy_str(out_pref->last_fingerprints_hash,
                 sizeof(out_pref->last_fingerprints_hash),
                 csilk_json_get_string(r, "last_fingerprints_hash"));
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_upsert_push_pref(void*                 pool,
                                 int64_t               user_id,
                                 int64_t               ledger_id,
                                 bool                  enabled,
                                 mf_insight_severity_t min_severity)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    const char*      sev_str = (min_severity == MF_INSIGHT_SEV_CRITICAL) ? "critical" : "warning";
    csilk_db_param_t p[4] = {
        db_param_int(user_id),
        db_param_int(ledger_id),
        db_param_int(enabled ? 1 : 0),
        db_param_str(sev_str),
    };
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "INSERT INTO ai_insight_push_prefs (user_id, ledger_id, enabled, min_severity) "
        "VALUES (?, ?, ?, ?) "
        "ON CONFLICT(user_id, ledger_id) DO UPDATE SET "
        "enabled = excluded.enabled, min_severity = excluded.min_severity, "
        "updated_at = CURRENT_TIMESTAMP",
        p);
}

int
mf_insight_repo_list_enabled_push_prefs(void*                    pool,
                                        mf_insight_push_pref_t** out_list,
                                        size_t*                  out_count)
{
    if (!pool || !out_list || !out_count) {
        return -1;
    }
    *out_list = NULL;
    *out_count = 0;
    csilk_json_t* rows = csilk_db_query(
        (csilk_db_pool_t*)pool,
        "SELECT user_id, ledger_id, enabled, min_severity, last_push_date, last_fingerprints_hash "
        "FROM ai_insight_push_prefs WHERE enabled = 1");
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        mf_insight_push_pref_t* arr = calloc(n, sizeof(mf_insight_push_pref_t));
        if (!arr) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            arr[i].user_id = db_get_int(r, "user_id");
            arr[i].ledger_id = db_get_int(r, "ledger_id");
            arr[i].enabled = true;
            const char* sev = csilk_json_get_string(r, "min_severity");
            arr[i].min_severity = (sev && strcmp(sev, "critical") == 0)
                                      ? MF_INSIGHT_SEV_CRITICAL
                                      : MF_INSIGHT_SEV_WARNING;
            copy_str(arr[i].last_push_date,
                     sizeof(arr[i].last_push_date),
                     csilk_json_get_string(r, "last_push_date"));
            copy_str(arr[i].last_fingerprints_hash,
                     sizeof(arr[i].last_fingerprints_hash),
                     csilk_json_get_string(r, "last_fingerprints_hash"));
        }
        *out_list = arr;
        *out_count = n;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_mark_pushed(void*       pool,
                            int64_t     user_id,
                            int64_t     ledger_id,
                            const char* push_date,
                            const char* fp_hash)
{
    if (!pool || user_id <= 0 || !push_date || !fp_hash) {
        return -1;
    }
    csilk_db_param_t p[4] = {
        db_param_str(push_date),
        db_param_str(fp_hash),
        db_param_int(user_id),
        db_param_int(ledger_id),
    };
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "UPDATE ai_insight_push_prefs SET last_push_date = ?, last_fingerprints_hash = ?, "
        "updated_at = CURRENT_TIMESTAMP WHERE user_id = ? AND ledger_id = ?",
        p);
}

int
mf_insight_repo_budget_stats(void*                         pool,
                             int64_t                       user_id,
                             int64_t                       ledger_id,
                             const char*                   cur_month_prefix,
                             const char*                   hist_start_date,
                             const char*                   cur_month_start,
                             double*                       out_cur_total,
                             double*                       out_hist_avg_total,
                             int*                          out_hist_months,
                             mf_insight_cat_budget_row_t** out_cats,
                             size_t*                       out_cat_count)
{
    if (!pool || user_id <= 0 || !cur_month_prefix || !hist_start_date || !cur_month_start) {
        return -1;
    }
    if (out_cur_total) *out_cur_total = 0.0;
    if (out_hist_avg_total) *out_hist_avg_total = 0.0;
    if (out_hist_months) *out_hist_months = 0;
    if (out_cats) *out_cats = NULL;
    if (out_cat_count) *out_cat_count = 0;

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             like_pat[32];
    snprintf(like_pat, sizeof(like_pat), "%s%%", cur_month_prefix);

    /* 1. Count distinct active historical months in [hist_start_date, cur_month_start) */
    int hist_months = 0;
    {
        csilk_db_param_t p[5] = {
            db_param_int(ledger_id),
            db_param_str(hist_start_date),
            db_param_str(cur_month_start),
            db_param_int(user_id),
            db_param_int(user_id),
        };
        csilk_json_t* rows = csilk_db_query_param(
            db,
            "SELECT SUBSTR(de.expense_date, 1, 7) AS ym, COALESCE(SUM(de.amount), 0) AS total "
            "FROM daily_expenses de "
            "LEFT JOIN assets a ON a.id = de.asset_id "
            "WHERE de.ledger_id = ? AND de.expense_type = 'expense' "
            "AND de.expense_date >= ? AND de.expense_date < ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
            "GROUP BY SUBSTR(de.expense_date, 1, 7)",
            p);
        if (!rows) {
            return -1;
        }
        size_t n = csilk_json_array_size(rows);
        double hist_sum = 0.0;
        for (size_t i = 0; i < n; i++) {
            double amt = db_get_num(csilk_json_array_get(rows, i), "total");
            if (amt > 0.0) {
                hist_sum += amt;
                hist_months++;
            }
        }
        csilk_json_free(rows);
        if (out_hist_months) *out_hist_months = hist_months;
        if (out_hist_avg_total && hist_months > 0) {
            *out_hist_avg_total = hist_sum / (double)hist_months;
        }
    }

    /* 2. Current month total */
    {
        csilk_db_param_t p[4] = {
            db_param_int(ledger_id),
            db_param_str(like_pat),
            db_param_int(user_id),
            db_param_int(user_id),
        };
        csilk_json_t* rows = csilk_db_query_param(
            db,
            "SELECT COALESCE(SUM(de.amount), 0) AS total "
            "FROM daily_expenses de "
            "LEFT JOIN assets a ON a.id = de.asset_id "
            "WHERE de.ledger_id = ? AND de.expense_type = 'expense' "
            "AND de.expense_date LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
            p);
        if (!rows) {
            return -1;
        }
        if (csilk_json_array_size(rows) > 0 && out_cur_total) {
            *out_cur_total = db_get_num(csilk_json_array_get(rows, 0), "total");
        }
        csilk_json_free(rows);
    }

    /* 3. Per-category current vs historical average */
    if (out_cats && out_cat_count && hist_months > 0) {
        csilk_db_param_t p[7] = {
            db_param_str(like_pat),
            db_param_str(hist_start_date),
            db_param_str(cur_month_start),
            db_param_int(ledger_id),
            db_param_str(hist_start_date),
            db_param_int(user_id),
            db_param_int(user_id),
        };
        csilk_json_t* rows = csilk_db_query_param(
            db,
            "SELECT de.category_id, COALESCE(c.name, '未分类') AS category_name, "
            "COALESCE(SUM(CASE WHEN de.expense_date LIKE ? THEN de.amount ELSE 0 END), 0) AS cur_amt, "
            "COALESCE(SUM(CASE WHEN de.expense_date >= ? AND de.expense_date < ? THEN de.amount ELSE 0 END), 0) AS hist_amt "
            "FROM daily_expenses de "
            "LEFT JOIN categories c ON c.id = de.category_id "
            "LEFT JOIN assets a ON a.id = de.asset_id "
            "WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND de.expense_date >= ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
            "GROUP BY de.category_id, c.name",
            p);
        if (!rows) {
            return -1;
        }
        size_t n = csilk_json_array_size(rows);
        if (n > 0) {
            mf_insight_cat_budget_row_t* arr = calloc(n, sizeof(mf_insight_cat_budget_row_t));
            if (!arr) {
                csilk_json_free(rows);
                return -1;
            }
            for (size_t i = 0; i < n; i++) {
                csilk_json_t* r = csilk_json_array_get(rows, i);
                arr[i].category_id = db_get_int(r, "category_id");
                copy_str(arr[i].category_name,
                         sizeof(arr[i].category_name),
                         csilk_json_get_string(r, "category_name"));
                arr[i].current_amount = db_get_num(r, "cur_amt");
                arr[i].hist_avg_amount = db_get_num(r, "hist_amt") / (double)hist_months;
                arr[i].hist_months = hist_months;
            }
            *out_cats = arr;
            *out_cat_count = n;
        }
        csilk_json_free(rows);
    }
    return 0;
}

int
mf_insight_repo_recent_expenses(void*                      pool,
                                int64_t                    user_id,
                                int64_t                    ledger_id,
                                const char*                date_7d_ago,
                                const char*                date_90d_ago,
                                mf_insight_expense_row_t** out_rows,
                                size_t*                    out_count)
{
    if (!pool || user_id <= 0 || !date_7d_ago || !date_90d_ago || !out_rows || !out_count) {
        return -1;
    }
    *out_rows = NULL;
    *out_count = 0;

    csilk_db_param_t params[8] = {
        db_param_int(ledger_id),
        db_param_str(date_90d_ago),
        db_param_int(user_id),
        db_param_int(user_id),
        db_param_int(ledger_id),
        db_param_str(date_7d_ago),
        db_param_int(user_id),
        db_param_int(user_id),
    };
    csilk_json_t* rows = csilk_db_query_param(
        (csilk_db_pool_t*)pool,
        "WITH cat_stats AS ("
        "  SELECT de.category_id, AVG(de.amount) AS avg_amt, COUNT(*) AS cnt "
        "  FROM daily_expenses de LEFT JOIN assets a ON a.id = de.asset_id "
        "  WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND de.expense_date >= ? "
        "  AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
        "  GROUP BY de.category_id"
        ") "
        "SELECT de.id AS expense_id, de.category_id, COALESCE(c.name, '未分类') AS category_name, "
        "de.amount, de.expense_date, COALESCE(de.note, '') AS note, "
        "COALESCE(cs.avg_amt, 0) AS cat_avg_90d, COALESCE(cs.cnt, 0) AS cat_samples_90d "
        "FROM daily_expenses de "
        "LEFT JOIN categories c ON c.id = de.category_id "
        "LEFT JOIN assets a ON a.id = de.asset_id "
        "LEFT JOIN cat_stats cs ON cs.category_id = de.category_id "
        "WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND de.expense_date >= ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
        "ORDER BY de.expense_date DESC, de.id DESC LIMIT 200",
        params);
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        mf_insight_expense_row_t* arr = calloc(n, sizeof(mf_insight_expense_row_t));
        if (!arr) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            arr[i].expense_id = db_get_int(r, "expense_id");
            arr[i].category_id = db_get_int(r, "category_id");
            copy_str(arr[i].category_name,
                     sizeof(arr[i].category_name),
                     csilk_json_get_string(r, "category_name"));
            arr[i].amount = db_get_num(r, "amount");
            copy_str(arr[i].expense_date,
                     sizeof(arr[i].expense_date),
                     csilk_json_get_string(r, "expense_date"));
            copy_str(arr[i].note, sizeof(arr[i].note), csilk_json_get_string(r, "note"));
            arr[i].cat_avg_90d = db_get_num(r, "cat_avg_90d");
            arr[i].cat_samples_90d = (int)db_get_int(r, "cat_samples_90d");
        }
        *out_rows = arr;
        *out_count = n;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_investment_holdings(void*                      pool,
                                    int64_t                    user_id,
                                    int64_t                    ledger_id,
                                    mf_insight_holding_row_t** out_rows,
                                    size_t*                    out_count)
{
    if (!pool || user_id <= 0 || !out_rows || !out_count) {
        return -1;
    }
    *out_rows = NULL;
    *out_count = 0;

    csilk_db_param_t params[3] = {
        db_param_int(ledger_id),
        db_param_int(user_id),
        db_param_int(user_id),
    };
    csilk_json_t* rows = csilk_db_query_param(
        (csilk_db_pool_t*)pool,
        "SELECT a.id AS asset_id, a.name, COALESCE(a.currency, 'CNY') AS currency, "
        "a.current_value, a.cost_basis, COALESCE(er.rate, 1.0) AS fx_to_cny "
        "FROM assets a "
        "JOIN categories c ON c.id = a.category_id "
        "LEFT JOIN exchange_rates er ON er.base_currency = COALESCE(a.currency, 'CNY') "
        "  AND er.target_currency = 'CNY' "
        "WHERE a.ledger_id = ? AND a.quantity > 0 "
        "AND c.asset_type IN ('stock', 'fund', 'bond', 'crypto') "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
        params);
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        mf_insight_holding_row_t* arr = calloc(n, sizeof(mf_insight_holding_row_t));
        if (!arr) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            arr[i].asset_id = db_get_int(r, "asset_id");
            copy_str(arr[i].name, sizeof(arr[i].name), csilk_json_get_string(r, "name"));
            copy_str(arr[i].currency, sizeof(arr[i].currency), csilk_json_get_string(r, "currency"));
            double fx = db_get_num(r, "fx_to_cny");
            if (fx <= 0.0 || strcmp(arr[i].currency, "CNY") == 0) {
                fx = 1.0;
            }
            arr[i].current_value_cny = db_get_num(r, "current_value") * fx;
            arr[i].cost_basis_cny = db_get_num(r, "cost_basis") * fx;
        }
        *out_rows = arr;
        *out_count = n;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_upcoming_schedules(void*                       pool,
                                   int64_t                     user_id,
                                   int64_t                     ledger_id,
                                   mf_insight_cashflow_row_t** out_schedules,
                                   size_t*                     out_schedule_count,
                                   int64_t*                    out_pending_dca_count,
                                   double*                     out_pending_dca_amount)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    if (out_schedules) *out_schedules = NULL;
    if (out_schedule_count) *out_schedule_count = 0;
    if (out_pending_dca_count) *out_pending_dca_count = 0;
    if (out_pending_dca_amount) *out_pending_dca_amount = 0.0;

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;

    if (out_schedules && out_schedule_count) {
        csilk_db_param_t p[3] = {
            db_param_int(ledger_id),
            db_param_int(user_id),
            db_param_int(user_id),
        };
        csilk_json_t* rows = csilk_db_query_param(
            db,
            "SELECT cs.name, cs.frequency, cs.start_date, COALESCE(cs.end_date, '') AS end_date, "
            "cs.expected_amount, cs.flow_type "
            "FROM cashflow_schedules cs "
            "LEFT JOIN assets a ON a.id = cs.source_asset_id "
            "WHERE cs.ledger_id = ? AND cs.status = 'active' "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
            p);
        if (!rows) {
            return -1;
        }
        size_t n = csilk_json_array_size(rows);
        if (n > 0) {
            mf_insight_cashflow_row_t* arr = calloc(n, sizeof(mf_insight_cashflow_row_t));
            if (!arr) {
                csilk_json_free(rows);
                return -1;
            }
            for (size_t i = 0; i < n; i++) {
                csilk_json_t* r = csilk_json_array_get(rows, i);
                copy_str(arr[i].name, sizeof(arr[i].name), csilk_json_get_string(r, "name"));
                copy_str(arr[i].frequency,
                         sizeof(arr[i].frequency),
                         csilk_json_get_string(r, "frequency"));
                copy_str(arr[i].start_date,
                         sizeof(arr[i].start_date),
                         csilk_json_get_string(r, "start_date"));
                copy_str(arr[i].end_date,
                         sizeof(arr[i].end_date),
                         csilk_json_get_string(r, "end_date"));
                arr[i].expected_amount = db_get_num(r, "expected_amount");
                copy_str(arr[i].flow_type,
                         sizeof(arr[i].flow_type),
                         csilk_json_get_string(r, "flow_type"));
            }
            *out_schedules = arr;
            *out_schedule_count = n;
        }
        csilk_json_free(rows);
    }

    {
        csilk_db_param_t p[3] = {
            db_param_int(ledger_id),
            db_param_int(user_id),
            db_param_int(user_id),
        };
        csilk_json_t* rows = csilk_db_query_param(
            db,
            "SELECT COUNT(*) AS cnt, COALESCE(SUM(de.planned_amount), 0) AS amt "
            "FROM dca_executions de "
            "JOIN dca_plans dp ON dp.id = de.plan_id "
            "LEFT JOIN assets a ON a.id = dp.funding_asset_id "
            "WHERE dp.ledger_id = ? AND dp.status = 'active' AND de.status = 'pending' "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
            p);
        if (!rows) {
            return -1;
        }
        if (csilk_json_array_size(rows) > 0) {
            csilk_json_t* r = csilk_json_array_get(rows, 0);
            if (out_pending_dca_count) *out_pending_dca_count = db_get_int(r, "cnt");
            if (out_pending_dca_amount) *out_pending_dca_amount = db_get_num(r, "amt");
        }
        csilk_json_free(rows);
    }
    return 0;
}

int
mf_insight_repo_monthly_hygiene(void*                       pool,
                                int64_t                     user_id,
                                int64_t                     ledger_id,
                                const char*                 month_prefix,
                                mf_insight_hygiene_stats_t* out_stats)
{
    if (!pool || user_id <= 0 || !month_prefix || !out_stats) {
        return -1;
    }
    memset(out_stats, 0, sizeof(*out_stats));
    char             like_pat[32];
    snprintf(like_pat, sizeof(like_pat), "%s%%", month_prefix);
    csilk_db_param_t p[4] = {
        db_param_int(ledger_id),
        db_param_str(like_pat),
        db_param_int(user_id),
        db_param_int(user_id),
    };
    csilk_json_t* rows = csilk_db_query_param(
        (csilk_db_pool_t*)pool,
        "SELECT COUNT(*) AS total_cnt, "
        "COALESCE(SUM(CASE WHEN NOT EXISTS (SELECT 1 FROM expense_tags et WHERE et.expense_id = de.id) "
        "  THEN 1 ELSE 0 END), 0) AS untagged_cnt, "
        "COALESCE(SUM(CASE WHEN de.category_id <= 0 OR c.name IN ('其他', '未分类', 'Other') "
        "  THEN 1 ELSE 0 END), 0) AS uncat_cnt "
        "FROM daily_expenses de "
        "LEFT JOIN categories c ON c.id = de.category_id "
        "LEFT JOIN assets a ON a.id = de.asset_id "
        "WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND de.expense_date LIKE ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
        p);
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        csilk_json_t* r = csilk_json_array_get(rows, 0);
        out_stats->total_count = db_get_int(r, "total_cnt");
        out_stats->untagged_count = db_get_int(r, "untagged_cnt");
        out_stats->uncategorized_count = db_get_int(r, "uncat_cnt");
    }
    csilk_json_free(rows);
    return 0;
}
```

- [ ] **Step 3: Re-configure CMake and compile `minefolio_core`**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake -B build -G "Unix Makefiles" && cmake --build build --target minefolio_core --parallel
```
Expected: Compiles cleanly with 0 warnings/errors.

- [ ] **Step 4: Commit**

```bash
git add backend/src/infrastructure/repositories/insight_repo_impl.h backend/src/infrastructure/repositories/insight_repo_impl.c
git commit -m "feat(insight): ✨ add RBAC-filtered insight repository implementation"
```

---

## Task 4: Application Use Cases (`application/insight`) & `test_insight_usecases`

**Files:**
- Create: `backend/src/application/insight/commands.h`
- Create: `backend/src/application/insight/usecases.h`
- Create: `backend/src/application/insight/usecases.c`
- Create: `backend/tests/unit/test_insight_usecases.c`
- Modify: `backend/CMakeLists.txt:389-395`

- [ ] **Step 1: Write failing unit test `backend/tests/unit/test_insight_usecases.c`**

Cover V043 migration, 5-detector real DB evaluation, `dismiss(days=7 / days=0)` & `restore`, V031 RBAC (`permission_level='none'` + `mask_balance=1` zero-leakage), and `insight_usecase_run_daily_digest` (1/day + 3-day unchanged-fingerprint cooldown).

```c
#include "application/insight/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_insight_usecases.db";

typedef struct {
    int  calls;
    char last_title[128];
    char last_content[1024];
} mock_push_capture_t;

static int
mock_enqueue_fn(void* pool, int64_t user_id, const char* title, const char* content, void* udata)
{
    (void)pool;
    (void)user_id;
    mock_push_capture_t* cap = (mock_push_capture_t*)udata;
    cap->calls++;
    snprintf(cap->last_title, sizeof(cap->last_title), "%s", title ? title : "");
    snprintf(cap->last_content, sizeof(cap->last_content), "%s", content ? content : "");
    return 0;
}

static csilk_db_pool_t*
setup_db(void)
{
    unlink(TEST_DB_PATH);
    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_insight_usecases_32b");
    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
seed_user_and_ledger(csilk_db_pool_t* pool,
                     int64_t          uid,
                     const char*      uname,
                     int64_t          lid,
                     int64_t          owner_id,
                     int64_t          cat_cash,
                     int64_t          cat_stock,
                     int64_t          cat_food)
{
    char sql[512];
    snprintf(sql,
             sizeof(sql),
             "INSERT INTO users (id, username, password_hash, role) VALUES (%lld, '%s', 'x', 'user')",
             (long long)uid,
             uname);
    assert(csilk_db_exec(pool, sql) == 0);

    if (owner_id == uid) {
        snprintf(sql,
                 sizeof(sql),
                 "INSERT INTO ledgers (id, owner_id, name, currency, is_default) "
                 "VALUES (%lld, %lld, '测试账本', 'CNY', 1)",
                 (long long)lid,
                 (long long)owner_id);
        assert(csilk_db_exec(pool, sql) == 0);
        snprintf(sql,
                 sizeof(sql),
                 "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (%lld, %lld, 'owner')",
                 (long long)lid,
                 (long long)uid);
        assert(csilk_db_exec(pool, sql) == 0);
    } else {
        snprintf(sql,
                 sizeof(sql),
                 "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (%lld, %lld, 'viewer')",
                 (long long)lid,
                 (long long)uid);
        assert(csilk_db_exec(pool, sql) == 0);
    }

    if (cat_cash > 0) {
        snprintf(sql,
                 sizeof(sql),
                 "INSERT INTO categories (id, user_id, name, type, asset_type, ledger_id) VALUES "
                 "(%lld, %lld, '现金', 'asset', 'cash', %lld),"
                 "(%lld, %lld, '股票', 'asset', 'stock', %lld),"
                 "(%lld, %lld, '餐饮', 'expense', 'cash', %lld)",
                 (long long)cat_cash,
                 (long long)owner_id,
                 (long long)lid,
                 (long long)cat_stock,
                 (long long)owner_id,
                 (long long)lid,
                 (long long)cat_food,
                 (long long)owner_id,
                 (long long)lid);
        assert(csilk_db_exec(pool, sql) == 0);
    }
}

int
main(void)
{
    csilk_db_pool_t* pool = setup_db();

    /* Owner = 1, Viewer = 2, Ledger = 1 */
    seed_user_and_ledger(pool, 1, "owner1", 1, 1, 10, 11, 12);
    seed_user_and_ledger(pool, 2, "viewer2", 1, 1, 0, 0, 0);

    assert(csilk_db_exec(pool,
                         "INSERT INTO accounts (id, user_id, ledger_id, name, institution) "
                         "VALUES (100, 1, 1, '公开券商', 'broker'), (101, 1, 1, '隐私账户', 'broker')") ==
           0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO account_permissions (account_id, user_id, permission_level, mask_balance) "
                         "VALUES (101, 2, 'read', 1)") == 0);

    /* Holdings: asset 201 (公开, 600 CNY, cost 1000 -> -40% drawdown), asset 202 (公开, 400 CNY),
       asset 203 (隐私账户, 9000 CNY -> masked for user 2!) */
    assert(csilk_db_exec(pool,
                         "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, current_value, quantity, cost_basis, currency) VALUES "
                         "(201, 1, 11, 100, 1, '公开标的A', 600, 10, 1000, 'CNY'), "
                         "(202, 1, 11, 100, 1, '公开标的B', 400, 10, 400, 'CNY'), "
                         "(203, 1, 11, 101, 1, '隐私大仓位C', 9000, 100, 10000, 'CNY'), "
                         "(204, 1, 10, 100, 1, '现金钱包', 5000, 1, 5000, 'CNY')") == 0);

    /* Recent expenses: 2 duplicate 600 CNY expenses today, plus 3 baseline months */
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    char today[16];
    snprintf(today,
             sizeof(today),
             "%04d-%02d-%02d",
             tm_now.tm_year + 1900,
             tm_now.tm_mon + 1,
             tm_now.tm_mday);
    struct tm tm_prev = tm_now;
    tm_prev.tm_mday = 15;
    tm_prev.tm_mon -= 1;
    mktime(&tm_prev);
    char prev_day[16];
    snprintf(prev_day,
             sizeof(prev_day),
             "%04d-%02d-%02d",
             tm_prev.tm_year + 1900,
             tm_prev.tm_mon + 1,
             tm_prev.tm_mday);

    char sql[512];
    snprintf(sql,
             sizeof(sql),
             "INSERT INTO daily_expenses (user_id, category_id, asset_id, expense_type, amount, expense_date, ledger_id) VALUES "
             "(1, 12, 204, 'expense', 200, '%s', 1), "
             "(1, 12, 204, 'expense', 600, '%s', 1), "
             "(1, 12, 204, 'expense', 600, '%s', 1)",
             prev_day,
             today,
             today);
    assert(csilk_db_exec(pool, sql) == 0);

    /* Evaluate for user 2 (masked account 101): asset 203 MUST NOT appear! */
    csilk_json_t*            resp = NULL;
    insight_usecase_result_t res = {0};
    assert(insight_usecase_evaluate(pool, 2, 1, &resp, &res) == 0);
    assert(resp != NULL);
    char* dumped = csilk_json_dumps(resp);
    assert(dumped != NULL);
    assert(strstr(dumped, "隐私大仓位C") == NULL);
    assert(strstr(dumped, "holding_conc:asset:201") != NULL); /* 600/(600+400) = 60% */
    assert(strstr(dumped, "holding_dd:asset:201") != NULL);
    free(dumped);
    csilk_json_free(resp);

    /* Dismiss holding_conc:asset:201 for 7 days, verify hidden, then restore */
    insight_dismiss_cmd_t dcmd = {
        .user_id = 2,
        .ledger_id = 1,
        .days = 7,
    };
    snprintf(dcmd.fingerprint, sizeof(dcmd.fingerprint), "holding_conc:asset:201");
    csilk_json_t* d_out = NULL;
    assert(insight_usecase_dismiss(pool, &dcmd, &d_out, &res) == 0);
    csilk_json_free(d_out);

    assert(insight_usecase_evaluate(pool, 2, 1, &resp, &res) == 0);
    assert(db_get_int(resp, "dismissed_count") == 1);
    dumped = csilk_json_dumps(resp);
    assert(strstr(dumped, "holding_conc:asset:201") == NULL);
    free(dumped);
    csilk_json_free(resp);

    int64_t restored = 0;
    assert(insight_usecase_restore_dismissals(pool, 2, 1, "holding_conc:asset:201", &restored, &res) ==
           0);
    assert(restored == 1);

    /* Daily digest anti-spam: 1st call pushes, 2nd call same day skips */
    assert(insight_usecase_set_push_pref(pool, 2, 1, true, MF_INSIGHT_SEV_WARNING, &res) == 0);
    mock_push_capture_t cap = {0};
    assert(insight_usecase_run_daily_digest(pool, mock_enqueue_fn, &cap) == 0);
    assert(cap.calls == 1);
    assert(strstr(cap.last_title, "Minefolio") != NULL);

    assert(insight_usecase_run_daily_digest(pool, mock_enqueue_fn, &cap) == 0);
    assert(cap.calls == 1); /* same day deduplicated */

    /* Simulate next day with identical fingerprints -> 3-day cooldown still skips! */
    assert(csilk_db_exec(pool,
                         "UPDATE ai_insight_push_prefs SET last_push_date = '2000-01-01' WHERE user_id = 2") ==
           0);
    /* Wait: '2000-01-01' is >3 days ago so it DOES push after 3 days! Test both <=2 days and >=3 days: */
    struct tm tm_yest = tm_now;
    tm_yest.tm_mday -= 1;
    mktime(&tm_yest);
    char yest[16];
    snprintf(yest,
             sizeof(yest),
             "%04d-%02d-%02d",
             tm_yest.tm_year + 1900,
             tm_yest.tm_mon + 1,
             tm_yest.tm_mday);
    snprintf(sql,
             sizeof(sql),
             "UPDATE ai_insight_push_prefs SET last_push_date = '%s' WHERE user_id = 2",
             yest);
    assert(csilk_db_exec(pool, sql) == 0);
    assert(insight_usecase_run_daily_digest(pool, mock_enqueue_fn, &cap) == 0);
    assert(cap.calls == 1); /* identical fingerprints within 3 days -> skipped */

    assert(csilk_db_exec(pool,
                         "UPDATE ai_insight_push_prefs SET last_push_date = '2020-01-01' WHERE user_id = 2") ==
           0);
    assert(insight_usecase_run_daily_digest(pool, mock_enqueue_fn, &cap) == 0);
    assert(cap.calls == 2); /* >= 3 days -> pushes again */

    db_close(pool);
    unlink(TEST_DB_PATH);
    printf("PASS: test_insight_usecases\n");
    return 0;
}
```

- [ ] **Step 2: Register `test_insight_usecases` in `backend/CMakeLists.txt` and verify failure**

Add after `test_tag_usecases` (line 390):
```cmake
add_minefolio_unit_test(test_insight_usecases tests/unit/test_insight_usecases.c)
add_dependencies(test_insight_usecases copy_assets)
```

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake -B build -G "Unix Makefiles" && cmake --build build --target test_insight_usecases
```
Expected: FAIL (missing `application/insight/usecases.h`).

- [ ] **Step 3: Create `backend/src/application/insight/commands.h`, `usecases.h`, and `usecases.c`**

`backend/src/application/insight/commands.h`:
```c
#pragma once

#include "domain/insight/entity.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t user_id;
    int64_t ledger_id;
    char    fingerprint[97];
    int     days; /* 0 = permanent, 1..90 = snooze days */
} insight_dismiss_cmd_t;

typedef struct {
    int  code;
    char message[256];
} insight_usecase_result_t;
```

`backend/src/application/insight/usecases.h`:
```c
#pragma once

#include "application/insight/commands.h"
#include "csilk/csilk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*insight_push_enqueue_fn)(
    void* pool, int64_t user_id, const char* title, const char* content, void* udata);

int insight_usecase_evaluate(void*                     pool,
                             int64_t                   user_id,
                             int64_t                   ledger_id,
                             csilk_json_t**            out_resp,
                             insight_usecase_result_t* out_res);

int insight_usecase_dismiss(void*                        pool,
                            const insight_dismiss_cmd_t* cmd,
                            csilk_json_t**               out_resp,
                            insight_usecase_result_t*    out_res);

int insight_usecase_restore_dismissals(void*                     pool,
                                       int64_t                   user_id,
                                       int64_t                   ledger_id,
                                       const char*               fingerprint,
                                       int64_t*                  out_restored,
                                       insight_usecase_result_t* out_res);

int insight_usecase_get_push_pref(void*                     pool,
                                  int64_t                   user_id,
                                  int64_t                   ledger_id,
                                  csilk_json_t**            out_resp,
                                  insight_usecase_result_t* out_res);

int insight_usecase_set_push_pref(void*                     pool,
                                  int64_t                   user_id,
                                  int64_t                   ledger_id,
                                  bool                      enabled,
                                  mf_insight_severity_t     min_severity,
                                  insight_usecase_result_t* out_res);

int insight_usecase_run_daily_digest(void*                   pool,
                                     insight_push_enqueue_fn enqueue_fn,
                                     void*                   udata);

#ifdef __cplusplus
}
#endif
```

`backend/src/application/insight/usecases.c`:
```c
#include "application/insight/usecases.h"
#include "common/ledger_utils.h"
#include "domain/insight/rules.h"
#include "infrastructure/repositories/insight_repo_impl.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
set_res(insight_usecase_result_t* res, int code, const char* msg)
{
    if (!res) {
        return;
    }
    res->code = code;
    snprintf(res->message, sizeof(res->message), "%s", msg ? msg : "");
}

static void
format_date_offset(time_t base, int delta_days, char* out, size_t cap)
{
    struct tm tm_buf;
    localtime_r(&base, &tm_buf);
    tm_buf.tm_mday += delta_days;
    mktime(&tm_buf);
    snprintf(out,
             cap,
             "%04d-%02d-%02d",
             tm_buf.tm_year + 1900,
             tm_buf.tm_mon + 1,
             tm_buf.tm_mday);
}

static int
days_between_dates(const char* older_ymd, const char* newer_ymd)
{
    int y1 = 0, m1 = 0, d1 = 0, y2 = 0, m2 = 0, d2 = 0;
    if (!older_ymd || !newer_ymd ||
        sscanf(older_ymd, "%d-%d-%d", &y1, &m1, &d1) != 3 ||
        sscanf(newer_ymd, "%d-%d-%d", &y2, &m2, &d2) != 3) {
        return 9999;
    }
    struct tm t1 = {0}, t2 = {0};
    t1.tm_year = y1 - 1900;
    t1.tm_mon = m1 - 1;
    t1.tm_mday = d1;
    t2.tm_year = y2 - 1900;
    t2.tm_mon = m2 - 1;
    t2.tm_mday = d2;
    time_t a = mktime(&t1);
    time_t b = mktime(&t2);
    if (a == (time_t)-1 || b == (time_t)-1) {
        return 9999;
    }
    return (int)difftime(b, a) / 86400;
}

static int
days_in_month(int y, int m)
{
    static const int mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) {
        return 30;
    }
    int d = mdays[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) {
        d = 29;
    }
    return d;
}

static bool
schedule_due_within_7d(const mf_insight_cashflow_row_t* s,
                       const char*                      today_ymd,
                       const char*                      end_7d_ymd,
                       char*                            out_due_ymd,
                       size_t                           out_cap)
{
    if (!s || !s->start_date[0]) {
        return false;
    }
    if (s->end_date[0] && strcmp(s->end_date, today_ymd) < 0) {
        return false;
    }
    int sy = 0, sm = 0, sd = 0;
    if (sscanf(s->start_date, "%d-%d-%d", &sy, &sm, &sd) != 3) {
        return false;
    }
    if (strcmp(s->frequency, "once") == 0) {
        if (strcmp(s->start_date, today_ymd) >= 0 && strcmp(s->start_date, end_7d_ymd) <= 0) {
            snprintf(out_due_ymd, out_cap, "%s", s->start_date);
            return true;
        }
        return false;
    }

    int step_months = 1;
    if (strcmp(s->frequency, "quarterly") == 0) {
        step_months = 3;
    } else if (strcmp(s->frequency, "semi_annual") == 0) {
        step_months = 6;
    } else if (strcmp(s->frequency, "annual") == 0) {
        step_months = 12;
    }

    int ty = 0, tm = 0, td = 0;
    if (sscanf(today_ymd, "%d-%d-%d", &ty, &tm, &td) != 3) {
        return false;
    }
    int months_diff = (ty - sy) * 12 + (tm - sm);
    if (months_diff < 0) {
        months_diff = 0;
    }
    int k = months_diff / step_months;
    for (int iter = 0; iter < 3; iter++) {
        int total_m = (sy * 12 + (sm - 1)) + (k + iter) * step_months;
        int cy = total_m / 12;
        int cm = (total_m % 12) + 1;
        int max_d = days_in_month(cy, cm);
        int cd = sd < max_d ? sd : max_d;
        char cand[16];
        snprintf(cand, sizeof(cand), "%04d-%02d-%02d", cy, cm, cd);
        if (strcmp(cand, today_ymd) >= 0 && strcmp(cand, end_7d_ymd) <= 0) {
            if (!s->end_date[0] || strcmp(cand, s->end_date) <= 0) {
                snprintf(out_due_ymd, out_cap, "%s", cand);
                return true;
            }
        }
    }
    return false;
}

static csilk_json_t*
insight_item_to_json(const mf_insight_item_t* it)
{
    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_string(obj, "fingerprint", it->fingerprint);
    csilk_json_add_string(obj, "rule_code", it->rule_code);
    csilk_json_add_string(obj, "severity", mf_insight_severity_str(it->severity));
    csilk_json_add_string(obj, "category", it->category);
    csilk_json_add_string(obj, "title", it->title);
    csilk_json_add_string(obj, "summary", it->summary);
    csilk_json_add_string(obj, "metric_label", it->metric_label);
    csilk_json_add_string(obj, "metric_value", it->metric_value);
    csilk_json_add_bool(obj, "is_amount_sensitive", it->is_amount_sensitive);
    csilk_json_add_string(obj, "action_link", it->action_link);

    csilk_json_t* act = csilk_json_object();
    csilk_json_add_string(act, "label", it->copilot_label);
    if (it->copilot_mode == MF_INSIGHT_COPILOT_WORKFLOW) {
        csilk_json_add_string(act, "mode", "workflow");
        csilk_json_add_string(act, "workflow_id", it->copilot_workflow_id);
        if (it->copilot_month[0]) {
            csilk_json_t* wp = csilk_json_object();
            csilk_json_add_string(wp, "month", it->copilot_month);
            csilk_json_add_object(act, "workflow_params", wp);
        }
    } else {
        csilk_json_add_string(act, "mode", "send");
        csilk_json_add_string(act, "prompt", it->copilot_prompt);
        if (it->copilot_page_key[0]) {
            csilk_json_t* pc = csilk_json_object();
            csilk_json_add_string(pc, "page_key", it->copilot_page_key);
            if (it->copilot_entity_type[0] && it->copilot_entity_id > 0) {
                csilk_json_add_string(pc, "entity_type", it->copilot_entity_type);
                csilk_json_add_int(pc, "entity_id", it->copilot_entity_id);
            }
            if (it->copilot_month[0]) {
                csilk_json_add_string(pc, "month", it->copilot_month);
            }
            csilk_json_add_object(act, "page_context", pc);
        }
    }
    csilk_json_add_object(obj, "copilot_action", act);
    return obj;
}

static size_t
collect_candidates(void*              pool,
                   int64_t            user_id,
                   int64_t            ledger_id,
                   const char*        today_ymd,
                   mf_insight_item_t* out_items,
                   size_t             cap)
{
    size_t    cnt = 0;
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    int yr = tm_now.tm_year + 1900;
    int mo = tm_now.tm_mon + 1;
    int mdays = days_in_month(yr, mo);
    double month_progress = (double)tm_now.tm_mday / (double)mdays;

    char cur_month[16], cur_month_start[16], hist_start[16], d7[16], d90[16], d_plus7[16], d_plus2[16];
    snprintf(cur_month, sizeof(cur_month), "%04d-%02d", yr, mo);
    snprintf(cur_month_start, sizeof(cur_month_start), "%04d-%02d-01", yr, mo);
    {
        struct tm tm_h = tm_now;
        tm_h.tm_mday = 1;
        tm_h.tm_mon -= 3;
        mktime(&tm_h);
        snprintf(hist_start,
                 sizeof(hist_start),
                 "%04d-%02d-01",
                 tm_h.tm_year + 1900,
                 tm_h.tm_mon + 1);
    }
    format_date_offset(now, -7, d7, sizeof(d7));
    format_date_offset(now, -90, d90, sizeof(d90));
    format_date_offset(now, 7, d_plus7, sizeof(d_plus7));
    format_date_offset(now, 2, d_plus2, sizeof(d_plus2));

    /* Rule 1: Budget Pace (max 2: total 1 + worst category 1) */
    {
        double                       cur_tot = 0.0, hist_avg_tot = 0.0;
        int                          hist_months = 0;
        mf_insight_cat_budget_row_t* cats = NULL;
        size_t                       cat_n = 0;
        if (mf_insight_repo_budget_stats(pool,
                                         user_id,
                                         ledger_id,
                                         cur_month,
                                         hist_start,
                                         cur_month_start,
                                         &cur_tot,
                                         &hist_avg_tot,
                                         &hist_months,
                                         &cats,
                                         &cat_n) == 0) {
            double baseline = hist_avg_tot * 1.2;
            mf_insight_severity_t sev =
                mf_insight_eval_budget_severity(cur_tot, baseline, month_progress, hist_months);
            if (sev != MF_INSIGHT_SEV_NONE && cnt < cap) {
                double pct = (cur_tot / baseline) * 100.0;
                mf_insight_item_t* it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(it->fingerprint, sizeof(it->fingerprint), "budget_pace:total:%s", cur_month);
                snprintf(it->rule_code, sizeof(it->rule_code), "budget_pace");
                it->severity = sev;
                it->rule_priority = 5;
                it->deviation_score = pct;
                snprintf(it->category, sizeof(it->category), "budget");
                snprintf(it->title,
                         sizeof(it->title),
                         sev == MF_INSIGHT_SEV_CRITICAL ? "本月总支出已超参考基线" : "本月消费流速偏快");
                snprintf(it->summary,
                         sizeof(it->summary),
                         "%s 月已支出达参考基线（近 %d 个月均值的 1.2 倍）的 %.1f%%。",
                         cur_month,
                         hist_months,
                         pct);
                snprintf(it->metric_label, sizeof(it->metric_label), "基线消耗");
                snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", pct);
                it->is_amount_sensitive = false;
                snprintf(it->action_link, sizeof(it->action_link), "minefolio://daily-expenses?month=%s", cur_month);
                it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "运行预算预警分析");
                snprintf(it->copilot_workflow_id, sizeof(it->copilot_workflow_id), "wf_budget_guard");
                snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
            }

            /* Worst category */
            int                   best_idx = -1;
            double                best_ratio = 0.0;
            mf_insight_severity_t best_sev = MF_INSIGHT_SEV_NONE;
            for (size_t i = 0; i < cat_n; i++) {
                double cat_base = cats[i].hist_avg_amount * 1.2;
                mf_insight_severity_t csev = mf_insight_eval_budget_severity(
                    cats[i].current_amount, cat_base, month_progress, cats[i].hist_months);
                if (csev != MF_INSIGHT_SEV_NONE && cat_base > 0.0) {
                    double r = cats[i].current_amount / cat_base;
                    if (best_idx < 0 || csev > best_sev || (csev == best_sev && r > best_ratio)) {
                        best_idx = (int)i;
                        best_ratio = r;
                        best_sev = csev;
                    }
                }
            }
            if (best_idx >= 0 && cnt < cap) {
                const mf_insight_cat_budget_row_t* c = &cats[best_idx];
                mf_insight_item_t*                 it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(it->fingerprint,
                         sizeof(it->fingerprint),
                         "budget_pace:cat:%lld:%s",
                         (long long)c->category_id,
                         cur_month);
                snprintf(it->rule_code, sizeof(it->rule_code), "budget_pace");
                it->severity = best_sev;
                it->rule_priority = 5;
                it->deviation_score = best_ratio * 100.0;
                snprintf(it->category, sizeof(it->category), "budget");
                snprintf(it->title, sizeof(it->title), "「%s」支出增速偏高", c->category_name);
                snprintf(it->summary,
                         sizeof(it->summary),
                         "%s 月「%s」已消耗参考基线的 %.1f%%，建议复盘近期该类消费。",
                         cur_month,
                         c->category_name,
                         best_ratio * 100.0);
                snprintf(it->metric_label, sizeof(it->metric_label), "类别占比");
                snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", best_ratio * 100.0);
                it->is_amount_sensitive = false;
                snprintf(it->action_link, sizeof(it->action_link), "minefolio://daily-expenses?month=%s", cur_month);
                it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "查看预算守卫报告");
                snprintf(it->copilot_workflow_id, sizeof(it->copilot_workflow_id), "wf_budget_guard");
                snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
            }
            free(cats);
        }
    }

    /* Rule 2: Anomaly & Duplicate Expense (max 2 + 2) */
    {
        mf_insight_expense_row_t* rows = NULL;
        size_t                    rn = 0;
        if (mf_insight_repo_recent_expenses(pool, user_id, ledger_id, d7, d90, &rows, &rn) == 0 &&
            rn > 0) {
            int anom_emitted = 0;
            for (size_t i = 0; i < rn && anom_emitted < 2 && cnt < cap; i++) {
                mf_insight_severity_t asev = mf_insight_eval_anomaly_severity(
                    rows[i].amount, rows[i].cat_avg_90d, rows[i].cat_samples_90d);
                if (asev != MF_INSIGHT_SEV_NONE) {
                    double ratio = rows[i].amount / rows[i].cat_avg_90d;
                    mf_insight_item_t* it = &out_items[cnt++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->fingerprint,
                             sizeof(it->fingerprint),
                             "anomaly_exp:%lld",
                             (long long)rows[i].expense_id);
                    snprintf(it->rule_code, sizeof(it->rule_code), "anomaly_expense");
                    it->severity = asev;
                    it->rule_priority = 4;
                    it->deviation_score = ratio * 10.0;
                    snprintf(it->category, sizeof(it->category), "spending");
                    snprintf(it->title, sizeof(it->title), "检测到异常大额消费");
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "%s 在「%s」消费 ¥%.2f，约为近 90 天同类均值的 %.1f 倍。",
                             rows[i].expense_date,
                             rows[i].category_name,
                             rows[i].amount,
                             ratio);
                    snprintf(it->metric_label, sizeof(it->metric_label), "单笔金额");
                    snprintf(it->metric_value, sizeof(it->metric_value), "¥%.2f", rows[i].amount);
                    it->is_amount_sensitive = true;
                    snprintf(it->action_link, sizeof(it->action_link), "minefolio://daily-expenses?month=%s", cur_month);
                    it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                    snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 核查该消费");
                    snprintf(it->copilot_prompt,
                             sizeof(it->copilot_prompt),
                             "帮我核查 %s 这笔「%s」支出（¥%.2f）是否异常并评估对本月预算的影响",
                             rows[i].expense_date,
                             rows[i].category_name,
                             rows[i].amount);
                    snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "daily_expenses");
                    snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
                    anom_emitted++;
                }
            }

            int dup_emitted = 0;
            for (size_t i = 0; i < rn && dup_emitted < 2 && cnt < cap; i++) {
                for (size_t j = i + 1; j < rn && dup_emitted < 2 && cnt < cap; j++) {
                    if (rows[i].category_id == rows[j].category_id &&
                        fabs(rows[i].amount - rows[j].amount) < 0.01 &&
                        abs(days_between_dates(rows[j].expense_date, rows[i].expense_date)) <= 2) {
                        int64_t min_id = rows[i].expense_id < rows[j].expense_id ? rows[i].expense_id
                                                                                : rows[j].expense_id;
                        int64_t max_id = rows[i].expense_id > rows[j].expense_id ? rows[i].expense_id
                                                                                : rows[j].expense_id;
                        mf_insight_item_t* it = &out_items[cnt++];
                        memset(it, 0, sizeof(*it));
                        snprintf(it->fingerprint,
                                 sizeof(it->fingerprint),
                                 "dup_exp:%lld:%lld",
                                 (long long)min_id,
                                 (long long)max_id);
                        snprintf(it->rule_code, sizeof(it->rule_code), "duplicate_expense");
                        it->severity = mf_insight_eval_duplicate_severity(rows[i].amount);
                        it->rule_priority = 4;
                        it->deviation_score = rows[i].amount;
                        snprintf(it->category, sizeof(it->category), "spending");
                        snprintf(it->title, sizeof(it->title), "疑似重复扣款");
                        snprintf(it->summary,
                                 sizeof(it->summary),
                                 "48 小时内在「%s」出现两笔相同金额支出（¥%.2f），请确认是否重复记账。",
                                 rows[i].category_name,
                                 rows[i].amount);
                        snprintf(it->metric_label, sizeof(it->metric_label), "重复金额");
                        snprintf(it->metric_value, sizeof(it->metric_value), "¥%.2f", rows[i].amount);
                        it->is_amount_sensitive = true;
                        snprintf(it->action_link, sizeof(it->action_link), "minefolio://daily-expenses?month=%s", cur_month);
                        it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                        snprintf(it->copilot_label, sizeof(it->copilot_label), "运行异常消费排查");
                        snprintf(it->copilot_workflow_id, sizeof(it->copilot_workflow_id), "wf_anomaly_detect");
                        dup_emitted++;
                        break;
                    }
                }
            }
            free(rows);
        }
    }

    /* Rule 3: Holding Concentration (max 1) & Drawdown (max 2) */
    {
        mf_insight_holding_row_t* holdings = NULL;
        size_t                    hn = 0;
        if (mf_insight_repo_investment_holdings(pool, user_id, ledger_id, &holdings, &hn) == 0 &&
            hn > 0) {
            double total_mv = 0.0;
            for (size_t i = 0; i < hn; i++) {
                total_mv += holdings[i].current_value_cny;
            }
            if (total_mv > 0.0) {
                int                   conc_idx = -1;
                double                conc_w = 0.0;
                mf_insight_severity_t conc_sev = MF_INSIGHT_SEV_NONE;
                for (size_t i = 0; i < hn; i++) {
                    double w = holdings[i].current_value_cny / total_mv;
                    mf_insight_severity_t s = mf_insight_eval_concentration_severity(w, (int)hn);
                    if (s != MF_INSIGHT_SEV_NONE && (conc_idx < 0 || w > conc_w)) {
                        conc_idx = (int)i;
                        conc_w = w;
                        conc_sev = s;
                    }
                }
                if (conc_idx >= 0 && cnt < cap) {
                    const mf_insight_holding_row_t* h = &holdings[conc_idx];
                    mf_insight_item_t*              it = &out_items[cnt++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->fingerprint,
                             sizeof(it->fingerprint),
                             "holding_conc:asset:%lld",
                             (long long)h->asset_id);
                    snprintf(it->rule_code, sizeof(it->rule_code), "holding_concentration");
                    it->severity = conc_sev;
                    it->rule_priority = 3;
                    it->deviation_score = conc_w * 100.0;
                    snprintf(it->category, sizeof(it->category), "portfolio");
                    snprintf(it->title, sizeof(it->title), "单一持仓集中度偏高");
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "「%s」占当前投资组合 %.1f%%，已超过 35%% 建议分散上限。",
                             h->name,
                             conc_w * 100.0);
                    snprintf(it->metric_label, sizeof(it->metric_label), "组合占比");
                    snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", conc_w * 100.0);
                    it->is_amount_sensitive = false;
                    snprintf(it->action_link, sizeof(it->action_link), "minefolio://asset/%lld", (long long)h->asset_id);
                    it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                    snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 诊断仓位");
                    snprintf(it->copilot_prompt,
                             sizeof(it->copilot_prompt),
                             "深度诊断持仓「%s」占比过高（%.1f%%）的风险，并给出分批再平衡建议",
                             h->name,
                             conc_w * 100.0);
                    snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "asset_detail");
                    snprintf(it->copilot_entity_type, sizeof(it->copilot_entity_type), "asset");
                    it->copilot_entity_id = h->asset_id;
                }
            }

            int dd_emitted = 0;
            for (size_t i = 0; i < hn && dd_emitted < 2 && cnt < cap; i++) {
                if (holdings[i].cost_basis_cny <= 0.0) {
                    continue;
                }
                double ret = (holdings[i].current_value_cny - holdings[i].cost_basis_cny) /
                             holdings[i].cost_basis_cny;
                mf_insight_severity_t dsev = mf_insight_eval_drawdown_severity(ret);
                if (dsev != MF_INSIGHT_SEV_NONE) {
                    mf_insight_item_t* it = &out_items[cnt++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->fingerprint,
                             sizeof(it->fingerprint),
                             "holding_dd:asset:%lld",
                             (long long)holdings[i].asset_id);
                    snprintf(it->rule_code, sizeof(it->rule_code), "holding_drawdown");
                    it->severity = dsev;
                    it->rule_priority = 3;
                    it->deviation_score = fabs(ret) * 100.0;
                    snprintf(it->category, sizeof(it->category), "portfolio");
                    snprintf(it->title, sizeof(it->title), "持仓标的回撤显著");
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "「%s」当前浮亏 %.1f%%，建议复盘成本结构与持仓逻辑。",
                             holdings[i].name,
                             ret * 100.0);
                    snprintf(it->metric_label, sizeof(it->metric_label), "浮动盈亏率");
                    snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", ret * 100.0);
                    it->is_amount_sensitive = false;
                    snprintf(it->action_link,
                             sizeof(it->action_link),
                             "minefolio://asset/%lld",
                             (long long)holdings[i].asset_id);
                    it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                    snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 复盘持仓");
                    snprintf(it->copilot_prompt,
                             sizeof(it->copilot_prompt),
                             "深度复盘「%s」当前浮亏 %.1f%% 的原因与后续仓位应对策略",
                             holdings[i].name,
                             ret * 100.0);
                    snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "asset_detail");
                    snprintf(it->copilot_entity_type, sizeof(it->copilot_entity_type), "asset");
                    it->copilot_entity_id = holdings[i].asset_id;
                    dd_emitted++;
                }
            }
            free(holdings);
        }
    }

    /* Rule 4: Upcoming 7d Cashflow Schedules & Pending DCA (max 1) */
    {
        mf_insight_cashflow_row_t* scheds = NULL;
        size_t                     sn = 0;
        int64_t                    dca_cnt = 0;
        double                     dca_amt = 0.0;
        if (mf_insight_repo_upcoming_schedules(
                pool, user_id, ledger_id, &scheds, &sn, &dca_cnt, &dca_amt) == 0) {
            int  due_cnt = 0;
            bool urgent_large = false;
            char nearest_due[16] = {0};
            snprintf(nearest_due, sizeof(nearest_due), "%s", today_ymd);
            for (size_t i = 0; i < sn; i++) {
                char due[16] = {0};
                if (schedule_due_within_7d(&scheds[i], today_ymd, d_plus7, due, sizeof(due))) {
                    if (due_cnt == 0 || strcmp(due, nearest_due) < 0) {
                        snprintf(nearest_due, sizeof(nearest_due), "%s", due);
                    }
                    if (strcmp(due, d_plus2) <= 0 && scheds[i].expected_amount >= 1000.0) {
                        urgent_large = true;
                    }
                    due_cnt++;
                }
            }
            free(scheds);

            if ((due_cnt > 0 || dca_cnt > 0) && cnt < cap) {
                mf_insight_item_t* it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(it->fingerprint, sizeof(it->fingerprint), "upcoming:%s", nearest_due);
                snprintf(it->rule_code, sizeof(it->rule_code), "upcoming_commitments");
                it->severity = urgent_large ? MF_INSIGHT_SEV_WARNING : MF_INSIGHT_SEV_INFO;
                it->rule_priority = 2;
                it->deviation_score = (double)(due_cnt + dca_cnt);
                snprintf(it->category, sizeof(it->category), "schedule");
                snprintf(it->title, sizeof(it->title), "近期账单与定投待办");
                snprintf(it->summary,
                         sizeof(it->summary),
                         "未来 7 天有 %d 项现金流计划到期，当前另有 %lld 笔待执行定投。",
                         due_cnt,
                         (long long)dca_cnt);
                snprintf(it->metric_label, sizeof(it->metric_label), "待处理项");
                snprintf(it->metric_value, sizeof(it->metric_value), "%lld 项", (long long)(due_cnt + dca_cnt));
                it->is_amount_sensitive = false;
                snprintf(it->action_link, sizeof(it->action_link), "minefolio://plans");
                it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "查看账单日历分析");
                snprintf(it->copilot_workflow_id, sizeof(it->copilot_workflow_id), "wf_bill_calendar");
            }
        }
    }

    /* Rule 5: Unorganized Expenses (max 1) */
    {
        mf_insight_hygiene_stats_t hs = {0};
        if (mf_insight_repo_monthly_hygiene(pool, user_id, ledger_id, cur_month, &hs) == 0 &&
            hs.total_count >= 5) {
            double untagged_ratio = (double)hs.untagged_count / (double)hs.total_count;
            double uncat_ratio = (double)hs.uncategorized_count / (double)hs.total_count;
            if ((untagged_ratio >= 0.60 || uncat_ratio >= 0.30) && cnt < cap) {
                mf_insight_item_t* it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(it->fingerprint, sizeof(it->fingerprint), "unorganized:%s", cur_month);
                snprintf(it->rule_code, sizeof(it->rule_code), "unorganized_expenses");
                it->severity = MF_INSIGHT_SEV_INFO;
                it->rule_priority = 1;
                it->deviation_score = untagged_ratio * 100.0;
                snprintf(it->category, sizeof(it->category), "hygiene");
                snprintf(it->title, sizeof(it->title), "本月账单有待梳理分类/标签");
                snprintf(it->summary,
                         sizeof(it->summary),
                         "%s 月共 %lld 笔支出，其中 %lld 笔未打标签、%lld 笔待细化分类。",
                         cur_month,
                         (long long)hs.total_count,
                         (long long)hs.untagged_count,
                         (long long)hs.uncategorized_count);
                snprintf(it->metric_label, sizeof(it->metric_label), "未打标占比");
                snprintf(it->metric_value, sizeof(it->metric_value), "%.0f%%", untagged_ratio * 100.0);
                it->is_amount_sensitive = false;
                snprintf(it->action_link, sizeof(it->action_link), "minefolio://daily-expenses?month=%s", cur_month);
                it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 协助整理");
                snprintf(it->copilot_prompt,
                         sizeof(it->copilot_prompt),
                         "梳理 %s 月未打标和待细化分类的日常支出，给出标签与分类优化建议",
                         cur_month);
                snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "daily_expenses");
                snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
            }
        }
    }

    return cnt;
}

int
insight_usecase_evaluate(void*                     pool,
                         int64_t                   user_id,
                         int64_t                   ledger_id,
                         csilk_json_t**            out_resp,
                         insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_resp) {
        set_res(out_res, 1002, "无效的请求参数");
        return -1;
    }

    time_t now = time(NULL);
    char   today_ymd[16], evaluated_at[32];
    format_date_offset(now, 0, today_ymd, sizeof(today_ymd));
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    strftime(evaluated_at, sizeof(evaluated_at), "%Y-%m-%d %H:%M:%S", &tm_buf);

    mf_insight_repo_purge_expired_dismissals(pool, user_id, ledger_id, today_ymd);

    mf_insight_item_t candidates[MF_INSIGHT_MAX_CANDIDATES];
    size_t            total_cand =
        collect_candidates(pool, user_id, ledger_id, today_ymd, candidates, MF_INSIGHT_MAX_CANDIDATES);

    mf_insight_item_t active[MF_INSIGHT_MAX_CANDIDATES];
    size_t            active_n = 0;
    size_t            dismissed_n = 0;
    for (size_t i = 0; i < total_cand; i++) {
        bool is_dis = false;
        if (mf_insight_repo_is_dismissed(
                pool, user_id, ledger_id, candidates[i].fingerprint, today_ymd, &is_dis) == 0 &&
            is_dis) {
            dismissed_n++;
        } else {
            active[active_n++] = candidates[i];
        }
    }

    size_t        returned_n = mf_insight_sort_and_cap(active, active_n, MF_INSIGHT_MAX_RETURNED);
    csilk_json_t* items_arr = csilk_json_array();
    for (size_t i = 0; i < returned_n; i++) {
        csilk_json_array_append(items_arr, insight_item_to_json(&active[i]));
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_array(resp, "items", items_arr);
    csilk_json_add_number(resp, "total_evaluated", (double)total_cand);
    csilk_json_add_number(resp, "dismissed_count", (double)dismissed_n);
    csilk_json_add_string(resp, "evaluated_at", evaluated_at);

    *out_resp = resp;
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_dismiss(void*                        pool,
                        const insight_dismiss_cmd_t* cmd,
                        csilk_json_t**               out_resp,
                        insight_usecase_result_t*    out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || cmd->ledger_id <= 0 ||
        !mf_insight_validate_fingerprint(cmd->fingerprint) ||
        !mf_insight_validate_dismiss_days(cmd->days)) {
        set_res(out_res, 1002, "fingerprint 或静默天数非法");
        return -1;
    }
    char snooze_until[16];
    if (cmd->days == 0) {
        snprintf(snooze_until, sizeof(snooze_until), "9999-12-31");
    } else {
        format_date_offset(time(NULL), cmd->days, snooze_until, sizeof(snooze_until));
    }

    if (mf_insight_repo_upsert_dismissal(
            pool, cmd->user_id, cmd->ledger_id, cmd->fingerprint, snooze_until) != 0) {
        set_res(out_res, 500, "保存忽略记录失败");
        return -1;
    }
    if (out_resp) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_string(resp, "fingerprint", cmd->fingerprint);
        csilk_json_add_string(resp, "snooze_until", snooze_until);
        *out_resp = resp;
    }
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_restore_dismissals(void*                     pool,
                                   int64_t                   user_id,
                                   int64_t                   ledger_id,
                                   const char*               fingerprint,
                                   int64_t*                  out_restored,
                                   insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        set_res(out_res, 1002, "无效的参数");
        return -1;
    }
    if (fingerprint && fingerprint[0] && !mf_insight_validate_fingerprint(fingerprint)) {
        set_res(out_res, 1002, "fingerprint 格式非法");
        return -1;
    }
    if (mf_insight_repo_delete_dismissals(pool, user_id, ledger_id, fingerprint, out_restored) != 0) {
        set_res(out_res, 500, "恢复忽略失败");
        return -1;
    }
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_get_push_pref(void*                     pool,
                              int64_t                   user_id,
                              int64_t                   ledger_id,
                              csilk_json_t**            out_resp,
                              insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_resp) {
        set_res(out_res, 1002, "无效的参数");
        return -1;
    }
    mf_insight_push_pref_t pref;
    if (mf_insight_repo_get_push_pref(pool, user_id, ledger_id, &pref) != 0) {
        set_res(out_res, 500, "读取推送偏好失败");
        return -1;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_bool(resp, "enabled", pref.enabled);
    csilk_json_add_string(resp, "min_severity", mf_insight_severity_str(pref.min_severity));
    csilk_json_add_string(resp, "last_push_date", pref.last_push_date);
    *out_resp = resp;
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_set_push_pref(void*                     pool,
                              int64_t                   user_id,
                              int64_t                   ledger_id,
                              bool                      enabled,
                              mf_insight_severity_t     min_severity,
                              insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 ||
        (min_severity != MF_INSIGHT_SEV_WARNING && min_severity != MF_INSIGHT_SEV_CRITICAL)) {
        set_res(out_res, 1002, "min_severity 仅允许 warning 或 critical");
        return -1;
    }
    if (mf_insight_repo_upsert_push_pref(pool, user_id, ledger_id, enabled, min_severity) != 0) {
        set_res(out_res, 500, "更新推送偏好失败");
        return -1;
    }
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_run_daily_digest(void* pool, insight_push_enqueue_fn enqueue_fn, void* udata)
{
    if (!pool || !enqueue_fn) {
        return -1;
    }
    mf_insight_push_pref_t* prefs = NULL;
    size_t                  pref_n = 0;
    if (mf_insight_repo_list_enabled_push_prefs(pool, &prefs, &pref_n) != 0 || pref_n == 0) {
        free(prefs);
        return 0;
    }

    char today_ymd[16];
    format_date_offset(time(NULL), 0, today_ymd, sizeof(today_ymd));

    for (size_t i = 0; i < pref_n; i++) {
        const mf_insight_push_pref_t* p = &prefs[i];
        char                          role[32] = {0};
        if (!ledger_get_user_role((csilk_db_pool_t*)pool, p->ledger_id, p->user_id, role, sizeof(role))) {
            continue;
        }
        if (strcmp(p->last_push_date, today_ymd) == 0) {
            continue;
        }

        csilk_json_t*            eval_resp = NULL;
        insight_usecase_result_t res = {0};
        if (insight_usecase_evaluate(pool, p->user_id, p->ledger_id, &eval_resp, &res) != 0 ||
            !eval_resp) {
            continue;
        }

        csilk_json_t* items = csilk_json_get(eval_resp, "items");
        size_t        item_n = items ? csilk_json_array_size(items) : 0;
        const char*   matched_fps[MF_INSIGHT_MAX_RETURNED];
        size_t        matched_n = 0;
        char          body[1800];
        size_t        off = 0;
        int           n_written = snprintf(body, sizeof(body), "今日检测到以下高优财务提醒：\n");
        if (n_written > 0) {
            off = (size_t)n_written;
        }

        for (size_t j = 0; j < item_n && matched_n < MF_INSIGHT_MAX_RETURNED; j++) {
            csilk_json_t*         it = csilk_json_array_get(items, j);
            const char*           sev_s = csilk_json_get_string(it, "severity");
            mf_insight_severity_t sev = mf_insight_parse_severity(sev_s);
            if (sev < p->min_severity) {
                continue;
            }
            const char* fp = csilk_json_get_string(it, "fingerprint");
            const char* title = csilk_json_get_string(it, "title");
            const char* sum = csilk_json_get_string(it, "summary");
            matched_fps[matched_n++] = fp;
            if (off < sizeof(body) - 1) {
                int add = snprintf(body + off,
                                   sizeof(body) - off,
                                   "• [%s] %s：%s\n",
                                   sev == MF_INSIGHT_SEV_CRITICAL ? "严重" : "预警",
                                   title ? title : "",
                                   sum ? sum : "");
                if (add > 0) {
                    off += (size_t)add;
                    if (off >= sizeof(body)) {
                        off = sizeof(body) - 1;
                    }
                }
            }
        }

        if (matched_n > 0) {
            char fp_hash[32];
            mf_insight_hash_fingerprints(matched_fps, matched_n, fp_hash, sizeof(fp_hash));
            bool same_fp = (strcmp(fp_hash, p->last_fingerprints_hash) == 0);
            int  age_days = p->last_push_date[0] ? days_between_dates(p->last_push_date, today_ymd) : 9999;
            if (!same_fp || age_days >= 3) {
                if (enqueue_fn(pool, p->user_id, "【Minefolio 财务预警汇总】", body, udata) == 0) {
                    mf_insight_repo_mark_pushed(pool, p->user_id, p->ledger_id, today_ymd, fp_hash);
                }
            }
        }
        csilk_json_free(eval_resp);
    }

    free(prefs);
    return 0;
}
```

- [ ] **Step 4: Build & run `test_insight_usecases`**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake -B build -G "Unix Makefiles" && cmake --build build --target test_insight_usecases --parallel && ctest --test-dir build -R test_insight_usecases --output-on-failure
```
Expected: `1/1 Test ...: test_insight_usecases ........... Passed`.

- [ ] **Step 5: Commit**

```bash
git add backend/CMakeLists.txt backend/src/application/insight/ backend/tests/unit/test_insight_usecases.c
git commit -m "feat(insight): ✨ implement 5 proactive insight detectors, RBAC filtering, and daily digest usecases"
```

---

## Task 5: HTTP Controller, Scheduler Hook & Dual-Engine Integration Test

**Files:**
- Create: `backend/src/interfaces/http/controllers/insight_controller.h`
- Create: `backend/src/interfaces/http/controllers/insight_controller.c`
- Modify: `backend/src/main.c:30-45,295-305`
- Modify: `backend/src/core/scheduler/scheduler_engine.h:23-32`
- Modify: `backend/src/core/scheduler/scheduler_engine.c:550-565`
- Modify: `backend/src/application/scheduler/usecases.c:50-65,695-710`
- Create: `backend/tests/test_insights.sh`

- [ ] **Step 1: Create `insight_controller.h` and `insight_controller.c`**

`backend/src/interfaces/http/controllers/insight_controller.h`:
```c
#pragma once

#include "csilk/core/server/server.h"

void register_insight_routes(csilk_app_t* app);
```

`backend/src/interfaces/http/controllers/insight_controller.c`:
```c
#include "interfaces/http/controllers/insight_controller.h"
#include "application/insight/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include "domain/insight/rules.h"
#include <string.h>

static void
api_insights_list_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t*            resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_evaluate(db_get_pool(), user_id, ledger_id, &resp, &res) == 0 && resp) {
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message);
    }
}

static void
api_insights_dismiss_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    insight_dismiss_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.user_id = user_id;
    cmd.ledger_id = ledger_id;
    const char* fp = csilk_json_get_string(body, "fingerprint");
    snprintf(cmd.fingerprint, sizeof(cmd.fingerprint), "%s", fp ? fp : "");
    cmd.days = csilk_json_get(body, "days") ? (int)db_get_int(body, "days") : 7;
    csilk_json_free(body);

    csilk_json_t*            resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_dismiss(db_get_pool(), &cmd, &resp, &res) == 0 && resp) {
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

static void
api_insights_restore_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char*              fp = csilk_get_query(c, "fingerprint");
    int64_t                  restored = 0;
    insight_usecase_result_t res = {0};
    if (insight_usecase_restore_dismissals(
            db_get_pool(), user_id, ledger_id, fp, &restored, &res) == 0) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_int(resp, "restored", restored);
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

static void
api_insights_push_pref_get_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t*            resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_get_push_pref(db_get_pool(), user_id, ledger_id, &resp, &res) == 0 &&
        resp) {
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message);
    }
}

static void
api_insights_push_pref_put_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    bool                  enabled = csilk_json_get_bool(body, "enabled") != 0;
    const char*           sev_str = csilk_json_get_string(body, "min_severity");
    mf_insight_severity_t sev =
        sev_str ? mf_insight_parse_severity(sev_str) : MF_INSIGHT_SEV_WARNING;
    csilk_json_free(body);

    insight_usecase_result_t res = {0};
    if (insight_usecase_set_push_pref(db_get_pool(), user_id, ledger_id, enabled, sev, &res) ==
        0) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_bool(resp, "enabled", enabled);
        csilk_json_add_string(resp, "min_severity", mf_insight_severity_str(sev));
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

void
register_insight_routes(csilk_app_t* app)
{
    csilk_app_get_ext(
        app, "/api/ai/insights", api_insights_list_handler, NULL, NULL, "List proactive insights", "");
    csilk_app_post_ext(
        app, "/api/ai/insights/dismiss", api_insights_dismiss_handler, NULL, NULL, "Dismiss insight", "");
    csilk_app_delete_ext(
        app, "/api/ai/insights/dismiss", api_insights_restore_handler, NULL, NULL, "Restore dismissed insights", "");
    csilk_app_get_ext(
        app, "/api/ai/insights/push-pref", api_insights_push_pref_get_handler, NULL, NULL, "Get insight push pref", "");
    csilk_app_put_ext(
        app, "/api/ai/insights/push-pref", api_insights_push_pref_put_handler, NULL, NULL, "Update insight push pref", "");
}
```

- [ ] **Step 2: Register routes in `main.c` and wire `proactive_insights_digest` hook in `scheduler_engine` + `application/scheduler/usecases.c`**

1. In `backend/src/main.c`:
   - Include `"interfaces/http/controllers/insight_controller.h"`
   - Call `register_insight_routes(app);` right after `register_task_routes(app);` (line 302).
2. In `backend/src/core/scheduler/scheduler_engine.h`:
   - Add `int (*run_insight_digest)(void* pool);` to `scheduler_push_hooks_t`.
3. In `backend/src/core/scheduler/scheduler_engine.c` (right before the `else` branch at line 560):
```c
        } else if (handler && strcmp(handler, "proactive_insights_digest") == 0) {
            if (s_push_hooks.run_insight_digest) {
                s_push_hooks.run_insight_digest(ctx->pool);
            }
            snprintf(output_summary, sizeof(output_summary), "AI 主动财务预警每日汇总巡检完成");
            snprintf(output_markdown,
                     md_cap,
                     "### 🔔 AI 主动财务预警每日汇总\n\n"
                     "> **触发源**: %s | **执行时间**: %s\n\n"
                     "- **巡检范围**: 已开启高优预警推送的用户账本\n"
                     "- **执行结论**: 已按防打扰去重策略完成汇总检查与投递。\n\n"
                     "---\n*Minefolio 系统内置任务调度*",
                     ctx->reason,
                     now_str);
```
4. In `backend/src/application/scheduler/usecases.c`:
   - Include `"application/insight/usecases.h"`
   - Add adapter + hook:
```c
static int
insight_digest_push_adapter(
    void* pool, int64_t user_id, const char* title, const char* content, void* udata)
{
    (void)udata;
    int64_t push_id = 0;
    char    err[256] = {0};
    return im_push_usecase_enqueue(
        pool, user_id, 0, "scheduler", title, content, 86400, &push_id, err, sizeof(err));
}

int
scheduler_engine_insight_digest_hook(void* pool)
{
    return insight_usecase_run_daily_digest(pool, insight_digest_push_adapter, NULL);
}
```
   - Set `.run_insight_digest = scheduler_engine_insight_digest_hook,` in `scheduler_application_register_push_hooks()`.
   - Append to `seeds[]` in `scheduler_usecase_seed_builtin_jobs()`:
```c
        {"AI 主动财务预警每日汇总",
         "每日晚间巡检已开启预警推送用户的财务高优异常并汇总发送至 IM 通道",           "0 20 * * *",
         "proactive_insights_digest", "silent_db"},
```

- [ ] **Step 3: Create dual-engine integration script `backend/tests/test_insights.sh`**

```bash
#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"
BUILD_DIR="${MINEFOLIO_BUILD_DIR:-$(cd "$SCRIPT_DIR/../build" && pwd)}"
PORT="${PORT:-18094}"
db_init_context "$PORT" "insights"
BASE="http://127.0.0.1:$PORT/api"
TMP_DIR="$(mktemp -d)"
SERVER_LOG="$TMP_DIR/server.log"
PASS=0
FAIL=0
SERVER_PID=""

cleanup() {
  db_stop_server "$SERVER_PID"
  db_clean
  rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

check() {
  if [ "$2" = "$3" ]; then
    PASS=$((PASS + 1))
    echo "  ✅ $1"
  else
    FAIL=$((FAIL + 1))
    echo "  ❌ $1 (期望: $2, 实际: $3)"
  fi
}

echo "=== Proactive Insights Integration Test ==="
db_clean
export TEST_JWT_SECRET="test-jwt-secret-for-insights-1234567890"
(
  cd "$BUILD_DIR"
  MINEFOLIO_PORT="$PORT" PORT="$PORT" MINEFOLIO_DB_DRIVER="$DB_DRIVER" MINEFOLIO_DB_DSN="$MINEFOLIO_DB_DSN" \
    MINEFOLIO_JWT_SECRET="$TEST_JWT_SECRET" mf_exec_isolated ./minefolio > "$SERVER_LOG" 2>&1
) &
SERVER_PID=$!

for _ in $(seq 1 40); do
  curl -sf "http://127.0.0.1:$PORT/healthz" >/dev/null 2>&1 && break
  sleep 0.25
done

rsa_encrypt() {
  node -e "
const http = require('http');
http.get('$BASE/auth/public-key', (res) => {
  let d = '';
  res.on('data', c => d += c);
  res.on('end', async () => {
    const outer = JSON.parse(d);
    const jwk = typeof outer.data.public_key === 'string'
      ? JSON.parse(outer.data.public_key) : outer.data.public_key;
    const key = await crypto.subtle.importKey('jwk', jwk,
      {name:'RSA-OAEP', hash:'SHA-256'}, false, ['encrypt']);
    const enc = await crypto.subtle.encrypt({name:'RSA-OAEP'}, key, Buffer.from('$1'));
    process.stdout.write(Buffer.from(enc).toString('base64')
      .replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,''));
  });
});"
}

JAR="$TMP_DIR/cookies.txt"
SETUP_PASS=$(rsa_encrypt "secret123")
SETUP_RES=$(curl -s -c "$JAR" -b "$JAR" -X POST "$BASE/system/setup" \
  -H "Content-Type: application/json" \
  -d "{\"username\":\"insighter\",\"password_enc\":\"$SETUP_PASS\"}")
TOKEN=$(printf '%s' "$SETUP_RES" | sed -n 's/.*"token":"\([^"]*\)".*/\1/p')
CSRF=$(awk '$6 == "csrf_token" { print $7 }' "$JAR" | head -1)
check "setup returns token" "1" "$([ -n "$TOKEN" ] && echo 1 || echo 0)"

LIST_RES=$(curl -sf -c "$JAR" -b "$JAR" -H "Authorization: Bearer $TOKEN" "$BASE/ai/insights")
LIST_CODE=$(printf '%s' "$LIST_RES" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.code)")
check "GET /api/ai/insights returns code 0" "0" "$LIST_CODE"

DISMISS_RES=$(curl -sf -c "$JAR" -b "$JAR" -X POST "$BASE/ai/insights/dismiss" \
  -H "Content-Type: application/json" -H "Origin: https://localhost" \
  -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" \
  -d '{"fingerprint":"budget_pace:total:2026-11","days":7}')
DISMISS_CODE=$(printf '%s' "$DISMISS_RES" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.code)")
check "POST /api/ai/insights/dismiss returns code 0" "0" "$DISMISS_CODE"

RESTORE_RES=$(curl -sf -c "$JAR" -b "$JAR" -X DELETE "$BASE/ai/insights/dismiss?fingerprint=budget_pace:total:2026-11" \
  -H "Origin: https://localhost" -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF")
RESTORED=$(printf '%s' "$RESTORE_RES" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.data?.restored)")
check "DELETE /api/ai/insights/dismiss restores 1 item" "1" "$RESTORED"

PUT_PREF=$(curl -sf -c "$JAR" -b "$JAR" -X PUT "$BASE/ai/insights/push-pref" \
  -H "Content-Type: application/json" -H "Origin: https://localhost" \
  -H "Authorization: Bearer $TOKEN" -H "X-CSRF-Token: $CSRF" \
  -d '{"enabled":true,"min_severity":"critical"}')
PREF_CODE=$(printf '%s' "$PUT_PREF" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.code)")
check "PUT /api/ai/insights/push-pref returns code 0" "0" "$PREF_CODE"

GET_PREF=$(curl -sf -c "$JAR" -b "$JAR" -H "Authorization: Bearer $TOKEN" "$BASE/ai/insights/push-pref")
PREF_SEV=$(printf '%s' "$GET_PREF" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); console.log(d.data?.min_severity)")
check "GET /api/ai/insights/push-pref persists critical" "critical" "$PREF_SEV"

echo "PASS: $PASS  FAIL: $FAIL"
[ "$FAIL" -eq 0 ]
```

Make executable (`chmod +x backend/tests/test_insights.sh`), build backend, and run `./tests/test_insights.sh`!

Run:
```bash
chmod +x /home/quintin/Data/source/c_cpp/Minefolio/backend/tests/test_insights.sh && cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake -B build -G "Unix Makefiles" && cmake --build build --parallel && ./tests/test_insights.sh
```
Expected: `PASS: 6  FAIL: 0`.

- [ ] **Step 4: Commit**

```bash
git add backend/src/interfaces/http/controllers/insight_controller.h backend/src/interfaces/http/controllers/insight_controller.c backend/src/main.c backend/src/core/scheduler/scheduler_engine.h backend/src/core/scheduler/scheduler_engine.c backend/src/application/scheduler/usecases.c backend/tests/test_insights.sh
git commit -m "feat(insight): ✨ add insight HTTP routes, scheduler daily digest hook, and integration test"
```

---

## Task 6: Frontend Insights API & `ProactiveInsightsCard.vue`

**Files:**
- Create: `frontend/src/api/insights.ts`
- Create: `frontend/src/components/dashboard/ProactiveInsightsCard.vue`
- Create: `frontend/tests/proactive-insights.spec.ts`

- [ ] **Step 1: Write failing Vitest spec `frontend/tests/proactive-insights.spec.ts`**

```ts
import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import { createMemoryHistory, createRouter } from 'vue-router'
import ElementPlus from 'element-plus'

vi.mock('@/api/insights', () => ({
  insightsApi: {
    getInsights: vi.fn(),
    dismissInsight: vi.fn(),
    restoreInsights: vi.fn(),
    getPushPref: vi.fn(),
    updatePushPref: vi.fn(),
  },
}))

import ProactiveInsightsCard from '@/components/dashboard/ProactiveInsightsCard.vue'
import { insightsApi } from '@/api/insights'
import { useCopilotStore } from '@/stores/copilot'
import { emitDataUpdated } from '@/utils/data-events'

describe('ProactiveInsightsCard', () => {
  const createTestRouter = () =>
    createRouter({
      history: createMemoryHistory(),
      routes: [
        { path: '/dashboard', component: { template: '<div />' } },
        { path: '/assets/:id', component: { template: '<div />' } },
        { path: '/scheduler', component: { template: '<div />' } },
      ],
    })

  beforeEach(() => {
    vi.clearAllMocks()
    setActivePinia(createPinia())
    ;(insightsApi.getPushPref as any).mockResolvedValue({
      enabled: false,
      min_severity: 'warning',
      last_push_date: '',
    })
  })

  it('renders compact healthy strip when no insights exist and launches health workflow', async () => {
    ;(insightsApi.getInsights as any).mockResolvedValue({
      items: [],
      total_evaluated: 0,
      dismissed_count: 0,
      evaluated_at: '2026-11-29 20:00:00',
    })
    const router = createTestRouter()
    await router.push('/dashboard')
    await router.isReady()

    const copilot = useCopilotStore()
    const wfSpy = vi.spyOn(copilot, 'runContextualWorkflow').mockResolvedValue(undefined)

    const wrapper = mount(ProactiveInsightsCard, {
      global: { plugins: [ElementPlus, router] },
    })
    await flushPromises()

    expect(wrapper.find('.insights-healthy-strip').exists()).toBe(true)
    await wrapper.find('.healthy-check-btn').trigger('click')
    expect(wfSpy).toHaveBeenCalledWith('wf_health_score', undefined)
  })

  it('renders top-3 cards, masks sensitive metrics, invokes copilot, and reloads on data-updated', async () => {
    ;(insightsApi.getInsights as any).mockResolvedValue({
      items: [
        {
          fingerprint: 'holding_conc:asset:42',
          rule_code: 'holding_concentration',
          severity: 'warning',
          category: 'portfolio',
          title: '单一持仓集中度偏高',
          summary: '占比 41.2%',
          metric_label: '占比',
          metric_value: '41.2%',
          is_amount_sensitive: false,
          action_link: 'minefolio://asset/42',
          copilot_action: {
            label: '让 Copilot 诊断仓位',
            mode: 'send',
            prompt: '分析集中度',
            page_context: { page_key: 'asset_detail', entity_type: 'asset', entity_id: 42 },
          },
        },
        {
          fingerprint: 'anomaly_exp:9',
          rule_code: 'anomaly_expense',
          severity: 'critical',
          category: 'spending',
          title: '异常大额消费',
          summary: '金额 ¥1200',
          metric_label: '单笔金额',
          metric_value: '¥1200.00',
          is_amount_sensitive: true,
          action_link: 'minefolio://daily-expenses?month=2026-11',
          copilot_action: {
            label: '核查该消费',
            mode: 'send',
            prompt: '核查',
          },
        },
      ],
      total_evaluated: 2,
      dismissed_count: 1,
      evaluated_at: '2026-11-29 20:00:00',
    })
    ;(insightsApi.dismissInsight as any).mockResolvedValue({ fingerprint: 'holding_conc:asset:42', snooze_until: '2026-12-06' })

    const router = createTestRouter()
    await router.push('/dashboard')
    await router.isReady()

    const copilot = useCopilotStore()
    const askSpy = vi.spyOn(copilot, 'askWithContext').mockResolvedValue(undefined)

    const wrapper = mount(ProactiveInsightsCard, {
      global: { plugins: [ElementPlus, router] },
    })
    await flushPromises()

    const cards = wrapper.findAll('.insight-item-card')
    expect(cards.length).toBe(2)
    expect(cards[0]!.find('.metric-val').classes()).not.toContain('mf-amount-mask')
    expect(cards[1]!.find('.metric-val').classes()).toContain('mf-amount-mask')

    await cards[0]!.find('.copilot-cta-btn').trigger('click')
    expect(askSpy).toHaveBeenCalledWith('分析集中度', {
      overrideContext: { page_key: 'asset_detail', entity_type: 'asset', entity_id: 42 },
    })

    emitDataUpdated(['expenses'], 'copilot')
    await new Promise((r) => setTimeout(r, 200))
    await flushPromises()
    expect(insightsApi.getInsights).toHaveBeenCalledTimes(2)
  })
})
```

- [ ] **Step 2: Run test to verify failure**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/frontend && npx vitest run tests/proactive-insights.spec.ts --config vite.config.mobile.ts
```
Expected: FAIL (`Cannot find module '@/api/insights'`).

- [ ] **Step 3: Create `frontend/src/api/insights.ts`**

```ts
import http from '@/utils/http'
import type { AiPageContext } from '@/stores/copilot'

export type InsightSeverity = 'critical' | 'warning' | 'info'

export interface InsightCopilotAction {
  label: string
  mode: 'send' | 'workflow'
  prompt?: string
  workflow_id?: string
  workflow_params?: Record<string, unknown>
  page_context?: AiPageContext
}

export interface InsightItem {
  fingerprint: string
  rule_code: string
  severity: InsightSeverity
  category: string
  title: string
  summary: string
  metric_label: string
  metric_value: string
  is_amount_sensitive: boolean
  action_link: string
  copilot_action: InsightCopilotAction
}

export interface InsightsResponse {
  items: InsightItem[]
  total_evaluated: number
  dismissed_count: number
  evaluated_at: string
}

export interface InsightPushPref {
  enabled: boolean
  min_severity: 'warning' | 'critical'
  last_push_date?: string
}

export const insightsApi = {
  getInsights: () => http.get<InsightsResponse>('/ai/insights'),

  dismissInsight: (fingerprint: string, days: number) =>
    http.post<{ fingerprint: string; snooze_until: string }>('/ai/insights/dismiss', {
      fingerprint,
      days,
    }),

  restoreInsights: (fingerprint?: string) =>
    http.delete<{ restored: number }>('/ai/insights/dismiss', {
      params: fingerprint ? { fingerprint } : undefined,
    }),

  getPushPref: () => http.get<InsightPushPref>('/ai/insights/push-pref'),

  updatePushPref: (payload: { enabled: boolean; min_severity: 'warning' | 'critical' }) =>
    http.put<InsightPushPref>('/ai/insights/push-pref', payload),
}
```

- [ ] **Step 4: Create `frontend/src/components/dashboard/ProactiveInsightsCard.vue`**

```vue
<template>
  <section class="proactive-insights-wrap" aria-label="AI 主动财务洞察">
    <div v-if="loadFailed && items.length === 0" class="insights-degraded-strip">
      <div class="strip-left">
        <Icon icon="ph:warning-circle-duotone" class="strip-icon is-muted" />
        <span>主动洞察检测暂不可用</span>
      </div>
      <el-button link type="primary" size="small" :loading="loading" @click="loadInsights">
        重新检测
      </el-button>
    </div>

    <div v-else-if="!loading && items.length === 0" class="insights-healthy-strip">
      <div class="strip-left">
        <Icon icon="ph:check-circle-duotone" class="strip-icon is-ok" />
        <span>当前账本未发现预算、消费或持仓异常</span>
        <el-button
          v-if="dismissedCount > 0"
          link
          size="small"
          @click="handleRestoreAll"
        >
          恢复已忽略 ({{ dismissedCount }})
        </el-button>
      </div>
      <div class="strip-actions">
        <el-button
          class="healthy-check-btn"
          size="small"
          plain
          @click="copilot.runContextualWorkflow('wf_health_score', undefined)"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> 财务健康体检
        </el-button>
      </div>
    </div>

    <div v-else-if="items.length > 0" class="insights-panel">
      <header class="insights-header">
        <div class="header-left">
          <Icon icon="ph:sparkle-duotone" class="panel-icon" />
          <span class="panel-title">AI 主动财务洞察</span>
          <span v-if="criticalCount > 0" class="sev-pill is-critical">严重 {{ criticalCount }}</span>
          <span v-if="warningCount > 0" class="sev-pill is-warning">预警 {{ warningCount }}</span>
        </div>

        <div class="header-right">
          <el-button
            v-if="dismissedCount > 0"
            link
            size="small"
            @click="handleRestoreAll"
          >
            恢复已忽略 ({{ dismissedCount }})
          </el-button>

          <el-popover placement="bottom-end" :width="270" trigger="click">
            <template #reference>
              <el-button link size="small" aria-label="IM 预警推送设置">
                <Icon :icon="pushPref.enabled ? 'ph:bell-ringing-duotone' : 'ph:bell-duotone'" />
              </el-button>
            </template>
            <div class="push-pref-popover">
              <div class="pref-row">
                <span>每日高优预警 IM 推送</span>
                <el-switch v-model="pushPref.enabled" size="small" @change="savePushPref" />
              </div>
              <div class="pref-row">
                <span>推送门槛</span>
                <el-radio-group v-model="pushPref.min_severity" size="small" @change="savePushPref">
                  <el-radio-button value="warning">预警+</el-radio-button>
                  <el-radio-button value="critical">仅严重</el-radio-button>
                </el-radio-group>
              </div>
              <div class="pref-hint">
                每晚 20:00 汇总，每日每账本至多 1 条。
                <el-button link type="primary" size="small" @click="router.push('/scheduler')">
                  通道配置
                </el-button>
              </div>
            </div>
          </el-popover>

          <el-button link size="small" :loading="loading" aria-label="刷新洞察" @click="loadInsights">
            <Icon icon="ph:arrows-clockwise-bold" />
          </el-button>
        </div>
      </header>

      <div class="insights-grid">
        <article
          v-for="item in visibleItems"
          :key="item.fingerprint"
          class="insight-item-card"
          :class="`sev-${item.severity}`"
        >
          <div class="card-top">
            <div class="card-title-row">
              <span class="sev-dot" :class="`sev-${item.severity}`" />
              <h4 class="card-title">{{ item.title }}</h4>
            </div>
            <el-dropdown trigger="click" @command="(days: number) => handleDismiss(item.fingerprint, days)">
              <button type="button" class="card-more-btn" aria-label="忽略操作">
                <Icon icon="ph:dots-three-bold" />
              </button>
              <template #dropdown>
                <el-dropdown-menu>
                  <el-dropdown-item :command="7">7 天内不再提示</el-dropdown-item>
                  <el-dropdown-item :command="0">永久忽略此项</el-dropdown-item>
                </el-dropdown-menu>
              </template>
            </el-dropdown>
          </div>

          <p class="card-summary">{{ item.summary }}</p>

          <div class="card-metric-row">
            <span class="metric-lbl">{{ item.metric_label }}</span>
            <span class="metric-val tabular-nums" :class="{ 'mf-amount-mask': item.is_amount_sensitive }">
              {{ item.metric_value }}
            </span>
          </div>

          <div class="card-actions">
            <el-button
              type="primary"
              size="small"
              plain
              class="copilot-cta-btn"
              @click="handleCopilotAction(item)"
            >
              <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" />
              {{ item.copilot_action.label }}
            </el-button>
            <el-button
              v-if="item.action_link"
              size="small"
              link
              @click="handleDeepLink(item.action_link)"
            >
              查看现场
            </el-button>
          </div>
        </article>
      </div>

      <div v-if="items.length > 3" class="insights-expand-row">
        <el-button link size="small" @click="expanded = !expanded">
          {{ expanded ? '收起洞察' : `展开其余 ${items.length - 3} 条洞察` }}
        </el-button>
      </div>
    </div>
  </section>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { insightsApi, type InsightItem } from '@/api/insights'
import { useCopilotStore } from '@/stores/copilot'
import { useDataRefresh } from '@/composables/useDataRefresh'
import { resolveInternalLink } from '@/utils/copilot-links'

const router = useRouter()
const copilot = useCopilotStore()

const loading = ref(false)
const loadFailed = ref(false)
const expanded = ref(false)
const items = ref<InsightItem[]>([])
const dismissedCount = ref(0)
const pushPref = reactive<{ enabled: boolean; min_severity: 'warning' | 'critical' }>({
  enabled: false,
  min_severity: 'warning',
})

const visibleItems = computed(() => (expanded.value ? items.value : items.value.slice(0, 3)))
const criticalCount = computed(() => items.value.filter((i) => i.severity === 'critical').length)
const warningCount = computed(() => items.value.filter((i) => i.severity === 'warning').length)

async function loadInsights() {
  loading.value = true
  try {
    const res = await insightsApi.getInsights()
    items.value = Array.isArray(res?.items) ? res.items : []
    dismissedCount.value = Number(res?.dismissed_count ?? 0)
    loadFailed.value = false
  } catch {
    loadFailed.value = true
  } finally {
    loading.value = false
  }
}

async function loadPushPref() {
  try {
    const pref = await insightsApi.getPushPref()
    if (pref) {
      pushPref.enabled = Boolean(pref.enabled)
      pushPref.min_severity = pref.min_severity === 'critical' ? 'critical' : 'warning'
    }
  } catch {
    /* ignore */
  }
}

async function savePushPref() {
  try {
    await insightsApi.updatePushPref({
      enabled: pushPref.enabled,
      min_severity: pushPref.min_severity,
    })
  } catch {
    /* ignore */
  }
}

async function handleDismiss(fingerprint: string, days: number) {
  items.value = items.value.filter((i) => i.fingerprint !== fingerprint)
  dismissedCount.value += 1
  try {
    await insightsApi.dismissInsight(fingerprint, days)
  } catch {
    void loadInsights()
  }
}

async function handleRestoreAll() {
  try {
    await insightsApi.restoreInsights()
    await loadInsights()
  } catch {
    /* ignore */
  }
}

function handleCopilotAction(item: InsightItem) {
  const act = item.copilot_action
  if (act.mode === 'workflow' && act.workflow_id) {
    void copilot.runContextualWorkflow(act.workflow_id, act.workflow_params)
    return
  }
  if (act.prompt) {
    void copilot.askWithContext(act.prompt, {
      overrideContext: act.page_context,
    })
  }
}

function handleDeepLink(href: string) {
  const target = resolveInternalLink(href)
  if (target) {
    void router.push(target)
  }
}

useDataRefresh(
  ['expenses', 'transactions', 'assets', 'accounts', 'plans', 'categories', 'tags', 'reports'],
  loadInsights,
)

onMounted(() => {
  void loadInsights()
  void loadPushPref()
})
</script>

<style scoped>
.proactive-insights-wrap {
  margin-bottom: 16px;
}

.insights-healthy-strip,
.insights-degraded-strip {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 10px 14px;
  border-radius: 12px;
  background: var(--mf-surface-card, var(--el-bg-color));
  border: 1px solid var(--mf-border);
  font-size: 13px;
}

.strip-left {
  display: flex;
  align-items: center;
  gap: 8px;
  color: var(--mf-text-main);
}

.strip-icon.is-ok {
  color: var(--el-color-success);
  font-size: 16px;
}

.strip-icon.is-muted {
  color: var(--mf-text-muted);
  font-size: 16px;
}

.insights-panel {
  border-radius: 14px;
  padding: 14px;
  background: var(--mf-surface-card, var(--el-bg-color));
  border: 1px solid var(--mf-border);
}

.insights-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 12px;
  gap: 8px;
}

.header-left,
.header-right {
  display: flex;
  align-items: center;
  gap: 8px;
}

.panel-icon {
  color: var(--el-color-primary);
  font-size: 18px;
}

.panel-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.sev-pill {
  font-size: 11px;
  font-weight: 600;
  padding: 2px 8px;
  border-radius: 999px;
}

.sev-pill.is-critical {
  background: var(--el-color-danger-light-9);
  color: var(--el-color-danger);
}

.sev-pill.is-warning {
  background: var(--el-color-warning-light-9);
  color: var(--el-color-warning-dark-2);
}

.insights-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
  gap: 12px;
}

.insight-item-card {
  position: relative;
  border-radius: 10px;
  padding: 12px 12px 12px 14px;
  border: 1px solid var(--mf-border);
  border-left-width: 4px;
  background: var(--mf-background, var(--el-fill-color-blank));
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.insight-item-card.sev-critical {
  border-left-color: var(--el-color-danger);
}

.insight-item-card.sev-warning {
  border-left-color: var(--el-color-warning);
}

.insight-item-card.sev-info {
  border-left-color: var(--el-color-primary);
}

.card-top {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.card-title-row {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
}

.sev-dot {
  width: 7px;
  height: 7px;
  border-radius: 50%;
  flex-shrink: 0;
}

.sev-dot.sev-critical { background: var(--el-color-danger); }
.sev-dot.sev-warning { background: var(--el-color-warning); }
.sev-dot.sev-info { background: var(--el-color-primary); }

.card-title {
  margin: 0;
  font-size: 13.5px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.card-more-btn {
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  cursor: pointer;
  padding: 2px 4px;
  border-radius: 4px;
}

.card-more-btn:hover {
  background: var(--el-fill-color-light);
}

.card-summary {
  margin: 0;
  font-size: 12.5px;
  line-height: 1.5;
  color: var(--mf-text-muted);
}

.card-metric-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  font-size: 12px;
  padding: 4px 8px;
  border-radius: 6px;
  background: var(--mf-surface-card, rgba(0, 0, 0, 0.03));
}

.metric-lbl {
  color: var(--mf-text-muted);
}

.metric-val {
  font-weight: 600;
  color: var(--mf-text-main);
}

.card-actions {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  margin-top: auto;
}

.insights-expand-row {
  margin-top: 10px;
  text-align: center;
}

.push-pref-popover {
  display: flex;
  flex-direction: column;
  gap: 10px;
  font-size: 12.5px;
}

.pref-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.pref-hint {
  font-size: 11.5px;
  color: var(--mf-text-muted);
  display: flex;
  align-items: center;
  justify-content: space-between;
}
</style>
```

- [ ] **Step 5: Run Vitest & typecheck, then commit**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/frontend && npm run typecheck && npx vitest run tests/proactive-insights.spec.ts --config vite.config.mobile.ts
```
Expected: 0 TypeScript errors, `2/2` tests PASS.

```bash
git add frontend/src/api/insights.ts frontend/src/components/dashboard/ProactiveInsightsCard.vue frontend/tests/proactive-insights.spec.ts
git commit -m "feat(frontend): ✨ implement insights API and ProactiveInsightsCard component"
```

---

## Task 7: Mount `ProactiveInsightsCard` in `Dashboard.vue` & Sync Declarations

**Files:**
- Modify: `frontend/src/views/Dashboard.vue:20-35,300-315`
- Modify: `frontend/src/components.d.ts` & `frontend/src/components.mobile.d.ts`

- [ ] **Step 1: Mount `<ProactiveInsightsCard />` inside `frontend/src/views/Dashboard.vue`**

1. Import `ProactiveInsightsCard` in `<script setup>` (right next to `DashboardSkeleton`):
```ts
import ProactiveInsightsCard from '@/components/dashboard/ProactiveInsightsCard.vue'
```
2. In template, place `<ProactiveInsightsCard />` right before `<!-- 顶部 Bento Grid 资产概览 -->`:
```vue
      <!-- AI 主动财务洞察卡片区 -->
      <ProactiveInsightsCard />
```

- [ ] **Step 2: Build frontend (`npm run build`) to regenerate component declarations and verify zero errors**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/frontend && npm run build
```
Expected: `vue-tsc -b && vite build` succeeds with 0 errors.

- [ ] **Step 3: Commit**

```bash
git add frontend/src/views/Dashboard.vue frontend/src/components.d.ts frontend/src/components.mobile.d.ts
git commit -m "feat(frontend): ✨ mount ProactiveInsightsCard in Dashboard"
```

---

## Task 8: Full-Stack Verification & Regression Gate

**Files:**
- Verify all modified/created files across backend and frontend

- [ ] **Step 1: Full backend build, unit tests, and integration test**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/backend && cmake -B build -G "Unix Makefiles" && cmake --build build --parallel && ctest --test-dir build --output-on-failure && ./tests/test_insights.sh
```
Expected: All CTest targets (including `test_domain_insight` and `test_insight_usecases`) and `test_insights.sh` PASS.

- [ ] **Step 2: Full frontend build and Vitest suite**

Run:
```bash
cd /home/quintin/Data/source/c_cpp/Minefolio/frontend && npm run build && npm run test
```
Expected: 0 TypeScript/Vite build errors and all Vitest tests PASS.

- [ ] **Step 3: Verify clean git state**

Run:
```bash
git status --short
```
Expected: Empty.
