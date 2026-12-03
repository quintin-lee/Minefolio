#include "services/ai/memory/vector_store.h"
#include "common/db.h"
#include "common/http_safety.h"
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const mf_vector_store_ops_t* s_mock_ops = NULL;

void
mf_vector_store_set_mock(const mf_vector_store_ops_t* mock_ops)
{
    s_mock_ops = mock_ops;
}

bool
mf_vector_store_is_enabled(const ai_vector_config_t* cfg)
{
    if (!cfg) {
        return false;
    }
    return strcmp(cfg->driver, "qdrant") == 0 && cfg->endpoint[0] != '\0';
}

static void
set_err(char* buf, size_t sz, const char* msg)
{
    if (buf && sz > 0) {
        snprintf(buf, sz, "%s", msg ? msg : "vector store error");
    }
}

static int
qdrant_http_req(const ai_vector_config_t* cfg,
                const char*               method,
                const char*               path,
                const char*               body_json,
                long                      timeout_ms,
                long*                     out_http_code,
                char**                    out_resp,
                char*                     err_buf,
                size_t                    err_sz)
{
    if (out_http_code) {
        *out_http_code = 0;
    }
    if (out_resp) {
        *out_resp = NULL;
    }
    if (!cfg || !cfg->endpoint[0] || !path) {
        set_err(err_buf, err_sz, "qdrant endpoint not configured");
        return -1;
    }

    char base[512];
    snprintf(base, sizeof(base), "%s", cfg->endpoint);
    size_t blen = strlen(base);
    while (blen > 0 && base[blen - 1] == '/') {
        base[--blen] = '\0';
    }
    char url[768];
    snprintf(url, sizeof(url), "%s%s", base, path);

    char resolve_entry[320] = {0};
    if (mf_http_validate_and_resolve_url(
            url, sizeof(url), true, false, resolve_entry, sizeof(resolve_entry)) != 0) {
        set_err(err_buf, err_sz, "qdrant URL blocked by SSRF policy");
        return -1;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        set_err(err_buf, err_sz, "curl_easy_init failed");
        return -1;
    }

    struct curl_slist* headers = curl_slist_append(NULL, "Content-Type: application/json");
    if (cfg->api_key[0]) {
        char key_hdr[600];
        snprintf(key_hdr, sizeof(key_hdr), "api-key: %s", cfg->api_key);
        headers = curl_slist_append(headers, key_hdr);
        explicit_bzero(key_hdr, sizeof(key_hdr));
    }

    mf_curl_buf_t resp_buf = {.data = NULL, .size = 0, .cap = 0, .max_bytes = MF_CURL_MAX_4MB};
    struct curl_slist* resolve_list = mf_http_curl_apply_security(curl, resolve_entry, NULL, false);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
    if (body_json) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_json);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(body_json));
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, mf_curl_bounded_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_buf);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1500L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms > 0 ? timeout_ms : 2500L);

    CURLcode crc = curl_easy_perform(curl);
    long     code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    if (out_http_code) {
        *out_http_code = code;
    }

    if (resolve_list) {
        curl_slist_free_all(resolve_list);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (crc != CURLE_OK || resp_buf.overflow) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf,
                     err_sz,
                     "qdrant request error: %s",
                     resp_buf.overflow ? "response too large" : curl_easy_strerror(crc));
        }
        free(resp_buf.data);
        return -1;
    }
    if (out_resp) {
        *out_resp = resp_buf.data;
    } else {
        free(resp_buf.data);
    }
    return 0;
}

static const char*
eff_collection(const ai_vector_config_t* cfg)
{
    return (cfg && cfg->collection[0]) ? cfg->collection : "minefolio_memories";
}

static int
qdrant_health_check(const ai_vector_config_t* cfg, char* err_buf, size_t err_sz)
{
    long  code = 0;
    char* resp = NULL;
    if (qdrant_http_req(cfg, "GET", "/healthz", NULL, 1500, &code, &resp, err_buf, err_sz) != 0) {
        return -1;
    }
    free(resp);
    if (code < 200 || code >= 300) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "qdrant /healthz returned HTTP %ld", code);
        }
        return -1;
    }
    return 0;
}

static void
qdrant_create_payload_index(const ai_vector_config_t* cfg,
                            const char*               col,
                            const char*               field_name,
                            const char*               schema_type)
{
    char path[256];
    snprintf(path, sizeof(path), "/collections/%s/index", col);
    csilk_json_t* body = csilk_json_object();
    csilk_json_add_string(body, "field_name", field_name);
    csilk_json_add_string(body, "field_schema", schema_type);
    size_t slen = 0;
    char*  s = csilk_json_serialize(body, &slen);
    csilk_json_free(body);
    if (s) {
        long  code = 0;
        char* resp = NULL;
        (void)qdrant_http_req(cfg, "PUT", path, s, 2000, &code, &resp, NULL, 0);
        free(resp);
        free(s);
    }
}

static int
qdrant_ensure_collection(const ai_vector_config_t* cfg, size_t dim, char* err_buf, size_t err_sz)
{
    if (!cfg || dim == 0) {
        set_err(err_buf, err_sz, "invalid collection dimension");
        return -1;
    }
    const char* col = eff_collection(cfg);
    char        path[256];
    snprintf(path, sizeof(path), "/collections/%s", col);

    long  code = 0;
    char* resp = NULL;
    if (qdrant_http_req(cfg, "GET", path, NULL, 2000, &code, &resp, err_buf, err_sz) != 0) {
        return -1;
    }
    free(resp);
    if (code >= 200 && code < 300) {
        return 0;
    }

    csilk_json_t* req = csilk_json_object();
    csilk_json_t* vecs = csilk_json_object();
    csilk_json_add_int(vecs, "size", (int64_t)dim);
    csilk_json_add_string(vecs, "distance", "Cosine");
    csilk_json_add_object(req, "vectors", vecs);
    size_t slen = 0;
    char*  s = csilk_json_serialize(req, &slen);
    csilk_json_free(req);
    if (!s) {
        return -1;
    }

    code = 0;
    resp = NULL;
    int rc = qdrant_http_req(cfg, "PUT", path, s, 3000, &code, &resp, err_buf, err_sz);
    free(s);
    free(resp);
    if (rc != 0 || code < 200 || code >= 300) {
        if (rc == 0 && err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "qdrant create collection failed HTTP %ld", code);
        }
        return -1;
    }

    qdrant_create_payload_index(cfg, col, "user_id", "integer");
    qdrant_create_payload_index(cfg, col, "ledger_id", "integer");
    qdrant_create_payload_index(cfg, col, "status", "keyword");
    qdrant_create_payload_index(cfg, col, "kind", "keyword");
    return 0;
}

static csilk_json_t*
float_vec_to_json(const float* vec, size_t dim)
{
    csilk_json_t* arr = csilk_json_array();
    for (size_t i = 0; i < dim; i++) {
        csilk_json_array_append(arr, csilk_json_number((double)vec[i]));
    }
    return arr;
}

static int
qdrant_upsert_point(const ai_vector_config_t* cfg,
                    int64_t                   point_id,
                    const float*              vec,
                    size_t                    dim,
                    const csilk_json_t*       payload,
                    char*                     err_buf,
                    size_t                    err_sz)
{
    if (!cfg || point_id <= 0 || !vec || dim == 0) {
        set_err(err_buf, err_sz, "invalid upsert arguments");
        return -1;
    }
    if (qdrant_ensure_collection(cfg, dim, err_buf, err_sz) != 0) {
        return -1;
    }

    csilk_json_t* root = csilk_json_object();
    csilk_json_t* pts = csilk_json_array();
    csilk_json_t* pt = csilk_json_object();
    csilk_json_add_int(pt, "id", point_id);
    csilk_json_add_array(pt, "vector", float_vec_to_json(vec, dim));
    if (payload) {
        csilk_json_add_object(pt, "payload", csilk_json_copy(payload));
    }
    csilk_json_array_append(pts, pt);
    csilk_json_add_array(root, "points", pts);

    size_t slen = 0;
    char*  s = csilk_json_serialize(root, &slen);
    csilk_json_free(root);
    if (!s) {
        return -1;
    }

    char path[256];
    snprintf(path, sizeof(path), "/collections/%s/points?wait=true", eff_collection(cfg));
    long  code = 0;
    char* resp = NULL;
    int   rc = qdrant_http_req(cfg, "PUT", path, s, 3000, &code, &resp, err_buf, err_sz);
    free(s);
    free(resp);
    if (rc != 0 || code < 200 || code >= 300) {
        if (rc == 0 && err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "qdrant upsert HTTP %ld", code);
        }
        return -1;
    }
    return 0;
}

static int
qdrant_delete_point(const ai_vector_config_t* cfg, int64_t point_id, char* err_buf, size_t err_sz)
{
    if (!cfg || point_id <= 0) {
        return -1;
    }
    csilk_json_t* root = csilk_json_object();
    csilk_json_t* pts = csilk_json_array();
    csilk_json_array_append(pts, csilk_json_int(point_id));
    csilk_json_add_array(root, "points", pts);

    size_t slen = 0;
    char*  s = csilk_json_serialize(root, &slen);
    csilk_json_free(root);
    if (!s) {
        return -1;
    }

    char path[256];
    snprintf(path, sizeof(path), "/collections/%s/points/delete?wait=true", eff_collection(cfg));
    long  code = 0;
    char* resp = NULL;
    int   rc = qdrant_http_req(cfg, "POST", path, s, 2500, &code, &resp, err_buf, err_sz);
    free(s);
    free(resp);
    if (rc != 0) {
        return -1;
    }
    if (code == 404) {
        return 0; /* collection 不存在视为已删除 */
    }
    if (code < 200 || code >= 300) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "qdrant delete HTTP %ld", code);
        }
        return -1;
    }
    return 0;
}

static int
qdrant_delete_by_user(const ai_vector_config_t* cfg,
                      int64_t                   user_id,
                      char*                     err_buf,
                      size_t                    err_sz)
{
    if (!cfg || user_id <= 0) {
        return -1;
    }
    csilk_json_t* root = csilk_json_object();
    csilk_json_t* filter = csilk_json_object();
    csilk_json_t* must = csilk_json_array();
    csilk_json_t* cond = csilk_json_object();
    csilk_json_t* match = csilk_json_object();
    csilk_json_add_int(match, "value", user_id);
    csilk_json_add_string(cond, "key", "user_id");
    csilk_json_add_object(cond, "match", match);
    csilk_json_array_append(must, cond);
    csilk_json_add_array(filter, "must", must);
    csilk_json_add_object(root, "filter", filter);

    size_t slen = 0;
    char*  s = csilk_json_serialize(root, &slen);
    csilk_json_free(root);
    if (!s) {
        return -1;
    }

    char path[256];
    snprintf(path, sizeof(path), "/collections/%s/points/delete?wait=true", eff_collection(cfg));
    long  code = 0;
    char* resp = NULL;
    int   rc = qdrant_http_req(cfg, "POST", path, s, 3000, &code, &resp, err_buf, err_sz);
    free(s);
    free(resp);
    if (rc != 0) {
        return -1;
    }
    if (code == 404) {
        return 0;
    }
    if (code < 200 || code >= 300) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "qdrant delete_by_user HTTP %ld", code);
        }
        return -1;
    }
    return 0;
}

static int
qdrant_search_filtered(const ai_vector_config_t* cfg,
                       const float*              vec,
                       size_t                    dim,
                       int64_t                   user_id,
                       int64_t                   ledger_id,
                       int                       limit,
                       float                     min_score,
                       mf_vector_hit_t*          out_hits,
                       size_t                    max_hits,
                       size_t*                   out_count,
                       char*                     err_buf,
                       size_t                    err_sz)
{
    if (out_count) {
        *out_count = 0;
    }
    if (!cfg || !vec || dim == 0 || user_id <= 0 || !out_hits || max_hits == 0 || !out_count) {
        set_err(err_buf, err_sz, "invalid search arguments");
        return -1;
    }
    if (limit <= 0) {
        limit = (int)max_hits;
    }
    if ((size_t)limit > max_hits) {
        limit = (int)max_hits;
    }

    csilk_json_t* root = csilk_json_object();
    csilk_json_add_array(root, "vector", float_vec_to_json(vec, dim));
    csilk_json_add_int(root, "limit", limit);
    csilk_json_add_bool(root, "with_payload", true);
    if (min_score > 0.0f) {
        csilk_json_add_number(root, "score_threshold", (double)min_score);
    }

    csilk_json_t* filter = csilk_json_object();
    csilk_json_t* must = csilk_json_array();

    /* 强租户隔离：user_id == X */
    csilk_json_t* c_user = csilk_json_object();
    csilk_json_t* m_user = csilk_json_object();
    csilk_json_add_int(m_user, "value", user_id);
    csilk_json_add_string(c_user, "key", "user_id");
    csilk_json_add_object(c_user, "match", m_user);
    csilk_json_array_append(must, c_user);

    /* 仅检索 active 条目 */
    csilk_json_t* c_stat = csilk_json_object();
    csilk_json_t* m_stat = csilk_json_object();
    csilk_json_add_string(m_stat, "value", "active");
    csilk_json_add_string(c_stat, "key", "status");
    csilk_json_add_object(c_stat, "match", m_stat);
    csilk_json_array_append(must, c_stat);

    if (ledger_id > 0) {
        csilk_json_t* c_lid = csilk_json_object();
        csilk_json_t* m_lid = csilk_json_object();
        csilk_json_t* any_arr = csilk_json_array();
        csilk_json_array_append(any_arr, csilk_json_int(0));
        csilk_json_array_append(any_arr, csilk_json_int(ledger_id));
        csilk_json_add_array(m_lid, "any", any_arr);
        csilk_json_add_string(c_lid, "key", "ledger_id");
        csilk_json_add_object(c_lid, "match", m_lid);
        csilk_json_array_append(must, c_lid);
    }

    csilk_json_add_array(filter, "must", must);
    csilk_json_add_object(root, "filter", filter);

    size_t slen = 0;
    char*  s = csilk_json_serialize(root, &slen);
    csilk_json_free(root);
    if (!s) {
        return -1;
    }

    char path[256];
    snprintf(path, sizeof(path), "/collections/%s/points/search", eff_collection(cfg));
    long  code = 0;
    char* resp = NULL;
    int   rc = qdrant_http_req(cfg, "POST", path, s, 1500, &code, &resp, err_buf, err_sz);
    free(s);
    if (rc != 0) {
        free(resp);
        return -1;
    }
    if (code == 404) {
        free(resp);
        *out_count = 0;
        return 0;
    }
    if (code < 200 || code >= 300 || !resp) {
        free(resp);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "qdrant search HTTP %ld", code);
        }
        return -1;
    }

    csilk_json_t* rjson = csilk_json_parse(resp);
    free(resp);
    if (!rjson) {
        set_err(err_buf, err_sz, "invalid qdrant search JSON");
        return -1;
    }

    const csilk_json_t* arr = csilk_json_get(rjson, "result");
    size_t              cnt = 0;
    if (arr && csilk_json_is_array(arr)) {
        size_t n = csilk_json_array_size(arr);
        for (size_t i = 0; i < n && cnt < max_hits; i++) {
            const csilk_json_t* item = csilk_json_array_get(arr, i);
            if (!item) {
                continue;
            }
            const csilk_json_t* id_node = csilk_json_get(item, "id");
            int64_t             pid =
                (id_node && csilk_json_is_number(id_node))
                                ? (int64_t)csilk_json_number_value(id_node)
                                : db_get_int(item, "id");
            if (pid <= 0) {
                continue;
            }
            const csilk_json_t* sc_node = csilk_json_get(item, "score");
            float               score =
                (sc_node && csilk_json_is_number(sc_node)) ? (float)csilk_json_number_value(sc_node)
                                                           : 0.0f;
            memset(&out_hits[cnt], 0, sizeof(out_hits[cnt]));
            out_hits[cnt].id = pid;
            out_hits[cnt].score = score;

            const csilk_json_t* pl = csilk_json_get(item, "payload");
            if (pl && csilk_json_is_object(pl)) {
                const char* k = csilk_json_get_string(pl, "kind");
                const char* mk = csilk_json_get_string(pl, "memory_key");
                if (k) {
                    snprintf(out_hits[cnt].kind, sizeof(out_hits[cnt].kind), "%s", k);
                }
                if (mk) {
                    snprintf(
                        out_hits[cnt].memory_key, sizeof(out_hits[cnt].memory_key), "%s", mk);
                }
                out_hits[cnt].ledger_id = db_get_int(pl, "ledger_id");
            }
            cnt++;
        }
    }
    csilk_json_free(rjson);
    *out_count = cnt;
    return 0;
}

static const mf_vector_store_ops_t s_qdrant_ops = {
    .health_check = qdrant_health_check,
    .ensure_collection = qdrant_ensure_collection,
    .upsert_point = qdrant_upsert_point,
    .delete_point = qdrant_delete_point,
    .delete_by_user = qdrant_delete_by_user,
    .search_filtered = qdrant_search_filtered,
};

static const mf_vector_store_ops_t*
active_ops(const ai_vector_config_t* cfg)
{
    if (s_mock_ops) {
        return s_mock_ops;
    }
    if (mf_vector_store_is_enabled(cfg)) {
        return &s_qdrant_ops;
    }
    return NULL;
}

int
mf_vector_store_health_check(const ai_vector_config_t* cfg, char* err_buf, size_t err_sz)
{
    const mf_vector_store_ops_t* ops = active_ops(cfg);
    if (!ops || !ops->health_check) {
        set_err(err_buf, err_sz, "vector store not enabled");
        return -1;
    }
    return ops->health_check(cfg, err_buf, err_sz);
}

int
mf_vector_store_ensure_collection(const ai_vector_config_t* cfg,
                                  size_t                    dim,
                                  char*                     err_buf,
                                  size_t                    err_sz)
{
    const mf_vector_store_ops_t* ops = active_ops(cfg);
    if (!ops || !ops->ensure_collection) {
        set_err(err_buf, err_sz, "vector store not enabled");
        return -1;
    }
    return ops->ensure_collection(cfg, dim, err_buf, err_sz);
}

int
mf_vector_store_upsert_point(const ai_vector_config_t* cfg,
                             int64_t                   point_id,
                             const float*              vec,
                             size_t                    dim,
                             const csilk_json_t*       payload,
                             char*                     err_buf,
                             size_t                    err_sz)
{
    const mf_vector_store_ops_t* ops = active_ops(cfg);
    if (!ops || !ops->upsert_point) {
        set_err(err_buf, err_sz, "vector store not enabled");
        return -1;
    }
    return ops->upsert_point(cfg, point_id, vec, dim, payload, err_buf, err_sz);
}

int
mf_vector_store_delete_point(const ai_vector_config_t* cfg,
                             int64_t                   point_id,
                             char*                     err_buf,
                             size_t                    err_sz)
{
    const mf_vector_store_ops_t* ops = active_ops(cfg);
    if (!ops || !ops->delete_point) {
        set_err(err_buf, err_sz, "vector store not enabled");
        return -1;
    }
    return ops->delete_point(cfg, point_id, err_buf, err_sz);
}

int
mf_vector_store_delete_by_user(const ai_vector_config_t* cfg,
                               int64_t                   user_id,
                               char*                     err_buf,
                               size_t                    err_sz)
{
    const mf_vector_store_ops_t* ops = active_ops(cfg);
    if (!ops || !ops->delete_by_user) {
        set_err(err_buf, err_sz, "vector store not enabled");
        return -1;
    }
    return ops->delete_by_user(cfg, user_id, err_buf, err_sz);
}

int
mf_vector_store_search_filtered(const ai_vector_config_t* cfg,
                                const float*              vec,
                                size_t                    dim,
                                int64_t                   user_id,
                                int64_t                   ledger_id,
                                int                       limit,
                                float                     min_score,
                                mf_vector_hit_t*          out_hits,
                                size_t                    max_hits,
                                size_t*                   out_count,
                                char*                     err_buf,
                                size_t                    err_sz)
{
    const mf_vector_store_ops_t* ops = active_ops(cfg);
    if (!ops || !ops->search_filtered) {
        set_err(err_buf, err_sz, "vector store not enabled");
        return -1;
    }
    return ops->search_filtered(
        cfg, vec, dim, user_id, ledger_id, limit, min_score, out_hits, max_hits, out_count, err_buf, err_sz);
}
