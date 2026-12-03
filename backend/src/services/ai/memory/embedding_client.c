#include "services/ai/memory/embedding_client.h"
#include "common/http_safety.h"
#include "services/ai/model/provider.h"
#include "csilk/csilk.h"
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static ai_embedding_test_fn_t s_test_fn = NULL;
static void*                  s_test_ud = NULL;

void
ai_embedding_set_test_fn(ai_embedding_test_fn_t fn, void* user_data)
{
    s_test_fn = fn;
    s_test_ud = user_data;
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

int
ai_embedding_generate(const ai_embedding_endpoint_t* ep,
                      const char*                    text,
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

    if (!ep || !ep->configured) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding endpoint not configured");
        }
        return -1;
    }

    char base[512];
    snprintf(base, sizeof(base), "%s", ep->base_url);
    size_t blen = strlen(base);
    while (blen > 0 && base[blen - 1] == '/') {
        base[--blen] = '\0';
    }
    char url[640];
    if (ends_with_str(base, "/embeddings")) {
        snprintf(url, sizeof(url), "%s", base);
    } else {
        snprintf(url, sizeof(url), "%s/embeddings", base);
    }

    bool allow_local = ep->is_local || ai_provider_allow_local(ep->provider_id);
    char resolve_entry[320] = {0};
    if (mf_http_validate_and_resolve_url(
            url, sizeof(url), allow_local, false, resolve_entry, sizeof(resolve_entry)) != 0) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding URL blocked by SSRF policy");
        }
        return -1;
    }

    csilk_json_t* req = csilk_json_object();
    csilk_json_add_string(req, "model", ep->model);
    csilk_json_add_string(req, "input", text);
    size_t req_len = 0;
    char*  req_json = csilk_json_serialize(req, &req_len);
    csilk_json_free(req);
    if (!req_json) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "failed to serialize embedding request");
        }
        return -1;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        free(req_json);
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

    mf_curl_buf_t resp_buf = {.data = NULL, .size = 0, .cap = 0, .max_bytes = MF_CURL_MAX_4MB};
    struct curl_slist* resolve_list = mf_http_curl_apply_security(curl, resolve_entry, NULL, false);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req_json);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)req_len);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, mf_curl_bounded_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_buf);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 2000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)(timeout_ms > 0 ? timeout_ms : 3000));

    CURLcode crc = curl_easy_perform(curl);
    long     http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

    if (resolve_list) {
        curl_slist_free_all(resolve_list);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    free(req_json);

    if (crc != CURLE_OK || resp_buf.overflow || http_code < 200 || http_code >= 300 ||
        !resp_buf.data) {
        if (err_buf && err_sz > 0) {
            if (crc != CURLE_OK) {
                snprintf(err_buf, err_sz, "embedding curl error: %s", curl_easy_strerror(crc));
            } else if (resp_buf.overflow) {
                snprintf(err_buf, err_sz, "embedding response exceeded limit");
            } else {
                snprintf(err_buf, err_sz, "embedding HTTP %ld", http_code);
            }
        }
        free(resp_buf.data);
        return -1;
    }

    csilk_json_t* root = csilk_json_parse(resp_buf.data);
    free(resp_buf.data);
    if (!root) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "invalid embedding JSON response");
        }
        return -1;
    }

    const csilk_json_t* data = csilk_json_get(root, "data");
    const csilk_json_t* emb = NULL;
    if (data && csilk_json_is_array(data) && csilk_json_array_size(data) > 0) {
        const csilk_json_t* first = csilk_json_array_get(data, 0);
        emb = first ? csilk_json_get(first, "embedding") : NULL;
    }
    if (!emb || !csilk_json_is_array(emb) || csilk_json_array_size(emb) == 0) {
        csilk_json_free(root);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding vector missing in response");
        }
        return -1;
    }

    size_t dim = csilk_json_array_size(emb);
    if (dim > 8192) {
        csilk_json_free(root);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "embedding dim exceeds 8192");
        }
        return -1;
    }

    float* vec = (float*)calloc(dim, sizeof(float));
    if (!vec) {
        csilk_json_free(root);
        return -1;
    }
    for (size_t i = 0; i < dim; i++) {
        vec[i] = (float)csilk_json_number_value(csilk_json_array_get(emb, i));
    }
    csilk_json_free(root);

    *out_vec = vec;
    *out_dim = dim;
    return 0;
}
