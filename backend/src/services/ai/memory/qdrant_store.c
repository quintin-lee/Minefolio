#include "services/ai/memory/vector_store.h"
#include "common/db.h"
#include "common/http_safety.h"
#include <curl/curl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const mf_vector_store_ops_t* s_mock_ops = NULL;

typedef struct {
    char   endpoint[512];
    char   collection[128];
    size_t dim;
    time_t checked_at;
} qdrant_col_cache_t;

static qdrant_col_cache_t s_col_cache = {0};
static pthread_mutex_t    s_col_cache_lock = PTHREAD_MUTEX_INITIALIZER;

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

static size_t
parse_qdrant_collection_dim(const char* resp)
{
    if (!resp || !resp[0]) {
        return 0;
    }
    csilk_json_t* rjson = csilk_json_parse(resp);
    if (!rjson) {
        return 0;
    }
    size_t              dim = 0;
    const csilk_json_t* res = csilk_json_get(rjson, "result");
    const csilk_json_t* cfg = res ? csilk_json_get(res, "config") : NULL;
    const csilk_json_t* params = cfg ? csilk_json_get(cfg, "params") : NULL;
    const csilk_json_t* vecs = params ? csilk_json_get(params, "vectors") : NULL;
    const csilk_json_t* sz_node = vecs ? csilk_json_get(vecs, "size") : NULL;
    if (sz_node && csilk_json_is_number(sz_node)) {
        double v = csilk_json_number_value(sz_node);
        if (v > 0.0) {
            dim = (size_t)v;
        }
    } else if (vecs) {
        int64_t iv = db_get_int(vecs, "size");
        if (iv > 0) {
            dim = (size_t)iv;
        }
    }
    csilk_json_free(rjson);
    return dim;
}

static void
col_cache_store(const ai_vector_config_t* cfg, const char* col, size_t dim)
{
    if (!cfg || !col || dim == 0) {
        return;
    }
    pthread_mutex_lock(&s_col_cache_lock);
    snprintf(s_col_cache.endpoint, sizeof(s_col_cache.endpoint), "%s", cfg->endpoint);
    snprintf(s_col_cache.collection, sizeof(s_col_cache.collection), "%s", col);
    s_col_cache.dim = dim;
    s_col_cache.checked_at = time(NULL);
    pthread_mutex_unlock(&s_col_cache_lock);
}

static bool
col_cache_lookup(const ai_vector_config_t* cfg, const char* col, size_t* out_dim)
{
    if (!cfg || !col || !out_dim) {
        return false;
    }
    bool   hit = false;
    time_t now = time(NULL);
    pthread_mutex_lock(&s_col_cache_lock);
    if (s_col_cache.dim > 0 && (now - s_col_cache.checked_at) < 300 &&
        strcmp(s_col_cache.endpoint, cfg->endpoint) == 0 &&
        strcmp(s_col_cache.collection, col) == 0) {
        *out_dim = s_col_cache.dim;
        hit = true;
    }
    pthread_mutex_unlock(&s_col_cache_lock);
    return hit;
}

static int
qdrant_get_collection_dim(const ai_vector_config_t* cfg,
                          size_t*                   out_dim,
                          char*                     err_buf,
                          size_t                    err_sz)
{
    if (out_dim) {
        *out_dim = 0;
    }
    if (!cfg || !out_dim) {
        return -1;
    }
    const char* col = eff_collection(cfg);
    size_t      cdim = 0;
    if (col_cache_lookup(cfg, col, &cdim)) {
        *out_dim = cdim;
        return 0;
    }
    char path[256];
    snprintf(path, sizeof(path), "/collections/%s", col);
    long  code = 0;
    char* resp = NULL;
    if (qdrant_http_req(cfg, "GET", path, NULL, 2000, &code, &resp, err_buf, err_sz) != 0) {
        return -1;
    }
    if (code == 404) {
        free(resp);
        *out_dim = 0;
        return 0;
    }
    if (code < 200 || code >= 300) {
        free(resp);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "qdrant get collection HTTP %ld", code);
        }
        return -1;
    }
    size_t dim = parse_qdrant_collection_dim(resp);
    free(resp);
    if (dim > 0) {
        col_cache_store(cfg, col, dim);
    }
    *out_dim = dim;
    return 0;
}

static int
qdrant_ensure_collection(const ai_vector_config_t* cfg, size_t dim, char* err_buf, size_t err_sz)
{
    if (!cfg || dim == 0) {
        set_err(err_buf, err_sz, "invalid collection dimension");
        return -1;
    }
    const char* col = eff_collection(cfg);
    size_t      cached_dim = 0;
    if (col_cache_lookup(cfg, col, &cached_dim)) {
        if (cached_dim == dim) {
            return 0;
        }
        if (err_buf && err_sz > 0) {
            snprintf(err_buf,
                     err_sz,
                     "qdrant collection dimension mismatch (collection=%zu, embedding=%zu)",
                     cached_dim,
                     dim);
        }
        return -1;
    }

    char path[256];
    snprintf(path, sizeof(path), "/collections/%s", col);

    long  code = 0;
    char* resp = NULL;
    if (qdrant_http_req(cfg, "GET", path, NULL, 2000, &code, &resp, err_buf, err_sz) != 0) {
        return -1;
    }
    if (code >= 200 && code < 300) {
        size_t existing_dim = parse_qdrant_collection_dim(resp);
        free(resp);
        if (existing_dim > 0) {
            col_cache_store(cfg, col, existing_dim);
            if (existing_dim != dim) {
                if (err_buf && err_sz > 0) {
                    snprintf(
                        err_buf,
                        err_sz,
                        "qdrant collection dimension mismatch (collection=%zu, embedding=%zu)",
                        existing_dim,
                        dim);
                }
                return -1;
            }
        }
        return 0;
    }
    free(resp);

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
    qdrant_create_payload_index(cfg, col, "expires_ts", "integer");
    col_cache_store(cfg, col, dim);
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
qdrant_post_delete_body(const ai_vector_config_t* cfg,
                        csilk_json_t*             root,
                        long                      timeout_ms,
                        const char*               err_tag,
                        char*                     err_buf,
                        size_t                    err_sz)
{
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
    int   rc = qdrant_http_req(cfg, "POST", path, s, timeout_ms, &code, &resp, err_buf, err_sz);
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
            snprintf(err_buf, err_sz, "%s HTTP %ld", err_tag, code);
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
    return qdrant_post_delete_body(cfg, root, 2500, "qdrant delete", err_buf, err_sz);
}

static void
append_match_int(csilk_json_t* arr, const char* key, int64_t val)
{
    csilk_json_t* c = csilk_json_object();
    csilk_json_t* m = csilk_json_object();
    csilk_json_add_int(m, "value", val);
    csilk_json_add_string(c, "key", key);
    csilk_json_add_object(c, "match", m);
    csilk_json_array_append(arr, c);
}

static void
append_match_str(csilk_json_t* arr, const char* key, const char* val)
{
    csilk_json_t* c = csilk_json_object();
    csilk_json_t* m = csilk_json_object();
    csilk_json_add_string(m, "value", val);
    csilk_json_add_string(c, "key", key);
    csilk_json_add_object(c, "match", m);
    csilk_json_array_append(arr, c);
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
    append_match_int(must, "user_id", user_id);
    csilk_json_add_array(filter, "must", must);
    csilk_json_add_object(root, "filter", filter);
    return qdrant_post_delete_body(cfg, root, 3000, "qdrant delete_by_user", err_buf, err_sz);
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

    /* 强租户隔离与仅检索 active 条目 */
    append_match_int(must, "user_id", user_id);
    append_match_str(must, "status", "active");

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

    /* 过滤已过期记忆（兼容无 expires_ts 字段的旧点、0 表示永不过期、以及 >= 当前时间） */
    {
        csilk_json_t* c_exp = csilk_json_object();
        csilk_json_t* exp_should = csilk_json_array();

        csilk_json_t* s1 = csilk_json_object();
        csilk_json_t* ie1 = csilk_json_object();
        csilk_json_add_string(ie1, "key", "expires_ts");
        csilk_json_add_object(s1, "is_empty", ie1);
        csilk_json_array_append(exp_should, s1);

        append_match_int(exp_should, "expires_ts", 0);

        csilk_json_t* s3 = csilk_json_object();
        csilk_json_t* r3 = csilk_json_object();
        csilk_json_add_int(r3, "gte", (int64_t)time(NULL));
        csilk_json_add_string(s3, "key", "expires_ts");
        csilk_json_add_object(s3, "range", r3);
        csilk_json_array_append(exp_should, s3);

        csilk_json_add_array(c_exp, "should", exp_should);
        csilk_json_array_append(must, c_exp);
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
    .get_collection_dim = qdrant_get_collection_dim,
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

#define VEC_DISPATCH(ops, field, err_buf, err_sz) \
    const mf_vector_store_ops_t* ops = active_ops(cfg); \
    if (!ops || !ops->field) {                          \
        set_err(err_buf, err_sz, "vector store not enabled"); \
        return -1;                                      \
    }

int mf_vector_store_health_check(const ai_vector_config_t* cfg, char* err_buf, size_t err_sz) {
    VEC_DISPATCH(ops, health_check, err_buf, err_sz);
    return ops->health_check(cfg, err_buf, err_sz);
}

int mf_vector_store_ensure_collection(const ai_vector_config_t* cfg, size_t dim, char* err_buf, size_t err_sz) {
    VEC_DISPATCH(ops, ensure_collection, err_buf, err_sz);
    return ops->ensure_collection(cfg, dim, err_buf, err_sz);
}

int mf_vector_store_upsert_point(const ai_vector_config_t* cfg, int64_t point_id, const float* vec, size_t dim,
                                 const csilk_json_t* payload, char* err_buf, size_t err_sz) {
    VEC_DISPATCH(ops, upsert_point, err_buf, err_sz);
    return ops->upsert_point(cfg, point_id, vec, dim, payload, err_buf, err_sz);
}

int mf_vector_store_delete_point(const ai_vector_config_t* cfg, int64_t point_id, char* err_buf, size_t err_sz) {
    VEC_DISPATCH(ops, delete_point, err_buf, err_sz);
    return ops->delete_point(cfg, point_id, err_buf, err_sz);
}

int mf_vector_store_delete_by_user(const ai_vector_config_t* cfg, int64_t user_id, char* err_buf, size_t err_sz) {
    VEC_DISPATCH(ops, delete_by_user, err_buf, err_sz);
    return ops->delete_by_user(cfg, user_id, err_buf, err_sz);
}

int mf_vector_store_search_filtered(const ai_vector_config_t* cfg, const float* vec, size_t dim, int64_t user_id,
                                    int64_t ledger_id, int limit, float min_score, mf_vector_hit_t* out_hits,
                                    size_t max_hits, size_t* out_count, char* err_buf, size_t err_sz) {
    VEC_DISPATCH(ops, search_filtered, err_buf, err_sz);
    return ops->search_filtered(
        cfg, vec, dim, user_id, ledger_id, limit, min_score, out_hits, max_hits, out_count, err_buf, err_sz);
}

int mf_vector_store_get_collection_dim(const ai_vector_config_t* cfg, size_t* out_dim, char* err_buf, size_t err_sz) {
    if (out_dim) *out_dim = 0;
    const mf_vector_store_ops_t* ops = active_ops(cfg);
    return (ops && ops->get_collection_dim) ? ops->get_collection_dim(cfg, out_dim, err_buf, err_sz) : 0;
}
