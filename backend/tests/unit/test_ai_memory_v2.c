#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/user_memory.h"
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

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_memory_v2.db";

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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_ai_memory_v2_32b");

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
                         "(1, '主账本', 1, 'CNY', 1), (2, '副账本', 1, 'CNY', 0)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(1, 1, 'owner'), (2, 1, 'owner')") == 0);
}

static void
test_ai_delete_lock_and_undo_snapshot(csilk_db_pool_t* pool)
{
    printf("Testing AI delete lock guard and undo snapshot...\n");
    ai_tool_registry_init();
    ai_policy_reset_frequency_limits();

    int64_t locked_id = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       0,
                                       "rule",
                                       "locked_rule_del",
                                       "锁定规则",
                                       "每月定投不能低于3000元",
                                       "user",
                                       1,
                                       1,
                                       "active",
                                       1,
                                       NULL,
                                       0,
                                       &locked_id) == 0);
    assert(locked_id > 0);

    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 100, NULL);
    assert(ctx != NULL);

    /* AI delete by id on locked memory must fail with 1004 */
    csilk_json_t* d1 = csilk_json_object();
    csilk_json_add_number(d1, "memory_id", (double)locked_id);
    char* o1 = ai_tool_dispatch_parsed(ctx, "delete_user_memory", d1);
    csilk_json_free(d1);
    csilk_json_t* j1 = csilk_json_parse(o1);
    free(o1);
    assert(j1 && csilk_json_get_string(j1, "error") != NULL);
    assert(strstr(csilk_json_get_string(j1, "error"), "锁定") != NULL);
    csilk_json_free(j1);
    assert(mf_ai_memory_repo_get(pool, 1, locked_id) != NULL);

    /* AI delete by key on locked memory must also fail */
    csilk_json_t* d2 = csilk_json_object();
    csilk_json_add_string(d2, "memory_key", "locked_rule_del");
    char* o2 = ai_tool_dispatch_parsed(ctx, "delete_user_memory", d2);
    csilk_json_free(d2);
    csilk_json_t* j2 = csilk_json_parse(o2);
    free(o2);
    assert(j2 && csilk_json_get_string(j2, "error") != NULL);
    csilk_json_free(j2);
    assert(mf_ai_memory_repo_get(pool, 1, locked_id) != NULL);

    /* Unlock -> AI delete succeeds with previous snapshot + ratio_only scrubbing */
    assert(mf_ai_memory_repo_update_ex(
               pool, 1, locked_id, -1, NULL, NULL, NULL, -1, -1, 0, NULL, NULL, false) == 0);
    csilk_json_add_string(ctx->metadata, "privacy_mode", "ratio_only");
    csilk_json_t* d3 = csilk_json_object();
    csilk_json_add_string(d3, "memory_key", "locked_rule_del");
    char* o3 = ai_tool_dispatch_parsed(ctx, "delete_user_memory", d3);
    csilk_json_free(d3);
    assert(o3 != NULL);
    assert(strstr(o3, "3000") == NULL); /* ratio_only scrubbed previous.content */
    csilk_json_t* j3 = csilk_json_parse(o3);
    free(o3);
    assert(j3 && csilk_json_get_bool(j3, "memory_deleted") == true);
    assert(csilk_json_get_bool(j3, "undoable") == true);
    const csilk_json_t* prev = csilk_json_get(j3, "previous");
    assert(prev && strcmp(csilk_json_get_string(prev, "memory_key"), "locked_rule_del") == 0);
    assert(strcmp(csilk_json_get_string(prev, "kind"), "rule") == 0);
    csilk_json_free(j3);
    assert(mf_ai_memory_repo_get(pool, 1, locked_id) == NULL);

    ai_tool_context_free(ctx);
    printf("  [OK] AI delete lock guard & undo snapshot passed\n");
}

static void
test_long_utf8_memory_and_field_level_privacy(csilk_db_pool_t* pool)
{
    printf("Testing long Chinese UTF-8 preservation and field-level ratio_only scrubbing...\n");
    /* 180+ Chinese characters (~560 bytes UTF-8) */
    const char* long_cn =
        "我的长期家庭财务规划非常明确：日常餐饮消费优先使用招商银行储蓄卡，单笔超过50000元"
        "的大额转账或基金加仓必须先在家庭会议确认风险承受能力后再执行；备用金保持在家庭"
        "十二个月刚性支出水平，权益类资产配置严格控制在总金融资产的百分之六十以内，债券"
        "与货币基金作为流动性压舱石，每年一月与七月固定执行两次再平衡检查。结尾标记XYZ999";

    mf_memory_save_cmd_t cmd = {
        .user_id = 1,
        .ledger_id = 2,
        .kind = "rule",
        .memory_key = "long_cn_plan_2",
        .title = "家庭资产配置核心原则50000元",
        .content = long_cn,
        .source = "user",
        .pinned = 1,
        .enabled = 1,
        .locked = 0,
    };
    csilk_json_t* saved = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_save(pool, &cmd, &saved, &code, msg, sizeof(msg)) == 0);
    int64_t mid = db_get_int(saved, "id");
    csilk_json_free(saved);

    /* Full mode: trailing marker XYZ999 must NOT be truncated */
    char   buf_full[4096] = {0};
    size_t len_full = ai_user_memory_retrieve_prompt(
        pool, 1, 2, "家庭资产配置", NULL, AI_PRIVACY_FULL, 10, buf_full, sizeof(buf_full), NULL);
    assert(len_full > 0);
    assert(strstr(buf_full, "结尾标记XYZ999") != NULL);

    /* Ratio-only mode: metadata ledger=2 and key=long_cn_plan_2 stay intact, 50000 is scrubbed */
    char   buf_ro[4096] = {0};
    size_t len_ro = ai_user_memory_retrieve_prompt(
        pool, 1, 2, "家庭资产配置", NULL, AI_PRIVACY_RATIO_ONLY, 10, buf_ro, sizeof(buf_ro), NULL);
    assert(len_ro > 0);
    assert(strstr(buf_ro, "ledger=2") != NULL);
    assert(strstr(buf_ro, "key=long_cn_plan_2") != NULL);
    assert(strstr(buf_ro, "50000") == NULL);
    assert(strstr(buf_ro, "结尾标记XYZ999") != NULL);

    assert(mf_ai_memory_repo_delete(pool, 1, mid) == 0);
    printf("  [OK] long UTF-8 preservation & field-level ratio_only passed\n");
}

static int64_t s_expired_cand_id = 0;

static int
mock_embed_const(const char* text, float** out_vec, size_t* out_dim, void* ud)
{
    (void)text;
    (void)ud;
    float* v = (float*)calloc(4, sizeof(float));
    if (!v) {
        return -1;
    }
    v[0] = 1.0f;
    *out_vec = v;
    *out_dim = 4;
    return 0;
}

static int
mock_vec_search_expired(const ai_vector_config_t* cfg,
                        const float*              vec,
                        size_t                    dim,
                        int64_t                   uid,
                        int64_t                   lid,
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
    (void)uid;
    (void)lid;
    (void)limit;
    (void)min_score;
    (void)err;
    (void)sz;
    *out_cnt = 0;
    if (s_expired_cand_id > 0 && max_hits >= 1) {
        memset(&out_hits[0], 0, sizeof(out_hits[0]));
        out_hits[0].id = s_expired_cand_id;
        out_hits[0].score = 0.99f;
        out_hits[0].ledger_id = 0;
        snprintf(out_hits[0].kind, sizeof(out_hits[0].kind), "rule");
        snprintf(out_hits[0].memory_key, sizeof(out_hits[0].memory_key), "expired_dedup_target");
        *out_cnt = 1;
    }
    return 0;
}

static const mf_vector_store_ops_t s_mock_expired_ops = {
    .search_filtered = mock_vec_search_expired,
};

static void
test_dedup_ignores_expired_candidates(csilk_db_pool_t* pool)
{
    printf("Testing vector dedup ignores expired candidates...\n");
    setenv("MINEFOLIO_VECTOR_DRIVER", "qdrant", 1);
    setenv("MINEFOLIO_VECTOR_ENDPOINT", "http://127.0.0.1:6333", 1);
    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "http://127.0.0.1:11434/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "bge-m3", 1);
    ai_embedding_set_test_fn(mock_embed_const, NULL);
    mf_vector_store_set_mock(&s_mock_expired_ops);

    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       0,
                                       "rule",
                                       "expired_dedup_target",
                                       "旧规则",
                                       "已过期的风控规则",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       "2020-01-01",
                                       0,
                                       &s_expired_cand_id) == 0);
    assert(s_expired_cand_id > 0);

    mf_memory_save_cmd_t cmd = {
        .user_id = 1,
        .ledger_id = 0,
        .kind = "rule",
        .memory_key = "fresh_rule_key",
        .title = "新规则",
        .content = "全新的风控规则",
        .source = "ai",
        .pinned = 0,
        .enabled = 1,
        .locked = 0,
    };
    csilk_json_t* saved = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_save(pool, &cmd, &saved, &code, msg, sizeof(msg)) == 0);
    int64_t new_id = db_get_int(saved, "id");
    assert(new_id > 0 && new_id != s_expired_cand_id);
    assert(strcmp(csilk_json_get_string(saved, "action"), "created") == 0);
    assert(csilk_json_get(saved, "similar_memories") == NULL);
    csilk_json_free(saved);

    assert(mf_ai_memory_repo_delete(pool, 1, s_expired_cand_id) == 0);
    assert(mf_ai_memory_repo_delete(pool, 1, new_id) == 0);
    ai_embedding_set_test_fn(NULL, NULL);
    mf_vector_store_set_mock(NULL);
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    printf("  [OK] expired candidate ignored during vector dedup\n");
}

static int s_embed_call_count = 0;

static int
mock_embed_counted(const char* text, float** out_vec, size_t* out_dim, void* ud)
{
    (void)text;
    (void)ud;
    s_embed_call_count++;
    float* v = (float*)calloc(4, sizeof(float));
    if (!v) {
        return -1;
    }
    v[0] = 1.0f;
    *out_vec = v;
    *out_dim = 4;
    return 0;
}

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
    (void)pid;
    (void)vec;
    (void)dim;
    (void)payload;
    (void)err;
    (void)sz;
    return 0;
}

static int
mock_vec_del_ok(const ai_vector_config_t* cfg, int64_t pid, char* err, size_t sz)
{
    (void)cfg;
    (void)pid;
    (void)err;
    (void)sz;
    return 0;
}

static int
mock_vec_col_dim_1536(const ai_vector_config_t* cfg, size_t* out_dim, char* err, size_t sz)
{
    (void)cfg;
    (void)err;
    (void)sz;
    *out_dim = 1536;
    return 0;
}

static const mf_vector_store_ops_t s_mock_stage2_ops = {
    .health_check = mock_vec_health_ok,
    .upsert_point = mock_vec_upsert_ok,
    .delete_point = mock_vec_del_ok,
    .search_filtered = mock_vec_search_expired,
    .get_collection_dim = mock_vec_col_dim_1536,
};

static void
test_short_circuit_bm25_and_threshold(csilk_db_pool_t* pool)
{
    printf("Testing retrieval short-circuit, BM25 synonyms, and hit threshold...\n");
    s_expired_cand_id = 0;
    s_embed_call_count = 0;
    setenv("MINEFOLIO_VECTOR_DRIVER", "qdrant", 1);
    setenv("MINEFOLIO_VECTOR_ENDPOINT", "http://127.0.0.1:6333", 1);
    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "http://127.0.0.1:11434/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "bge-m3", 1);
    ai_embedding_set_test_fn(mock_embed_counted, NULL);
    mf_vector_store_set_mock(&s_mock_stage2_ops);

    int64_t ids[5] = {0};
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "fact", "hobby_photo", "摄影爱好",
                                    "喜欢购买微单相机镜头", "user", 0, 1, &ids[0]) == 0);
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "fact", "hobby_coffee", "咖啡偏好",
                                    "每天早晨喝美式黑咖啡", "user", 0, 1, &ids[1]) == 0);
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "fact", "hobby_travel", "旅行意愿",
                                    "秋天想去京都看红叶", "user", 0, 1, &ids[2]) == 0);
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "preference", "etf_pos_pref", "投资仓位",
                                    "持有美股标普ETF基金，仓位上限30%", "user", 0, 1, &ids[3]) == 0);
    assert(mf_ai_memory_repo_upsert(pool, 1, 0, "fact", "hobby_pet", "宠物开销",
                                    "家里养了一只橘猫", "user", 0, 1, &ids[4]) == 0);

    /* 1. Active <= limit -> short-circuit skips embedding */
    char buf1[2048] = {0};
    ai_user_memory_retrieve_prompt(
        pool, 1, 1, "纳指最近适合加仓吗", NULL, AI_PRIVACY_FULL, 10, buf1, sizeof(buf1), NULL);
    assert(s_embed_call_count == 0);

    /* 2. Greeting query -> short-circuit skips embedding even when active > limit */
    ai_user_memory_retrieve_prompt(
        pool, 1, 1, "你好", NULL, AI_PRIVACY_FULL, 2, buf1, sizeof(buf1), NULL);
    assert(s_embed_call_count == 0);

    /* 3. Synonym query with active > limit -> hits etf_pos_pref, excludes hobby_photo, no hit_count inflation on misses */
    char buf2[2048] = {0};
    size_t len2 = ai_user_memory_retrieve_prompt(
        pool, 1, 1, "纳指最近适合加仓吗", NULL, AI_PRIVACY_FULL, 2, buf2, sizeof(buf2), NULL);
    assert(len2 > 0);
    assert(s_embed_call_count == 1);
    assert(strstr(buf2, "美股标普ETF基金") != NULL);
    assert(strstr(buf2, "微单相机") == NULL);

    csilk_json_t* photo = mf_ai_memory_repo_get(pool, 1, ids[0]);
    assert(photo && db_get_int(photo, "hit_count") == 0);
    csilk_json_free(photo);

    for (int i = 0; i < 5; i++) {
        assert(mf_ai_memory_repo_delete(pool, 1, ids[i]) == 0);
    }
    ai_embedding_set_test_fn(NULL, NULL);
    mf_vector_store_set_mock(NULL);
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    printf("  [OK] short-circuit, BM25 synonyms & hit threshold passed\n");
}

static void
test_outbox_coalescing_bulk_reindex_and_archive_expired(csilk_db_pool_t* pool)
{
    printf("Testing outbox coalescing, >20 bulk reindex, expiry archive & status flags...\n");
    setenv("MINEFOLIO_VECTOR_DRIVER", "qdrant", 1);
    setenv("MINEFOLIO_VECTOR_ENDPOINT", "http://127.0.0.1:6333", 1);
    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "http://127.0.0.1:11434/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "bge-m3", 1);
    setenv("MINEFOLIO_EMBEDDING_DIM", "1024", 1);
    ai_embedding_set_test_fn(mock_embed_counted, NULL);
    mf_vector_store_set_mock(&s_mock_stage2_ops);

    /* Coalescing: multiple outbox enqueues for same memory_id keep only 1 row */
    assert(mf_ai_memory_outbox_enqueue(pool, 1, 9001, "upsert", "{\"v\":1}") == 0);
    assert(mf_ai_memory_outbox_enqueue(pool, 1, 9001, "upsert", "{\"v\":2}") == 0);
    assert(mf_ai_memory_outbox_enqueue(pool, 1, 9001, "delete", "{}") == 0);
    csilk_json_t* pend = mf_ai_memory_outbox_fetch_pending(pool, 64);
    int           cnt9001 = 0;
    for (size_t i = 0; pend && i < csilk_json_array_size(pend); i++) {
        const csilk_json_t* r = csilk_json_array_get(pend, i);
        if (db_get_int(r, "memory_id") == 9001) {
            cnt9001++;
            assert(strcmp(csilk_json_get_string(r, "op"), "delete") == 0);
        }
    }
    if (pend) {
        csilk_json_free(pend);
    }
    assert(cnt9001 == 1);
    assert(ai_memory_sync_process_pending_sync(pool) >= 1);

    /* Bulk > 20 active memories reindex drains all without 16-item cap */
    int64_t bulk_ids[22] = {0};
    for (int i = 0; i < 22; i++) {
        char k[32], c[64];
        snprintf(k, sizeof(k), "bulk_mem_%d", i);
        snprintf(c, sizeof(c), "批量向量重建测试条目 #%d", i);
        assert(mf_ai_memory_repo_upsert(pool, 1, 0, "fact", k, "批量测试", c, "user", 0, 1,
                                        &bulk_ids[i]) == 0);
    }
    csilk_json_t* reidx = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_vector_reindex(pool, 1, &reidx, &code, msg, sizeof(msg)) == 0);
    assert(reidx && db_get_int(reidx, "queued") >= 22);
    csilk_json_free(reidx);

    int drained = ai_memory_sync_process_pending_sync(pool);
    assert(drained >= 22);
    /* Re-running immediately after inflight release must cleanly yield 0 (no stuck inflight IDs) */
    assert(ai_memory_sync_process_pending_sync(pool) == 0);

    int64_t act = 0, idx = 0, pnd = 0, fail = 0;
    assert(mf_ai_memory_repo_vector_stats_ex(pool, 1, &act, &idx, &pnd, &fail) == 0);
    assert(idx >= 22 && pnd == 0);

    /* Expired memory auto-archived by maintenance */
    int64_t exp_mid = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool, 1, 0, "fact", "maint_exp", "过期条目",
                                       "即将被自动归档", "ai", 0, 1, "active", 0,
                                       "2020-01-01", 0, &exp_mid) == 0);
    assert(ai_memory_sync_maintenance(pool) >= 1);
    csilk_json_t* exp_row = mf_ai_memory_repo_get(pool, 1, exp_mid);
    assert(exp_row && strcmp(csilk_json_get_string(exp_row, "status"), "archived") == 0);
    csilk_json_free(exp_row);
    (void)ai_memory_sync_process_pending_sync(pool);

    /* Vector status reports dimension_mismatch when collection_dim (1536) != configured (1024) */
    csilk_json_t* st = NULL;
    assert(mf_memory_usecase_vector_status(pool, 1, &st, &code, msg, sizeof(msg)) == 0);
    assert(st && csilk_json_get_bool(st, "dimension_mismatch") == true);
    assert(db_get_int(st, "collection_dim") == 1536);
    assert(csilk_json_get(st, "failed_outbox") != NULL);
    assert(csilk_json_get(st, "privacy_blocked") != NULL);
    csilk_json_free(st);

    assert(mf_ai_memory_repo_delete(pool, 1, exp_mid) == 0);
    for (int i = 0; i < 22; i++) {
        assert(mf_ai_memory_repo_delete(pool, 1, bulk_ids[i]) == 0);
    }
    ai_embedding_set_test_fn(NULL, NULL);
    mf_vector_store_set_mock(NULL);
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    unsetenv("MINEFOLIO_EMBEDDING_DIM");
    printf("  [OK] outbox coalescing, >20 bulk reindex & expiry maintenance passed\n");
}

static void
test_v054_memory_refs_persistence(csilk_db_pool_t* pool)
{
    printf("Testing V054 memory_refs persistence on ai_messages...\n");
    int64_t sid = mf_ai_session_insert(pool, 1, "溯源持久化测试", "deepseek-chat", "deepseek");
    assert(sid > 0);
    const char* refs_json = "[{\"id\":1,\"kind\":\"rule\",\"title\":\"仓位控制\",\"match_mode\":\"hybrid\"}]";
    int64_t     mid = mf_ai_message_insert_ex(
        pool, sid, "assistant", "已参考您的仓位控制规则。", "deepseek-chat", NULL, NULL, refs_json);
    assert(mid > 0);

    int64_t       total = 0;
    csilk_json_t* list = mf_ai_message_list(pool, sid, 1, 20, &total);
    assert(list && total == 1 && csilk_json_array_size(list) == 1);
    const csilk_json_t* row = csilk_json_array_get(list, 0);
    const char*         got_refs = csilk_json_get_string(row, "memory_refs");
    assert(got_refs && strcmp(got_refs, refs_json) == 0);
    csilk_json_free(list);
    assert(mf_ai_session_delete(pool, 1, sid) == 1);
    printf("  [OK] V054 memory_refs persistence passed\n");
}

static void
test_distill_parse_and_episodic_session_search(csilk_db_pool_t* pool)
{
    printf("Testing distill JSON parsing and search_past_sessions episodic retrieval...\n");

    const char* fenced =
        "这是提炼结果：\n```json\n[\n"
        "  {\"kind\":\"rule\",\"memory_key\":\"rule.max_loss\",\"title\":\"止损线\",\"content\":\"单笔亏损超过8%止损\"},\n"
        "  {\"kind\":\"invalid_kind\",\"content\":\"ignore\"},\n"
        "  {\"kind\":\"preference\",\"title\":\"咖啡\",\"content\":\"每天一杯美式\"},\n"
        "  {\"kind\":\"fact\",\"title\":\"备用金\",\"content\":\"保留六个月现金\"},\n"
        "  {\"kind\":\"fact\",\"title\":\"多余第四条\",\"content\":\"应被截断\"}\n"
        "]\n```";
    csilk_json_t* parsed = ai_memory_distill_parse_response(fenced);
    assert(parsed && csilk_json_array_size(parsed) == 3);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(parsed, 0), "memory_key"),
                  "rule_max_loss") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(parsed, 0), "op"), "create") == 0);
    csilk_json_free(parsed);
    assert(ai_memory_distill_parse_response("无可提炼内容 []") == NULL);

    /* Confidence filtering + op/evidence parsing */
    const char* with_conf =
        "[{\"kind\":\"rule\",\"op\":\"update\",\"memory_key\":\"rule.dca\",\"title\":\"定投金额\","
        "\"content\":\"每月定投从3000元提高到5000元\",\"confidence\":0.92,\"evidence\":\"用户明确表示加码\"},"
        "{\"kind\":\"fact\",\"title\":\"低置信噪音\",\"content\":\"可能是猜测\",\"confidence\":0.25}]";
    csilk_json_t* parsed2 = ai_memory_distill_parse_response(with_conf);
    assert(parsed2 && csilk_json_array_size(parsed2) == 1);
    const csilk_json_t* p0 = csilk_json_array_get(parsed2, 0);
    assert(strcmp(csilk_json_get_string(p0, "op"), "update") == 0);
    assert(strcmp(csilk_json_get_string(p0, "evidence"), "用户明确表示加码") == 0);
    csilk_json_free(parsed2);

    /* Episodic session summaries + tenant isolation + ratio_only */
    int64_t s1 = mf_ai_session_insert(pool, 1, "房贷提前还款测算", "deepseek-chat", "deepseek");
    int64_t s2 = mf_ai_session_insert(pool, 2, "Bob秘密会话", "deepseek-chat", "deepseek");
    assert(s1 > 0 && s2 > 0);
    assert(mf_ai_summary_upsert(pool,
                                s1,
                                1,
                                "讨论了商业房贷提前还款 200000 元方案，缩短年限可节省利息 65000 元",
                                120) == 1);
    assert(mf_ai_summary_upsert(pool, s2, 2, "Bob的商业房贷提前还款机密", 50) == 1);

    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 999, NULL);
    csilk_json_t*      args = csilk_json_object();
    csilk_json_add_string(args, "query", "房贷提前还款");
    char* out = ai_tool_dispatch_parsed(ctx, "search_past_sessions", args);
    csilk_json_free(args);
    assert(out != NULL);
    assert(strstr(out, "缩短年限") != NULL);
    assert(strstr(out, "Bob") == NULL);
    free(out);

    /* RATIO_ONLY scrubs absolute amounts in past session summaries */
    csilk_json_add_string(ctx->metadata, "privacy_mode", "ratio_only");
    csilk_json_t* args2 = csilk_json_object();
    csilk_json_add_string(args2, "query", "房贷");
    char* out_ro = ai_tool_dispatch_parsed(ctx, "search_past_sessions", args2);
    csilk_json_free(args2);
    assert(out_ro != NULL);
    assert(strstr(out_ro, "200000") == NULL);
    assert(strstr(out_ro, "65000") == NULL);
    assert(strstr(out_ro, "缩短年限") != NULL);
    free(out_ro);

    ai_tool_context_free(ctx);
    assert(mf_ai_session_delete(pool, 1, s1) == 1);
    assert(mf_ai_session_delete(pool, 2, s2) == 1);
    printf("  [OK] distill parsing & search_past_sessions passed\n");
}

static void
test_embedding_url_nvidia_and_http_error(void)
{
    char url[640];
    ai_embedding_build_url("https://integrate.api.nvidia.com/v1", url, sizeof(url));
    assert(strcmp(url, "https://integrate.api.nvidia.com/v1/embeddings") == 0);

    ai_embedding_build_url("https://integrate.api.nvidia.com/v1/", url, sizeof(url));
    assert(strcmp(url, "https://integrate.api.nvidia.com/v1/embeddings") == 0);

    ai_embedding_build_url("https://integrate.api.nvidia.com", url, sizeof(url));
    assert(strcmp(url, "https://integrate.api.nvidia.com/v1/embeddings") == 0);

    ai_embedding_build_url("https://api.example.com/v1/chat/completions", url, sizeof(url));
    assert(strcmp(url, "https://api.example.com/v1/embeddings") == 0);

    ai_embedding_build_url("https://api.example.com/v1/messages", url, sizeof(url));
    assert(strcmp(url, "https://api.example.com/v1/embeddings") == 0);

    ai_embedding_build_url("https://api.example.com/v1/embeddings", url, sizeof(url));
    assert(strcmp(url, "https://api.example.com/v1/embeddings") == 0);

    ai_embedding_build_url("https://ark.cn-beijing.volces.com/api/v3", url, sizeof(url));
    assert(strcmp(url, "https://ark.cn-beijing.volces.com/api/v3/embeddings") == 0);

    assert(ai_embedding_needs_nvidia_input_type("https://integrate.api.nvidia.com/v1",
                                                "nvidia/nemotron-3.5-embed-8b") == true);
    assert(ai_embedding_needs_nvidia_input_type("https://integrate.api.nvidia.com/v1",
                                                "nvidia/nv-embedqa-e5-v5") == true);
    assert(ai_embedding_needs_nvidia_input_type("https://integrate.api.nvidia.com/v1",
                                                "nvidia/llama-3.2-nv-embedqa-1b-v2") == true);
    assert(ai_embedding_needs_nvidia_input_type("https://integrate.api.nvidia.com/v1",
                                                "baai/bge-m3") == false);
    assert(ai_embedding_needs_nvidia_input_type("https://api.openai.com/v1",
                                                "text-embedding-3-small") == false);
    assert(ai_embedding_needs_nvidia_input_type("http://127.0.0.1:11434/v1", "bge-m3") == false);

    char err[256];
    ai_embedding_format_http_error(
        404, "{\"error\":{\"message\":\"Function not found\"}}", err, sizeof(err));
    assert(strstr(err, "embedding HTTP 404: Function not found") != NULL);

    ai_embedding_format_http_error(404, "{\"detail\":\"Not Found\"}", err, sizeof(err));
    assert(strstr(err, "embedding HTTP 404: Not Found") != NULL);

    ai_embedding_format_http_error(400, "{\"title\":\"Bad Request\"}", err, sizeof(err));
    assert(strstr(err, "embedding HTTP 400: Bad Request") != NULL);

    ai_embedding_format_http_error(502, "Bad\nGateway", err, sizeof(err));
    assert(strstr(err, "embedding HTTP 502: Bad Gateway") != NULL);

    ai_embedding_format_http_error(404, NULL, err, sizeof(err));
    assert(strcmp(err, "embedding HTTP 404") == 0);

    printf("  [OK] embedding URL normalization, NVIDIA detection & HTTP error format passed\n");
}

static void
test_lexical_dedup_fallback_and_conflict_distill(csilk_db_pool_t* pool)
{
    printf("Testing no-vector lexical dedup fallback & conflict-safe distill flush...\n");
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");

    /* 1. AI saves two highly similar preferences without vector store -> lexical merge */
    mf_memory_save_cmd_t c1 = {
        .user_id = 1,
        .ledger_id = 1,
        .kind = "preference",
        .memory_key = "dining_cmb_pref",
        .title = "餐饮支付银行卡",
        .content = "日常餐饮消费优先使用招商银行信用卡支付",
        .source = "ai",
        .enabled = 1,
    };
    csilk_json_t* s1 = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_save(pool, &c1, &s1, &code, msg, sizeof(msg)) == 0);
    int64_t id1 = db_get_int(s1, "id");
    csilk_json_free(s1);

    mf_memory_save_cmd_t c2 = {
        .user_id = 1,
        .ledger_id = 1,
        .kind = "preference",
        .memory_key = NULL,
        .title = "餐饮支付银行卡",
        .content = "平时餐饮消费优先使用招商银行信用卡",
        .source = "ai",
        .enabled = 1,
    };
    csilk_json_t* s2 = NULL;
    assert(mf_memory_usecase_save(pool, &c2, &s2, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(s2, "id") == id1);
    assert(strcmp(csilk_json_get_string(s2, "action"), "updated") == 0);
    assert(csilk_json_get_bool(s2, "dedup_merged") == true);
    csilk_json_free(s2);

    /* 2. Distill update proposal does NOT overwrite active memory; creates upd_* candidate */
    const char* upd_json =
        "[{\"kind\":\"preference\",\"op\":\"update\",\"memory_key\":\"dining_cmb_pref\","
        "\"title\":\"餐饮支付银行卡\",\"content\":\"改用工商银行借记卡支付日常餐饮\","
        "\"confidence\":0.9,\"evidence\":\"用户改用工行卡\"}]";
    csilk_json_t* staged = ai_memory_distill_parse_response(upd_json);
    assert(staged != NULL);
    ai_memory_distill_stage_test_items(1, 777, 1, staged);
    assert(ai_memory_sync_maintenance(pool) >= 0); /* also flushes pending distill items */

    csilk_json_t* orig = mf_ai_memory_repo_get(pool, 1, id1);
    assert(orig && strcmp(csilk_json_get_string(orig, "status"), "active") == 0);
    assert(strstr(csilk_json_get_string(orig, "content"), "招商银行") != NULL);
    csilk_json_free(orig);

    csilk_json_t* cand = mf_ai_memory_repo_find_by_key(pool, 1, 1, "upd_dining_cmb_pref");
    assert(cand != NULL);
    assert(strcmp(csilk_json_get_string(cand, "status"), "candidate") == 0);
    assert(strstr(csilk_json_get_string(cand, "title"), "[更新建议]") != NULL);
    assert(strstr(csilk_json_get_string(cand, "content"), "用户改用工行卡") != NULL);
    int64_t cand_id = db_get_int(cand, "id");
    csilk_json_free(cand);

    assert(mf_ai_memory_repo_delete(pool, 1, cand_id) == 0);
    assert(mf_ai_memory_repo_delete(pool, 1, id1) == 0);
    printf("  [OK] lexical dedup fallback & conflict-safe distill flush passed\n");
}

int
main(void)
{
    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);

    test_ai_delete_lock_and_undo_snapshot(pool);
    test_long_utf8_memory_and_field_level_privacy(pool);
    test_dedup_ignores_expired_candidates(pool);
    test_short_circuit_bm25_and_threshold(pool);
    test_outbox_coalescing_bulk_reindex_and_archive_expired(pool);
    test_v054_memory_refs_persistence(pool);
    test_distill_parse_and_episodic_session_search(pool);
    test_embedding_url_nvidia_and_http_error();
    test_lexical_dedup_fallback_and_conflict_distill(pool);

    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("All test_ai_memory_v2 assertions passed!\n");
    return 0;
}
