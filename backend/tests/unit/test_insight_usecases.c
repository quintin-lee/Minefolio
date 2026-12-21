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
mock_enqueue_fn(csilk_db_pool_t* pool, int64_t user_id, const char* title, const char* content, void* udata)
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
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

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
             "INSERT INTO users (id, username, password, role) VALUES (%lld, '%s', 'x', 'user')",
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
                         "INSERT INTO account_permissions (ledger_id, account_id, user_id, permission_level, mask_balance) "
                         "VALUES (1, 101, 2, 'viewer', 1)") == 0);

    /* Holdings: asset 201 (公开, 600 CNY, cost 1000 -> -40% drawdown), asset 202 (公开, 400 CNY),
       asset 203 (隐私账户, 9000 CNY -> masked for user 2!) */
    assert(csilk_db_exec(pool,
                         "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, current_value, quantity, cost_basis, currency) VALUES "
                         "(201, 1, 11, 100, 1, '公开标的A', 600, 10, 1000, 'CNY'), "
                         "(202, 1, 11, 100, 1, '公开标的B', 400, 10, 400, 'CNY'), "
                         "(203, 1, 11, 101, 1, '隐私大仓位C', 9000, 100, 10000, 'CNY'), "
                         "(204, 1, 10, 100, 1, '现金钱包', 5000, 1, 5000, 'CNY')") == 0);

    /* Recent expenses: 2 duplicate 600 CNY expenses today, plus 1 baseline month */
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
    char* dumped = csilk_json_serialize(resp, NULL);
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
    dumped = csilk_json_serialize(resp, NULL);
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

    /* Simulate yesterday with identical fingerprints -> 3-day cooldown still skips */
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

    /* Realtime insight notification: skips disabled, pushes new hash once, dedups repeat */
    assert(csilk_db_exec(pool,
                         "UPDATE ai_insight_push_prefs SET last_fingerprints_hash = 'oldhash', last_push_date = '' WHERE user_id = 2") ==
           0);
    assert(insight_usecase_notify_realtime(pool, 2, 1, mock_enqueue_fn, &cap) == 0);
    assert(cap.calls == 3);
    assert(strstr(cap.last_title, "实时") != NULL);

    assert(insight_usecase_notify_realtime(pool, 2, 1, mock_enqueue_fn, &cap) == 0);
    assert(cap.calls == 3); /* unchanged fingerprints -> deduplicated */

    assert(insight_usecase_set_push_pref(pool, 2, 1, false, MF_INSIGHT_SEV_WARNING, &res) == 0);
    assert(csilk_db_exec(pool,
                         "UPDATE ai_insight_push_prefs SET last_fingerprints_hash = 'reset' WHERE user_id = 2") ==
           0);
    assert(insight_usecase_notify_realtime(pool, 2, 1, mock_enqueue_fn, &cap) == 0);
    assert(cap.calls == 3); /* disabled -> skipped */

    unlink(TEST_DB_PATH);
    printf("PASS: test_insight_usecases\n");
    return 0;
}
