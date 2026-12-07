#include "application/account/commands.h"
#include "application/account/dtos.h"
#include "application/account/usecases.h"
#include "application/sync/usecases.h"
#include "application/tag/commands.h"
#include "application/tag/dtos.h"
#include "application/tag/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/sync_repo_impl.h"
#include "infrastructure/repositories/tag_repo_impl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_sync_incremental.db";

static csilk_db_pool_t*
setup_test_db(void)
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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_sync_incr_32bytes!!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
test_timestamp_normalization(void)
{
    char out[32] = {0};
    assert(mf_sync_normalize_ts("2026-12-07T10:15:30Z", out, sizeof(out)) == 0);
    assert(strcmp(out, "2026-12-07 10:15:30") == 0);

    assert(mf_sync_normalize_ts("W/\"2026-12-07 10:15:30\"", out, sizeof(out)) == 0);
    assert(strcmp(out, "2026-12-07 10:15:30") == 0);

    assert(mf_sync_normalize_ts("\"2026-12-07T10:15:30.123+00:00\"", out, sizeof(out)) == 0);
    assert(strcmp(out, "2026-12-07 10:15:30") == 0);

    assert(mf_sync_normalize_ts("2026-12-07T10:15:30+08:00", out, sizeof(out)) != 0);
    assert(mf_sync_normalize_ts("not-a-timestamp", out, sizeof(out)) != 0);
    assert(mf_sync_normalize_ts("", out, sizeof(out)) != 0);
    printf("  [OK] test_timestamp_normalization\n");
}

int
main(void)
{
    printf("=== Starting Incremental Sync & Optimistic Lock Tests ===\n");
    test_timestamp_normalization();

    csilk_db_pool_t* pool = setup_test_db();
    int64_t          user_id = 0;
    assert(mf_auth_repo_create(pool, "sync_tester", "hash_sync_123456", &user_id) == 0);
    assert(user_id > 0);

    char uid_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)user_id);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledgers (name, owner_id, is_default) VALUES ('主账本', ?, 1)",
               (const char*[]){uid_s, NULL}) == 0);
    csilk_json_t* lrows = csilk_db_query_param_json(
        pool, "SELECT id FROM ledgers WHERE owner_id=? LIMIT 1", (const char*[]){uid_s, NULL});
    assert(lrows && csilk_json_array_size(lrows) == 1);
    int64_t ledger_id = db_get_int(csilk_json_array_get(lrows, 0), "id");
    csilk_json_free(lrows);
    char lid_s[32];
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
               (const char*[]){lid_s, uid_s, NULL}) == 0);

    /* 1. Create account & tag with known timestamps */
    create_account_cmd_t acct_cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .name = "招商银行",
        .institution = "bank_card",
        .currency = "CNY",
    };
    account_usecase_result_t acct_res = {0};
    assert(account_usecase_create(pool, &acct_cmd, &acct_res) == 0 && acct_res.id > 0);
    char aid_s[32];
    snprintf(aid_s, sizeof(aid_s), "%lld", (long long)acct_res.id);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE accounts SET updated_at='2026-12-01 10:00:00' WHERE id=?",
               (const char*[]){aid_s, NULL}) == 0);

    create_tag_cmd_t tag_cmd = {.user_id = user_id, .name = "SyncTag", .color = "#112233"};
    tag_usecase_result_t tag_res = {0};
    int64_t              tag_id = 0;
    assert(tag_usecase_create(pool, &tag_cmd, &tag_id, &tag_res) == 0 && tag_id > 0);
    char tid_s[32];
    snprintf(tid_s, sizeof(tid_s), "%lld", (long long)tag_id);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE tags SET updated_at='2026-12-05 12:00:00' WHERE id=?",
               (const char*[]){tid_s, NULL}) == 0);

    /* 2. Optimistic lock match vs conflict + remote_payload */
    csilk_json_t* conflict_data = NULL;
    assert(sync_usecase_check_optimistic_lock(pool,
                                              MF_IDEM_TABLE_ACCOUNTS,
                                              acct_res.id,
                                              user_id,
                                              ledger_id,
                                              "2026-12-01T10:00:00Z",
                                              &conflict_data) == 0);
    assert(conflict_data == NULL);

    assert(sync_usecase_check_optimistic_lock(pool,
                                              MF_IDEM_TABLE_ACCOUNTS,
                                              acct_res.id,
                                              user_id,
                                              ledger_id,
                                              "2026-11-30 09:00:00",
                                              &conflict_data) == 1);
    assert(conflict_data != NULL);
    const char* server_ts = csilk_json_get_string(conflict_data, "server_updated_at");
    assert(server_ts && strcmp(server_ts, "2026-12-01 10:00:00") == 0);
    const csilk_json_t* remote_payload = csilk_json_get(conflict_data, "remote_payload");
    assert(remote_payload && strcmp(csilk_json_get_string(remote_payload, "name"), "招商银行") == 0);
    csilk_json_free(conflict_data);
    conflict_data = NULL;

    /* 3. updated_since filtering on accounts & tags */
    csilk_json_t* acct_list_rows = NULL;
    int64_t       acct_total = 0;
    assert(account_usecase_query_paged_since(pool,
                                             user_id,
                                             ledger_id,
                                             1,
                                             1,
                                             20,
                                             "2026-12-02 00:00:00",
                                             &acct_list_rows,
                                             &acct_total) == 0);
    assert(acct_total == 0 && csilk_json_array_size(acct_list_rows) == 0);
    csilk_json_free(acct_list_rows);

    assert(account_usecase_query_paged_since(pool,
                                             user_id,
                                             ledger_id,
                                             1,
                                             1,
                                             20,
                                             "2026-12-01 10:00:00",
                                             &acct_list_rows,
                                             &acct_total) == 0);
    assert(acct_total == 1 && csilk_json_array_size(acct_list_rows) == 1);
    csilk_json_free(acct_list_rows);

    csilk_json_t* tag_list_rows = NULL;
    int64_t       tag_total = 0;
    assert(tag_usecase_list_paged_since(
               pool, user_id, 1, 20, "2026-12-06 00:00:00", &tag_list_rows, &tag_total) == 0);
    assert(tag_total == 0);
    csilk_json_free(tag_list_rows);

    assert(tag_usecase_list_paged_since(
               pool, user_id, 1, 20, "2026-12-05T12:00:00Z", &tag_list_rows, &tag_total) == 0);
    assert(tag_total == 1 && csilk_json_array_size(tag_list_rows) == 1);
    csilk_json_free(tag_list_rows);

    /* 4. Tombstone recording and incremental query */
    sync_usecase_record_tombstone(pool, user_id, ledger_id, "accounts", acct_res.id);
    sync_usecase_record_tombstone(pool, user_id, 0, "tags", tag_id);
    assert(csilk_db_exec(pool,
                         "UPDATE sync_tombstones SET deleted_at='2026-12-02 08:00:00' "
                         "WHERE table_name='accounts'") == 0);
    assert(csilk_db_exec(pool,
                         "UPDATE sync_tombstones SET deleted_at='2026-12-06 08:00:00' "
                         "WHERE table_name='tags'") == 0);

    csilk_json_t* ts_resp = NULL;
    assert(sync_usecase_list_tombstones(pool, user_id, ledger_id, "2026-12-05 00:00:00", &ts_resp) ==
           0);
    assert(ts_resp != NULL);
    assert(csilk_json_get_string(ts_resp, "server_time") != NULL);
    assert(csilk_json_get_string(ts_resp, "retention_cutoff") != NULL);
    assert(!csilk_json_get_bool(ts_resp, "truncated"));
    const csilk_json_t* tombstones = csilk_json_get(ts_resp, "tombstones");
    assert(tombstones && csilk_json_array_size(tombstones) == 1);
    const csilk_json_t* t0 = csilk_json_array_get(tombstones, 0);
    assert(strcmp(csilk_json_get_string(t0, "table_name"), "tags") == 0);
    assert(db_get_int(t0, "record_id") == tag_id);
    csilk_json_free(ts_resp);

    /* 5. Truncated flag for cursors older than retention window, plus TTL pruning */
    csilk_json_t* old_resp = NULL;
    assert(sync_usecase_list_tombstones(pool, user_id, ledger_id, "2020-01-01 00:00:00", &old_resp) ==
           0);
    assert(old_resp != NULL);
    assert(csilk_json_get_bool(old_resp, "truncated") == true);
    csilk_json_free(old_resp);

    /* Seed one stale tombstone (100 days old) and one recent tombstone (today UTC) */
    char stale_ts[32] = {0}, recent_ts[32] = {0};
    mf_sync_utc_offset(-100LL * 86400LL, stale_ts, sizeof(stale_ts));
    mf_sync_utc_now(recent_ts, sizeof(recent_ts));
    char sql_upd1[160], sql_upd2[160];
    snprintf(sql_upd1,
             sizeof(sql_upd1),
             "UPDATE sync_tombstones SET deleted_at='%s' WHERE table_name='accounts'",
             stale_ts);
    snprintf(sql_upd2,
             sizeof(sql_upd2),
             "UPDATE sync_tombstones SET deleted_at='%s' WHERE table_name='tags'",
             recent_ts);
    assert(csilk_db_exec(pool, sql_upd1) == 0);
    assert(csilk_db_exec(pool, sql_upd2) == 0);

    assert(mf_sync_prune_tombstones(pool, 90) == 0);
    csilk_json_t* after_prune = NULL;
    assert(sync_usecase_list_tombstones(
               pool, user_id, ledger_id, recent_ts, &after_prune) == 0);
    const csilk_json_t* rem = csilk_json_get(after_prune, "tombstones");
    assert(rem && csilk_json_array_size(rem) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(rem, 0), "table_name"), "tags") == 0);
    csilk_json_free(after_prune);

    /* Stale row must be physically deleted from DB even when queried from epoch */
    csilk_json_t* raw_list = NULL;
    bool          has_more = false;
    assert(mf_sync_list_tombstones(
               pool, user_id, ledger_id, "2000-01-01 00:00:00", 100, &raw_list, &has_more) == 0);
    assert(raw_list && csilk_json_array_size(raw_list) == 1);
    assert(!has_more);
    csilk_json_free(raw_list);

    unlink(TEST_DB_PATH);
    printf("PASS: test_sync_incremental completed successfully\n");
    return 0;
}
