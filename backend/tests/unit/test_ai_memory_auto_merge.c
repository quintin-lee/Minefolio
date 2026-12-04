#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/memory_merge.h"
#include "services/ai/memory/memory_sync.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_memory_auto_merge.db";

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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_auto_merge_32b");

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
                         "(3, 'carol', 'h', 'user')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
                         "(1, '主账本', 3, 'CNY', 1), (2, '副账本', 3, 'CNY', 0)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(1, 3, 'owner'), (2, 3, 'owner')") == 0);
}

static int
mock_embed_fn(const char* text, float** out_vec, size_t* out_dim, void* user_data)
{
    int* mode = (int*)user_data;
    if (mode && *mode == -1) {
        return -1;
    }
    float* v = (float*)calloc(4, sizeof(float));
    assert(v != NULL);
    if (text && (strstr(text, "美股科技") || strstr(text, "纳斯达克"))) {
        v[0] = 0.99f;
        v[1] = 0.10f;
    } else if (text && strstr(text, "房贷")) {
        v[1] = 0.99f;
        v[2] = 0.10f;
    } else {
        v[3] = 1.0f;
    }
    *out_vec = v;
    *out_dim = 4;
    return 0;
}

static void
test_dual_channel_auto_merge(csilk_db_pool_t* pool)
{
    printf("Testing dual-channel clustering & tiered auto-merge...\n");

    int64_t ai_a = 0, ai_b = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       1,
                                       "rule",
                                       "m_ai_a",
                                       "单股风控规则",
                                       "单只股票持仓不超过总资产15%上限",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_a) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       1,
                                       "rule",
                                       "m_ai_b",
                                       "单股风控规则补充",
                                       "单只股票持仓不超过总资产15%上限，严格止损",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_b) == 0);
    assert(mf_ai_memory_repo_add_hits(pool, 3, ai_a, 2) == 0);
    assert(mf_ai_memory_repo_add_hits(pool, 3, ai_b, 4) == 0);

    int64_t usr_anchor = 0, ai_dup_usr = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "preference",
                                       "m_usr_anchor",
                                       "餐饮支付账户",
                                       "平时餐饮消费优先使用招行储蓄卡支付",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &usr_anchor) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "preference",
                                       "m_ai_dup_usr",
                                       "餐饮支付偏好",
                                       "平时餐饮消费优先使用招行储蓄卡支付",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_dup_usr) == 0);
    assert(mf_ai_memory_repo_add_hits(pool, 3, ai_dup_usr, 3) == 0);

    int64_t usr1 = 0, usr2 = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_usr1",
                                       "工作城市",
                                       "目前在上海从事软件开发工作",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &usr1) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_usr2",
                                       "工作城市补充",
                                       "目前在上海从事软件开发工作和架构",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &usr2) == 0);

    int64_t diff_lid = 0, ent1 = 0, ent2 = 0, pinned_ai = 0, locked_ai = 0, perm_fact = 0,
            temp_a = 0, temp_b = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       2,
                                       "rule",
                                       "m_diff_lid",
                                       "单股风控规则",
                                       "单只股票持仓不超过总资产15%上限",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &diff_lid) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_ent1",
                                       "账户别名",
                                       "常用工资卡余额提醒阈值一万元",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ent1) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_ent2",
                                       "账户别名二",
                                       "常用工资卡余额提醒阈值一万元",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ent2) == 0);
    assert(mf_ai_memory_repo_update_link_stale(pool, 3, ent1, true, "account", 10, false, NULL) ==
           0);
    assert(mf_ai_memory_repo_update_link_stale(pool, 3, ent2, true, "account", 11, false, NULL) ==
           0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       1,
                                       "rule",
                                       "m_pinned",
                                       "置顶风控",
                                       "单只股票持仓不超过总资产15%上限",
                                       "ai",
                                       1,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &pinned_ai) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       1,
                                       "rule",
                                       "m_locked",
                                       "锁定风控",
                                       "单只股票持仓不超过总资产15%上限",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       1,
                                       NULL,
                                       0,
                                       &locked_ai) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_perm",
                                       "出差报销",
                                       "出差住宿标准每晚不超过500元",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &perm_fact) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_temp_a",
                                       "出差报销临时",
                                       "出差住宿标准每晚不超过500元",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       "2099-03-01",
                                       0,
                                       &temp_a) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_temp_b",
                                       "出差报销临时二",
                                       "出差住宿标准每晚不超过500元含早餐",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       "2099-06-15",
                                       0,
                                       &temp_b) == 0);

    csilk_json_t* res = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_consolidate(pool, 3, false, &res, &code, msg, sizeof(msg)) == 0);
    assert(res != NULL);
    assert(db_get_int(res, "merged_clusters") == 3);
    assert(db_get_int(res, "merged_archived_count") == 3);
    csilk_json_free(res);

    csilk_json_t* r_a = mf_ai_memory_repo_get(pool, 3, ai_a);
    csilk_json_t* r_b = mf_ai_memory_repo_get(pool, 3, ai_b);
    assert(r_a && strcmp(csilk_json_get_string(r_a, "status"), "archived") == 0);
    assert(strcmp(csilk_json_get_string(r_a, "archive_reason"), "merged_duplicate") == 0);
    assert(db_get_int(r_a, "merged_into_id") == ai_b);
    assert(r_b && strcmp(csilk_json_get_string(r_b, "status"), "active") == 0);
    assert(db_get_int(r_b, "hit_count") == 6);
    csilk_json_free(r_a);
    csilk_json_free(r_b);

    csilk_json_t* r_ua = mf_ai_memory_repo_get(pool, 3, usr_anchor);
    csilk_json_t* r_ad = mf_ai_memory_repo_get(pool, 3, ai_dup_usr);
    assert(r_ua && strcmp(csilk_json_get_string(r_ua, "status"), "active") == 0);
    assert(strcmp(csilk_json_get_string(r_ua, "content"), "平时餐饮消费优先使用招行储蓄卡支付") ==
           0);
    assert(db_get_int(r_ua, "hit_count") == 3);
    assert(r_ad && strcmp(csilk_json_get_string(r_ad, "status"), "archived") == 0);
    assert(db_get_int(r_ad, "merged_into_id") == usr_anchor);
    csilk_json_free(r_ua);
    csilk_json_free(r_ad);

    const int64_t must_stay[7] = {usr1, usr2, diff_lid, ent1, ent2, pinned_ai, locked_ai};
    for (int i = 0; i < 7; i++) {
        csilk_json_t* r = mf_ai_memory_repo_get(pool, 3, must_stay[i]);
        assert(r && strcmp(csilk_json_get_string(r, "status"), "active") == 0);
        csilk_json_free(r);
    }

    csilk_json_t* r_perm = mf_ai_memory_repo_get(pool, 3, perm_fact);
    csilk_json_t* r_ta = mf_ai_memory_repo_get(pool, 3, temp_a);
    csilk_json_t* r_tb = mf_ai_memory_repo_get(pool, 3, temp_b);
    assert(r_perm && strcmp(csilk_json_get_string(r_perm, "status"), "active") == 0);
    assert(r_ta && strcmp(csilk_json_get_string(r_ta, "status"), "archived") == 0);
    assert(r_tb && strcmp(csilk_json_get_string(r_tb, "status"), "active") == 0);
    assert(strcmp(csilk_json_get_string(r_tb, "expires_at"), "2099-06-15") == 0);
    csilk_json_free(r_perm);
    csilk_json_free(r_ta);
    csilk_json_free(r_tb);

    int64_t vec1 = 0, vec2 = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_vec1",
                                       "美股科技配置",
                                       "长期看好美股科技大盘蓝筹增长潜力",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &vec1) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       3,
                                       0,
                                       "fact",
                                       "m_vec2",
                                       "纳斯达克持仓",
                                       "纳斯达克100指数基金占个人权益配置核心",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &vec2) == 0);

    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "https://api.openai.com/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "text-embedding-3-small", 1);
    setenv("MINEFOLIO_AI_PRIVACY_MODE", "quantized", 1);

    int emb_mode = -1;
    ai_embedding_set_test_fn(mock_embed_fn, &emb_mode);
    csilk_json_t* fb_res = NULL;
    assert(mf_memory_usecase_consolidate(pool, 3, false, &fb_res, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(fb_res, "merged_clusters") == 0);
    csilk_json_free(fb_res);

    emb_mode = 0;
    csilk_json_t* vec_res = NULL;
    assert(mf_memory_usecase_consolidate(pool, 3, false, &vec_res, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(vec_res, "merged_clusters") == 1);
    assert(db_get_int(vec_res, "merged_archived_count") == 1);
    csilk_json_free(vec_res);

    csilk_json_t* rv1 = mf_ai_memory_repo_get(pool, 3, vec1);
    csilk_json_t* rv2 = mf_ai_memory_repo_get(pool, 3, vec2);
    assert((rv1 && strcmp(csilk_json_get_string(rv1, "status"), "archived") == 0) ||
           (rv2 && strcmp(csilk_json_get_string(rv2, "status"), "archived") == 0));
    const char* ar = (rv1 && strcmp(csilk_json_get_string(rv1, "status"), "archived") == 0)
                         ? csilk_json_get_string(rv1, "archive_reason")
                         : csilk_json_get_string(rv2, "archive_reason");
    assert(strcmp(ar, "merged_duplicate") == 0);
    if (rv1) {
        csilk_json_free(rv1);
    }
    if (rv2) {
        csilk_json_free(rv2);
    }

    ai_embedding_set_test_fn(NULL, NULL);
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    unsetenv("MINEFOLIO_AI_PRIVACY_MODE");
}

int
main(void)
{
    ai_memory_distill_pool_init();
    ai_memory_sync_init();

    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);
    test_dual_channel_auto_merge(pool);

    ai_memory_distill_pool_shutdown();
    ai_memory_sync_shutdown();
    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("ALL test_ai_memory_auto_merge PASSED\n");
    return 0;
}
