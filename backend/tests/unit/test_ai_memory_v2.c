#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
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

int
main(void)
{
    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);

    test_ai_delete_lock_and_undo_snapshot(pool);
    test_long_utf8_memory_and_field_level_privacy(pool);
    test_dedup_ignores_expired_candidates(pool);

    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("All test_ai_memory_v2 assertions passed!\n");
    return 0;
}
