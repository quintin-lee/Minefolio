#include "application/ai/memory_usecases.h"
#include "application/ai/config_provider.h"
#include "common/http_safety.h"
#include "config/key_manager.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/vector_store.h"
#include "services/ai/model/provider.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
set_err_out(int* out_code, char* out_msg, size_t msg_sz, int code, const char* msg)
{
    if (out_code) {
        *out_code = code;
    }
    if (out_msg && msg_sz > 0) {
        snprintf(out_msg, msg_sz, "%s", msg ? msg : "error");
    }
}

int
mf_memory_usecase_vector_status(void*          pool,
                                int64_t        user_id,
                                csilk_json_t** out_data,
                                int*           out_code,
                                char*          out_msg,
                                size_t         msg_sz)
{
    if (!pool || user_id <= 0 || !out_data) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "参数错误");
        return -1;
    }
    ai_memory_sync_flush_completions(pool);

    ai_config_t*            cfg = ai_config_acquire();
    ai_vector_config_t      vcfg;
    ai_embedding_endpoint_t ep;
    ai_vector_config_resolve_effective(cfg ? &cfg->vector : NULL, &vcfg);
    ai_embedding_resolve_endpoint(cfg, &vcfg, &ep);
    if (cfg) {
        ai_config_release(cfg);
    }

    int64_t active_cnt = 0, indexed_cnt = 0, pending_cnt = 0;
    (void)mf_ai_memory_repo_vector_stats(pool, user_id, &active_cnt, &indexed_cnt, &pending_cnt);

    bool enabled = mf_vector_store_is_enabled(&vcfg);
    bool healthy = false;
    char health_err[256] = {0};
    if (enabled) {
        healthy = (mf_vector_store_health_check(&vcfg, health_err, sizeof(health_err)) == 0);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "enabled", enabled);
    csilk_json_add_string(res, "driver", vcfg.driver);
    csilk_json_add_string(res, "collection", vcfg.collection);
    csilk_json_add_bool(res, "healthy", healthy);
    csilk_json_add_string(res, "health_error", health_err);
    csilk_json_add_bool(res, "embedding_configured", ep.configured);
    csilk_json_add_bool(res, "embedding_is_local", ep.is_local);
    csilk_json_add_string(res, "embedding_model", ep.model);
    csilk_json_add_number(res, "active_memories", (double)active_cnt);
    csilk_json_add_number(res, "indexed_memories", (double)indexed_cnt);
    csilk_json_add_number(res, "pending_outbox", (double)pending_cnt);

    explicit_bzero(&vcfg, sizeof(vcfg));
    ai_embedding_endpoint_clear(&ep);
    *out_data = res;
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

int
mf_memory_usecase_vector_reindex(void*          pool,
                                 int64_t        user_id,
                                 csilk_json_t** out_data,
                                 int*           out_code,
                                 char*          out_msg,
                                 size_t         msg_sz)
{
    if (!pool || user_id <= 0 || !out_data) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "参数错误");
        return -1;
    }
    ai_memory_sync_flush_completions(pool);
    int queued = mf_ai_memory_outbox_enqueue_reindex_user(pool, user_id);
    if (queued < 0) {
        set_err_out(out_code, out_msg, msg_sz, 500, "入队重建索引失败");
        return -1;
    }
    ai_memory_sync_kick(pool);

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "queued", (double)queued);
    *out_data = res;
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

int
mf_memory_usecase_vector_test(const csilk_json_t* body,
                              csilk_json_t**      out_data,
                              int*                out_code,
                              char*               out_msg,
                              size_t              msg_sz)
{
    if (!out_data) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "参数错误");
        return -1;
    }

    ai_config_t* cfg = ai_config_acquire();
    ai_config_t  tmp_cfg;
    memset(&tmp_cfg, 0, sizeof(tmp_cfg));
    if (cfg) {
        tmp_cfg.vector = cfg->vector;
        tmp_cfg.providers = cfg->providers;
        tmp_cfg.provider_count = cfg->provider_count;
        snprintf(tmp_cfg.default_provider,
                 sizeof(tmp_cfg.default_provider),
                 "%s",
                 cfg->default_provider);
    }

    if (body && csilk_json_get(body, "vector")) {
        char verr[256] = {0};
        if (mf_memory_usecase_vector_settings_apply(&tmp_cfg, body, verr, sizeof(verr)) != 0) {
            if (cfg) {
                ai_config_release(cfg);
            }
            explicit_bzero(&tmp_cfg.vector, sizeof(tmp_cfg.vector));
            set_err_out(out_code, out_msg, msg_sz, 1002, verr);
            return -1;
        }
    }

    ai_vector_config_t      vcfg;
    ai_embedding_endpoint_t ep;
    ai_vector_config_resolve_effective(&tmp_cfg.vector, &vcfg);
    ai_embedding_resolve_endpoint(&tmp_cfg, &vcfg, &ep);
    if (cfg) {
        ai_config_release(cfg);
    }

    char qerr[256] = {0};
    bool qdrant_ok = mf_vector_store_is_enabled(&vcfg) &&
                     (mf_vector_store_health_check(&vcfg, qerr, sizeof(qerr)) == 0);

    char   eerr[256] = {0};
    float* vec = NULL;
    size_t dim = 0;
    bool   emb_ok = false;
    if (ep.configured) {
        if (ai_embedding_generate(&ep, "minefolio vector probe", 3000, &vec, &dim, eerr, sizeof(eerr)) ==
                0 &&
            vec && dim > 0) {
            emb_ok = true;
            if (qdrant_ok) {
                (void)mf_vector_store_ensure_collection(&vcfg, dim, qerr, sizeof(qerr));
            }
        }
        free(vec);
    } else {
        snprintf(eerr, sizeof(eerr), "embedding endpoint not configured");
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "qdrant_ok", qdrant_ok);
    csilk_json_add_string(res, "qdrant_error", qerr);
    csilk_json_add_bool(res, "embedding_ok", emb_ok);
    csilk_json_add_string(res, "embedding_error", eerr);
    csilk_json_add_number(res, "embedding_dim", (double)dim);
    csilk_json_add_bool(res, "embedding_is_local", ep.is_local);

    explicit_bzero(&tmp_cfg.vector, sizeof(tmp_cfg.vector));
    explicit_bzero(&vcfg, sizeof(vcfg));
    ai_embedding_endpoint_clear(&ep);

    *out_data = res;
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

csilk_json_t*
mf_memory_usecase_vector_settings_json(const ai_config_t* cfg)
{
    const ai_vector_config_t* base = cfg ? &cfg->vector : NULL;
    ai_vector_config_t        eff;
    ai_vector_config_resolve_effective(base, &eff);

    csilk_json_t* v = csilk_json_object();
    csilk_json_add_string(v, "driver", (base && base->driver[0]) ? base->driver : "none");
    csilk_json_add_string(v, "endpoint", base ? base->endpoint : "");
    csilk_json_add_bool(v, "has_api_key", base && base->api_key[0] != '\0');
    csilk_json_add_string(
        v, "collection", (base && base->collection[0]) ? base->collection : "minefolio_memories");
    csilk_json_add_string(v, "embedding_provider", base ? base->embedding_provider : "");
    csilk_json_add_string(v, "embedding_base_url", base ? base->embedding_base_url : "");
    csilk_json_add_bool(
        v, "has_embedding_api_key", base && base->embedding_api_key[0] != '\0');
    csilk_json_add_string(v, "embedding_model", base ? base->embedding_model : "");
    csilk_json_add_number(v, "embedding_dim", base ? (double)base->embedding_dim : 0.0);

    csilk_json_add_string(v, "effective_driver", eff.driver);
    csilk_json_add_string(v, "effective_endpoint", eff.endpoint);
    csilk_json_add_string(v, "effective_collection", eff.collection);
    csilk_json_add_string(v, "effective_embedding_model", eff.embedding_model);
    explicit_bzero(&eff, sizeof(eff));
    return v;
}

csilk_json_t*
mf_memory_usecase_vector_serialize_raw(const ai_config_t* cfg)
{
    const ai_vector_config_t* base = cfg ? &cfg->vector : NULL;
    csilk_json_t*             v = csilk_json_object();
    csilk_json_add_string(v, "driver", (base && base->driver[0]) ? base->driver : "none");
    csilk_json_add_string(v, "endpoint", base ? base->endpoint : "");
    csilk_json_add_string(v, "api_key", base ? base->api_key : "");
    csilk_json_add_string(
        v, "collection", (base && base->collection[0]) ? base->collection : "minefolio_memories");
    csilk_json_add_string(v, "embedding_provider", base ? base->embedding_provider : "");
    csilk_json_add_string(v, "embedding_base_url", base ? base->embedding_base_url : "");
    csilk_json_add_string(v, "embedding_api_key", base ? base->embedding_api_key : "");
    csilk_json_add_string(v, "embedding_model", base ? base->embedding_model : "");
    csilk_json_add_int(v, "embedding_dim", base ? base->embedding_dim : 0);
    return v;
}

static void
apply_secret_field(const csilk_json_t* obj,
                   const char*         key,
                   const char*         enc_key,
                   char*               dst,
                   size_t              dst_sz)
{
    const char* raw_enc = enc_key ? csilk_json_get_string(obj, enc_key) : NULL;
    const char* raw = (raw_enc && raw_enc[0]) ? raw_enc : csilk_json_get_string(obj, key);
    if (!raw || !raw[0]) {
        return;
    }
    if (strcmp(raw, "__CLEAR__") == 0) {
        explicit_bzero(dst, dst_sz);
        return;
    }
    char   dec[512] = {0};
    size_t dlen = sizeof(dec);
    if (auth_key_decrypt(raw, dec, &dlen) == 0) {
        snprintf(dst, dst_sz, "%s", dec);
    } else {
        snprintf(dst, dst_sz, "%s", raw);
    }
    explicit_bzero(dec, sizeof(dec));
}

int
mf_memory_usecase_vector_settings_apply(ai_config_t*        cfg,
                                        const csilk_json_t* body,
                                        char*               out_err,
                                        size_t              err_sz)
{
    if (!cfg || !body) {
        return 0;
    }
    const csilk_json_t* vec = csilk_json_get(body, "vector");
    if (!vec || !csilk_json_is_object(vec)) {
        return 0;
    }

    const char* drv = csilk_json_get_string(vec, "driver");
    if (drv) {
        if (strcmp(drv, "none") != 0 && strcmp(drv, "qdrant") != 0) {
            if (out_err && err_sz > 0) {
                snprintf(out_err, err_sz, "无效的 vector.driver，允许值为 none / qdrant");
            }
            return -1;
        }
        snprintf(cfg->vector.driver, sizeof(cfg->vector.driver), "%s", drv);
    }

    if (csilk_json_get(vec, "endpoint")) {
        const char* ep = csilk_json_get_string(vec, "endpoint");
        if (ep && ep[0]) {
            if (mf_http_validate_and_resolve_url(ep, 512, true, true, NULL, 0) != 0) {
                if (out_err && err_sz > 0) {
                    snprintf(out_err, err_sz, "非法的 Qdrant endpoint URL");
                }
                return -1;
            }
        }
        snprintf(cfg->vector.endpoint, sizeof(cfg->vector.endpoint), "%s", ep ? ep : "");
    }

    apply_secret_field(
        vec, "api_key", "api_key_enc", cfg->vector.api_key, sizeof(cfg->vector.api_key));

    if (csilk_json_get(vec, "collection")) {
        const char* col = csilk_json_get_string(vec, "collection");
        snprintf(cfg->vector.collection,
                 sizeof(cfg->vector.collection),
                 "%s",
                 (col && col[0]) ? col : "minefolio_memories");
    }
    if (csilk_json_get(vec, "embedding_provider")) {
        const char* epv = csilk_json_get_string(vec, "embedding_provider");
        snprintf(cfg->vector.embedding_provider,
                 sizeof(cfg->vector.embedding_provider),
                 "%s",
                 epv ? epv : "");
    }
    if (csilk_json_get(vec, "embedding_base_url")) {
        const char* ebu = csilk_json_get_string(vec, "embedding_base_url");
        if (ebu && ebu[0]) {
            bool local_ok = ai_embedding_is_local_endpoint(ebu, cfg->vector.embedding_provider) ||
                            ai_provider_allow_local(cfg->vector.embedding_provider);
            if (mf_http_validate_and_resolve_url(ebu, 512, local_ok, true, NULL, 0) != 0) {
                if (out_err && err_sz > 0) {
                    snprintf(out_err, err_sz, "非法的 Embedding Base URL");
                }
                return -1;
            }
        }
        snprintf(cfg->vector.embedding_base_url,
                 sizeof(cfg->vector.embedding_base_url),
                 "%s",
                 ebu ? ebu : "");
    }

    apply_secret_field(vec,
                       "embedding_api_key",
                       "embedding_api_key_enc",
                       cfg->vector.embedding_api_key,
                       sizeof(cfg->vector.embedding_api_key));

    if (csilk_json_get(vec, "embedding_model")) {
        const char* em = csilk_json_get_string(vec, "embedding_model");
        snprintf(cfg->vector.embedding_model,
                 sizeof(cfg->vector.embedding_model),
                 "%s",
                 em ? em : "");
    }
    const csilk_json_t* edim = csilk_json_get(vec, "embedding_dim");
    if (edim && csilk_json_is_number(edim)) {
        int d = (int)csilk_json_number_value(edim);
        cfg->vector.embedding_dim = d > 0 ? d : 0;
    }
    return 0;
}
