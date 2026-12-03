#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/memory_sync.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_memory_lifecycle.db";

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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_lifecycle_32bytes");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
seed_base_data(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) VALUES "
                         "(1, 'alice', 'h', 'user'), (2, 'bob', 'h', 'user')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
                         "(1, '主账本', 1, 'CNY', 1)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(1, 1, 'owner')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO accounts (id, user_id, ledger_id, name, currency, archived) "
                         "VALUES (10, 1, 1, '招行储蓄', 'CNY', 0)") == 0);
}

static void
test_approve_restore_counts_and_batch(csilk_db_pool_t* pool)
{
    printf("Testing approve, restore, list counts & batch operations...\n");

    int64_t cand_id = 0, arch_id = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       1,
                                       "preference",
                                       "cand_key",
                                       "候选偏好",
                                       "喜欢低波动定投",
                                       "ai",
                                       0,
                                       1,
                                       "candidate",
                                       0,
                                       NULL,
                                       0,
                                       &cand_id) == 0 &&
           cand_id > 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       1,
                                       "fact",
                                       "expired_arch_key",
                                       "过期事实",
                                       "旧房租到期提醒",
                                       "user",
                                       0,
                                       1,
                                       "archived",
                                       0,
                                       "2020-01-01",
                                       0,
                                       &arch_id) == 0 &&
           arch_id > 0);

    csilk_json_t* list_resp = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_list(
               pool, 1, 0, NULL, "all", NULL, true, true, &list_resp, &code, msg, sizeof(msg)) ==
           0);
    const csilk_json_t* counts = csilk_json_get(list_resp, "counts");
    assert(counts != NULL);
    assert(db_get_int(counts, "candidate") == 1);
    assert(db_get_int(counts, "archived") == 1);
    assert(db_get_int(list_resp, "total") == 2);
    csilk_json_free(list_resp);

    // Approve candidate -> active
    csilk_json_t* app_resp = NULL;
    assert(mf_memory_usecase_approve(pool, 1, cand_id, &app_resp, &code, msg, sizeof(msg)) == 0);
    assert(strcmp(csilk_json_get_string(app_resp, "status"), "active") == 0);
    csilk_json_free(app_resp);

    // Approve archived must fail with 1004
    csilk_json_t* bad_app = NULL;
    assert(mf_memory_usecase_approve(pool, 1, arch_id, &bad_app, &code, msg, sizeof(msg)) != 0);
    assert(code == 1004);

    // Restore archived -> active and clears past expires_at
    csilk_json_t* rst_resp = NULL;
    assert(mf_memory_usecase_restore(pool, 1, arch_id, &rst_resp, &code, msg, sizeof(msg)) == 0);
    assert(strcmp(csilk_json_get_string(rst_resp, "status"), "active") == 0);
    const char* exp_after = csilk_json_get_string(rst_resp, "expires_at");
    assert(!exp_after || !exp_after[0]);
    csilk_json_free(rst_resp);

    // Batch lock & archive & delete
    csilk_json_t* ids = csilk_json_array();
    csilk_json_array_append(ids, csilk_json_number((double)cand_id));
    csilk_json_array_append(ids, csilk_json_number((double)arch_id));

    csilk_json_t* batch_res = NULL;
    assert(mf_memory_usecase_batch(pool, 1, ids, "lock", &batch_res, &code, msg, sizeof(msg)) ==
           0);
    assert(db_get_int(batch_res, "succeeded") == 2);
    assert(db_get_int(batch_res, "failed") == 0);
    csilk_json_free(batch_res);

    csilk_json_t* row = mf_ai_memory_repo_get(pool, 1, cand_id);
    assert(row && db_get_int(row, "locked") == 1);
    csilk_json_free(row);

    batch_res = NULL;
    assert(mf_memory_usecase_batch(
               pool, 1, ids, "archive", &batch_res, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(batch_res, "succeeded") == 2);
    csilk_json_free(batch_res);

    batch_res = NULL;
    assert(mf_memory_usecase_batch(pool, 1, ids, "delete", &batch_res, &code, msg, sizeof(msg)) ==
           0);
    assert(db_get_int(batch_res, "succeeded") == 2);
    csilk_json_free(batch_res);

    // Invalid batch action rejected
    assert(mf_memory_usecase_batch(pool, 1, ids, "drop_all", &batch_res, &code, msg, sizeof(msg)) !=
           0);
    assert(code == 1002);
    csilk_json_free(ids);

    printf("  [OK] approve, restore, list counts & batch operations passed\n");
}

static void
test_export_import_and_distill(csilk_db_pool_t* pool)
{
    printf("Testing JSON/Markdown export, skip/overwrite import & session distill...\n");

    mf_memory_save_cmd_t sc = {0};
    sc.user_id = 1;
    sc.ledger_id = 1;
    sc.kind = "profile";
    sc.memory_key = "exp_profile_1";
    sc.title = "职业档案";
    sc.content = "自由职业者，收入按季度结算";
    sc.source = "user";
    sc.pinned = 1;
    sc.enabled = 1;
    csilk_json_t* saved = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_save(pool, &sc, &saved, &code, msg, sizeof(msg)) == 0);
    csilk_json_free(saved);

    // Export JSON
    csilk_json_t* exp_json = NULL;
    assert(mf_memory_usecase_export(
               pool, 1, "json", &exp_json, NULL, &code, msg, sizeof(msg)) == 0);
    assert(exp_json != NULL);
    assert(db_get_int(exp_json, "count") >= 1);
    const csilk_json_t* mems = csilk_json_get(exp_json, "memories");
    assert(mems && csilk_json_array_size(mems) >= 1);

    // Export Markdown
    char* exp_md = NULL;
    assert(mf_memory_usecase_export(
               pool, 1, "markdown", NULL, &exp_md, &code, msg, sizeof(msg)) == 0);
    assert(exp_md != NULL);
    assert(strstr(exp_md, "## profile") != NULL);
    assert(strstr(exp_md, "职业档案") != NULL);
    free(exp_md);

    // Import into user 2 with skip + overwrite
    csilk_json_t* imp_res = NULL;
    assert(mf_memory_usecase_import(
               pool, 1, mems, "skip", &imp_res, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(imp_res, "skipped") >= 1);
    assert(db_get_int(imp_res, "created") == 0);
    csilk_json_free(imp_res);

    imp_res = NULL;
    assert(mf_memory_usecase_import(
               pool, 1, mems, "overwrite", &imp_res, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(imp_res, "updated") >= 1);
    csilk_json_free(imp_res);
    csilk_json_free(exp_json);

    // Manual distill: session 999 missing -> 1003; valid session -> queued=true
    csilk_json_t* dist_res = NULL;
    assert(mf_memory_usecase_distill_session(pool, 1, 999, &dist_res, &code, msg, sizeof(msg)) !=
           0);
    assert(code == 1003);

    int64_t sid = mf_ai_session_insert(pool, 1, "理财规划对话", "mock-model", "openai");
    assert(sid > 0);
    assert(mf_ai_message_insert(pool, sid, "user", "我每月发薪日是 15 号", "mock-model", NULL, NULL) >
           0);
    assert(mf_memory_usecase_distill_session(pool, 1, sid, &dist_res, &code, msg, sizeof(msg)) ==
           0);
    assert(csilk_json_get_bool(dist_res, "queued") == true);
    csilk_json_free(dist_res);

    /* Auto-trigger check: >=4 msgs + signal words executes without crash or leak */
    assert(mf_ai_message_insert(pool, sid, "assistant", "好的，已记录发薪日", "mock-model", NULL, NULL) > 0);
    assert(mf_ai_message_insert(pool, sid, "user", "以后定投规则按每月16号自动执行", "mock-model", NULL, NULL) > 0);
    assert(mf_ai_message_insert(pool, sid, "assistant", "明白了", "mock-model", NULL, NULL) > 0);
    ai_memory_distill_reset_throttle();
    ai_memory_distill_maybe_trigger(pool, 1, sid, 1);

    printf("  [OK] export, import & session distill passed\n");
}

static void
test_stale_entities_and_cold_facts(csilk_db_pool_t* pool)
{
    printf("Testing stale linked entities and cold fact detection...\n");

    // 1. Memory linked to active account 10
    mf_memory_save_cmd_t sc1 = {0};
    sc1.user_id = 1;
    sc1.ledger_id = 1;
    sc1.kind = "rule";
    sc1.memory_key = "acc_rule_10";
    sc1.title = "招行卡规则";
    sc1.content = "发薪日自动划转 3000 元到储蓄卡";
    sc1.source = "user";
    sc1.linked_entity_type = "account";
    sc1.linked_entity_id = 10;
    csilk_json_t* s1 = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_save(pool, &sc1, &s1, &code, msg, sizeof(msg)) == 0);
    int64_t mem_acc_id = db_get_int(s1, "id");
    csilk_json_free(s1);

    // 2. Memory linked to missing asset 999
    mf_memory_save_cmd_t sc2 = {0};
    sc2.user_id = 1;
    sc2.ledger_id = 1;
    sc2.kind = "fact";
    sc2.memory_key = "missing_asset_fact";
    sc2.title = "冷门旧事实";
    sc2.content = "2020 年买入过某短期理财产品";
    sc2.source = "user";
    sc2.linked_entity_type = "asset";
    sc2.linked_entity_id = 999;
    csilk_json_t* s2 = NULL;
    assert(mf_memory_usecase_save(pool, &sc2, &s2, &code, msg, sizeof(msg)) == 0);
    int64_t mem_asset_id = db_get_int(s2, "id");
    csilk_json_free(s2);

    // Backdate second memory so it triggers >120d 0-hit cold fact detection too
    char sql[128];
    snprintf(sql,
             sizeof(sql),
             "UPDATE ai_user_memories SET updated_at = '2020-01-01 00:00:00' WHERE id = %lld",
             (long long)mem_asset_id);
    assert(csilk_db_exec(pool, sql) == 0);

    // Archive account 10
    assert(csilk_db_exec(pool, "UPDATE accounts SET archived = 1 WHERE id = 10") == 0);

    csilk_json_t* stale_resp = NULL;
    assert(mf_memory_usecase_check_stale(pool, 1, &stale_resp, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(stale_resp, "stale_count") == 2);
    assert(db_get_int(stale_resp, "cold_count") >= 1);
    csilk_json_free(stale_resp);

    // Verify DB stale_reason persisted
    csilk_json_t* r_acc = mf_ai_memory_repo_get(pool, 1, mem_acc_id);
    assert(r_acc && strstr(csilk_json_get_string(r_acc, "stale_reason"), "已归档") != NULL);
    csilk_json_free(r_acc);

    // Editing memory clears link & stale_reason
    mf_memory_update_cmd_t ucmd = {0};
    ucmd.user_id = 1;
    ucmd.id = mem_acc_id;
    ucmd.ledger_id = -1;
    ucmd.pinned = -1;
    ucmd.enabled = -1;
    ucmd.locked = -1;
    ucmd.content = "已改用新工资卡收款";
    ucmd.clear_link = true;
    csilk_json_t* ures = NULL;
    assert(mf_memory_usecase_update(pool, &ucmd, &ures, &code, msg, sizeof(msg)) == 0);
    const char* cleared_stale = csilk_json_get_string(ures, "stale_reason");
    assert(!cleared_stale || !cleared_stale[0]);
    csilk_json_free(ures);

    printf("  [OK] stale entity checks and cold fact detection passed\n");
}

int
main(void)
{
    ai_memory_distill_pool_init();
    ai_memory_sync_init();

    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);

    test_approve_restore_counts_and_batch(pool);
    test_export_import_and_distill(pool);
    test_stale_entities_and_cold_facts(pool);

    ai_memory_distill_pool_shutdown();
    ai_memory_sync_shutdown();
    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);

    printf("All test_ai_memory_lifecycle assertions passed!\n");
    return 0;
}
