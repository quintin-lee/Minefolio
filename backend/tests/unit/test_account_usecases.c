#include "application/account/usecases.h"
#include "application/category/usecases.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_account_usecases.db";

static csilk_db_pool_t* setup_test_db(void) {
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_account_usecases_32b!");

    csilk_db_pool_t* pool = NULL;
    int rc = db_init(&pool);
    assert(rc == 0 && pool != NULL);

    rc = db_run_migrations(pool);
    assert(rc == 0);

    return pool;
}

int main(void) {
    printf("=== Starting Account Usecases & Repository Tests ===\n");
    csilk_db_pool_t* pool = setup_test_db();

    int64_t user_id = 0;
    int rc = mf_auth_repo_create(pool, "account_tester", "hash_pw_123456", &user_id);
    assert(rc == 0 && user_id > 0);

    // 1. Seed default ledger
    csilk_db_exec_param(pool, "INSERT INTO ledgers (user_id, name, is_default) VALUES (?, '默认账本', 1);",
                        (const char*[]){"1", NULL});
    int64_t ledger_id = ledger_get_default(pool, user_id);
    assert(ledger_id > 0);

    // 2. Test account_usecase_seed_default
    account_usecase_seed_default(pool, user_id, ledger_id);
    int64_t def_id = account_find_default(pool, user_id, ledger_id);
    assert(def_id > 0);
    printf("  [OK] account_usecase_seed_default created id=%lld\n", (long long)def_id);

    // Idempotent test
    account_usecase_seed_default(pool, user_id, ledger_id);
    int64_t def_id_2 = account_find_default(pool, user_id, ledger_id);
    assert(def_id_2 == def_id);
    printf("  [OK] account_usecase_seed_default is idempotent\n");

    // 3. Test account_usecase_create
    account_usecase_result_t res;

    // Missing user_id
    create_account_cmd_t cmd_fail1 = {.user_id = 0, .name = "招商银行", .institution = "bank_card"};
    rc = account_usecase_create(pool, &cmd_fail1, &res);
    assert(rc != 0 && res.code == 1002);

    // Invalid name
    create_account_cmd_t cmd_fail2 = {.user_id = user_id, .name = "", .institution = "bank_card"};
    rc = account_usecase_create(pool, &cmd_fail2, &res);
    assert(rc != 0 && res.code == 1002);

    // Invalid institution
    create_account_cmd_t cmd_fail3 = {.user_id = user_id, .name = "招行", .institution = "super_bank"};
    rc = account_usecase_create(pool, &cmd_fail3, &res);
    assert(rc != 0 && res.code == 1002);

    // Valid creation
    create_account_cmd_t cmd_ok = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .name = "招商银行储蓄卡",
        .institution = "bank_card",
        .account_no = "62258888",
        .currency = "CNY",
        .icon = "ph:bank",
        .note = "工资卡",
        .sort_order = 10,
    };
    rc = account_usecase_create(pool, &cmd_ok, &res);
    assert(rc == 0 && res.code == 0 && res.id > 0);
    int64_t acct_id = res.id;
    printf("  [OK] account_usecase_create succeeded id=%lld\n", (long long)acct_id);

    // Duplicate name conflict in same ledger
    rc = account_usecase_create(pool, &cmd_ok, &res);
    assert(rc != 0 && res.code == 1004);
    assert(strstr(res.message, "同名账户") != NULL);
    printf("  [OK] account_usecase_create duplicate name rejected with 1004\n");

    // Idempotency-Key deduplication on create
    create_account_cmd_t cmd_idem = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .name = "幂等测试账户",
        .institution = "bank_card",
        .currency = "CNY",
        .idempotency_key = "sync:accounts:11111111-2222-4333-8444-555555555555",
    };
    rc = account_usecase_create(pool, &cmd_idem, &res);
    assert(rc == 0 && res.code == 0 && res.id > 0);
    int64_t idem_acct_id = res.id;
    rc = account_usecase_create(pool, &cmd_idem, &res);
    assert(rc == 0 && res.code == 0 && res.id == idem_acct_id);

    char long_key[140];
    memset(long_key, 'a', sizeof(long_key) - 1);
    long_key[sizeof(long_key) - 1] = '\0';
    create_account_cmd_t cmd_long_key = cmd_idem;
    cmd_long_key.name = "超长键账户";
    cmd_long_key.idempotency_key = long_key;
    rc = account_usecase_create(pool, &cmd_long_key, &res);
    assert(rc != 0 && res.code == 1002);
    printf("  [OK] account_usecase_create idempotency_key deduplication verified\n");

    // 4. Test account_usecase_query
    csilk_json_t* list = NULL;
    int64_t total = 0;
    rc = account_usecase_query(pool, user_id, ledger_id, 0, &list, &total);
    assert(rc == 0 && list != NULL);
    assert(total >= 2); // default account + cmb account
    assert(csilk_json_array_size(list) >= 2);
    csilk_json_free(list);
    printf("  [OK] account_usecase_query listed accounts total=%lld\n", (long long)total);

    csilk_json_t* page1 = NULL;
    int64_t       p1_total = 0;
    rc = account_usecase_query_paged(pool, user_id, ledger_id, 0, 1, 1, &page1, &p1_total);
    assert(rc == 0 && page1 != NULL && p1_total == total && csilk_json_array_size(page1) == 1);
    int64_t id_p1 = (int64_t)db_get_num(csilk_json_array_get(page1, 0), "id");
    csilk_json_free(page1);

    csilk_json_t* page2 = NULL;
    int64_t       p2_total = 0;
    rc = account_usecase_query_paged(pool, user_id, ledger_id, 0, 2, 1, &page2, &p2_total);
    assert(rc == 0 && page2 != NULL && p2_total == total && csilk_json_array_size(page2) == 1);
    int64_t id_p2 = (int64_t)db_get_num(csilk_json_array_get(page2, 0), "id");
    assert(id_p1 != id_p2);
    csilk_json_free(page2);
    printf("  [OK] account_usecase_query_paged pagination verified\n");

    // 5. Test account_usecase_update
    update_account_cmd_t upd_cmd = {
        .user_id = user_id,
        .id = acct_id,
        .name = "招商银行工资卡",
        .institution = "bank_card",
        .account_no = "62259999",
        .currency = "CNY",
        .icon = "ph:credit-card",
        .note = "主薪资卡",
        .sort_order = 20,
        .has_sort_order = 1,
        .has_archived = 0,
        .archived = 0,
    };
    rc = account_usecase_update(pool, &upd_cmd, &res);
    assert(rc == 0 && res.code == 0);

    // Verify update
    csilk_json_t* got = account_get(pool, user_id, acct_id);
    assert(got != NULL && csilk_json_array_size(got) == 1);
    const csilk_json_t* row = csilk_json_array_get(got, 0);
    assert(strcmp(csilk_json_get_string(row, "name"), "招商银行工资卡") == 0);
    assert(strcmp(csilk_json_get_string(row, "note"), "主薪资卡") == 0);
    csilk_json_free(got);
    printf("  [OK] account_usecase_update updated attributes\n");

    // Re-updating with own current name succeeds
    rc = account_usecase_update(pool, &upd_cmd, &res);
    assert(rc == 0 && res.code == 0);

    // Updating to another existing account name in same ledger fails with 1004
    upd_cmd.name = "默认账户";
    rc = account_usecase_update(pool, &upd_cmd, &res);
    assert(rc != 0 && res.code == 1004 && strstr(res.message, "同名账户") != NULL);
    upd_cmd.name = "招商银行工资卡";
    printf("  [OK] account_usecase_update duplicate name rejected with 1004\n");

    // Update non-existent
    upd_cmd.id = 999999;
    rc = account_usecase_update(pool, &upd_cmd, &res);
    assert(rc != 0 && res.code == 1003);

    // 6. Test account_usecase_archive
    rc = account_usecase_archive(pool, user_id, acct_id, 1, &res);
    assert(rc == 0 && res.code == 0);

    // Query without archived -> should not include acct_id
    rc = account_usecase_query(pool, user_id, ledger_id, 0, &list, &total);
    assert(rc == 0 && list != NULL);
    for (size_t i = 0; i < (size_t)csilk_json_array_size(list); i++) {
        const csilk_json_t* r = csilk_json_array_get(list, i);
        assert((int64_t)db_get_num(r, "id") != acct_id);
    }
    csilk_json_free(list);

    // Query with archived -> should include acct_id
    rc = account_usecase_query(pool, user_id, ledger_id, 1, &list, &total);
    assert(rc == 0 && list != NULL);
    bool found_archived = false;
    for (size_t i = 0; i < (size_t)csilk_json_array_size(list); i++) {
        const csilk_json_t* r = csilk_json_array_get(list, i);
        if ((int64_t)db_get_num(r, "id") == acct_id) {
            found_archived = true;
            assert(db_get_int(r, "archived") == 1);
        }
    }
    assert(found_archived);
    csilk_json_free(list);
    printf("  [OK] account_usecase_archive & query filter verified\n");

    // Unarchive
    rc = account_usecase_archive(pool, user_id, acct_id, 0, &res);
    assert(rc == 0 && res.code == 0);

    // 7. Test account_usecase_delete
    // Seed category and insert an asset under acct_id to test deletion protection
    category_usecase_seed_defaults(pool, user_id, ledger_id);
    csilk_json_t* cats = csilk_db_query_param_json(pool,
        "SELECT id FROM categories WHERE user_id=? LIMIT 1;",
        (const char*[]){"1", NULL});
    assert(cats != NULL && csilk_json_array_size(cats) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(cats, 0), "id");
    csilk_json_free(cats);

    char acct_id_str[32], uid_str[32], lid_str[32], cat_str[32];
    snprintf(acct_id_str, sizeof(acct_id_str), "%lld", (long long)acct_id);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);
    int ins_rc = csilk_db_exec_param(pool,
                        "INSERT INTO assets (user_id, category_id, account_id, name, currency, current_value) "
                        "VALUES (?, ?, ?, '储蓄存款', 'CNY', 5000.0);",
                        (const char*[]){uid_str, cat_str, acct_id_str, NULL});
    printf("  ins_rc = %d\n", ins_rc);
    assert(ins_rc == 0);

    delete_account_cmd_t del_cmd = {.user_id = user_id, .id = acct_id};
    rc = account_usecase_delete(pool, &del_cmd, &res);
    assert(rc != 0 && res.code == 1004);
    printf("  [OK] account_usecase_delete rejected when assets present (1004)\n");

    // Delete the asset and delete account again
    csilk_db_exec_param(pool, "DELETE FROM assets WHERE account_id = ?;", (const char*[]){acct_id_str, NULL});
    rc = account_usecase_delete(pool, &del_cmd, &res);
    assert(rc == 0 && res.code == 0);
    printf("  [OK] account_usecase_delete succeeded after removing assets\n");

    // Try deleting again -> 1003
    rc = account_usecase_delete(pool, &del_cmd, &res);
    assert(rc != 0 && res.code == 1003);

    // 8. Regression test: concurrent lock-order between seed mutexes and g_tx_mutex
    {
        enum { LOCK_ORDER_ITERS = 50 };
        typedef struct {
            csilk_db_pool_t*  pool;
            int64_t           user_id;
            int64_t           ledger_ids[LOCK_ORDER_ITERS];
            pthread_barrier_t barrier;
        } acct_lock_order_ctx_t;

        extern void* test_acct_lock_order_thread_a(void* p);
        extern void* test_acct_lock_order_thread_b(void* p);

        acct_lock_order_ctx_t ctx = {0};
        ctx.pool = pool;
        ctx.user_id = user_id;
        assert(pthread_barrier_init(&ctx.barrier, NULL, 2) == 0);

        for (int i = 0; i < LOCK_ORDER_ITERS; i++) {
            char lname[64];
            snprintf(lname, sizeof(lname), "acct_lock_order_ledger_%d", i);
            assert(csilk_db_exec_param(
                       pool,
                       "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, ?, 0);",
                       (const char*[]){uid_str, lname, NULL}) == 0);
            csilk_json_t* lr = csilk_db_query_param_json(
                pool,
                "SELECT id FROM ledgers WHERE name=? ORDER BY id DESC LIMIT 1;",
                (const char*[]){lname, NULL});
            assert(lr && csilk_json_array_size(lr) == 1);
            ctx.ledger_ids[i] = db_get_int(csilk_json_array_get(lr, 0), "id");
            csilk_json_free(lr);
            assert(ctx.ledger_ids[i] > 0);

            char lid_buf[32];
            snprintf(lid_buf, sizeof(lid_buf), "%lld", (long long)ctx.ledger_ids[i]);
            assert(csilk_db_exec_param(
                       pool,
                       "INSERT OR IGNORE INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner');",
                       (const char*[]){lid_buf, uid_str, NULL}) == 0);
        }

        pthread_t ta, tb;
        assert(pthread_create(&ta, NULL, test_acct_lock_order_thread_a, &ctx) == 0);
        assert(pthread_create(&tb, NULL, test_acct_lock_order_thread_b, &ctx) == 0);

        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += 5;

        int jrc_a = pthread_timedjoin_np(ta, NULL, &deadline);
        if (jrc_a != 0) {
            fprintf(stderr, "DEADLOCK DETECTED: acct_lock_order_thread_a timed out (rc=%d)\n", jrc_a);
            abort();
        }
        int jrc_b = pthread_timedjoin_np(tb, NULL, &deadline);
        if (jrc_b != 0) {
            fprintf(stderr, "DEADLOCK DETECTED: acct_lock_order_thread_b timed out (rc=%d)\n", jrc_b);
            abort();
        }
        pthread_barrier_destroy(&ctx.barrier);
        printf("  [OK] concurrent seed lock-order regression test (50 iterations) passed without deadlock\n");
    }

    printf("=== Account Usecases & Repository Tests Passed ===\n");
    return 0;
}

void* test_acct_lock_order_thread_a(void* p) {
    struct {
        csilk_db_pool_t*  pool;
        int64_t           user_id;
        int64_t           ledger_ids[50];
        pthread_barrier_t barrier;
    }* ctx = p;
    for (int i = 0; i < 50; i++) {
        pthread_barrier_wait(&ctx->barrier);
        account_usecase_seed_default(ctx->pool, ctx->user_id, ctx->ledger_ids[i]);
        category_usecase_seed_defaults(ctx->pool, ctx->user_id, ctx->ledger_ids[i]);
    }
    return NULL;
}

void* test_acct_lock_order_thread_b(void* p) {
    struct {
        csilk_db_pool_t*  pool;
        int64_t           user_id;
        int64_t           ledger_ids[50];
        pthread_barrier_t barrier;
    }* ctx = p;
    for (int i = 0; i < 50; i++) {
        pthread_barrier_wait(&ctx->barrier);
        db_tx_scope_t scope = {0};
        assert(db_tx_scope_begin(ctx->pool, "test_acct_lock_order", &scope) == 0);
        category_usecase_seed_defaults(ctx->pool, ctx->user_id, ctx->ledger_ids[i]);
        account_usecase_seed_default(ctx->pool, ctx->user_id, ctx->ledger_ids[i]);
        assert(db_tx_scope_commit(ctx->pool, &scope) == 0);
    }
    return NULL;
}
