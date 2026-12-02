#include "application/ai/usecases.h"
#include "domain/ai/entity.h"
#include "domain/ai/rules.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "infrastructure/repositories/ai_settings_repo_impl.h"
#include "infrastructure/repositories/ai_trace_repo_impl.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "services/ai_workflow_service.h"
#include "services/ai/tools/mask.h"
#include "services/ai/model/provider.h"
#include "application/ai/config_provider.h"
#include "common/ai_config.h"
#include "common/http_safety.h"
#include "config/key_manager.h"
#include "config/secret.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t s_settings_write_lock = PTHREAD_MUTEX_INITIALIZER;

static void
parse_string_array(const csilk_json_t* arr, char*** out_ptrs, int* out_count)
{
    if (!arr || !csilk_json_is_array(arr)) {
        *out_ptrs = NULL;
        *out_count = 0;
        return;
    }
    int n = csilk_json_array_size(arr);
    *out_ptrs = (char**)malloc(sizeof(char*) * (size_t)(n + 1));
    if (!*out_ptrs) {
        *out_count = 0;
        return;
    }
    *out_count = n;
    for (size_t i = 0; i < (size_t)n; i++) {
        const char* s = csilk_json_string_value(csilk_json_array_get(arr, i));
        (*out_ptrs)[i] = s ? strdup(s) : strdup("");
    }
    (*out_ptrs)[n] = NULL;
}

int
ai_usecase_models_list(csilk_json_t** out_data, ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    ai_config_t* cfg = ai_config_acquire();
    if (!cfg) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "AI config not loaded");
        return -1;
    }

    csilk_json_t* out = csilk_json_array();
    for (int i = 0; i < cfg->provider_count; i++) {
        csilk_json_t* p = csilk_json_object();
        csilk_json_add_string(p, "provider_id", cfg->providers[i].id);
        csilk_json_add_string(p, "provider_name", cfg->providers[i].name);
        csilk_json_t* ml = csilk_json_array();
        for (int j = 0; j < cfg->providers[i].model_count; j++) {
            csilk_json_add_item(ml, csilk_json_string_new(cfg->providers[i].models[j]));
        }
        csilk_json_add_array(p, "models", ml);
        csilk_json_array_append(out, p);
    }

    ai_config_release(cfg);
    *out_data = out;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_sessions_list(void*                pool,
                         int64_t              user_id,
                         int64_t              page,
                         int64_t              page_size,
                         csilk_json_t**       out_data,
                         int64_t*             out_total,
                         ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || !out_data || !out_total) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    int64_t       total = 0;
    csilk_json_t* list =
        mf_ai_session_list((csilk_db_pool_t*)pool, user_id, page, page_size, &total);
    if (!list) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询失败");
        return -1;
    }

    *out_data = list;
    *out_total = total;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_sessions_create(void*                          pool,
                           const ai_create_session_cmd_t* cmd,
                           int64_t*                       out_id,
                           ai_usecase_result_t*           out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || !cmd || cmd->user_id <= 0 || !out_id) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    char title_buf[128];
    char err[256];
    if (mf_ai_rule_validate_session_title(
            cmd->title, title_buf, sizeof(title_buf), err, sizeof(err)) != 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "%s", err);
        return -1;
    }

    int64_t id = mf_ai_session_insert(
        (csilk_db_pool_t*)pool, cmd->user_id, title_buf, cmd->model, cmd->provider);
    if (id <= 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "创建失败");
        return -1;
    }

    *out_id = id;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_sessions_get(
    void* pool, int64_t user_id, int64_t id, csilk_json_t** out_data, ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || id <= 0 || !out_data) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    csilk_json_t* r = mf_ai_session_get((csilk_db_pool_t*)pool, user_id, id);
    if (!r) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "会话不存在");
        return -1;
    }

    *out_data = r;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_sessions_update(void*                          pool,
                           const ai_update_session_cmd_t* cmd,
                           ai_usecase_result_t*           out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || !cmd || cmd->user_id <= 0 || cmd->id <= 0) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    int ok =
        mf_ai_session_update((csilk_db_pool_t*)pool, cmd->user_id, cmd->id, cmd->title, cmd->model);
    if (!ok) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "会话不存在");
        return -1;
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_sessions_delete(void* pool, int64_t user_id, int64_t id, ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || id <= 0) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    csilk_db_pool_t* p = (csilk_db_pool_t*)pool;

    /* 先校验归属：FK 依赖要求子表(ai_traces)先删，而按 session_id 清 trace 必须在
     * 确认会话属于该用户之后执行，避免用他人会话 id 删掉其 trace */
    csilk_json_t* exist = mf_ai_session_get(p, user_id, id);
    if (!exist) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "会话不存在");
        return -1;
    }
    csilk_json_free(exist);

    /* 应用层级联清理附属 trace：旧库 ai_traces.session_id FK 无 ON DELETE 行为
     * （SQLite 无法 ALTER 约束；PRAGMA foreign_keys=ON 时直接删会话会 FK 失败）；
     * PG 新库/重放 V018 后已有 ON DELETE CASCADE，此 DELETE 幂等无害。
     * 必须先删子表再删会话，两步同事务保证不留半清理状态。 */
    db_tx_scope_t scope = {0};
    if (db_tx_scope_begin(p, "ai_session_delete", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "开启数据库事务失败");
        return -1;
    }
    if (mf_ai_trace_repo_delete_by_session(p, user_id, id) != 0) {
        db_tx_scope_rollback(p, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "删除会话追踪失败");
        return -1;
    }
    int ok = mf_ai_session_delete(p, user_id, id);
    if (!ok) {
        db_tx_scope_rollback(p, &scope);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "会话不存在");
        return -1;
    }
    if (db_tx_scope_commit(p, &scope) != 0) {
        db_tx_scope_rollback(p, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_messages_list(void*                pool,
                         int64_t              user_id,
                         int64_t              session_id,
                         int64_t              page,
                         int64_t              page_size,
                         csilk_json_t**       out_data,
                         int64_t*             out_total,
                         ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || session_id <= 0 || !out_data || !out_total) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    csilk_json_t* sess = mf_ai_session_get((csilk_db_pool_t*)pool, user_id, session_id);
    if (!sess) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "会话不存在");
        return -1;
    }
    csilk_json_free(sess);

    int64_t       total = 0;
    csilk_json_t* list =
        mf_ai_message_list((csilk_db_pool_t*)pool, session_id, page, page_size, &total);

    *out_data = list;
    *out_total = total;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_settings_get(csilk_json_t** out_data, ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    ai_config_t* cfg = ai_config_acquire();
    if (!cfg) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "AI config not loaded");
        return -1;
    }

    csilk_json_t* out = csilk_json_object();
    csilk_json_t* prov_arr = csilk_json_array();
    for (int i = 0; i < cfg->provider_count; i++) {
        csilk_json_t* p = csilk_json_object();
        csilk_json_add_string(p, "id", cfg->providers[i].id);
        csilk_json_add_string(p, "name", cfg->providers[i].name);
        csilk_json_add_string(p, "base_url", cfg->providers[i].base_url);
        csilk_json_add_bool(p, "has_api_key", cfg->providers[i].api_key[0] != '\0');
        csilk_json_t* ml = csilk_json_array();
        for (int j = 0; j < cfg->providers[i].model_count; j++) {
            csilk_json_add_item(ml, csilk_json_string_new(cfg->providers[i].models[j]));
        }
        csilk_json_add_array(p, "models", ml);
        if (cfg->providers[i].price_input > 0.0 || cfg->providers[i].price_output > 0.0) {
            csilk_json_add_number(p, "price_input", cfg->providers[i].price_input);
            csilk_json_add_number(p, "price_output", cfg->providers[i].price_output);
        }
        csilk_json_array_append(prov_arr, p);
    }
    csilk_json_add_array(out, "providers", prov_arr);
    csilk_json_add_string(out, "default_provider", cfg->default_provider);
    csilk_json_add_string(out, "default_model", cfg->default_model);
    csilk_json_add_number(out, "context_size", (double)cfg->context_size);
    csilk_json_add_string(out, "system_prompt", cfg->system_prompt);
    const char* cfg_pm =
        ai_privacy_mode_to_string(ai_privacy_mode_parse(cfg->privacy_mode));
    const char* eff_pm = ai_privacy_mode_to_string(ai_privacy_mode_effective(
        ai_privacy_mode_from_env(), ai_privacy_mode_parse(cfg->privacy_mode), AI_PRIVACY_FULL));
    csilk_json_add_string(out, "privacy_mode", cfg_pm);
    csilk_json_add_string(out, "effective_privacy_mode", eff_pm);

    *out_data = out;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    ai_config_release(cfg);
    return 0;
}

static int
ai_usecase_settings_update_locked(void* pool, const csilk_json_t* body, ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!body) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "请求体必须为 JSON");
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    ai_config_t      cfg = {0};
    char*            db_json = db_pool ? mf_ai_settings_repo_load(db_pool) : NULL;
    if (db_json) {
        ai_config_load_json(db_json, &cfg);
        explicit_bzero(db_json, strlen(db_json));
        free(db_json);
    } else {
        const char* cfg_path = config_env_get("AI_CONFIG", NULL, 0, "config/ai.json");
        ai_config_load(cfg_path, &cfg);
    }

    const csilk_json_t* prov_arr = csilk_json_get(body, "providers");
    if (prov_arr && csilk_json_is_array(prov_arr)) {
        int            pc = (int)csilk_json_array_size(prov_arr);
        ai_provider_t* new_provs = (ai_provider_t*)malloc(sizeof(ai_provider_t) * (size_t)pc);
        if (new_provs) {
            memset(new_provs, 0, sizeof(ai_provider_t) * (size_t)pc);
            for (int i = 0; i < pc; i++) {
                const csilk_json_t* p = csilk_json_array_get(prov_arr, i);
                const char*         pid =
                    csilk_json_get_string(p, "id") ? csilk_json_get_string(p, "id") : "";
                strncpy(new_provs[i].id, pid, sizeof(new_provs[i].id) - 1);
                strncpy(new_provs[i].name,
                        csilk_json_get_string(p, "name") ? csilk_json_get_string(p, "name") : "",
                        sizeof(new_provs[i].name) - 1);
                const char* k_enc = csilk_json_get_string(p, "api_key_enc");
                const char* k = csilk_json_get_string(p, "api_key");
                const char* raw_k = (k_enc && k_enc[0]) ? k_enc : k;
                if (raw_k && raw_k[0]) {
                    char   dec_buf[512] = {0};
                    size_t dec_len = sizeof(dec_buf);
                    if (auth_key_decrypt(raw_k, dec_buf, &dec_len) == 0) {
                        size_t _copy_len = dec_len < sizeof(new_provs[i].api_key) - 1
                                               ? dec_len
                                               : sizeof(new_provs[i].api_key) - 1;
                        memcpy(new_provs[i].api_key, dec_buf, _copy_len);
                        new_provs[i].api_key[_copy_len] = '\0';
                    } else {
                        size_t _rk_len = strlen(raw_k);
                        size_t _copy_len = _rk_len < sizeof(new_provs[i].api_key) - 1
                                               ? _rk_len
                                               : sizeof(new_provs[i].api_key) - 1;
                        memcpy(new_provs[i].api_key, raw_k, _copy_len);
                        new_provs[i].api_key[_copy_len] = '\0';
                    }
                    explicit_bzero(dec_buf, sizeof(dec_buf));
                } else {
                    ai_provider_t* old_p = ai_config_find_provider(&cfg, pid);
                    if (!old_p || old_p->api_key[0] == '\0') {
                        ai_config_t* snap = ai_config_acquire();
                        if (snap) {
                            old_p = ai_config_find_provider(snap, pid);
                            if (old_p && old_p->api_key[0]) {
                                size_t _src_len = strlen(old_p->api_key);
                                size_t _copy_len = _src_len < sizeof(new_provs[i].api_key) - 1
                                                       ? _src_len
                                                       : sizeof(new_provs[i].api_key) - 1;
                                memcpy(new_provs[i].api_key, old_p->api_key, _copy_len);
                                new_provs[i].api_key[_copy_len] = '\0';
                            }
                            ai_config_release(snap);
                        }
                    } else if (old_p && old_p->api_key[0]) {
                        size_t _src_len = strlen(old_p->api_key);
                        size_t _copy_len = _src_len < sizeof(new_provs[i].api_key) - 1
                                               ? _src_len
                                               : sizeof(new_provs[i].api_key) - 1;
                        memcpy(new_provs[i].api_key, old_p->api_key, _copy_len);
                        new_provs[i].api_key[_copy_len] = '\0';
                    }
                }
                const char* in_burl = csilk_json_get_string(p, "base_url");
                if (in_burl && in_burl[0]) {
                    const char* dname = ai_model_resolve_driver(pid, in_burl);
                    bool        allow_local = ai_provider_allow_local(dname);
                    if (mf_http_validate_and_resolve_url(in_burl, 512, allow_local, true, NULL, 0) !=
                        0) {
                        for (int k_i = 0; k_i <= i; k_i++) {
                            explicit_bzero(new_provs[k_i].api_key, sizeof(new_provs[k_i].api_key));
                            if (new_provs[k_i].models) {
                                for (int m_j = 0; new_provs[k_i].models[m_j]; m_j++) {
                                    free(new_provs[k_i].models[m_j]);
                                }
                                free(new_provs[k_i].models);
                            }
                        }
                        free(new_provs);
                        ai_config_free(&cfg);
                        out_res->code = 1002;
                        snprintf(out_res->message,
                                 sizeof(out_res->message),
                                 "非法或受限的 AI Base URL");
                        return -1;
                    }
                }
                strncpy(new_provs[i].base_url,
                        in_burl ? in_burl : "",
                        sizeof(new_provs[i].base_url) - 1);
                parse_string_array(
                    csilk_json_get(p, "models"), &new_provs[i].models, &new_provs[i].model_count);
                /* 价格字段透传：body 有值用 body，未携带时继承旧配置（避免被清零） */
                {
                    const csilk_json_t* body_pi = csilk_json_get(p, "price_input");
                    const csilk_json_t* body_po = csilk_json_get(p, "price_output");
                    ai_provider_t*      old_pi_p = ai_config_find_provider(&cfg, pid);
                    if (!old_pi_p) {
                        ai_config_t* snap = ai_config_acquire();
                        bool         found_in_snap = false;
                        if (snap) {
                            ai_provider_t* snap_p = ai_config_find_provider(snap, pid);
                            if (snap_p) {
                                new_provs[i].price_input = snap_p->price_input;
                                new_provs[i].price_output = snap_p->price_output;
                                found_in_snap = true;
                            }
                            ai_config_release(snap);
                        }
                        if (found_in_snap) {
                            new_provs[i].price_input = (body_pi && csilk_json_is_number(body_pi))
                                                           ? csilk_json_number_value(body_pi)
                                                           : new_provs[i].price_input;
                            new_provs[i].price_output = (body_po && csilk_json_is_number(body_po))
                                                            ? csilk_json_number_value(body_po)
                                                            : new_provs[i].price_output;
                        } else {
                            new_provs[i].price_input = (body_pi && csilk_json_is_number(body_pi))
                                                           ? csilk_json_number_value(body_pi)
                                                           : 0.0;
                            new_provs[i].price_output = (body_po && csilk_json_is_number(body_po))
                                                            ? csilk_json_number_value(body_po)
                                                            : 0.0;
                        }
                    } else {
                        new_provs[i].price_input = (body_pi && csilk_json_is_number(body_pi))
                                                       ? csilk_json_number_value(body_pi)
                                                       : old_pi_p->price_input;
                        new_provs[i].price_output = (body_po && csilk_json_is_number(body_po))
                                                        ? csilk_json_number_value(body_po)
                                                        : old_pi_p->price_output;
                    }
                }
            }
            if (cfg.providers) {
                for (int i = 0; i < cfg.provider_count; i++) {
                    explicit_bzero(cfg.providers[i].api_key, sizeof(cfg.providers[i].api_key));
                    if (cfg.providers[i].models) {
                        for (int j = 0; cfg.providers[i].models[j]; j++) {
                            free(cfg.providers[i].models[j]);
                        }
                        free(cfg.providers[i].models);
                    }
                }
                free(cfg.providers);
            }
            cfg.providers = new_provs;
            cfg.provider_count = pc;
        }
    }

    const char* dp = csilk_json_get_string(body, "default_provider");
    if (dp) {
        strncpy(cfg.default_provider, dp, sizeof(cfg.default_provider) - 1);
    }
    const char* dm = csilk_json_get_string(body, "default_model");
    if (dm) {
        strncpy(cfg.default_model, dm, sizeof(cfg.default_model) - 1);
    }
    const csilk_json_t* csv = csilk_json_get(body, "context_size");
    if (csv) {
        double v = csilk_json_number_value(csv);
        cfg.context_size = mf_ai_rule_clamp_context_size((int)v);
    }
    const char* sp = csilk_json_get_string(body, "system_prompt");
    if (sp) {
        strncpy(cfg.system_prompt, sp, sizeof(cfg.system_prompt) - 1);
    }
    const char* pm = csilk_json_get_string(body, "privacy_mode");
    if (pm && pm[0]) {
        if (strcmp(pm, "full") != 0 && strcmp(pm, "quantized") != 0 &&
            strcmp(pm, "ratio_only") != 0) {
            ai_config_free(&cfg);
            out_res->code = 1002;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "无效的 privacy_mode，允许值为 full / quantized / ratio_only");
            return -1;
        }
        snprintf(cfg.privacy_mode, sizeof(cfg.privacy_mode), "%s", pm);
    } else if (!cfg.privacy_mode[0]) {
        snprintf(cfg.privacy_mode, sizeof(cfg.privacy_mode), "%s", "full");
    }

    csilk_json_t* root = csilk_json_object();
    csilk_json_t* prov_arr_out = csilk_json_array();
    for (int i = 0; i < cfg.provider_count; i++) {
        csilk_json_t* p = csilk_json_object();
        csilk_json_add_string(p, "id", cfg.providers[i].id);
        csilk_json_add_string(p, "name", cfg.providers[i].name);
        csilk_json_add_string(p, "api_key", cfg.providers[i].api_key);
        csilk_json_add_string(p, "base_url", cfg.providers[i].base_url);
        csilk_json_t* ml = csilk_json_array();
        for (int j = 0; j < cfg.providers[i].model_count; j++) {
            csilk_json_array_append(ml, csilk_json_string_new(cfg.providers[i].models[j]));
        }
        csilk_json_add_array(p, "models", ml);
        if (cfg.providers[i].price_input > 0.0 || cfg.providers[i].price_output > 0.0) {
            csilk_json_add_number(p, "price_input", cfg.providers[i].price_input);
            csilk_json_add_number(p, "price_output", cfg.providers[i].price_output);
        }
        csilk_json_array_append(prov_arr_out, p);
    }
    csilk_json_add_array(root, "providers", prov_arr_out);
    csilk_json_add_string(root, "default_provider", cfg.default_provider);
    csilk_json_add_string(root, "default_model", cfg.default_model);
    csilk_json_add_number(root, "context_size", (double)cfg.context_size);
    csilk_json_add_string(root, "system_prompt", cfg.system_prompt);
    csilk_json_add_string(root, "privacy_mode", cfg.privacy_mode);
    size_t slen = 0;
    char*  json = csilk_json_serialize(root, &slen);
    csilk_json_free(root);

    int db_save_ok = -1;
    if (json) {
        if (db_pool) {
            db_save_ok = mf_ai_settings_repo_save(db_pool, json);
        }
        explicit_bzero(json, slen);
        free(json);
    }

    const char* cfg_path = config_env_get("AI_CONFIG", NULL, 0, "config/ai.json");
    int         file_save_ok = ai_config_save(cfg_path, &cfg);

    ai_config_free(&cfg);

    if (db_save_ok != 0 && file_save_ok != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "保存配置失败");
        return -1;
    }

    ai_config_provider_reload(db_pool);

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_settings_update(void* pool, const csilk_json_t* body, ai_usecase_result_t* out_res)
{
    pthread_mutex_lock(&s_settings_write_lock);
    int rc = ai_usecase_settings_update_locked(pool, body, out_res);
    pthread_mutex_unlock(&s_settings_write_lock);
    return rc;
}

int
ai_usecase_workflows_list(csilk_json_t** out_data, ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* list = ai_workflow_get_definitions_json();
    *out_data = list;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_trace_list(void*                pool,
                      int64_t              user_id,
                      int64_t              page,
                      int64_t              page_size,
                      const char*          provider,
                      const char*          model,
                      csilk_json_t**       out_data,
                      int64_t*             out_total,
                      ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || !out_data || !out_total) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    int64_t       total = 0;
    csilk_json_t* list =
        mf_ai_trace_list((csilk_db_pool_t*)pool, user_id, page, page_size, provider, model, &total);
    if (!list) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询 Trace 失败");
        return -1;
    }

    *out_data = list;
    *out_total = total;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_trace_stats(void*                pool,
                       int64_t              user_id,
                       csilk_json_t**       out_data,
                       ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || !out_data) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    csilk_json_t* r = mf_ai_trace_stats((csilk_db_pool_t*)pool, user_id);
    if (!r) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询统计失败");
        return -1;
    }

    csilk_json_t* stats = csilk_json_array_get(r, 0);
    csilk_json_t* out = csilk_json_object();
    csilk_json_add_number(out, "total_traces", db_get_int(stats, "total_traces"));
    csilk_json_add_number(out, "total_tokens", db_get_int(stats, "total_tokens"));
    csilk_json_add_number(out, "avg_latency_ms", db_get_num(stats, "avg_latency_ms"));
    csilk_json_add_number(out, "avg_first_token_ms", db_get_num(stats, "avg_first_token_ms"));
    /* repo 已聚合但此前被丢弃的字段：前端统计卡与类型定义均期待它们 */
    csilk_json_add_number(out, "avg_tokens_per_sec", db_get_num(stats, "avg_tokens_per_sec"));
    csilk_json_add_number(out, "total_cost_usd", db_get_num(stats, "total_cost_usd"));
    csilk_json_free(r);

    *out_data = out;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
ai_usecase_trace_get(
    void* pool, int64_t user_id, int64_t id, csilk_json_t** out_data, ai_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || id <= 0 || !out_data) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    csilk_json_t* r = mf_ai_trace_get((csilk_db_pool_t*)pool, user_id, id);
    if (!r || csilk_json_array_size(r) == 0) {
        if (r) {
            csilk_json_free(r);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "Trace 不存在");
        return -1;
    }

    csilk_json_t* row = csilk_json_array_get(r, 0);
    csilk_json_t* out = csilk_json_object();
    csilk_json_add_number(out, "id", db_get_num(row, "id"));
    csilk_json_add_number(out, "user_id", db_get_num(row, "user_id"));
    csilk_json_add_number(out, "session_id", db_get_num(row, "session_id"));
    csilk_json_add_string(out, "provider", csilk_json_get_string(row, "provider"));
    csilk_json_add_string(out, "model", csilk_json_get_string(row, "model"));
    csilk_json_add_string(out, "input_messages", csilk_json_get_string(row, "input_messages"));
    csilk_json_add_string(out, "output_content", csilk_json_get_string(row, "output_content"));
    csilk_json_add_string(out, "system_prompt", csilk_json_get_string(row, "system_prompt"));
    csilk_json_add_number(out, "prompt_tokens", db_get_num(row, "prompt_tokens"));
    csilk_json_add_number(out, "completion_tokens", db_get_num(row, "completion_tokens"));
    csilk_json_add_number(out, "total_tokens", db_get_num(row, "total_tokens"));
    csilk_json_add_number(out, "latency_ms", db_get_num(row, "latency_ms"));
    csilk_json_add_number(out, "first_token_ms", db_get_num(row, "first_token_ms"));
    csilk_json_add_number(out, "tokens_per_sec", db_get_num(row, "tokens_per_sec"));
    csilk_json_add_number(out, "cost_usd", db_get_num(row, "cost_usd"));
    csilk_json_add_number(out, "temperature", db_get_num(row, "temperature"));
    csilk_json_add_number(out, "max_tokens", db_get_num(row, "max_tokens"));
    csilk_json_add_number(out, "top_p", db_get_num(row, "top_p"));
    csilk_json_add_string(out, "status", csilk_json_get_string(row, "status"));
    csilk_json_add_string(out, "error_message", csilk_json_get_string(row, "error_message"));
    csilk_json_add_string(out, "metadata", csilk_json_get_string(row, "metadata"));
    csilk_json_add_string(out, "created_at", csilk_json_get_string(row, "created_at"));
    csilk_json_free(r);

    *out_data = out;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

void
ai_usecase_mark_action_executed(void* pool, int64_t user_id, const char* draft_token)
{
    if (!pool || user_id <= 0 || !draft_token || !draft_token[0]) {
        return;
    }
    mf_ai_repo_mark_draft_executed((csilk_db_pool_t*)pool, user_id, draft_token);
}
