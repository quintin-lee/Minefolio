#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "services/ai/memory/embedding_cache.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/summary.h"
#include "services/ai/memory/vector_store.h"
#include "services/ai/policy/policy.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/registry.h"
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

static bool    s_mock_del_col_called = false;
static int     s_mock_batch_calls = 0;
static int64_t s_mock_last_upsert_pid = 0;
static int64_t s_mock_sess_hit_sid = 0;
static int64_t s_mock_sess_search_uid = 0;

static int
mock_vec_health_ok(const ai_vector_config_t* cfg, char* err, size_t sz)
{
    (void)cfg;
    (void)err;
    (void)sz;
    return 0;
}

static int
mock_vec_upsert_ok(const ai_vector_config_t* cfg,
                   int64_t                   pid,
                   const float*              vec,
                   size_t                    dim,
                   const csilk_json_t*       payload,
                   char*                     err,
                   size_t                    sz)
{
    (void)cfg;
    (void)vec;
    (void)dim;
    (void)payload;
    (void)err;
    (void)sz;
    s_mock_last_upsert_pid = pid;
    return 0;
}

static int
mock_vec_upsert_batch_ok(const ai_vector_config_t*  cfg,
                         const int64_t*             pids,
                         const float* const*        vecs,
                         size_t                     cnt,
                         size_t                     dim,
                         const csilk_json_t* const* pls,
                         char*                      err,
                         size_t                     sz)
{
    (void)cfg;
    (void)pids;
    (void)vecs;
    (void)cnt;
    (void)dim;
    (void)pls;
    (void)err;
    (void)sz;
    s_mock_batch_calls++;
    return 0;
}

static int
mock_vec_del_col_ok(const ai_vector_config_t* cfg, char* err, size_t sz)
{
    (void)cfg;
    (void)err;
    (void)sz;
    s_mock_del_col_called = true;
    return 0;
}

static int
mock_vec_col_dim_1024(const ai_vector_config_t* cfg, size_t* out_dim, char* err, size_t sz)
{
    (void)cfg;
    (void)err;
    (void)sz;
    *out_dim = 1024;
    return 0;
}

static int
mock_vec_search_sessions(const ai_vector_config_t* cfg,
                         const float*              vec,
                         size_t                    dim,
                         int64_t                   uid,
                         int64_t                   exclude_sid,
                         int                       limit,
                         float                     min_score,
                         mf_vector_hit_t*          out_hits,
                         size_t                    max_hits,
                         size_t*                   out_cnt,
                         char*                     err,
                         size_t                    sz)
{
    (void)cfg;
    (void)vec;
    (void)dim;
    (void)exclude_sid;
    (void)limit;
    (void)min_score;
    (void)err;
    (void)sz;
    s_mock_sess_search_uid = uid;
    *out_cnt = 0;
    if (uid == 1 && s_mock_sess_hit_sid > 0 && max_hits >= 1) {
        memset(&out_hits[0], 0, sizeof(out_hits[0]));
        out_hits[0].id = 1000000000000LL + s_mock_sess_hit_sid;
        out_hits[0].session_id = s_mock_sess_hit_sid;
        out_hits[0].score = 0.91f;
        *out_cnt = 1;
    }
    return 0;
}

static const mf_vector_store_ops_t s_mock_stage3_ops = {
    .health_check = mock_vec_health_ok,
    .upsert_point = mock_vec_upsert_ok,
    .upsert_points_batch = mock_vec_upsert_batch_ok,
    .delete_collection = mock_vec_del_col_ok,
    .get_collection_dim = mock_vec_col_dim_1024,
    .search_sessions = mock_vec_search_sessions,
};

static int
mock_embed_4d(const char* text, float** out_vec, size_t* out_dim, void* ud)
{
    (void)text;
    (void)ud;
    float* v = (float*)calloc(4, sizeof(float));
    if (!v) {
        return -1;
    }
    v[0] = 0.5f;
    v[1] = 0.5f;
    *out_vec = v;
    *out_dim = 4;
    return 0;
}

static void
test_embedding_cache_circuit_breaker_and_recovery(csilk_db_pool_t* pool)
{
    printf("Testing embedding LRU cache, circuit breaker, batch sync & vector recovery...\n");
    ai_embedding_cache_reset();

    ai_embedding_endpoint_t ep = {
        .base_url = "https://api.example.com/v1",
        .model = "bge-m3",
        .configured = true,
    };
    float  v_in[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    float* v_out = NULL;
    size_t dim = 0;

    ai_embedding_cache_store(&ep, "query", "hello_0", v_in, 4);
    assert(ai_embedding_cache_lookup(&ep, "query", "hello_0", &v_out, &dim) == true);
    assert(dim == 4 && v_out[2] == 3.0f);
    free(v_out);

    /* Fill 260 entries -> hello_0 evicted by 256-slot LRU */
    for (int i = 1; i <= 260; i++) {
        char k[32];
        snprintf(k, sizeof(k), "hello_%d", i);
        v_in[0] = (float)i;
        ai_embedding_cache_store(&ep, "query", k, v_in, 4);
    }
    assert(ai_embedding_cache_lookup(&ep, "query", "hello_0", &v_out, &dim) == false);
    assert(ai_embedding_cache_lookup(&ep, "query", "hello_260", &v_out, &dim) == true);
    assert(v_out[0] == 260.0f);
    free(v_out);

    /* Circuit breaker: 3 failures open breaker; success resets */
    assert(ai_embedding_cb_allow(&ep) == true);
    ai_embedding_cb_record_failure(&ep);
    ai_embedding_cb_record_failure(&ep);
    assert(ai_embedding_cb_allow(&ep) == true);
    ai_embedding_cb_record_failure(&ep);
    assert(ai_embedding_cb_allow(&ep) == false);
    ai_embedding_cb_record_success(&ep);
    assert(ai_embedding_cb_allow(&ep) == true);
    ai_embedding_cache_reset();

    /* Batch sync + partial bad outbox isolation + stale_model_count + retry_failed + reset_collection */
    setenv("MINEFOLIO_VECTOR_DRIVER", "qdrant", 1);
    setenv("MINEFOLIO_VECTOR_ENDPOINT", "http://127.0.0.1:6333", 1);
    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "http://127.0.0.1:11434/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "bge-m3", 1);
    ai_embedding_set_test_fn(mock_embed_4d, NULL);
    mf_vector_store_set_mock(&s_mock_stage3_ops);
    s_mock_batch_calls = 0;
    s_mock_del_col_called = false;

    int64_t m1 = 0, m2 = 0, m3 = 0;
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "rule", "b_sync_1", "批量1", "控制单股仓位", "user", 0, 1, &m1) == 0);
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "rule", "b_sync_2", "批量2", "保持备用金", "user", 0, 1, &m2) == 0);
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "rule", "b_sync_3", "批量3", "每月定投指数", "user", 0, 1, &m3) == 0);
    assert(mf_ai_memory_outbox_enqueue(pool, 1, m1, "upsert", "{\"id\":1,\"kind\":\"rule\",\"title\":\"批量1\",\"content\":\"控制单股仓位\"}") == 0);
    assert(mf_ai_memory_outbox_enqueue(pool, 1, m2, "upsert", "{\"id\":2,\"kind\":\"rule\",\"title\":\"批量2\",\"content\":\"保持备用金\"}") == 0);
    assert(mf_ai_memory_outbox_enqueue(pool, 1, m3, "upsert", "{\"id\":3,\"kind\":\"rule\",\"title\":\"批量3\",\"content\":\"每月定投指数\"}") == 0);
    /* Invalid empty-content outbox row should fail individually while the 3 valid ones succeed */
    assert(mf_ai_memory_outbox_enqueue(pool, 1, 99999, "upsert", "{\"id\":99999,\"kind\":\"fact\",\"content\":\"\"}") == 0);

    int proc = ai_memory_sync_process_pending_sync(pool);
    assert(proc >= 3);
    assert(s_mock_batch_calls >= 1);

    /* Simulate dead-letter attempts=5 and verify retry_failed resets it */
    assert(csilk_db_exec(pool, "UPDATE ai_memory_sync_outbox SET attempts = 5 WHERE memory_id = 99999") == 0);
    csilk_json_t* retry_res = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_vector_retry_failed(pool, 1, &retry_res, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(retry_res, "retried") == 1);
    csilk_json_free(retry_res);
    assert(csilk_db_exec(pool, "DELETE FROM ai_memory_sync_outbox WHERE memory_id = 99999") == 0);

    /* Model drift detection: switch configured model -> stale_model_count >= 3 */
    setenv("MINEFOLIO_EMBEDDING_MODEL", "text-embedding-3-small", 1);
    csilk_json_t* st = NULL;
    assert(mf_memory_usecase_vector_status(pool, 1, &st, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(st, "stale_model_count") >= 3);
    csilk_json_free(st);

    /* Reset collection deletes collection, clears embedded metadata, and queues reindex */
    csilk_json_t* rst = NULL;
    assert(mf_memory_usecase_vector_reset_collection(pool, &rst, &code, msg, sizeof(msg)) == 0);
    assert(s_mock_del_col_called == true);
    assert(csilk_json_get_bool(rst, "reset") == true);
    assert(db_get_int(rst, "queued") >= 3);
    csilk_json_free(rst);

    csilk_json_t* r1 = mf_ai_memory_repo_get(pool, 1, m1);
    assert(r1 && db_get_int(r1, "embedding_dim") == 0);
    csilk_json_free(r1);
    (void)ai_memory_sync_process_pending_sync(pool);

    assert(mf_ai_memory_repo_delete(pool, 1, m1) == 0);
    assert(mf_ai_memory_repo_delete(pool, 1, m2) == 0);
    assert(mf_ai_memory_repo_delete(pool, 1, m3) == 0);
    ai_embedding_set_test_fn(NULL, NULL);
    mf_vector_store_set_mock(NULL);
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    printf("  [OK] embedding LRU cache, circuit breaker, batch sync & vector recovery passed\n");
}

static void
test_tool_entity_link_episodic_vector_and_maint_sweep(csilk_db_pool_t* pool)
{
    printf("Testing save_user_memory entity link, episodic vector search & maint sweep...\n");
    ai_tool_registry_init();
    ai_policy_reset_frequency_limits();

    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 888, NULL);
    assert(ctx != NULL);
    csilk_json_add_int(ctx->metadata, "ledger_id", 1);

    /* 1. save_user_memory accepts linked_entity_type & linked_entity_id */
    csilk_json_t* sa = csilk_json_object();
    csilk_json_add_string(sa, "kind", "preference");
    csilk_json_add_string(sa, "memory_key", "tool_linked_acc10");
    csilk_json_add_string(sa, "title", "招行储蓄卡偏好");
    csilk_json_add_string(sa, "content", "发薪后固定使用招行储蓄卡购买稳健理财");
    csilk_json_add_string(sa, "linked_entity_type", "account");
    csilk_json_add_number(sa, "linked_entity_id", 10);
    char* so = ai_tool_dispatch_parsed(ctx, "save_user_memory", sa);
    csilk_json_free(sa);
    assert(so != NULL);
    csilk_json_t* sj = csilk_json_parse(so);
    free(so);
    assert(sj && csilk_json_get_bool(sj, "success"));
    int64_t linked_mid = db_get_int(sj, "id");
    assert(linked_mid > 0);
    assert(strcmp(csilk_json_get_string(sj, "linked_entity_type"), "account") == 0);
    assert(db_get_int(sj, "linked_entity_id") == 10);
    csilk_json_free(sj);

    /* 2. Maintenance sweep checks stale entities (account 10 was archived earlier) */
    assert(ai_memory_sync_maintenance(pool) >= 0);
    csilk_json_t* checked = mf_ai_memory_repo_get(pool, 1, linked_mid);
    assert(checked && strstr(csilk_json_get_string(checked, "stale_reason"), "已归档") != NULL);
    csilk_json_free(checked);
    assert(mf_ai_memory_repo_delete(pool, 1, linked_mid) == 0);

    /* 3. Summary flush enqueues session_summary into outbox -> syncs with 1e12+sid point_id */
    ai_memory_sync_shutdown(); /* run deterministic synchronous outbox drain below */
    setenv("MINEFOLIO_VECTOR_DRIVER", "qdrant", 1);
    setenv("MINEFOLIO_VECTOR_ENDPOINT", "http://127.0.0.1:6333", 1);
    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "http://127.0.0.1:11434/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "bge-m3", 1);
    ai_embedding_set_test_fn(mock_embed_4d, NULL);
    mf_vector_store_set_mock(&s_mock_stage3_ops);

    int64_t ep_s1 = mf_ai_session_insert(pool, 1, "退休现金流测算", "deepseek-chat", "deepseek");
    int64_t ep_s2 = mf_ai_session_insert(pool, 2, "Bob秘密规划", "deepseek-chat", "deepseek");
    assert(ep_s1 > 0 && ep_s2 > 0);
    ai_summary_pool_init();
    assert(ai_summary_pool_enqueue_test_task(
               ep_s1, 1, "测算了45岁依靠股息与债券利息覆盖家庭日常开支的可行性") == 0);
    ai_summary_flush_pending(pool, ep_s1);
    ai_summary_pool_shutdown();

    s_mock_last_upsert_pid = 0;
    assert(ai_memory_sync_process_pending_sync(pool) >= 1);
    assert(s_mock_last_upsert_pid == (1000000000000LL + ep_s1));

    /* 4. search_past_sessions retrieves ep_s1 semantically with zero lexical overlap */
    assert(mf_ai_summary_upsert(pool, ep_s2, 2, "Bob的二十年后的生活费来源", 30) == 1);
    s_mock_sess_hit_sid = ep_s1;
    s_mock_sess_search_uid = 0;

    csilk_json_t* qargs = csilk_json_object();
    csilk_json_add_string(qargs, "query", "二十年后的生活费来源");
    char* qout = ai_tool_dispatch_parsed(ctx, "search_past_sessions", qargs);
    csilk_json_free(qargs);
    assert(qout != NULL);
    assert(s_mock_sess_search_uid == 1);
    assert(strstr(qout, "退休现金流测算") != NULL);
    assert(strstr(qout, "\"vector\"") != NULL);
    assert(strstr(qout, "Bob") == NULL);
    free(qout);

    assert(mf_ai_session_delete(pool, 1, ep_s1) == 1);
    assert(mf_ai_session_delete(pool, 2, ep_s2) == 1);

    /* 5. Maintenance flushes all staged summaries across sessions & topic trigger safety guards */
    int64_t ep_s3 = mf_ai_session_insert(pool, 1, "房贷提前还款评估", "deepseek-chat", "deepseek");
    assert(ep_s3 > 0);
    ai_summary_pool_init();
    assert(ai_summary_pool_enqueue_test_task(
               ep_s3, 1, "讨论了公积金贷款与商贷利差，暂定年底提前还款10万") == 0);
    s_mock_last_upsert_pid = 0;
    assert(ai_memory_sync_maintenance(pool) >= 0);
    char* ep_s3_sum = mf_ai_summary_get(pool, ep_s3);
    assert(ep_s3_sum && strstr(ep_s3_sum, "提前还款") != NULL);
    free(ep_s3_sum);
    assert(ai_memory_sync_process_pending_sync(pool) >= 1);
    assert(s_mock_last_upsert_pid == (1000000000000LL + ep_s3));

    for (int m = 0; m < 4; m++) {
        assert(mf_ai_message_insert(
                   pool, ep_s3, "user", "房贷提前还款怎么算最划算", NULL, NULL, NULL) > 0);
        assert(mf_ai_message_insert(
                   pool, ep_s3, "assistant", "建议优先核对违约金条款", NULL, NULL, NULL) > 0);
    }
    ai_runtime_context_t tctx = {0};
    tctx.user_id = 1;
    tctx.session_id = ep_s3;
    ai_summary_maybe_trigger_topic(pool, &tctx); /* existing summary (<16 msgs) or no key -> safe */
    ai_summary_pool_shutdown();
    assert(mf_ai_session_delete(pool, 1, ep_s3) == 1);

    ai_tool_context_free(ctx);
    ai_embedding_set_test_fn(NULL, NULL);
    mf_vector_store_set_mock(NULL);
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    printf("  [OK] tool entity link, episodic vector search & maint sweep passed\n");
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
    test_embedding_cache_circuit_breaker_and_recovery(pool);
    test_tool_entity_link_episodic_vector_and_maint_sweep(pool);

    ai_memory_distill_pool_shutdown();
    ai_memory_sync_shutdown();
    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);

    printf("All test_ai_memory_lifecycle assertions passed!\n");
    return 0;
}
