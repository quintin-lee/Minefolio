#include "application/auth/auth_internal.h"
#include <stdatomic.h>

/* OAuth mock 仅在启动期从 MINEFOLIO_TEST_OAUTH_MOCK 环境变量固化一次。
   禁止在请求路径反复 getenv（原实现在每次 callback 都 getenv，生产误设该变量
   即可伪造任意 OAuth 用户）。环境变量在进程启动时由测试桩/CI 设定，运行期
   不再重新读取；测试可在进程内通过 reset 重新固化以模拟不同的启动环境。 */
static _Atomic int s_oauth_mock_enabled = -1; /* -1 未解析 */
static int
oauth_mock_enabled(void)
{
    int enabled = atomic_load_explicit(&s_oauth_mock_enabled, memory_order_acquire);
    if (enabled < 0) {
        const char* e = getenv("MINEFOLIO_TEST_OAUTH_MOCK");
        enabled = (e && strcmp(e, "1") == 0) ? 1 : 0;
        atomic_store_explicit(&s_oauth_mock_enabled, enabled, memory_order_release);
    }
    return enabled;
}

void
auth_oauth_mock_reset(void)
{
    atomic_store_explicit(&s_oauth_mock_enabled, -1, memory_order_release);
}

int
auth_usecase_oauth_providers(csilk_json_t** out_data, auth_usecase_result_t* out_res)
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

    csilk_json_t* providers = csilk_json_array();
    const char*   gh_client_id = config_secret_get("OAUTH_GITHUB_CLIENT_ID", NULL, 0);
    if (gh_client_id && gh_client_id[0]) {
        csilk_json_t* gh = csilk_json_object();
        csilk_json_add_string(gh, "id", "github");
        csilk_json_add_string(gh, "name", "GitHub");
        csilk_json_add_string(gh, "icon", "ph:github-logo");
        char auth_url[512];
        snprintf(auth_url,
                 sizeof(auth_url),
                 "https://github.com/login/oauth/authorize?client_id=%s&scope=read:user,user:email",
                 gh_client_id);
        csilk_json_add_string(gh, "auth_url", auth_url);
        csilk_json_array_append(providers, gh);
    }

    char        oidc_client_id[256] = {0};
    char        oidc_auth_url[512] = {0};
    char        oidc_token_url[512] = {0};
    char        oidc_redirect_uri[512] = {0};
    const char* has_id =
        config_secret_get("OAUTH_OIDC_CLIENT_ID", oidc_client_id, sizeof(oidc_client_id));
    const char* has_auth =
        config_env_get("OAUTH_OIDC_AUTH_URL", oidc_auth_url, sizeof(oidc_auth_url), NULL);
    const char* has_tok =
        config_env_get("OAUTH_OIDC_TOKEN_URL", oidc_token_url, sizeof(oidc_token_url), NULL);
    const char* has_redir = config_env_get(
        "OAUTH_OIDC_REDIRECT_URI", oidc_redirect_uri, sizeof(oidc_redirect_uri), NULL);
    if (has_id && oidc_client_id[0] && has_auth && oidc_auth_url[0] && has_tok &&
        oidc_token_url[0]) {
        csilk_json_t* oidc = csilk_json_object();
        csilk_json_add_string(oidc, "id", "oidc");
        csilk_json_add_string(oidc, "name", "Single Sign-On (OIDC)");
        csilk_json_add_string(oidc, "icon", "ph:key");
        char full_auth_url[1536];
        if (has_redir && oidc_redirect_uri[0]) {
            CURL* esc_curl = curl_easy_init();
            char* enc_redir =
                esc_curl
                    ? curl_easy_escape(esc_curl, oidc_redirect_uri, (int)strlen(oidc_redirect_uri))
                    : NULL;
            snprintf(full_auth_url,
                     sizeof(full_auth_url),
                     "%s?client_id=%s&redirect_uri=%s&response_type=code&scope=openid%%20profile%%"
                     "20email",
                     oidc_auth_url,
                     oidc_client_id,
                     enc_redir ? enc_redir : oidc_redirect_uri);
            if (enc_redir) {
                curl_free(enc_redir);
            }
            if (esc_curl) {
                curl_easy_cleanup(esc_curl);
            }
        } else {
            snprintf(full_auth_url,
                     sizeof(full_auth_url),
                     "%s?client_id=%s&response_type=code&scope=openid%%20profile%%20email",
                     oidc_auth_url,
                     oidc_client_id);
        }
        csilk_json_add_string(oidc, "auth_url", full_auth_url);
        csilk_json_array_append(providers, oidc);
    }
    OPENSSL_cleanse(oidc_client_id, sizeof(oidc_client_id));

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_array(resp, "providers", providers);

    *out_data = resp;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

typedef struct {
    char*  data;
    size_t size;
    size_t cap;
} oauth_curl_buf_t;

static size_t
oauth_curl_write_cb(void* ptr, size_t size, size_t nmemb, void* userdata)
{
    static const size_t MAX_OAUTH_RESP = 1024U * 1024U;
    oauth_curl_buf_t*   b = (oauth_curl_buf_t*)userdata;
    if (!b || !ptr) {
        return 0;
    }
    if (size != 0 && nmemb > SIZE_MAX / size) {
        return 0;
    }
    size_t total = size * nmemb;
    if (total > MAX_OAUTH_RESP || b->size > MAX_OAUTH_RESP - total) {
        return 0;
    }
    if (b->size + total + 1 > b->cap) {
        size_t new_cap = (b->cap + total + 1) * 2;
        if (new_cap > MAX_OAUTH_RESP + 1) {
            new_cap = MAX_OAUTH_RESP + 1;
        }
        char* nd = realloc(b->data, new_cap);
        if (!nd) {
            return 0;
        }
        b->data = nd;
        b->cap = new_cap;
    }
    memcpy(b->data + b->size, ptr, total);
    b->size += total;
    b->data[b->size] = '\0';
    return total;
}

static int
oauth_exchange_github(
    const char* code, char* out_oauth_id, size_t id_cap, char* out_username, size_t un_cap)
{
    const char* client_id = config_secret_get("OAUTH_GITHUB_CLIENT_ID", NULL, 0);
    const char* client_secret = config_secret_get("OAUTH_GITHUB_CLIENT_SECRET", NULL, 0);
    if (!client_id || !client_id[0] || !client_secret || !client_secret[0]) {
        return -2; /* 未配置 */
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        return -1;
    }

    char* enc_code = curl_easy_escape(curl, code, (int)strlen(code));
    if (!enc_code) {
        curl_easy_cleanup(curl);
        return -1;
    }

    char post_fields[1024];
    int  pf_n = snprintf(post_fields,
                        sizeof(post_fields),
                        "client_id=%s&client_secret=%s&code=%s",
                        client_id,
                        client_secret,
                        enc_code);
    curl_free(enc_code);
    if (pf_n < 0 || (size_t)pf_n >= sizeof(post_fields)) {
        OPENSSL_cleanse(post_fields, sizeof(post_fields));
        curl_easy_cleanup(curl);
        return -1;
    }

    struct curl_slist* headers = NULL;
    headers = curl_slist_append(headers, "Accept: application/json");
    headers = curl_slist_append(headers, "User-Agent: Minefolio-Backend");

    oauth_curl_buf_t buf = {.data = malloc(4096), .size = 0, .cap = 4096};
    if (buf.data) {
        buf.data[0] = '\0';
    }

    curl_easy_setopt(curl, CURLOPT_URL, "https://github.com/login/oauth/access_token");
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_fields);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, oauth_curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

    CURLcode res = curl_easy_perform(curl);
    OPENSSL_cleanse(post_fields, sizeof(post_fields));
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

    if (res != CURLE_OK || http_code != 200 || !buf.data || buf.size == 0) {
        if (buf.data) {
            free(buf.data);
        }
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        return -1;
    }

    csilk_json_t* tok_resp = csilk_json_parse(buf.data);
    free(buf.data);
    if (!tok_resp) {
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        return -1;
    }
    const char* access_tok = csilk_json_get_string(tok_resp, "access_token");
    if (!access_tok || !access_tok[0]) {
        csilk_json_free(tok_resp);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        return -1;
    }

    char auth_hdr[512];
    snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", access_tok);
    curl_slist_free_all(headers);
    headers = NULL;
    headers = curl_slist_append(headers, auth_hdr);
    OPENSSL_cleanse(auth_hdr, sizeof(auth_hdr));
    headers = curl_slist_append(headers, "Accept: application/json");
    headers = curl_slist_append(headers, "User-Agent: Minefolio-Backend");
    csilk_json_free(tok_resp);

    oauth_curl_buf_t user_buf = {.data = malloc(8192), .size = 0, .cap = 8192};
    if (user_buf.data) {
        user_buf.data[0] = '\0';
    }

    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_URL, "https://api.github.com/user");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &user_buf);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

    res = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK || http_code != 200 || !user_buf.data || user_buf.size == 0) {
        if (user_buf.data) {
            free(user_buf.data);
        }
        return -1;
    }

    csilk_json_t* u_resp = csilk_json_parse(user_buf.data);
    free(user_buf.data);
    if (!u_resp) {
        return -1;
    }

    int64_t     gh_id = (int64_t)csilk_json_get_number(u_resp, "id");
    const char* gh_login = csilk_json_get_string(u_resp, "login");
    if (gh_id <= 0) {
        csilk_json_free(u_resp);
        return -1;
    }
    snprintf(out_oauth_id, id_cap, "%lld", (long long)gh_id);
    snprintf(out_username, un_cap, "%s", gh_login ? gh_login : out_oauth_id);
    csilk_json_free(u_resp);
    return 0;
}

static int
oauth_exchange_oidc(
    const char* code, char* out_oauth_id, size_t id_cap, char* out_username, size_t un_cap)
{
    char client_id[256] = {0};
    char client_secret[512] = {0};
    char token_url[512] = {0};
    char userinfo_url[512] = {0};
    char jwks_url[512] = {0};
    char issuer[512] = {0};
    char redirect_uri[512] = {0};
    char allow_local_buf[16] = {0};

    if (!config_secret_get("OAUTH_OIDC_CLIENT_ID", client_id, sizeof(client_id)) || !client_id[0] ||
        !config_secret_get("OAUTH_OIDC_CLIENT_SECRET", client_secret, sizeof(client_secret)) ||
        !client_secret[0] ||
        !config_env_get("OAUTH_OIDC_TOKEN_URL", token_url, sizeof(token_url), NULL) ||
        !token_url[0]) {
        OPENSSL_cleanse(client_id, sizeof(client_id));
        OPENSSL_cleanse(client_secret, sizeof(client_secret));
        return -2;
    }
    config_env_get("OAUTH_OIDC_USERINFO_URL", userinfo_url, sizeof(userinfo_url), NULL);
    config_env_get("OAUTH_OIDC_JWKS_URL", jwks_url, sizeof(jwks_url), NULL);
    config_env_get("OAUTH_OIDC_ISSUER", issuer, sizeof(issuer), NULL);
    config_env_get("OAUTH_OIDC_REDIRECT_URI", redirect_uri, sizeof(redirect_uri), NULL);
    config_env_get("OAUTH_OIDC_ALLOW_LOCAL", allow_local_buf, sizeof(allow_local_buf), "0");
    bool allow_local =
        (strcmp(allow_local_buf, "1") == 0 || strcasecmp(allow_local_buf, "true") == 0);

    CURL* esc = curl_easy_init();
    if (!esc) {
        OPENSSL_cleanse(client_id, sizeof(client_id));
        OPENSSL_cleanse(client_secret, sizeof(client_secret));
        return -1;
    }
    char* enc_code = curl_easy_escape(esc, code, (int)strlen(code));
    char* enc_cid = curl_easy_escape(esc, client_id, (int)strlen(client_id));
    char* enc_csec = curl_easy_escape(esc, client_secret, (int)strlen(client_secret));
    char* enc_redir =
        redirect_uri[0] ? curl_easy_escape(esc, redirect_uri, (int)strlen(redirect_uri)) : NULL;

    char post_fields[2048];
    int  pf_n = -1;
    if (enc_code && enc_cid && enc_csec) {
        if (enc_redir) {
            pf_n = snprintf(post_fields,
                            sizeof(post_fields),
                            "grant_type=authorization_code&code=%s&client_id=%s&client_secret=%s&"
                            "redirect_uri=%s",
                            enc_code,
                            enc_cid,
                            enc_csec,
                            enc_redir);
        } else {
            pf_n = snprintf(post_fields,
                            sizeof(post_fields),
                            "grant_type=authorization_code&code=%s&client_id=%s&client_secret=%s",
                            enc_code,
                            enc_cid,
                            enc_csec);
        }
    }
    if (enc_code) {
        curl_free(enc_code);
    }
    if (enc_cid) {
        curl_free(enc_cid);
    }
    if (enc_csec) {
        OPENSSL_cleanse(enc_csec, strlen(enc_csec));
        curl_free(enc_csec);
    }
    if (enc_redir) {
        curl_free(enc_redir);
    }
    curl_easy_cleanup(esc);
    OPENSSL_cleanse(client_secret, sizeof(client_secret));

    if (pf_n < 0 || (size_t)pf_n >= sizeof(post_fields)) {
        OPENSSL_cleanse(post_fields, sizeof(post_fields));
        OPENSSL_cleanse(client_id, sizeof(client_id));
        return -1;
    }

    struct curl_slist* tok_hdrs = NULL;
    tok_hdrs = curl_slist_append(tok_hdrs, "Accept: application/json");
    tok_hdrs = curl_slist_append(tok_hdrs, "Content-Type: application/x-www-form-urlencoded");
    tok_hdrs = curl_slist_append(tok_hdrs, "User-Agent: Minefolio-Backend");

    char* tok_body = NULL;
    int   http_rc =
        mf_auth_oidc_http_request(token_url, post_fields, tok_hdrs, allow_local, &tok_body);
    OPENSSL_cleanse(post_fields, sizeof(post_fields));
    curl_slist_free_all(tok_hdrs);
    if (http_rc != 0 || !tok_body) {
        OPENSSL_cleanse(client_id, sizeof(client_id));
        return -1;
    }

    csilk_json_t* tok_resp = csilk_json_parse(tok_body);
    OPENSSL_cleanse(tok_body, strlen(tok_body));
    free(tok_body);
    if (!tok_resp) {
        OPENSSL_cleanse(client_id, sizeof(client_id));
        return -1;
    }

    const char* access_tok = csilk_json_get_string(tok_resp, "access_token");
    const char* id_token = csilk_json_get_string(tok_resp, "id_token");

    bool has_id_sub = false;
    char id_sub[128] = {0};
    char id_user[128] = {0};

    if (!jwks_url[0] && !userinfo_url[0]) {
        /* Reject unauthenticated OIDC identity claims when neither JWKS nor UserInfo is configured */
        csilk_json_free(tok_resp);
        OPENSSL_cleanse(client_id, sizeof(client_id));
        return -1;
    }

    if (id_token && id_token[0] && jwks_url[0]) {
        char* jwks_body = NULL;
        if (mf_auth_oidc_http_request(jwks_url, NULL, NULL, allow_local, &jwks_body) != 0 ||
            !jwks_body) {
            csilk_json_free(tok_resp);
            OPENSSL_cleanse(client_id, sizeof(client_id));
            return -1;
        }
        int vrc = auth_oidc_verify_id_token(id_token,
                                            client_id,
                                            issuer[0] ? issuer : NULL,
                                            jwks_body,
                                            0,
                                            id_sub,
                                            sizeof(id_sub),
                                            id_user,
                                            sizeof(id_user));
        free(jwks_body);
        if (vrc != 0) {
            csilk_json_free(tok_resp);
            OPENSSL_cleanse(client_id, sizeof(client_id));
            return -1;
        }
        has_id_sub = true;
    }
    OPENSSL_cleanse(client_id, sizeof(client_id));

    bool has_ui_sub = false;
    char ui_sub[128] = {0};
    char ui_user[128] = {0};

    if (userinfo_url[0] && access_tok && access_tok[0]) {
        char auth_hdr[1024];
        int  ahn = snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", access_tok);
        if (ahn < 0 || (size_t)ahn >= sizeof(auth_hdr)) {
            OPENSSL_cleanse(auth_hdr, sizeof(auth_hdr));
            csilk_json_free(tok_resp);
            return -1;
        }
        struct curl_slist* ui_hdrs = NULL;
        ui_hdrs = curl_slist_append(ui_hdrs, auth_hdr);
        OPENSSL_cleanse(auth_hdr, sizeof(auth_hdr));
        ui_hdrs = curl_slist_append(ui_hdrs, "Accept: application/json");
        ui_hdrs = curl_slist_append(ui_hdrs, "User-Agent: Minefolio-Backend");

        char* ui_body = NULL;
        int   ui_rc = mf_auth_oidc_http_request(userinfo_url, NULL, ui_hdrs, allow_local, &ui_body);
        curl_slist_free_all(ui_hdrs);
        if (ui_rc == 0 && ui_body) {
            csilk_json_t* ui_resp = csilk_json_parse(ui_body);
            free(ui_body);
            if (ui_resp) {
                const char* sub = csilk_json_get_string(ui_resp, "sub");
                const char* pref = csilk_json_get_string(ui_resp, "preferred_username");
                const char* email = csilk_json_get_string(ui_resp, "email");
                const char* name = csilk_json_get_string(ui_resp, "name");
                if (sub && sub[0]) {
                    snprintf(ui_sub, sizeof(ui_sub), "%s", sub);
                    const char* pick =
                        (pref && pref[0])
                            ? pref
                            : ((email && email[0]) ? email : ((name && name[0]) ? name : sub));
                    snprintf(ui_user, sizeof(ui_user), "%s", pick);
                    has_ui_sub = true;
                }
                csilk_json_free(ui_resp);
            }
        } else {
            free(ui_body);
        }
    }
    csilk_json_free(tok_resp);

    if (has_id_sub && has_ui_sub && strcmp(id_sub, ui_sub) != 0) {
        /* Prevent sub-substitution mismatch between ID Token and UserInfo */
        return -1;
    }

    if (has_ui_sub) {
        snprintf(out_oauth_id, id_cap, "%s", ui_sub);
        snprintf(out_username, un_cap, "%s", ui_user[0] ? ui_user : ui_sub);
        return 0;
    }
    if (has_id_sub) {
        snprintf(out_oauth_id, id_cap, "%s", id_sub);
        snprintf(out_username, un_cap, "%s", id_user[0] ? id_user : id_sub);
        return 0;
    }
    return -1;
}

int
auth_usecase_oauth_callback(void*                       pool,
                            const oauth_callback_cmd_t* cmd,
                            csilk_json_t**              out_data,
                            auth_usecase_result_t*      out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || !cmd || !cmd->provider || !cmd->provider[0]) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "OAuth 提供商 (provider) 不能为空");
        return -1;
    }

    if (!cmd->code || !cmd->code[0]) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "授权码 (code) 不能为空");
        return -1;
    }

    char provider_buf[64] = {0};
    strncpy(provider_buf, cmd->provider, sizeof(provider_buf) - 1);

    char oauth_id_buf[128] = {0};
    char username_buf[128] = {0};

    /* 启动期固化的 OAuth mock 开关，见 oauth_mock_enabled() */
    if (oauth_mock_enabled()) {
        if (strncmp(cmd->code, "mock_code_", 10) == 0) {
            snprintf(oauth_id_buf, sizeof(oauth_id_buf), "sub_%s", cmd->code + 10);
            snprintf(username_buf,
                     sizeof(username_buf),
                     "%s",
                     cmd->username && cmd->username[0] ? cmd->username : oauth_id_buf);
        } else {
            out_res->code = 1002;
            snprintf(
                out_res->message, sizeof(out_res->message), "OAuth 授权置换失败 (Mock 拒识 Code)");
            return -1;
        }
    } else {
        if (strcmp(provider_buf, "github") == 0) {
            int ex_rc = oauth_exchange_github(
                cmd->code, oauth_id_buf, sizeof(oauth_id_buf), username_buf, sizeof(username_buf));
            if (ex_rc == -2) {
                out_res->code = 1002;
                snprintf(
                    out_res->message, sizeof(out_res->message), "GitHub OAuth 服务端配置未就绪");
                return -1;
            } else if (ex_rc != 0) {
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "OAuth 授权置换失败");
                return -1;
            }
        } else if (strcmp(provider_buf, "oidc") == 0) {
            int ex_rc = oauth_exchange_oidc(
                cmd->code, oauth_id_buf, sizeof(oauth_id_buf), username_buf, sizeof(username_buf));
            if (ex_rc == -2) {
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "OIDC OAuth 服务端配置未就绪");
                return -1;
            } else if (ex_rc != 0) {
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "OAuth 授权置换失败");
                return -1;
            }
        } else {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "不支持的 OAuth 提供商");
            return -1;
        }
    }

    mf_user_t oauth_user = {0};
    int       rc = mf_auth_repo_find_by_oauth(pool, provider_buf, oauth_id_buf, &oauth_user);

    int64_t user_id = -1;
    int     token_version = 0;
    char    final_username[128] = {0};

    if (rc == 0) {
        if (oauth_user.disabled) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "账号已被禁用，请联系管理员");
            return -1;
        }
        int is_2fa_active =
            oauth_user.totp_enabled || ((oauth_user.totp_secret[0] != '\0') &&
                                        (oauth_user.totp_backup_codes[0] != '\0' &&
                                         strcmp(oauth_user.totp_backup_codes, "[]") != 0));
        if (is_2fa_active) {
            char* temp_token =
                jwt_generate_temp_token(NULL, oauth_user.id, (int)oauth_user.token_version, 300);
            csilk_json_t* resp = csilk_json_object();
            csilk_json_add_bool(resp, "require_2fa", true);
            csilk_json_add_string(resp, "temp_token", temp_token ? temp_token : "");
            if (temp_token) {
                free(temp_token);
            }
            *out_data = resp;
            out_res->code = 0;
            snprintf(out_res->message, sizeof(out_res->message), "ok");
            return 0;
        }
        user_id = oauth_user.id;
        token_version = (int)oauth_user.token_version;
        snprintf(final_username, sizeof(final_username), "%s", oauth_user.username);
    } else {
        if (!mf_auth_is_registration_allowed()) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "当前系统已关闭用户注册");
            return -1;
        }
        mf_user_t check_un = {0};
        if (mf_auth_repo_find_by_username(pool, username_buf, &check_un) == 0) {
            snprintf(final_username,
                     sizeof(final_username),
                     "%s_%d",
                     username_buf,
                     (int)(time(NULL) % 10000));
        } else {
            snprintf(final_username, sizeof(final_username), "%s", username_buf);
        }

        if (mf_auth_repo_create_oauth(pool, final_username, provider_buf, oauth_id_buf, &user_id) !=
                0 ||
            user_id <= 0) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "创建 OAuth 关联用户失败");
            return -1;
        }

        mf_auth_seed_new_user_defaults((csilk_db_pool_t*)pool, user_id);
    }

    char*         token = jwt_generate_token(NULL, user_id, token_version);
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "token", token ? token : "");
    csilk_json_add_number(resp, "expires_in", 604800);

    csilk_json_t* u_obj = csilk_json_object();
    csilk_json_add_number(u_obj, "id", (double)user_id);
    csilk_json_add_string(u_obj, "username", final_username);
    csilk_json_add_string(u_obj, "oauth_provider", provider_buf);
    csilk_json_add_object(resp, "user", u_obj);

    if (token) {
        free(token);
    }
    *out_data = resp;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
