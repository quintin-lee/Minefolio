#include "application/ai/memory_usecases.h"
#include "application/insight/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/user_memory.h"
#include "services/ai/memory/vector_store.h"
#include "services/ai/policy/policy.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/registry.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_memory.db";

#include "test_ai_memory_internal.h"

static bool
is_valid_utf8(const char* s)
{
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        if (*p < 0x80) {
            p += 1;
        } else if ((*p & 0xE0) == 0xC0) {
            if ((p[1] & 0xC0) != 0x80) return false;
            p += 2;
        } else if ((*p & 0xF0) == 0xE0) {
            if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return false;
            p += 3;
        } else if ((*p & 0xF8) == 0xF0) {
            if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return false;
            p += 4;
        } else {
            return false;
        }
    }
    return true;
}

static void
test_utf8_safe_truncation(void)
{
    printf("Testing UTF-8 safe truncation in user_memory and memory summary...\n");
    const char* cjk = "中文财务偏好设置与风险控制规则";
    for (size_t sz = 2; sz <= 20; sz++) {
        char buf[32];
        memset(buf, 'X', sizeof(buf));
        ai_user_memory_sanitize_text(cjk, buf, sz);
        assert(strlen(buf) < sz);
        assert(is_valid_utf8(buf));
    }

    /* Huge UTF-8 summary should produce valid JSON string inside ai_memory_build_messages_budgeted */
    char huge_sum[4050];
    size_t off = 0;
    while (off + 3 < sizeof(huge_sum) - 1) {
        memcpy(huge_sum + off, "财", 3);
        off += 3;
    }
    huge_sum[off] = '\0';
    csilk_json_t* msgs = ai_memory_build_messages_budgeted("sys", NULL, "hi", 10, 4096, huge_sum, NULL);
    assert(msgs != NULL && csilk_json_array_size(msgs) >= 2);
    const csilk_json_t* sum_msg = csilk_json_array_get(msgs, 1);
    const char*         sum_txt = csilk_json_get_string(sum_msg, "content");
    assert(sum_txt != NULL && is_valid_utf8(sum_txt));
    assert(strstr(sum_txt, "[摘要结束]") != NULL);
    csilk_json_free(msgs);
    printf("  [OK] UTF-8 safe memory truncation passed\n");
}

static void
test_history_normalization(void)
{
    printf("Testing history role/empty normalization in ai_memory_build_messages_budgeted...\n");

    /* 1. 21-row history sliced by max_history=20 starts at a0 (odd offset): must drop a0 so user goes first */
    csilk_json_t* h21 = csilk_json_array();
    for (int i = 0; i < 21; i++) {
        csilk_json_t* m = csilk_json_object();
        csilk_json_add_string(m, "role", (i % 2 == 0) ? "user" : "assistant");
        char buf[32];
        snprintf(buf, sizeof(buf), "%s#%d", (i % 2 == 0) ? "u" : "a", i / 2);
        csilk_json_add_string(m, "content", buf);
        csilk_json_array_append(h21, m);
    }
    csilk_json_t* out21 = ai_memory_build_messages("Sys", h21, NULL, 20, NULL);
    assert(out21 != NULL);
    /* Sys(0) + 19 alternating messages starting at u#1..u#10 => 20 messages total */
    assert(csilk_json_array_size(out21) == 20);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(out21, 1), "role"), "user") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(out21, 1), "content"), "u#1") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(out21, 19), "role"), "user") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(out21, 19), "content"), "u#10") == 0);
    csilk_json_free(out21);
    csilk_json_free(h21);

    /* 2. Empty assistant messages stripped & consecutive user messages merged */
    csilk_json_t* hpoison = csilk_json_array();
    const struct {
        const char* role;
        const char* content;
    } seq[] = {
        {"assistant", "orphan-start"},
        {"user", "u1"},
        {"assistant", ""},
        {"user", "u2"},
        {"assistant", ""},
        {"user", "u3"},
    };
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        csilk_json_t* m = csilk_json_object();
        csilk_json_add_string(m, "role", seq[i].role);
        csilk_json_add_string(m, "content", seq[i].content);
        csilk_json_array_append(hpoison, m);
    }
    csilk_json_t* out_poison = ai_memory_build_messages("Sys", hpoison, "u4", 20, NULL);
    assert(out_poison != NULL);
    /* Sys(0) + single merged user("u1\n\nu2\n\nu3\n\nu4") => 2 messages */
    assert(csilk_json_array_size(out_poison) == 2);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(out_poison, 1), "role"), "user") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(out_poison, 1), "content"),
                  "u1\n\nu2\n\nu3\n\nu4") == 0);
    csilk_json_free(out_poison);
    csilk_json_free(hpoison);

    printf("  [OK] History normalization passed\n");
}

static void
test_pinned_priority_and_expiry(csilk_db_pool_t* pool)
{
    printf("Testing pinned guaranteed priority and expired memory exclusion...\n");
    int64_t pin_id = 0, exp_id = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       0,
                                       "fact",
                                       "pinned_cpf_fact",
                                       "公积金账户",
                                       "每月双边缴存公积金合计4200元",
                                       "user",
                                       1,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &pin_id) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       0,
                                       "fact",
                                       "expired_promo",
                                       "过期活动",
                                       "过期优惠券提醒不应注入",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       "2020-01-01",
                                       0,
                                       &exp_id) == 0);

    /* Query matches unpinned rule ("房贷") strongly, but max_items=1 MUST still pick pinned item */
    char          buf[2048] = {0};
    csilk_json_t* refs = NULL;
    size_t        len = ai_user_memory_retrieve_prompt(
        pool, 1, 1, "帮我算一下房贷月供", NULL, AI_PRIVACY_FULL, 1, buf, sizeof(buf), &refs);
    assert(len > 0);
    assert(strstr(buf, "公积金合计4200元") != NULL);
    assert(refs && csilk_json_array_size(refs) == 1);
    assert(csilk_json_get_bool(csilk_json_array_get(refs, 0), "pinned") == true);
    csilk_json_free(refs);

    /* Larger max_items still excludes expired memory */
    char buf2[4096] = {0};
    ai_user_memory_retrieve_prompt(
        pool, 1, 1, "过期优惠券提醒", NULL, AI_PRIVACY_FULL, 20, buf2, sizeof(buf2), NULL);
    assert(strstr(buf2, "过期优惠券提醒不应注入") == NULL);

    assert(mf_ai_memory_repo_delete(pool, 1, pin_id) == 0);
    assert(mf_ai_memory_repo_delete(pool, 1, exp_id) == 0);
    printf("  [OK] pinned priority & expiry passed\n");
}

static void
test_ai_update_snapshot_and_lock_protection(csilk_db_pool_t* pool)
{
    printf("Testing AI update snapshot, pinned preservation, and locked/disabled guards...\n");
    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 200, NULL);
    assert(ctx != NULL);

    /* 1. Initial save with pinned=true */
    csilk_json_t* a1 = csilk_json_object();
    csilk_json_add_string(a1, "kind", "preference");
    csilk_json_add_string(a1, "memory_key", "pay_card_pref");
    csilk_json_add_string(a1, "title", "支付偏好");
    csilk_json_add_string(a1, "content", "日常消费优先招商银行卡");
    csilk_json_add_bool(a1, "pinned", true);
    char* o1 = ai_tool_dispatch_parsed(ctx, "save_user_memory", a1);
    csilk_json_free(a1);
    csilk_json_t* j1 = csilk_json_parse(o1);
    free(o1);
    assert(j1 && csilk_json_get_bool(j1, "success"));
    assert(strcmp(csilk_json_get_string(j1, "action"), "created") == 0);
    int64_t mid = db_get_int(j1, "id");
    assert(mid > 0);
    csilk_json_free(j1);

    /* 2. Overwrite without pinned -> action=updated, previous captured, pinned preserved */
    csilk_json_t* a2 = csilk_json_object();
    csilk_json_add_string(a2, "kind", "preference");
    csilk_json_add_string(a2, "memory_key", "pay_card_pref");
    csilk_json_add_string(a2, "title", "支付偏好");
    csilk_json_add_string(a2, "content", "改用微信零钱通");
    char* o2 = ai_tool_dispatch_parsed(ctx, "save_user_memory", a2);
    csilk_json_free(a2);
    csilk_json_t* j2 = csilk_json_parse(o2);
    free(o2);
    assert(j2 && csilk_json_get_bool(j2, "success"));
    assert(strcmp(csilk_json_get_string(j2, "action"), "updated") == 0);
    assert(db_get_int(j2, "pinned") == 1);
    const csilk_json_t* prev = csilk_json_get(j2, "previous");
    assert(prev && strcmp(csilk_json_get_string(prev, "content"), "日常消费优先招商银行卡") == 0);
    csilk_json_free(j2);

    /* 3. Lock memory -> AI overwrite rejected */
    assert(mf_ai_memory_repo_update_ex(
               pool, 1, mid, -1, NULL, NULL, NULL, -1, -1, 1, NULL, NULL, false) == 0);
    csilk_json_t* a3 = csilk_json_object();
    csilk_json_add_string(a3, "kind", "preference");
    csilk_json_add_string(a3, "memory_key", "pay_card_pref");
    csilk_json_add_string(a3, "content", "强行改写");
    char* o3 = ai_tool_dispatch_parsed(ctx, "save_user_memory", a3);
    csilk_json_free(a3);
    csilk_json_t* j3 = csilk_json_parse(o3);
    free(o3);
    assert(j3 && csilk_json_get_string(j3, "error") != NULL);
    csilk_json_free(j3);

    /* 4. Unlock + disable -> AI cannot resurrect disabled memory */
    assert(mf_ai_memory_repo_update_ex(
               pool, 1, mid, -1, NULL, NULL, NULL, -1, 0, 0, NULL, NULL, false) == 0);
    csilk_json_t* a4 = csilk_json_object();
    csilk_json_add_string(a4, "kind", "preference");
    csilk_json_add_string(a4, "memory_key", "pay_card_pref");
    csilk_json_add_string(a4, "content", "尝试复活");
    char* o4 = ai_tool_dispatch_parsed(ctx, "save_user_memory", a4);
    csilk_json_free(a4);
    csilk_json_t* j4 = csilk_json_parse(o4);
    free(o4);
    assert(j4 && csilk_json_get_string(j4, "error") != NULL);
    csilk_json_free(j4);

    assert(mf_ai_memory_repo_delete(pool, 1, mid) == 0);
    ai_tool_context_free(ctx);
    printf("  [OK] AI update snapshot & lock/disabled protection passed\n");
}

static void
test_overlong_title_and_key_sanitization(csilk_db_pool_t* pool)
{
    printf("Testing overlong title+key sanitization (no stack overflow, compact fallback)...\n");

    /* title+key > 256 chars each so the full line would exceed sizeof(line) = 512 */
    char long_title[512] = {0};
    char long_key[512] = {0};
    for (int i = 0; i < 500; i++) {
        long_title[i] = 'T';
        long_key[i] = 'K';
    }
    long_title[500] = 0;
    long_key[500] = 0;

    /* Upsert a memory with an overlong title and key */
    int64_t mid = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       0,
                                       "fact",
                                       long_key,
                                       long_title,
                                       "overlong content",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &mid) == 0);

    /* Retrieve with a small max_body so compact fallback kicks in */
    char          buf[512] = {0};
    csilk_json_t* refs = NULL;
    size_t        len = ai_user_memory_retrieve_prompt(pool,
                                             1,
                                             1,
                                             "query", /* matches nothing */
                                             NULL,
                                             AI_PRIVACY_FULL,
                                             1, /* max_items=1 to focus on the one entry */
                                             buf,
                                             sizeof(buf),
                                             &refs);
    /* The function should not crash and should return a valid (possibly compact) prompt */
    assert(len < sizeof(buf)); /* no overflow */
    if (refs) {
        assert(csilk_json_array_size(refs) >= 0);
        csilk_json_free(refs);
    }

    assert(mf_ai_memory_repo_delete(pool, 1, mid) == 0);
    printf("  [OK] overlong title+key sanitization passed\n");
}

static void
test_ratio_only_privacy_and_tool_acl(csilk_db_pool_t* pool)
{
    printf("Testing RATIO_ONLY memory tool scrubbing, embedding guard, and ledger ACL...\n");
    ai_tool_context_t* alice_ro = ai_tool_context_create(pool, 1, 201, NULL);
    csilk_json_add_string(alice_ro->metadata, "privacy_mode", "ratio_only");

    csilk_json_t* sa = csilk_json_object();
    csilk_json_add_string(sa, "kind", "fact");
    csilk_json_add_string(sa, "memory_key", "cash_reserve_fact");
    csilk_json_add_string(sa, "title", "现金储备");
    csilk_json_add_string(sa, "content", "备用金目标 50000 元，占总资产 20%");
    char* so = ai_tool_dispatch_parsed(alice_ro, "save_user_memory", sa);
    csilk_json_free(sa);
    assert(so != NULL);
    assert(strstr(so, "50000") == NULL);
    assert(strstr(so, "20%") != NULL);
    csilk_json_t* sj = csilk_json_parse(so);
    free(so);
    int64_t mid = db_get_int(sj, "id");
    csilk_json_free(sj);

    csilk_json_t* la = csilk_json_object();
    char*         lo = ai_tool_dispatch_parsed(alice_ro, "list_user_memories", la);
    csilk_json_free(la);
    assert(lo != NULL);
    assert(strstr(lo, "50000") == NULL);
    free(lo);

    /* Cloud vs Local embedding privacy guard */
    ai_embedding_endpoint_t cloud_ep = {.base_url = "https://api.openai.com/v1",
                                        .model = "text-embedding-3-small",
                                        .is_local = false,
                                        .configured = true};
    ai_embedding_endpoint_t local_ep = {.base_url = "http://127.0.0.1:11434/v1",
                                        .model = "bge-m3",
                                        .is_local = true,
                                        .configured = true};
    assert(ai_embedding_allowed_for_privacy(AI_PRIVACY_RATIO_ONLY, &cloud_ep) == false);
    assert(ai_embedding_allowed_for_privacy(AI_PRIVACY_RATIO_ONLY, &local_ep) == true);
    assert(ai_embedding_allowed_for_privacy(AI_PRIVACY_FULL, &cloud_ep) == true);

    /* Explicit provider->driver overrides custom provider ID heuristics while preserving
     * fail-closed SSRF/privacy checks when base_url is public */
    assert(ai_embedding_is_local_endpoint_ex(NULL, "custom-id", "ollama") == true);
    assert(ai_embedding_is_local_endpoint_ex(NULL, "custom-id", "openai") == false);
    assert(ai_embedding_is_local_endpoint_ex("https://ollama.example.com/v1", "custom-id", "ollama") ==
           false);

    ai_provider_t custom_ollama = {0};
    snprintf(custom_ollama.id, sizeof(custom_ollama.id), "my-local-llm");
    snprintf(custom_ollama.driver, sizeof(custom_ollama.driver), "ollama");
    ai_vector_config_t vcfg_local = {0};
    snprintf(vcfg_local.embedding_provider, sizeof(vcfg_local.embedding_provider), "my-local-llm");
    ai_config_t cfg_custom = {0};
    cfg_custom.providers = &custom_ollama;
    cfg_custom.provider_count = 1;
    ai_embedding_endpoint_t resolved_local = {0};
    ai_embedding_resolve_endpoint(&cfg_custom, &vcfg_local, &resolved_local);
    assert(strcmp(resolved_local.driver, "ollama") == 0);
    assert(strcmp(resolved_local.base_url, "http://localhost:11434/v1") == 0);
    assert(resolved_local.is_local == true);
    assert(ai_embedding_allowed_for_privacy(AI_PRIVACY_RATIO_ONLY, &resolved_local) == true);

    snprintf(custom_ollama.base_url, sizeof(custom_ollama.base_url), "https://ollama.example.com/v1");
    ai_embedding_endpoint_t resolved_pub = {0};
    ai_embedding_resolve_endpoint(&cfg_custom, &vcfg_local, &resolved_pub);
    assert(strcmp(resolved_pub.driver, "ollama") == 0);
    assert(resolved_pub.is_local == false);
    assert(ai_embedding_allowed_for_privacy(AI_PRIVACY_RATIO_ONLY, &resolved_pub) == false);

    /* Bob (user 2) cannot write into Alice's ledger (ledger_id=1) */
    ai_tool_context_t* bob_ctx = ai_tool_context_create(pool, 2, 202, NULL);
    csilk_json_t*      ba = csilk_json_object();
    csilk_json_add_string(ba, "kind", "rule");
    csilk_json_add_number(ba, "ledger_id", 1);
    csilk_json_add_string(ba, "content", "越权写入测试");
    char* bo = ai_tool_dispatch_parsed(bob_ctx, "save_user_memory", ba);
    csilk_json_free(ba);
    assert(bo != NULL && strstr(bo, "Forbidden") != NULL);
    free(bo);

    assert(mf_ai_memory_repo_delete(pool, 1, mid) == 0);
    ai_tool_context_free(bob_ctx);
    ai_tool_context_free(alice_ro);
    printf("  [OK] RATIO_ONLY privacy & ledger ACL passed\n");
}

/* Mock embedding & mock Qdrant store for deterministic hybrid/outbox/dedup tests */
typedef struct {
    bool    used;
    int64_t id;
    int64_t user_id;
    int64_t ledger_id;
    char    kind[24];
    char    memory_key[80];
    char    status[24];
    float   vec[4];
} mock_vec_pt_t;

static mock_vec_pt_t s_mock_pts[32];
static bool          s_mock_fail = false;
static int64_t       s_last_search_uid = 0;
static int64_t       s_last_search_lid = -1;

static int
mock_embed_fn(const char* text, float** out_vec, size_t* out_dim, void* ud)
{
    (void)ud;
    if (s_mock_fail) {
        return -1;
    }
    float* v = (float*)calloc(4, sizeof(float));
    if (!v) {
        return -1;
    }
    if (text && (strstr(text, "保守") || strstr(text, "单股") || strstr(text, "单只股票") ||
                 strstr(text, "纳指") || strstr(text, "ETF") || strstr(text, "加仓"))) {
        v[0] = 1.0f;
    } else if (text && (strstr(text, "餐饮") || strstr(text, "午饭"))) {
        v[1] = 1.0f;
    } else if (text && (strstr(text, "房贷") || strstr(text, "月供"))) {
        v[2] = 1.0f;
    } else {
        v[3] = 1.0f;
    }
    *out_vec = v;
    *out_dim = 4;
    return 0;
}

static int
mock_vec_health(const ai_vector_config_t* cfg, char* err, size_t sz)
{
    (void)cfg;
    if (s_mock_fail) {
        snprintf(err, sz, "mock qdrant down");
        return -1;
    }
    return 0;
}

static int
mock_vec_ensure(const ai_vector_config_t* cfg, size_t dim, char* err, size_t sz)
{
    (void)cfg;
    (void)dim;
    (void)err;
    (void)sz;
    return s_mock_fail ? -1 : 0;
}

static int
mock_vec_upsert(const ai_vector_config_t* cfg,
                int64_t                   pid,
                const float*              vec,
                size_t                    dim,
                const csilk_json_t*       payload,
                char*                     err,
                size_t                    sz)
{
    (void)cfg;
    (void)err;
    (void)sz;
    if (s_mock_fail || dim != 4) {
        return -1;
    }
    int slot = -1;
    for (int i = 0; i < 32; i++) {
        if (s_mock_pts[i].used && s_mock_pts[i].id == pid) {
            slot = i;
            break;
        }
        if (!s_mock_pts[i].used && slot < 0) {
            slot = i;
        }
    }
    if (slot < 0) {
        return -1;
    }
    s_mock_pts[slot].used = true;
    s_mock_pts[slot].id = pid;
    s_mock_pts[slot].user_id = payload ? db_get_int(payload, "user_id") : 0;
    s_mock_pts[slot].ledger_id = payload ? db_get_int(payload, "ledger_id") : 0;
    const char* k = payload ? csilk_json_get_string(payload, "kind") : "fact";
    const char* mk = payload ? csilk_json_get_string(payload, "memory_key") : "";
    const char* st = payload ? csilk_json_get_string(payload, "status") : "active";
    snprintf(s_mock_pts[slot].kind, sizeof(s_mock_pts[slot].kind), "%s", k ? k : "fact");
    snprintf(s_mock_pts[slot].memory_key,
             sizeof(s_mock_pts[slot].memory_key),
             "%s",
             mk ? mk : "");
    snprintf(s_mock_pts[slot].status, sizeof(s_mock_pts[slot].status), "%s", st ? st : "active");
    memcpy(s_mock_pts[slot].vec, vec, sizeof(float) * 4);
    return 0;
}

static int
mock_vec_delete(const ai_vector_config_t* cfg, int64_t pid, char* err, size_t sz)
{
    (void)cfg;
    (void)err;
    (void)sz;
    if (s_mock_fail) {
        return -1;
    }
    for (int i = 0; i < 32; i++) {
        if (s_mock_pts[i].used && s_mock_pts[i].id == pid) {
            s_mock_pts[i].used = false;
        }
    }
    return 0;
}

static int
mock_vec_delete_user(const ai_vector_config_t* cfg, int64_t uid, char* err, size_t sz)
{
    (void)cfg;
    (void)err;
    (void)sz;
    for (int i = 0; i < 32; i++) {
        if (s_mock_pts[i].used && s_mock_pts[i].user_id == uid) {
            s_mock_pts[i].used = false;
        }
    }
    return 0;
}

static int
mock_vec_search(const ai_vector_config_t* cfg,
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
    (void)err;
    (void)sz;
    *out_cnt = 0;
    s_last_search_uid = uid;
    s_last_search_lid = lid;
    if (s_mock_fail || dim != 4) {
        return -1;
    }
    size_t c = 0;
    for (int i = 0; i < 32 && c < max_hits && (int)c < limit; i++) {
        if (!s_mock_pts[i].used || s_mock_pts[i].user_id != uid ||
            strcmp(s_mock_pts[i].status, "active") != 0) {
            continue;
        }
        if (lid > 0 && s_mock_pts[i].ledger_id != 0 && s_mock_pts[i].ledger_id != lid) {
            continue;
        }
        float dot = 0.0f;
        for (int d = 0; d < 4; d++) {
            dot += vec[d] * s_mock_pts[i].vec[d];
        }
        if (dot >= min_score) {
            memset(&out_hits[c], 0, sizeof(out_hits[c]));
            out_hits[c].id = s_mock_pts[i].id;
            out_hits[c].score = dot;
            out_hits[c].ledger_id = s_mock_pts[i].ledger_id;
            snprintf(out_hits[c].kind, sizeof(out_hits[c].kind), "%s", s_mock_pts[i].kind);
            snprintf(out_hits[c].memory_key,
                     sizeof(out_hits[c].memory_key),
                     "%s",
                     s_mock_pts[i].memory_key);
            c++;
        }
    }
    *out_cnt = c;
    return 0;
}

static const mf_vector_store_ops_t s_mock_vec_ops = {
    .health_check = mock_vec_health,
    .ensure_collection = mock_vec_ensure,
    .upsert_point = mock_vec_upsert,
    .delete_point = mock_vec_delete,
    .delete_by_user = mock_vec_delete_user,
    .search_filtered = mock_vec_search,
};

static void
test_vector_outbox_hybrid_and_dedup(csilk_db_pool_t* pool)
{
    printf("Testing Qdrant mock + Outbox sync + RRF hybrid recall + semantic dedup + fallback...\n");
    memset(s_mock_pts, 0, sizeof(s_mock_pts));
    s_mock_fail = false;

    setenv("MINEFOLIO_VECTOR_DRIVER", "qdrant", 1);
    setenv("MINEFOLIO_VECTOR_ENDPOINT", "http://127.0.0.1:6333", 1);
    setenv("MINEFOLIO_EMBEDDING_BASE_URL", "http://127.0.0.1:11434/v1", 1);
    setenv("MINEFOLIO_EMBEDDING_MODEL", "bge-m3", 1);
    ai_embedding_set_test_fn(mock_embed_fn, NULL);
    mf_vector_store_set_mock(&s_mock_vec_ops);

    /* 1. Save via usecase -> enqueue outbox -> sync synchronously */
    mf_memory_save_cmd_t cmd = {
        .user_id = 1,
        .ledger_id = 0,
        .kind = "rule",
        .memory_key = "position_cap_rule",
        .title = "仓位红线",
        .content = "保守型，单股不超10%",
        .source = "user",
        .pinned = 0,
        .enabled = 1,
        .locked = 0,
    };
    csilk_json_t* saved = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_save(pool, &cmd, &saved, &code, msg, sizeof(msg)) == 0);
    int64_t rule_id = db_get_int(saved, "id");
    assert(rule_id > 0);
    csilk_json_free(saved);

    int processed = ai_memory_sync_process_pending_sync(pool);
    assert(processed >= 1);

    int64_t active_cnt = 0, idx_cnt = 0, pend_cnt = 0;
    assert(mf_ai_memory_repo_vector_stats(pool, 1, &active_cnt, &idx_cnt, &pend_cnt) == 0);
    assert(idx_cnt >= 1 && pend_cnt == 0);

    /* 2. Cross-word semantic recall: "这笔纳指 ETF 适合加仓吗" has 0 lexical overlap with "保守型，单股不超10%" */
    char          rbuf[2048] = {0};
    csilk_json_t* refs = NULL;
    size_t        rlen = ai_user_memory_retrieve_prompt(pool,
                                               1,
                                               1,
                                               "这笔纳指 ETF 适合加仓吗",
                                               NULL,
                                               AI_PRIVACY_FULL,
                                               6,
                                               rbuf,
                                               sizeof(rbuf),
                                               &refs);
    assert(rlen > 0);
    assert(s_last_search_uid == 1 && s_last_search_lid == 1);
    assert(strstr(rbuf, "保守型，单股不超10%") != NULL);
    bool found_vec_ref = false;
    for (size_t i = 0; refs && i < csilk_json_array_size(refs); i++) {
        const csilk_json_t* it = csilk_json_array_get(refs, i);
        const char*         mk = csilk_json_get_string(it, "memory_key");
        const char*         mm = csilk_json_get_string(it, "match_mode");
        if (mk && strcmp(mk, "position_cap_rule") == 0 && mm &&
            (strcmp(mm, "hybrid") == 0 || strcmp(mm, "vector") == 0)) {
            found_vec_ref = true;
            break;
        }
    }
    assert(found_vec_ref);
    csilk_json_free(refs);

    /* 3. AI semantic dedup: saving equivalent rule without key merges into position_cap_rule */
    mf_memory_save_cmd_t dup_cmd = {
        .user_id = 1,
        .ledger_id = 0,
        .kind = "rule",
        .memory_key = NULL,
        .title = "风控要求",
        .content = "保守风格，单只股票仓位不超10%",
        .source = "ai",
        .pinned = -1,
        .enabled = 1,
        .locked = 0,
    };
    csilk_json_t* dsaved = NULL;
    assert(mf_memory_usecase_save(pool, &dup_cmd, &dsaved, &code, msg, sizeof(msg)) == 0);
    assert(db_get_int(dsaved, "id") == rule_id);
    assert(strcmp(csilk_json_get_string(dsaved, "action"), "updated") == 0);
    assert(csilk_json_get_bool(dsaved, "dedup_merged") == true);
    csilk_json_free(dsaved);
    (void)ai_memory_sync_process_pending_sync(pool);

    /* 4. Graceful lexical fallback when Qdrant/Embedding fails */
    s_mock_fail = true;
    char fbuf[2048] = {0};
    assert(ai_user_memory_retrieve_prompt(
               pool, 1, 1, "房贷月供", NULL, AI_PRIVACY_FULL, 3, fbuf, sizeof(fbuf), NULL) > 0);
    assert(strstr(fbuf, "商业房贷利率 3.2%") != NULL);

    /* Cleanup */
    s_mock_fail = false;
    assert(mf_memory_usecase_delete(pool, 1, rule_id, &code, msg, sizeof(msg)) == 0);
    (void)ai_memory_sync_process_pending_sync(pool);
    ai_embedding_set_test_fn(NULL, NULL);
    mf_vector_store_set_mock(NULL);
    unsetenv("MINEFOLIO_VECTOR_DRIVER");
    unsetenv("MINEFOLIO_VECTOR_ENDPOINT");
    unsetenv("MINEFOLIO_EMBEDDING_BASE_URL");
    unsetenv("MINEFOLIO_EMBEDDING_MODEL");
    printf("  [OK] Qdrant mock, Outbox sync, RRF recall, dedup & fallback passed\n");
}

int
main(void)
{
    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);

    test_memory_repo_and_prompt_sanitization(pool);
    test_memory_tools(pool);
    test_budgets_and_insight_linkage(pool);
    test_budgeted_history_and_topk_memory(pool);
    test_utf8_safe_truncation();
    test_history_normalization();
    test_pinned_priority_and_expiry(pool);
    test_ai_update_snapshot_and_lock_protection(pool);
    test_overlong_title_and_key_sanitization(pool);
    test_ratio_only_privacy_and_tool_acl(pool);
    test_vector_outbox_hybrid_and_dedup(pool);

    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("All test_ai_memory assertions passed!\n");
    return 0;
}
