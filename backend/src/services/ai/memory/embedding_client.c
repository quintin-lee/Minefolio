#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/embedding_cache.h"
#include "common/http_safety.h"
#include "services/ai/model/provider.h"
#include "csilk/csilk.h"
#include <ctype.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static ai_embedding_test_fn_t s_test_fn = NULL;
static void*                  s_test_ud = NULL;
static _Thread_local CURL*    tl_emb_curl = NULL;

void
ai_embedding_thread_curl_init(void)
{
    if (!tl_emb_curl) {
        tl_emb_curl = curl_easy_init();
    }
}

void
ai_embedding_thread_curl_cleanup(void)
{
    if (tl_emb_curl) {
        curl_easy_cleanup(tl_emb_curl);
        tl_emb_curl = NULL;
    }
}

void
ai_embedding_set_test_fn(ai_embedding_test_fn_t fn, void* user_data)
{
    s_test_fn = fn;
    s_test_ud = user_data;
    ai_embedding_cache_reset();
}

static bool
extract_url_host(const char* url, char* host_out, size_t host_cap)
{
    if (!url || !host_out || host_cap < 2) {
        return false;
    }
    host_out[0] = '\0';
    const char* p = NULL;
    if (strncmp(url, "https://", 8) == 0) {
        p = url + 8;
    } else if (strncmp(url, "http://", 7) == 0) {
        p = url + 7;
    } else {
        return false;
    }
    if (*p == '[') {
        p++;
        const char* endb = strchr(p, ']');
        if (!endb) {
            return false;
        }
        size_t len = (size_t)(endb - p);
        if (len == 0 || len >= host_cap) {
            return false;
        }
        memcpy(host_out, p, len);
        host_out[len] = '\0';
        return true;
    }
    size_t i = 0;
    while (p[i] && p[i] != '/' && p[i] != ':' && p[i] != '?' && p[i] != '#' && i + 1 < host_cap) {
        host_out[i] = p[i];
        i++;
    }
    host_out[i] = '\0';
    return i > 0;
}

bool
ai_embedding_is_local_endpoint(const char* base_url, const char* provider_id)
{
    if (provider_id && provider_id[0]) {
        const char* drv = ai_model_resolve_driver(provider_id, base_url);
        if (drv && strcmp(drv, "ollama") == 0) {
            return true;
        }
    }
    if (!base_url || !base_url[0]) {
        return false;
    }
    char host[256];
    if (!extract_url_host(base_url, host, sizeof(host))) {
        return false;
    }
    if (mf_http_host_is_private_literal(host)) {
        return true;
    }
    /* Docker Compose 内部单标签服务名（如 ollama / tei）视为本地网络 */
    if (strchr(host, '.') == NULL && strchr(host, ':') == NULL) {
        return true;
    }
    return false;
}

void
ai_embedding_resolve_endpoint(const ai_config_t*        cfg,
                                const ai_vector_config_t* vcfg,
                                ai_embedding_endpoint_t*  out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));

    ai_vector_config_t eff;
    ai_vector_config_resolve_effective(vcfg ? vcfg : (cfg ? &cfg->vector : NULL), &eff);

    const ai_provider_t* prov = NULL;
    if (cfg && eff.embedding_provider[0]) {
        prov = ai_config_find_provider(cfg, eff.embedding_provider);
    } else if (cfg && !eff.embedding_base_url[0] && eff.embedding_model[0] &&
               cfg->default_provider[0]) {
        prov = ai_config_find_provider(cfg, cfg->default_provider);
    }

    if (eff.embedding_provider[0]) {
        snprintf(out->provider_id, sizeof(out->provider_id), "%s", eff.embedding_provider);
    } else if (prov) {
        snprintf(out->provider_id, sizeof(out->provider_id), "%s", prov->id);
    }

    if (eff.embedding_base_url[0]) {
        snprintf(out->base_url, sizeof(out->base_url), "%s", eff.embedding_base_url);
    } else if (prov) {
        if (prov->base_url[0]) {
            snprintf(out->base_url, sizeof(out->base_url), "%s", prov->base_url);
        } else {
            const char* drv = ai_model_resolve_driver(prov->id, "");
            snprintf(out->base_url,
                     sizeof(out->base_url),
                     "%s",
                     (drv && strcmp(drv, "ollama") == 0) ? "http://localhost:11434/v1"
                                                         : "https://api.openai.com/v1");
        }
    }

    if (eff.embedding_api_key[0]) {
        snprintf(out->api_key, sizeof(out->api_key), "%s", eff.embedding_api_key);
    } else if (prov) {
        (void)ai_provider_resolve_api_key(prov, out->api_key, sizeof(out->api_key));
    }

    if (eff.embedding_model[0]) {
        snprintf(out->model, sizeof(out->model), "%s", eff.embedding_model);
    } else if (out->base_url[0]) {
        bool local_hint = ai_embedding_is_local_endpoint(out->base_url, out->provider_id);
        snprintf(out->model,
                 sizeof(out->model),
                 "%s",
                 local_hint ? "bge-m3" : "text-embedding-3-small");
    }

    out->is_local = ai_embedding_is_local_endpoint(out->base_url, out->provider_id);
    out->configured = (out->base_url[0] != '\0' && out->model[0] != '\0');
    explicit_bzero(eff.api_key, sizeof(eff.api_key));
    explicit_bzero(eff.embedding_api_key, sizeof(eff.embedding_api_key));
}

bool
ai_embedding_allowed_for_privacy(ai_privacy_mode_t mode, const ai_embedding_endpoint_t* ep)
{
    if (!ep || !ep->configured) {
        return false;
    }
    if (mode == AI_PRIVACY_RATIO_ONLY && !ep->is_local) {
        return false;
    }
    return true;
}

void
ai_embedding_endpoint_clear(ai_embedding_endpoint_t* ep)
{
    if (ep) {
        explicit_bzero(ep, sizeof(*ep));
    }
}

static bool
ends_with_str(const char* s, const char* suffix)
{
    if (!s || !suffix) {
        return false;
    }
    size_t sl = strlen(s);
    size_t su = strlen(suffix);
    return sl >= su && strcmp(s + sl - su, suffix) == 0;
}

static bool
contains_ci(const char* hay, const char* needle)
{
    if (!hay || !needle || !needle[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

void
ai_embedding_build_url(const char* base_url, char* url_out, size_t url_cap)
{
    if (!url_out || url_cap == 0) {
        return;
    }
    url_out[0] = '\0';
    if (!base_url || !base_url[0]) {
        return;
    }

    char base[512];
    snprintf(base, sizeof(base), "%s", base_url);
    size_t blen = strlen(base);
    while (blen > 0 && base[blen - 1] == '/') {
        base[--blen] = '\0';
    }
    if (blen == 0) {
        return;
    }

    if (ends_with_str(base, "/embeddings")) {
        snprintf(url_out, url_cap, "%s", base);
        return;
    }
    if (ends_with_str(base, "/chat/completions")) {
        blen -= strlen("/chat/completions");
        base[blen] = '\0';
    } else if (ends_with_str(base, "/messages")) {
        blen -= strlen("/messages");
        base[blen] = '\0';
    }

    const char* scheme = strstr(base, "://");
    if (scheme && !strchr(scheme + 3, '/')) {
        snprintf(url_out, url_cap, "%s/v1/embeddings", base);
    } else {
        snprintf(url_out, url_cap, "%s/embeddings", base);
    }
}

bool
ai_embedding_needs_nvidia_input_type(const char* base_url, const char* model)
{
    if (!model || !model[0]) {
        return false;
    }
    if (strncasecmp(model, "nvidia/", 7) == 0) {
        return true;
    }
    if ((contains_ci(model, "nv-embed") || contains_ci(model, "nemotron")) &&
        contains_ci(base_url, "nvidia.com")) {
        return true;
    }
    return false;
}

static void
sanitize_error_snippet(const char* src, char* dst, size_t dst_cap)
{
    if (!dst || dst_cap == 0) {
        return;
    }
    dst[0] = '\0';
    if (!src) {
        return;
    }
    while (*src && (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n')) {
        src++;
    }
    size_t out_i = 0;
    bool   prev_space = false;
    for (const char* p = src; *p && out_i + 1 < dst_cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_space && out_i > 0) {
                dst[out_i++] = ' ';
                prev_space = true;
            }
        } else if (c >= 0x20 && c != 0x7f) {
            dst[out_i++] = (char)c;
            prev_space = false;
        }
    }
    while (out_i > 0 && dst[out_i - 1] == ' ') {
        out_i--;
    }
    dst[out_i] = '\0';
}

void
ai_embedding_format_http_error(long        http_code,
                               const char* resp_body,
                               char*       err_buf,
                               size_t      err_sz)
{
    if (!err_buf || err_sz == 0) {
        return;
    }
    char detail[144] = {0};
    if (resp_body && resp_body[0]) {
        csilk_json_t* err_json = csilk_json_parse(resp_body);
        if (err_json) {
            const char*         msg = NULL;
            const csilk_json_t* err_obj = csilk_json_get(err_json, "error");
            if (err_obj && csilk_json_is_object(err_obj)) {
                msg = csilk_json_get_string(err_obj, "message");
            }
            if (!msg || !msg[0]) {
                msg = csilk_json_get_string(err_json, "error");
            }
            if (!msg || !msg[0]) {
                msg = csilk_json_get_string(err_json, "detail");
            }
            if (!msg || !msg[0]) {
                msg = csilk_json_get_string(err_json, "message");
            }
            if (!msg || !msg[0]) {
                msg = csilk_json_get_string(err_json, "title");
            }
            if (msg && msg[0]) {
                sanitize_error_snippet(msg, detail, sizeof(detail));
            }
            csilk_json_free(err_json);
        }
        if (!detail[0]) {
            sanitize_error_snippet(resp_body, detail, sizeof(detail));
        }
    }
    if (detail[0]) {
        snprintf(err_buf, err_sz, "embedding HTTP %ld: %s", http_code, detail);
    } else {
        snprintf(err_buf, err_sz, "embedding HTTP %ld", http_code);
    }
}

static int
perform_embedding_http(const ai_embedding_endpoint_t* ep,
                       const char*                    req_json,
                       size_t                         req_len,
                       int                            timeout_ms,
                       csilk_json_t**                 out_root,
                       char*                          err_buf,
                       size_t                         err_sz)
{
    *out_root = NULL;
    if (!ep || !ep->configured) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding endpoint not configured");
        }
        return -1;
    }
    if (!ai_embedding_cb_allow(ep)) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding circuit breaker open");
        }
        return -1;
    }

    char url[640];
    ai_embedding_build_url(ep->base_url, url, sizeof(url));
    if (!url[0]) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding base URL empty");
        }
        return -1;
    }

    const char* env_proxy = NULL;
    if (!ep->is_local) {
        env_proxy = getenv("https_proxy");
        if (!env_proxy || !env_proxy[0]) {
            env_proxy = getenv("HTTPS_PROXY");
        }
        if (!env_proxy || !env_proxy[0]) {
            env_proxy = getenv("http_proxy");
        }
        if (!env_proxy || !env_proxy[0]) {
            env_proxy = getenv("HTTP_PROXY");
        }
    }
    bool has_proxy = (env_proxy && env_proxy[0]);
    bool allow_local = ep->is_local || ai_provider_allow_local(ep->provider_id);
    char resolve_entry[320] = {0};
    if (mf_http_validate_and_resolve_url(
            url, sizeof(url), allow_local, has_proxy, resolve_entry, sizeof(resolve_entry)) != 0) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding URL blocked by SSRF policy");
        }
        return -1;
    }

    bool  own_curl = false;
    CURL* curl = tl_emb_curl;
    if (curl) {
        curl_easy_reset(curl);
    } else {
        curl = curl_easy_init();
        own_curl = true;
    }
    if (!curl) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "curl_easy_init failed");
        }
        return -1;
    }

    struct curl_slist* headers = curl_slist_append(NULL, "Content-Type: application/json");
    if (ep->api_key[0]) {
        char auth_hdr[600];
        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", ep->api_key);
        headers = curl_slist_append(headers, auth_hdr);
        explicit_bzero(auth_hdr, sizeof(auth_hdr));
    }

    mf_curl_buf_t      resp_buf = {.data = NULL, .size = 0, .cap = 0, .max_bytes = MF_CURL_MAX_4MB};
    struct curl_slist* resolve_list =
        mf_http_curl_apply_security(curl, resolve_entry, env_proxy, false);
    long total_ms = timeout_ms > 0 ? (long)timeout_ms : 10000L;
    long conn_ms = total_ms < 5000L ? total_ms : 5000L;
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req_json);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)req_len);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, mf_curl_bounded_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_buf);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, conn_ms);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, total_ms);

    CURLcode crc = curl_easy_perform(curl);
    long     http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

    if (resolve_list) {
        curl_slist_free_all(resolve_list);
    }
    curl_slist_free_all(headers);
    if (own_curl) {
        curl_easy_cleanup(curl);
    } else {
        curl_easy_reset(curl);
    }

    if (crc != CURLE_OK || resp_buf.overflow || http_code < 200 || http_code >= 300 ||
        !resp_buf.data) {
        char log_err[256] = {0};
        if (crc != CURLE_OK) {
            snprintf(log_err, sizeof(log_err), "embedding curl error: %s", curl_easy_strerror(crc));
        } else if (resp_buf.overflow) {
            snprintf(log_err, sizeof(log_err), "embedding response exceeded limit");
        } else {
            ai_embedding_format_http_error(http_code, resp_buf.data, log_err, sizeof(log_err));
        }
        CSILK_LOG_W("ai_embedding: POST %s model=%s timeout=%ldms failed (%s)",
                    url,
                    ep->model,
                    total_ms,
                    log_err);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "%s", log_err);
        }
        free(resp_buf.data);
        ai_embedding_cb_record_failure(ep);
        return -1;
    }

    csilk_json_t* root = csilk_json_parse(resp_buf.data);
    free(resp_buf.data);
    if (!root) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "invalid embedding JSON response");
        }
        ai_embedding_cb_record_failure(ep);
        return -1;
    }
    ai_embedding_cb_record_success(ep);
    *out_root = root;
    return 0;
}

static int
parse_embedding_array_item(const csilk_json_t* emb, float** out_vec, size_t* out_dim)
{
    if (!emb || !csilk_json_is_array(emb)) {
        return -1;
    }
    size_t dim = csilk_json_array_size(emb);
    if (dim == 0 || dim > 8192) {
        return -1;
    }
    float* vec = (float*)calloc(dim, sizeof(float));
    if (!vec) {
        return -1;
    }
    for (size_t i = 0; i < dim; i++) {
        vec[i] = (float)csilk_json_number_value(csilk_json_array_get(emb, i));
    }
    *out_vec = vec;
    *out_dim = dim;
    return 0;
}

int
ai_embedding_generate_ex(const ai_embedding_endpoint_t* ep,
                         const char*                    text,
                         const char*                    input_type,
                         int                            timeout_ms,
                         float**                        out_vec,
                         size_t*                        out_dim,
                         char*                          err_buf,
                         size_t                         err_sz)
{
    if (out_vec) {
        *out_vec = NULL;
    }
    if (out_dim) {
        *out_dim = 0;
    }
    if (err_buf && err_sz > 0) {
        err_buf[0] = '\0';
    }
    if (!text || !text[0] || !out_vec || !out_dim) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "invalid embedding arguments");
        }
        return -1;
    }

    if (s_test_fn) {
        int trc = s_test_fn(text, out_vec, out_dim, s_test_ud);
        if (trc != 0 && err_buf && err_sz > 0 && !err_buf[0]) {
            snprintf(err_buf, err_sz, "test embedding hook failed");
        }
        return trc;
    }

    bool is_query = (input_type && strcmp(input_type, "query") == 0);
    if (is_query && ai_embedding_cache_lookup(ep, input_type, text, out_vec, out_dim)) {
        return 0;
    }

    csilk_json_t* req = csilk_json_object();
    csilk_json_add_string(req, "model", ep ? ep->model : "");
    if (ep && ai_embedding_needs_nvidia_input_type(ep->base_url, ep->model)) {
        csilk_json_t* inp = csilk_json_array();
        csilk_json_array_append(inp, csilk_json_string_new(text));
        csilk_json_add_array(req, "input", inp);
        csilk_json_add_string(
            req, "input_type", (input_type && input_type[0]) ? input_type : "passage");
        csilk_json_add_string(req, "encoding_format", "float");
        csilk_json_add_string(req, "truncate", "END");
    } else {
        csilk_json_add_string(req, "input", text);
    }
    size_t req_len = 0;
    char*  req_json = csilk_json_serialize(req, &req_len);
    csilk_json_free(req);
    if (!req_json) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "failed to serialize embedding request");
        }
        return -1;
    }

    csilk_json_t* root = NULL;
    int           hrc = perform_embedding_http(ep, req_json, req_len, timeout_ms, &root, err_buf, err_sz);
    free(req_json);
    if (hrc != 0 || !root) {
        return -1;
    }

    const csilk_json_t* data = csilk_json_get(root, "data");
    const csilk_json_t* emb = NULL;
    if (data && csilk_json_is_array(data) && csilk_json_array_size(data) > 0) {
        const csilk_json_t* first = csilk_json_array_get(data, 0);
        emb = first ? csilk_json_get(first, "embedding") : NULL;
    }
    float* vec = NULL;
    size_t dim = 0;
    int    prc = parse_embedding_array_item(emb, &vec, &dim);
    csilk_json_free(root);
    if (prc != 0 || !vec) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding vector missing or invalid in response");
        }
        return -1;
    }

    if (is_query) {
        ai_embedding_cache_store(ep, input_type, text, vec, dim);
    }
    *out_vec = vec;
    *out_dim = dim;
    return 0;
}

int
ai_embedding_generate_batch(const ai_embedding_endpoint_t* ep,
                            const char* const*             texts,
                            size_t                         count,
                            const char*                    input_type,
                            int                            timeout_ms,
                            float***                       out_vecs,
                            size_t*                        out_dim,
                            char*                          err_buf,
                            size_t                         err_sz)
{
    if (out_vecs) {
        *out_vecs = NULL;
    }
    if (out_dim) {
        *out_dim = 0;
    }
    if (err_buf && err_sz > 0) {
        err_buf[0] = '\0';
    }
    if (!texts || count == 0 || !out_vecs || !out_dim) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "invalid batch embedding arguments");
        }
        return -1;
    }

    float** vecs = (float**)calloc(count, sizeof(float*));
    if (!vecs) {
        return -1;
    }

    if (s_test_fn) {
        size_t common_dim = 0;
        for (size_t i = 0; i < count; i++) {
            size_t d = 0;
            if (!texts[i] || !texts[i][0] ||
                s_test_fn(texts[i], &vecs[i], &d, s_test_ud) != 0 || !vecs[i] || d == 0 ||
                (common_dim > 0 && d != common_dim)) {
                for (size_t j = 0; j < count; j++) {
                    free(vecs[j]);
                }
                free(vecs);
                if (err_buf && err_sz > 0 && !err_buf[0]) {
                    snprintf(err_buf, err_sz, "test batch embedding hook failed");
                }
                return -1;
            }
            common_dim = d;
        }
        *out_vecs = vecs;
        *out_dim = common_dim;
        return 0;
    }

    csilk_json_t* req = csilk_json_object();
    csilk_json_add_string(req, "model", ep ? ep->model : "");
    csilk_json_t* inp = csilk_json_array();
    for (size_t i = 0; i < count; i++) {
        csilk_json_array_append(inp, csilk_json_string_new(texts[i] ? texts[i] : ""));
    }
    csilk_json_add_array(req, "input", inp);
    if (ep && ai_embedding_needs_nvidia_input_type(ep->base_url, ep->model)) {
        csilk_json_add_string(
            req, "input_type", (input_type && input_type[0]) ? input_type : "passage");
        csilk_json_add_string(req, "encoding_format", "float");
        csilk_json_add_string(req, "truncate", "END");
    }
    size_t req_len = 0;
    char*  req_json = csilk_json_serialize(req, &req_len);
    csilk_json_free(req);
    if (!req_json) {
        free(vecs);
        return -1;
    }

    csilk_json_t* root = NULL;
    int           hrc = perform_embedding_http(ep, req_json, req_len, timeout_ms, &root, err_buf, err_sz);
    free(req_json);
    if (hrc != 0 || !root) {
        free(vecs);
        return -1;
    }

    const csilk_json_t* data = csilk_json_get(root, "data");
    size_t              common_dim = 0;
    bool                ok = (data && csilk_json_is_array(data) && csilk_json_array_size(data) == count);
    if (ok) {
        for (size_t i = 0; i < count; i++) {
            const csilk_json_t* item = csilk_json_array_get(data, i);
            const csilk_json_t* idx_node = item ? csilk_json_get(item, "index") : NULL;
            size_t              slot = i;
            if (idx_node && csilk_json_is_number(idx_node)) {
                int64_t iv = (int64_t)csilk_json_number_value(idx_node);
                if (iv >= 0 && (size_t)iv < count) {
                    slot = (size_t)iv;
                }
            }
            const csilk_json_t* emb = item ? csilk_json_get(item, "embedding") : NULL;
            size_t              d = 0;
            if (vecs[slot] || parse_embedding_array_item(emb, &vecs[slot], &d) != 0 ||
                (common_dim > 0 && d != common_dim)) {
                ok = false;
                break;
            }
            common_dim = d;
        }
    }
    csilk_json_free(root);

    if (!ok || common_dim == 0) {
        for (size_t i = 0; i < count; i++) {
            free(vecs[i]);
        }
        free(vecs);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "batch embedding response invalid");
        }
        return -1;
    }

    *out_vecs = vecs;
    *out_dim = common_dim;
    return 0;
}

int
ai_embedding_generate(const ai_embedding_endpoint_t* ep,
                      const char*                    text,
                      int                            timeout_ms,
                      float**                        out_vec,
                      size_t*                        out_dim,
                      char*                          err_buf,
                      size_t                         err_sz)
{
    return ai_embedding_generate_ex(
        ep, text, "passage", timeout_ms, out_vec, out_dim, err_buf, err_sz);
}
