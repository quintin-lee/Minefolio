#include "services/ai/memory/memory_merge.h"
#include "application/ai/config_provider.h"
#include "application/ai/memory_usecases.h"
#include "common/ai_config.h"
#include "common/db.h"
#include "common/http_safety.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_distill_internal.h"
#include "services/ai/memory/memory_ranker.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/user_memory.h"
#include "services/ai/model/provider.h"
#include "services/ai/tools/mask.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MERGE_MAX_ITEMS 128
#define MERGE_MAX_CLUSTERS_PER_RUN 10
#define MERGE_VEC_COS_THRESHOLD 0.88f
#define MERGE_LEX_CLUSTER_THRESHOLD 0.75
#define MERGE_LEX_RULE_ONLY_THRESHOLD 0.88

typedef struct {
    int64_t id;
    int64_t ledger_id;
    int64_t linked_entity_id;
    int64_t hit_count;
    bool    is_user;
    bool    has_expiry;
    char    kind[16];
    char    entity_type[24];
    char    expires_at[32];
    char    updated_at[32];
    char    title[200];
    char    content[960];
    char    embed_text[1200];
} merge_item_t;

static bool
same_bucket(const merge_item_t* a, const merge_item_t* b)
{
    return a->ledger_id == b->ledger_id && a->has_expiry == b->has_expiry &&
           a->linked_entity_id == b->linked_entity_id && strcmp(a->kind, b->kind) == 0 &&
           strcmp(a->entity_type, b->entity_type) == 0;
}

static double
cosine_sim(const float* a, const float* b, size_t dim)
{
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (size_t i = 0; i < dim; i++) {
        dot += (double)a[i] * (double)b[i];
        na += (double)a[i] * (double)a[i];
        nb += (double)b[i] * (double)b[i];
    }
    double denom = sqrt(na) * sqrt(nb);
    return (denom > 1e-12) ? (dot / denom) : 0.0;
}

static int
uf_find(int* parent, int x)
{
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}

static void
uf_union(int* parent, int a, int b)
{
    int ra = uf_find(parent, a);
    int rb = uf_find(parent, b);
    if (ra != rb) {
        parent[rb] = ra;
    }
}

static bool
is_better_primary(const merge_item_t* cand, const merge_item_t* cur)
{
    if (cand->is_user != cur->is_user) {
        return cand->is_user;
    }
    if (cand->hit_count != cur->hit_count) {
        return cand->hit_count > cur->hit_count;
    }
    size_t clen = strlen(cand->content);
    size_t klen = strlen(cur->content);
    if (clen != klen) {
        return clen > klen;
    }
    int cmp = strcmp(cand->updated_at, cur->updated_at);
    if (cmp != 0) {
        return cmp > 0;
    }
    return cand->id < cur->id;
}

static mf_memory_merge_llm_test_fn_t s_llm_test_fn = NULL;
static void*                         s_llm_test_ud = NULL;

void
mf_memory_merge_set_llm_test_fn(mf_memory_merge_llm_test_fn_t fn, void* user_data)
{
    s_llm_test_fn = fn;
    s_llm_test_ud = user_data;
}

static bool
cluster_is_rule_only(const merge_item_t* items, const int* members, int mcnt, int primary_idx)
{
    if (items[primary_idx].is_user) {
        return true;
    }
    const char* pc = items[primary_idx].content;
    for (int i = 0; i < mcnt; i++) {
        int idx = members[i];
        if (idx == primary_idx) {
            continue;
        }
        const char* sc = items[idx].content;
        bool        contained = (strstr(pc, sc) != NULL);
        if (!contained &&
            ai_memory_lexical_overlap(items[primary_idx].embed_text, items[idx].embed_text) <
                MERGE_LEX_RULE_ONLY_THRESHOLD) {
            return false;
        }
    }
    return true;
}

static bool
resolve_llm_for_merge(char*  dname,
                      size_t dname_sz,
                      char*  api_key,
                      size_t key_sz,
                      char*  base_url,
                      size_t url_sz,
                      char*  model,
                      size_t model_sz)
{
    ai_config_t*      cfg = ai_config_acquire();
    ai_provider_t*    prov = cfg ? ai_config_default_provider(cfg) : NULL;
    ai_privacy_mode_t pm =
        ai_privacy_mode_effective(ai_privacy_mode_from_env(),
                                  ai_privacy_mode_parse(cfg ? cfg->privacy_mode : NULL),
                                  AI_PRIVACY_FULL);
    if (!prov) {
        if (cfg) {
            ai_config_release(cfg);
        }
        return false;
    }
    const char* resolved_drv = ai_model_resolve_driver(prov->id, prov->base_url);
    bool        is_ollama = (strcmp(resolved_drv, "ollama") == 0);
    bool        is_local_ollama =
        is_ollama && (!prov->base_url[0] || ai_embedding_is_local_endpoint(prov->base_url, NULL));
    if (pm != AI_PRIVACY_FULL && !is_local_ollama) {
        ai_config_release(cfg);
        return false;
    }
    bool has_key = (ai_provider_resolve_api_key(prov, api_key, key_sz) == 0);
    bool url_ok =
        !prov->base_url[0] ||
        (mf_http_validate_and_resolve_url(
             prov->base_url, 512, ai_provider_allow_local(resolved_drv), false, NULL, 0) == 0);
    if ((!has_key && !is_ollama) || !url_ok) {
        explicit_bzero(api_key, key_sz);
        ai_config_release(cfg);
        return false;
    }
    snprintf(dname, dname_sz, "%s", resolved_drv);
    snprintf(base_url, url_sz, "%s", prov->base_url[0] ? prov->base_url : "");
    snprintf(model,
             model_sz,
             "%s",
             cfg->default_model[0]
                 ? cfg->default_model
                 : ((prov->models && prov->model_count > 0 && prov->models[0]) ? prov->models[0]
                                                                               : "gpt-4o-mini"));
    ai_config_release(cfg);
    return true;
}

static bool
parse_merged_json(const char* raw, char* out_title, size_t t_sz, char* out_content, size_t c_sz)
{
    if (!raw || !raw[0]) {
        return false;
    }
    const char* lb = strchr(raw, '{');
    const char* rb = strrchr(raw, '}');
    if (!lb || !rb || rb <= lb) {
        return false;
    }
    size_t len = (size_t)(rb - lb + 1);
    if (len > 4096) {
        return false;
    }
    char* slice = (char*)malloc(len + 1);
    if (!slice) {
        return false;
    }
    memcpy(slice, lb, len);
    slice[len] = '\0';
    csilk_json_t* obj = csilk_json_parse(slice);
    free(slice);
    if (!obj || !csilk_json_is_object(obj)) {
        if (obj) {
            csilk_json_free(obj);
        }
        return false;
    }
    const char* t = csilk_json_get_string(obj, "title");
    const char* c = csilk_json_get_string(obj, "content");
    if (!c || !c[0]) {
        csilk_json_free(obj);
        return false;
    }
    char clean_t[200], clean_c[960];
    ai_user_memory_sanitize_text(t ? t : "", clean_t, sizeof(clean_t));
    ai_user_memory_sanitize_text(c, clean_c, sizeof(clean_c));
    csilk_json_free(obj);
    if (!clean_c[0]) {
        return false;
    }
    mf_memory_distill_utf8_copy_safe(out_title, t_sz, clean_t, t_sz - 1);
    mf_memory_distill_utf8_copy_safe(out_content, c_sz, clean_c, c_sz - 1);
    return out_content[0] != '\0';
}

static bool
try_llm_synthesize(const merge_item_t* items,
                   const int*          members,
                   int                 mcnt,
                   char*               out_title,
                   size_t              t_sz,
                   char*               out_content,
                   size_t              c_sz)
{
    char dname[16] = {0}, api_key[512] = {0}, base_url[512] = {0}, model[128] = {0};
    if (!resolve_llm_for_merge(dname,
                               sizeof(dname),
                               api_key,
                               sizeof(api_key),
                               base_url,
                               sizeof(base_url),
                               model,
                               sizeof(model))) {
        return false;
    }
    size_t need = 128;
    for (int i = 0; i < mcnt; i++) {
        const merge_item_t* it = &items[members[i]];
        need += strlen(it->title) + strlen(it->content) + 48;
    }
    if (need > 262144) {
        explicit_bzero(api_key, sizeof(api_key));
        return false;
    }
    char* prompt = (char*)malloc(need);
    if (!prompt) {
        explicit_bzero(api_key, sizeof(api_key));
        return false;
    }
    int w = snprintf(prompt, need, "请将以下同一主题的长期财务记忆合并为一条精炼记忆：\n");
    if (w < 0 || (size_t)w >= need) {
        free(prompt);
        explicit_bzero(api_key, sizeof(api_key));
        return false;
    }
    size_t off = (size_t)w;
    for (int i = 0; i < mcnt; i++) {
        const merge_item_t* it = &items[members[i]];
        w = snprintf(prompt + off,
                     need - off,
                     "%d. 标题:%s | 内容:%s\n",
                     i + 1,
                     it->title,
                     it->content);
        if (w < 0 || (size_t)w >= (need - off)) {
            free(prompt);
            explicit_bzero(api_key, sizeof(api_key));
            return false;
        }
        off += (size_t)w;
    }
    ai_mask_pii_text(prompt, prompt, off + 1);

    if (s_llm_test_fn) {
        char mock_resp[4096] = {0};
        int  trc = s_llm_test_fn(prompt, mock_resp, sizeof(mock_resp), s_llm_test_ud);
        free(prompt);
        explicit_bzero(api_key, sizeof(api_key));
        return (trc == 0 && mock_resp[0] &&
                parse_merged_json(mock_resp, out_title, t_sz, out_content, c_sz));
    }

    csilk_ai_t* inst = csilk_ai_new(dname, api_key, base_url[0] ? base_url : NULL);
    explicit_bzero(api_key, sizeof(api_key));
    if (!inst) {
        free(prompt);
        return false;
    }
    csilk_ai_message_t msgs[2] = {
        {.role = "system",
         .content = "你是个人财务长期记忆整理助手。请把多条相似记忆融合成一条，保留所有关键数字、规"
                    "则与实体，"
                    "去除重复表述。仅输出纯 JSON "
                    "对象：{\"title\":\"<=30字标题\",\"content\":\"<=200字正文\"}。"},
        {.role = "user",   .content = prompt                                                  },
    };
    csilk_ai_chat_request_t req = {
        .model = model,
        .messages = msgs,
        .message_count = 2,
        .temperature = 0.1,
        .max_tokens = (strcmp(dname, "openai") == 0) ? 0 : 512,
        .stream = 0,
        .timeout_ms = 30000,
    };
    csilk_ai_chat_response_t res = {0};
    bool ok = (csilk_ai_chat(inst, &req, &res) == 0 && res.content && res.content[0] &&
               parse_merged_json(res.content, out_title, t_sz, out_content, c_sz));
    csilk_ai_chat_response_free(&res);
    csilk_ai_free(inst);
    free(prompt);
    return ok;
}

static int
cluster_bucket_vector_or_lexical(merge_item_t*                  items,
                                 const int*                     bidx,
                                 int                            bcnt,
                                 const ai_embedding_endpoint_t* ep,
                                 bool                           use_vec,
                                 int*                           uf_parent)
{
    float** vecs = NULL;
    size_t  dim = 0;
    if (use_vec && ep && bcnt >= 2) {
        const char* texts[MERGE_MAX_ITEMS];
        for (int i = 0; i < bcnt; i++) {
            texts[i] = items[bidx[i]].embed_text;
        }
        char err[128] = {0};
        if (ai_embedding_generate_batch(
                ep, texts, (size_t)bcnt, "passage", 10000, &vecs, &dim, err, sizeof(err)) != 0 ||
            !vecs || dim == 0) {
            if (vecs) {
                for (int i = 0; i < bcnt; i++) {
                    free(vecs[i]);
                }
                free(vecs);
                vecs = NULL;
            }
        }
    }

    for (int i = 0; i < bcnt; i++) {
        for (int j = i + 1; j < bcnt; j++) {
            bool sim = false;
            if (vecs) {
                sim = (cosine_sim(vecs[i], vecs[j], dim) >= (double)MERGE_VEC_COS_THRESHOLD);
            } else {
                sim = (ai_memory_lexical_overlap(items[bidx[i]].embed_text,
                                                 items[bidx[j]].embed_text) >=
                       MERGE_LEX_CLUSTER_THRESHOLD);
            }
            if (sim) {
                uf_union(uf_parent, bidx[i], bidx[j]);
            }
        }
    }

    if (vecs) {
        for (int i = 0; i < bcnt; i++) {
            free(vecs[i]);
        }
        free(vecs);
    }
    return 0;
}

static int
commit_cluster_merge(void*               pool,
                     int64_t             user_id,
                     const merge_item_t* items,
                     const int*          members,
                     int                 mcnt,
                     int                 primary_idx,
                     const char*         mode,
                     const char*         new_title,
                     const char*         new_content,
                     const char*         best_exp)
{
    int64_t          primary_id = items[primary_idx].id;
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    db_tx_scope_t    scope;
    if (db_tx_scope_begin(db, "memory_auto_merge", &scope) != 0) {
        return -1;
    }

    csilk_json_t* pri_row = mf_ai_memory_repo_get(pool, user_id, primary_id);
    bool          pri_active =
        (pri_row && csilk_json_get_string(pri_row, "status") &&
         strcmp(csilk_json_get_string(pri_row, "status"), "active") == 0);
    if (pri_row) {
        csilk_json_free(pri_row);
    }
    if (!pri_active) {
        db_tx_scope_rollback(db, &scope);
        return -1;
    }

    bool    sec_active[MERGE_MAX_ITEMS] = {false};
    int64_t delta_hits = 0;
    for (int i = 0; i < mcnt; i++) {
        int idx = members[i];
        if (idx == primary_idx) {
            continue;
        }
        csilk_json_t* srow = mf_ai_memory_repo_get(pool, user_id, items[idx].id);
        sec_active[i] = (srow && csilk_json_get_string(srow, "status") &&
                         strcmp(csilk_json_get_string(srow, "status"), "active") == 0);
        if (srow) {
            csilk_json_free(srow);
        }
        if (sec_active[i] && items[idx].hit_count > 0) {
            delta_hits += items[idx].hit_count;
        }
    }
    if (delta_hits > 0 && mf_ai_memory_repo_add_hits(pool, user_id, primary_id, delta_hits) != 0) {
        db_tx_scope_rollback(db, &scope);
        return -1;
    }

    bool need_exp_upd = items[primary_idx].has_expiry && best_exp[0] &&
                        (!items[primary_idx].expires_at[0] ||
                         strncmp(best_exp, items[primary_idx].expires_at, 10) > 0);
    bool need_text_upd = (new_content != NULL);

    if (need_text_upd || need_exp_upd) {
        if (mf_ai_memory_repo_update_ex(pool,
                                        user_id,
                                        primary_id,
                                        -1,
                                        NULL,
                                        need_text_upd ? new_title : NULL,
                                        need_text_upd ? new_content : NULL,
                                        -1,
                                        -1,
                                        -1,
                                        NULL,
                                        need_exp_upd ? best_exp : NULL,
                                        false) != 0) {
            db_tx_scope_rollback(db, &scope);
            return -1;
        }
    }

    for (int i = 0; i < mcnt; i++) {
        int idx = members[i];
        if (idx == primary_idx || !sec_active[i]) {
            continue;
        }
        if (mf_ai_memory_repo_archive_with_meta(pool, user_id, items[idx].id, mode, primary_id) !=
            0) {
            db_tx_scope_rollback(db, &scope);
            return -1;
        }
        if (mf_ai_memory_outbox_enqueue(pool, user_id, items[idx].id, "delete", "{}") != 0) {
            db_tx_scope_rollback(db, &scope);
            return -1;
        }
    }

    if (need_text_upd || need_exp_upd) {
        csilk_json_t* refreshed = mf_ai_memory_repo_get(pool, user_id, primary_id);
        if (refreshed) {
            mf_memory_usecase_enqueue_sync_in_tx(pool, user_id, refreshed);
            csilk_json_free(refreshed);
        }
    }

    if (db_tx_scope_commit(db, &scope) != 0) {
        db_tx_scope_rollback(db, &scope);
        return -1;
    }
    return 0;
}

int
mf_memory_merge_run_for_user(void*         pool,
                             int64_t       user_id,
                             bool          dry_run,
                             int*          out_clusters,
                             int*          out_archived_cnt,
                             csilk_json_t* archived_ids,
                             csilk_json_t* merges_arr)
{
    if (out_clusters) {
        *out_clusters = 0;
    }
    if (out_archived_cnt) {
        *out_archived_cnt = 0;
    }
    if (!pool || user_id <= 0) {
        return -1;
    }

    csilk_json_t* list =
        mf_ai_memory_repo_list_ex(pool, user_id, 0, false, false, NULL, "active", NULL);
    if (!list || !csilk_json_is_array(list)) {
        if (list) {
            csilk_json_free(list);
        }
        return list ? 0 : -1;
    }

    merge_item_t* items = (merge_item_t*)calloc(MERGE_MAX_ITEMS, sizeof(merge_item_t));
    if (!items) {
        csilk_json_free(list);
        return -1;
    }
    int    cnt = 0;
    size_t raw_n = csilk_json_array_size(list);
    for (size_t i = 0; i < raw_n && cnt < MERGE_MAX_ITEMS; i++) {
        const csilk_json_t* r = csilk_json_array_get(list, i);
        if (!r || db_get_int(r, "pinned") != 0 || db_get_int(r, "locked") != 0) {
            continue;
        }
        merge_item_t* it = &items[cnt++];
        it->id = db_get_int(r, "id");
        it->ledger_id = db_get_int(r, "ledger_id");
        it->linked_entity_id = db_get_int(r, "linked_entity_id");
        it->hit_count = db_get_int(r, "hit_count");
        const char* src = csilk_json_get_string(r, "source");
        it->is_user = (src && strcmp(src, "user") == 0);
        const char* exp = csilk_json_get_string(r, "expires_at");
        it->has_expiry = (exp && exp[0] != '\0');
        snprintf(it->expires_at, sizeof(it->expires_at), "%s", exp ? exp : "");
        snprintf(it->kind,
                 sizeof(it->kind),
                 "%s",
                 csilk_json_get_string(r, "kind") ? csilk_json_get_string(r, "kind") : "fact");
        snprintf(it->entity_type,
                 sizeof(it->entity_type),
                 "%s",
                 csilk_json_get_string(r, "linked_entity_type")
                     ? csilk_json_get_string(r, "linked_entity_type")
                     : "");
        snprintf(it->updated_at,
                 sizeof(it->updated_at),
                 "%s",
                 csilk_json_get_string(r, "updated_at") ? csilk_json_get_string(r, "updated_at")
                                                        : "");
        ai_user_memory_sanitize_text(
            csilk_json_get_string(r, "title") ? csilk_json_get_string(r, "title") : "",
            it->title,
            sizeof(it->title));
        ai_user_memory_sanitize_text(
            csilk_json_get_string(r, "content") ? csilk_json_get_string(r, "content") : "",
            it->content,
            sizeof(it->content));
        if (it->title[0]) {
            snprintf(it->embed_text,
                     sizeof(it->embed_text),
                     "[%s] %s: %s",
                     it->kind,
                     it->title,
                     it->content);
        } else {
            snprintf(it->embed_text, sizeof(it->embed_text), "[%s] %s", it->kind, it->content);
        }
    }
    csilk_json_free(list);

    if (cnt < 2) {
        free(items);
        return 0;
    }

    ai_config_t*            cfg = ai_config_acquire();
    ai_vector_config_t      vcfg;
    ai_embedding_endpoint_t ep;
    ai_vector_config_resolve_effective(cfg ? &cfg->vector : NULL, &vcfg);
    ai_embedding_resolve_endpoint(cfg, &vcfg, &ep);
    ai_privacy_mode_t pm =
        ai_privacy_mode_effective(ai_privacy_mode_from_env(),
                                  ai_privacy_mode_parse(cfg ? cfg->privacy_mode : NULL),
                                  AI_PRIVACY_FULL);
    if (cfg) {
        ai_config_release(cfg);
    }
    bool use_vec = ep.configured && ai_embedding_allowed_for_privacy(pm, &ep);

    int  uf_parent[MERGE_MAX_ITEMS];
    bool bucket_done[MERGE_MAX_ITEMS] = {false};
    for (int i = 0; i < cnt; i++) {
        uf_parent[i] = i;
    }

    for (int i = 0; i < cnt; i++) {
        if (bucket_done[i]) {
            continue;
        }
        int bidx[MERGE_MAX_ITEMS];
        int bcnt = 0;
        for (int j = i; j < cnt; j++) {
            if (!bucket_done[j] && same_bucket(&items[i], &items[j])) {
                bucket_done[j] = true;
                bidx[bcnt++] = j;
            }
        }
        if (bcnt >= 2) {
            (void)cluster_bucket_vector_or_lexical(items, bidx, bcnt, &ep, use_vec, uf_parent);
        }
    }

    explicit_bzero(&vcfg, sizeof(vcfg));
    ai_embedding_endpoint_clear(&ep);

    bool comp_done[MERGE_MAX_ITEMS] = {false};
    int  clusters = 0;
    int  archived_cnt = 0;

    for (int i = 0; i < cnt && clusters < MERGE_MAX_CLUSTERS_PER_RUN; i++) {
        int root = uf_find(uf_parent, i);
        if (comp_done[root]) {
            continue;
        }
        comp_done[root] = true;

        int members[MERGE_MAX_ITEMS];
        int mcnt = 0;
        int user_cnt = 0;
        for (int j = 0; j < cnt; j++) {
            if (uf_find(uf_parent, j) == root) {
                members[mcnt++] = j;
                if (items[j].is_user) {
                    user_cnt++;
                }
            }
        }
        if (mcnt < 2 || user_cnt >= 2) {
            continue;
        }

        int  primary_idx = members[0];
        char best_exp[32] = {0};
        snprintf(best_exp, sizeof(best_exp), "%s", items[members[0]].expires_at);
        for (int k = 1; k < mcnt; k++) {
            int idx = members[k];
            if (is_better_primary(&items[idx], &items[primary_idx])) {
                primary_idx = idx;
            }
            if (items[idx].expires_at[0] &&
                (!best_exp[0] || strncmp(items[idx].expires_at, best_exp, 10) > 0)) {
                snprintf(best_exp, sizeof(best_exp), "%s", items[idx].expires_at);
            }
        }

        const char* mode = "merged_duplicate";
        char        synth_title[200] = {0};
        char        synth_content[960] = {0};
        const char* upd_title = NULL;
        const char* upd_content = NULL;

        if (!cluster_is_rule_only(items, members, mcnt, primary_idx)) {
            if (dry_run) {
                char dk[16], ak[512], bu[512], md[128];
                if (resolve_llm_for_merge(
                        dk, sizeof(dk), ak, sizeof(ak), bu, sizeof(bu), md, sizeof(md))) {
                    explicit_bzero(ak, sizeof(ak));
                    mode = "merged_llm";
                }
            } else if (try_llm_synthesize(items,
                                          members,
                                          mcnt,
                                          synth_title,
                                          sizeof(synth_title),
                                          synth_content,
                                          sizeof(synth_content))) {
                mode = "merged_llm";
                upd_title = synth_title[0] ? synth_title : items[primary_idx].title;
                upd_content = synth_content;
            }
        }

        if (!dry_run && commit_cluster_merge(pool,
                                             user_id,
                                             items,
                                             members,
                                             mcnt,
                                             primary_idx,
                                             mode,
                                             upd_title,
                                             upd_content,
                                             best_exp) != 0) {
            ai_embedding_endpoint_clear(&ep);
            free(items);
            return -1;
        }

        csilk_json_t* c_arch = csilk_json_array();
        for (int k = 0; k < mcnt; k++) {
            int idx = members[k];
            if (idx == primary_idx) {
                continue;
            }
            csilk_json_array_append(c_arch, csilk_json_number((double)items[idx].id));
            if (archived_ids) {
                csilk_json_array_append(archived_ids, csilk_json_number((double)items[idx].id));
            }
            archived_cnt++;
        }
        if (merges_arr) {
            csilk_json_t* mobj = csilk_json_object();
            csilk_json_add_int(mobj, "primary_id", items[primary_idx].id);
            csilk_json_add_string(
                mobj, "primary_title", upd_title ? upd_title : items[primary_idx].title);
            csilk_json_add_array(mobj, "archived_ids", c_arch);
            csilk_json_add_string(mobj, "mode", mode);
            csilk_json_array_append(merges_arr, mobj);
        } else {
            csilk_json_free(c_arch);
        }
        clusters++;
    }

    ai_embedding_endpoint_clear(&ep);
    free(items);
    if (!dry_run && archived_cnt > 0) {
        ai_memory_sync_kick(pool);
    }
    if (out_clusters) {
        *out_clusters = clusters;
    }
    if (out_archived_cnt) {
        *out_archived_cnt = archived_cnt;
    }
    return 0;
}
