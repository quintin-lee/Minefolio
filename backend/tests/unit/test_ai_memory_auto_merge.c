#include "application/ai/config_provider.h"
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

typedef struct {
    int  calls;
    bool check_multi_member_prompt;
    int  expected_prompt_entries;
} mock_llm_ctx_t;

static int
mock_llm_merge_fn(const char* prompt, char* out_json, size_t out_json_sz, void* user_data)
{
    mock_llm_ctx_t* ctx = (mock_llm_ctx_t*)user_data;
    if (ctx) {
        ctx->calls++;
        if (ctx->check_multi_member_prompt && prompt) {
            for (int i = 1; i <= ctx->expected_prompt_entries; i++) {
                char marker[32];
                snprintf(marker, sizeof(marker), "%d. 标题:", i);
                assert(strstr(prompt, marker) != NULL);
            }
        }
    }
    snprintf(out_json,
             out_json_sz,
             "{\"title\":\"融合后消费预算规则\",\"content\":"
             "\"每月餐饮预算3000元且严格不超支，月底前完成复盘并记录超支原因\"}");
    return 0;
}

static int
count_embed_fn(const char* text, float** out_vec, size_t* out_dim, void* user_data)
{
    int* calls = (int*)user_data;
    if (calls) {
        (*calls)++;
    }
    return mock_embed_fn(text, out_vec, out_dim, NULL);
}

static void
test_llm_merge_reverse_containment_and_privacy(csilk_db_pool_t* pool)
{
    printf("Testing reverse containment, merged_llm, privacy gates & >4KB prompt...\n");

    char cfg_path[256];
    snprintf(cfg_path, sizeof(cfg_path), "/tmp/mf_test_auto_merge_ai_%d.json", (int)getpid());
    FILE* f = fopen(cfg_path, "w");
    assert(f != NULL);
    const char* cfg_json =
        "{\"providers\":[{\"id\":\"openai\",\"name\":\"Test OpenAI\",\"api_key\":\"sk-test-123\","
        "\"base_url\":\"\",\"models\":[\"gpt-4o-mini\"]}],\"default_provider\":\"openai\","
        "\"default_model\":\"gpt-4o-mini\",\"context_size\":20,\"system_prompt\":\"test\"}";
    assert(fwrite(cfg_json, 1, strlen(cfg_json), f) == strlen(cfg_json));
    assert(fclose(f) == 0);

    config_secret_set_test_override("AI_CONFIG", cfg_path);
    ai_config_provider_init(NULL);

    /* Separate user 10 to isolate this test from user 3's items */
    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) VALUES "
                         "(10, 'dave', 'h', 'user')") == 0);

    /* Case A: short primary (higher hit_count) is substring of longer secondary -> must NOT
     * silently drop secondary's extra detail via rule-only; should trigger merged_llm */
    int64_t r_pri = 0, r_sec = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       10,
                                       0,
                                       "rule",
                                       "rev_pri",
                                       "餐饮预算",
                                       "每月餐饮预算3000元",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &r_pri) == 0);
    assert(mf_ai_memory_repo_add_hits(pool, 10, r_pri, 8) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       10,
                                       0,
                                       "rule",
                                       "rev_sec",
                                       "餐饮预算补充条款",
                                       "每月餐饮预算3000元，月底前必须完成复盘并标注超支明细",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &r_sec) == 0);

    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "https://api.openai.com/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "text-embedding-3-small", 1);
    setenv("MINEFOLIO_AI_PRIVACY_MODE", "full", 1);

    mock_llm_ctx_t llm_ctx = {0};
    mf_memory_merge_set_llm_test_fn(mock_llm_merge_fn, &llm_ctx);
    int emb_calls = 0;
    ai_embedding_set_test_fn(count_embed_fn, &emb_calls);

    /* dry_run=true under AI_PRIVACY_FULL previews merged_llm with ZERO LLM calls */
    csilk_json_t* dry_res = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_consolidate(pool, 10, true, &dry_res, &code, msg, sizeof(msg)) == 0);
    assert(llm_ctx.calls == 0);
    assert(db_get_int(dry_res, "merged_clusters") == 1);
    const csilk_json_t* dry_merges = csilk_json_get_array(dry_res, "merges");
    assert(dry_merges && csilk_json_array_size(dry_merges) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(dry_merges, 0), "mode"),
                  "merged_llm") == 0);
    csilk_json_free(dry_res);

    /* AI_PRIVACY_RATIO_ONLY must block cloud embedding endpoint and keep emb_calls unchanged,
     * and must also block cloud LLM synthesis (llm_ctx.calls stays 0) */
    setenv("MINEFOLIO_AI_PRIVACY_MODE", "ratio_only", 1);
    int emb_before_ratio = emb_calls;
    csilk_json_t* ratio_dry = NULL;
    assert(mf_memory_usecase_consolidate(pool, 10, true, &ratio_dry, &code, msg, sizeof(msg)) ==
           0);
    assert(emb_calls == emb_before_ratio);
    assert(llm_ctx.calls == 0);
    csilk_json_free(ratio_dry);

    /* AI_PRIVACY_QUANTIZED allows cloud embedding but MUST block cloud LLM synthesis */
    setenv("MINEFOLIO_AI_PRIVACY_MODE", "quantized", 1);
    int emb_before_q = emb_calls;
    csilk_json_t* q_dry = NULL;
    assert(mf_memory_usecase_consolidate(pool, 10, true, &q_dry, &code, msg, sizeof(msg)) == 0);
    assert(emb_calls > emb_before_q);
    assert(llm_ctx.calls == 0);
    const csilk_json_t* q_merges = csilk_json_get_array(q_dry, "merges");
    assert(q_merges && csilk_json_array_size(q_merges) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(q_merges, 0), "mode"),
                  "merged_duplicate") == 0);
    csilk_json_free(q_dry);

    /* Real consolidate under AI_PRIVACY_FULL executes merged_llm and updates primary_title */
    setenv("MINEFOLIO_AI_PRIVACY_MODE", "full", 1);
    csilk_json_t* real_res = NULL;
    assert(mf_memory_usecase_consolidate(pool, 10, false, &real_res, &code, msg, sizeof(msg)) ==
           0);
    assert(llm_ctx.calls == 1);
    assert(db_get_int(real_res, "merged_clusters") == 1);
    const csilk_json_t* real_merges = csilk_json_get_array(real_res, "merges");
    assert(real_merges && csilk_json_array_size(real_merges) == 1);
    const csilk_json_t* m0 = csilk_json_array_get(real_merges, 0);
    assert(strcmp(csilk_json_get_string(m0, "mode"), "merged_llm") == 0);
    assert(strcmp(csilk_json_get_string(m0, "primary_title"), "融合后消费预算规则") == 0);
    csilk_json_free(real_res);

    csilk_json_t* rp = mf_ai_memory_repo_get(pool, 10, r_pri);
    csilk_json_t* rs = mf_ai_memory_repo_get(pool, 10, r_sec);
    assert(rp && strcmp(csilk_json_get_string(rp, "status"), "active") == 0);
    assert(strcmp(csilk_json_get_string(rp, "title"), "融合后消费预算规则") == 0);
    assert(rs && strcmp(csilk_json_get_string(rs, "status"), "archived") == 0);
    assert(strcmp(csilk_json_get_string(rs, "archive_reason"), "merged_llm") == 0);
    assert(db_get_int(rs, "merged_into_id") == r_pri);
    csilk_json_free(rp);
    csilk_json_free(rs);

    /* Case B: large cluster (>4KB total text) passes ALL 6 items to LLM prompt without truncation */
    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) VALUES "
                         "(11, 'eve', 'h', 'user')") == 0);
    for (int i = 0; i < 6; i++) {
        char pad[820];
        for (size_t j = 0; j + 1 < sizeof(pad); j++) {
            pad[j] = (char)('a' + (((int)j * (i + 3) + i * 5) % 26));
            if (j % 9 == 8) {
                pad[j] = ' ';
            }
        }
        pad[sizeof(pad) - 1] = '\0';
        char    key[32], title[64], content[950];
        int64_t mid = 0;
        snprintf(key, sizeof(key), "big_%d", i);
        snprintf(title, sizeof(title), "美股科技配置第%d条", i + 1);
        snprintf(content, sizeof(content), "纳斯达克指数权重第%d阶段_%s", i + 1, pad);
        assert(mf_ai_memory_repo_upsert_ex(
                   pool, 11, 0, "fact", key, title, content, "ai", 0, 1, "active", 0, NULL, 0, &mid) ==
               0);
    }
    mock_llm_ctx_t big_ctx = {.calls = 0, .check_multi_member_prompt = true, .expected_prompt_entries = 6};
    mf_memory_merge_set_llm_test_fn(mock_llm_merge_fn, &big_ctx);
    csilk_json_t* big_res = NULL;
    assert(mf_memory_usecase_consolidate(pool, 11, false, &big_res, &code, msg, sizeof(msg)) == 0);
    assert(big_ctx.calls == 1);
    assert(db_get_int(big_res, "merged_archived_count") == 5);
    csilk_json_free(big_res);

    mf_memory_merge_set_llm_test_fn(NULL, NULL);
    ai_embedding_set_test_fn(NULL, NULL);
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    unsetenv("MINEFOLIO_AI_PRIVACY_MODE");
    ai_config_provider_shutdown();
    config_secret_set_test_override("AI_CONFIG", NULL);
    unlink(cfg_path);
}

int
main(void)
{
    ai_memory_distill_pool_init();
    ai_memory_sync_init();

    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);
    test_dual_channel_auto_merge(pool);
    test_llm_merge_reverse_containment_and_privacy(pool);

    ai_memory_distill_pool_shutdown();
    ai_memory_sync_shutdown();
    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("ALL test_ai_memory_auto_merge PASSED\n");
    return 0;
}
