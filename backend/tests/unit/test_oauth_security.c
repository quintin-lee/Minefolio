#include <assert.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <openssl/evp.h>
#include <openssl/bn.h>
#include <openssl/rsa.h>
#include <openssl/sha.h>
#include <openssl/core_names.h>
#include "csilk/core/primitives/codec.h"
#include "common/db.h"
#include "application/auth/commands.h"
#include "application/auth/dtos.h"
#include "application/auth/usecases.h"
#include "domain/auth/repository.h"

static bool
extract_query_param(const char* url, const char* key, char* out, size_t cap)
{
    if (!url || !key || !out || cap == 0) {
        return false;
    }
    const char* q = strchr(url, '?');
    if (!q) {
        return false;
    }
    size_t      klen = strlen(key);
    const char* p = q + 1;
    while (*p) {
        const char* amp = strchr(p, '&');
        size_t      slen = amp ? (size_t)(amp - p) : strlen(p);
        if (slen > klen + 1 && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = slen - klen - 1;
            if (vlen >= cap) {
                vlen = cap - 1;
            }
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = '\0';
            return true;
        }
        if (!amp) {
            break;
        }
        p = amp + 1;
    }
    return false;
}

static void
issue_provider_params(csilk_db_pool_t*       pool,
                      const char* provider_id,
                      char*       out_state,
                      size_t      state_cap,
                      char*       out_challenge,
                      size_t      chal_cap,
                      char*       out_nonce,
                      size_t      nonce_cap)
{
    csilk_json_t*         pdata = NULL;
    auth_usecase_result_t pres = {0};
    assert(auth_usecase_oauth_providers(pool, &pdata, &pres) == 0 && pdata != NULL);
    const csilk_json_t* parr = csilk_json_get(pdata, "providers");
    assert(parr != NULL);
    const char* auth_url = NULL;
    for (size_t i = 0; i < csilk_json_array_size(parr); i++) {
        const csilk_json_t* item = csilk_json_array_get(parr, i);
        const char*         id = csilk_json_get_string(item, "id");
        if (id && strcmp(id, provider_id) == 0) {
            auth_url = csilk_json_get_string(item, "auth_url");
            break;
        }
    }
    assert(auth_url != NULL && auth_url[0] != '\0');
    assert(extract_query_param(auth_url, "state", out_state, state_cap));
    if (out_challenge && chal_cap > 0) {
        assert(extract_query_param(auth_url, "code_challenge", out_challenge, chal_cap));
        char method[16] = {0};
        assert(extract_query_param(auth_url, "code_challenge_method", method, sizeof(method)));
        assert(strcmp(method, "S256") == 0);
    }
    if (out_nonce && nonce_cap > 0) {
        assert(extract_query_param(auth_url, "nonce", out_nonce, nonce_cap));
    }
    csilk_json_free(pdata);
}

static void
make_signed_jwt(EVP_PKEY* pkey,
                const char* hdr_json,
                const char* pay_json,
                char* out_jwt,
                size_t out_cap)
{
    char hdr_b64[512] = {0};
    char pay_b64[1024] = {0};
    csilk_base64url_encode((const uint8_t*)hdr_json, strlen(hdr_json), hdr_b64);
    csilk_base64url_encode((const uint8_t*)pay_json, strlen(pay_json), pay_b64);

    char signing[1600];
    snprintf(signing, sizeof(signing), "%s.%s", hdr_b64, pay_b64);

    if (!pkey) {
        snprintf(out_jwt, out_cap, "%s.unsigned_sig", signing);
        return;
    }

    uint8_t sig[512];
    size_t  sig_len = sizeof(sig);
    EVP_MD_CTX* mctx = EVP_MD_CTX_new();
    assert(mctx != NULL);
    assert(EVP_DigestSignInit(mctx, NULL, EVP_sha256(), NULL, pkey) == 1);
    assert(EVP_DigestSign(mctx, sig, &sig_len, (const uint8_t*)signing, strlen(signing)) == 1);
    EVP_MD_CTX_free(mctx);

    char sig_b64[1024] = {0};
    csilk_base64url_encode(sig, sig_len, sig_b64);
    snprintf(out_jwt, out_cap, "%s.%s", signing, sig_b64);
}

static void
test_oidc_id_token_and_provider_gating(csilk_db_pool_t* pool)
{
    /* Generate test RSA keypair & JWKS */
    EVP_PKEY* pkey = EVP_RSA_gen(2048);
    assert(pkey != NULL);

    BIGNUM* bn_n = NULL;
    BIGNUM* bn_e = NULL;
    assert(EVP_PKEY_get_bn_param(pkey, OSSL_PKEY_PARAM_RSA_N, &bn_n) == 1);
    assert(EVP_PKEY_get_bn_param(pkey, OSSL_PKEY_PARAM_RSA_E, &bn_e) == 1);
    uint8_t n_bytes[512], e_bytes[64];
    int     n_len = BN_bn2bin(bn_n, n_bytes);
    int     e_len = BN_bn2bin(bn_e, e_bytes);
    char    n_b64[1024] = {0}, e_b64[128] = {0};
    csilk_base64url_encode(n_bytes, (size_t)n_len, n_b64);
    csilk_base64url_encode(e_bytes, (size_t)e_len, e_b64);
    BN_free(bn_n);
    BN_free(bn_e);

    char jwks[2048];
    snprintf(jwks,
             sizeof(jwks),
             "{\"keys\":[{\"kty\":\"RSA\",\"use\":\"sig\",\"alg\":\"RS256\",\"kid\":\"k1\","
             "\"n\":\"%s\",\"e\":\"%s\"}]}",
             n_b64,
             e_b64);

    char jwt[4096], sub[128], uname[128];
    const char* hdr_rs = "{\"alg\":\"RS256\",\"typ\":\"JWT\",\"kid\":\"k1\"}";

    /* Valid RS256 ID token with array aud + matching azp */
    make_signed_jwt(pkey,
                    hdr_rs,
                    "{\"iss\":\"https://idp.example\",\"sub\":\"oidc-u-1\",\"aud\":[\"mf-app\","
                    "\"other\"],\"azp\":\"mf-app\",\"exp\":2000000100,\"preferred_username\":"
                    "\"alice_oidc\"}",
                    jwt,
                    sizeof(jwt));
    assert(auth_oidc_verify_id_token(
               jwt, "mf-app", "https://idp.example", jwks, 2000000000, sub, sizeof(sub), uname, sizeof(uname)) ==
           0);
    assert(strcmp(sub, "oidc-u-1") == 0);
    assert(strcmp(uname, "alice_oidc") == 0);

    /* Expired token rejected */
    assert(auth_oidc_verify_id_token(
               jwt, "mf-app", "https://idp.example", jwks, 2000000200, sub, sizeof(sub), uname, sizeof(uname)) !=
           0);

    /* Wrong issuer rejected */
    assert(auth_oidc_verify_id_token(
               jwt, "mf-app", "https://evil.example", jwks, 2000000000, sub, sizeof(sub), uname, sizeof(uname)) !=
           0);

    /* Wrong aud rejected */
    assert(auth_oidc_verify_id_token(
               jwt, "wrong-client", "https://idp.example", jwks, 2000000000, sub, sizeof(sub), uname, sizeof(uname)) !=
           0);

    /* alg=none MUST always be rejected even when jwks_json is NULL */
    make_signed_jwt(NULL,
                    "{\"alg\":\"none\"}",
                    "{\"iss\":\"https://idp.example\",\"sub\":\"oidc-u-1\",\"aud\":\"mf-app\","
                    "\"exp\":2000000100}",
                    jwt,
                    sizeof(jwt));
    assert(auth_oidc_verify_id_token(
               jwt, "mf-app", "https://idp.example", NULL, 2000000000, sub, sizeof(sub), uname, sizeof(uname)) !=
           0);

    /* Tampered signature MUST fail JWKS verification */
    make_signed_jwt(pkey,
                    hdr_rs,
                    "{\"iss\":\"https://idp.example\",\"sub\":\"oidc-u-1\",\"aud\":\"mf-app\","
                    "\"exp\":2000000100}",
                    jwt,
                    sizeof(jwt));
    jwt[strlen(jwt) - 4] = (jwt[strlen(jwt) - 4] == 'A') ? 'B' : 'A';
    assert(auth_oidc_verify_id_token(
               jwt, "mf-app", "https://idp.example", jwks, 2000000000, sub, sizeof(sub), uname, sizeof(uname)) !=
           0);

    /* Multi-aud ID token WITHOUT azp MUST be rejected */
    make_signed_jwt(pkey,
                    hdr_rs,
                    "{\"iss\":\"https://idp.example\",\"sub\":\"oidc-u-1\",\"aud\":[\"mf-app\","
                    "\"other\"],\"exp\":2000000100}",
                    jwt,
                    sizeof(jwt));
    assert(auth_oidc_verify_id_token(
               jwt, "mf-app", "https://idp.example", jwks, 2000000000, sub, sizeof(sub), uname, sizeof(uname)) !=
           0);

    /* Nonce validation in auth_oidc_verify_id_token_ex */
    make_signed_jwt(pkey,
                    hdr_rs,
                    "{\"iss\":\"https://idp.example\",\"sub\":\"oidc-u-1\",\"aud\":\"mf-app\","
                    "\"nonce\":\"expected_nonce_val\",\"exp\":2000000100}",
                    jwt,
                    sizeof(jwt));
    assert(auth_oidc_verify_id_token_ex(jwt,
                                        "mf-app",
                                        "https://idp.example",
                                        "expected_nonce_val",
                                        jwks,
                                        2000000000,
                                        sub,
                                        sizeof(sub),
                                        uname,
                                        sizeof(uname)) == 0);
    assert(auth_oidc_verify_id_token_ex(jwt,
                                        "mf-app",
                                        "https://idp.example",
                                        "wrong_nonce_val",
                                        jwks,
                                        2000000000,
                                        sub,
                                        sizeof(sub),
                                        uname,
                                        sizeof(uname)) != 0);

    make_signed_jwt(pkey,
                    hdr_rs,
                    "{\"iss\":\"https://idp.example\",\"sub\":\"oidc-u-1\",\"aud\":\"mf-app\","
                    "\"exp\":2000000100}",
                    jwt,
                    sizeof(jwt));
    assert(auth_oidc_verify_id_token_ex(jwt,
                                        "mf-app",
                                        "https://idp.example",
                                        "expected_nonce_val",
                                        jwks,
                                        2000000000,
                                        sub,
                                        sizeof(sub),
                                        uname,
                                        sizeof(uname)) != 0);

    EVP_PKEY_free(pkey);

    /* OIDC provider listing requires CLIENT_ID + AUTH_URL + TOKEN_URL */
    setenv("OAUTH_OIDC_CLIENT_ID", "oidc_cid_test", 1);
    setenv("OAUTH_OIDC_AUTH_URL", "https://idp.example/auth", 1);
    unsetenv("OAUTH_OIDC_TOKEN_URL");
    unsetenv("MINEFOLIO_OAUTH_OIDC_TOKEN_URL");
    csilk_json_t*         pdata = NULL;
    auth_usecase_result_t pres = {0};
    assert(auth_usecase_oauth_providers(pool, &pdata, &pres) == 0 && pdata != NULL);
    const csilk_json_t* parr = csilk_json_get(pdata, "providers");
    assert(parr && csilk_json_array_size(parr) == 0);
    csilk_json_free(pdata);

    setenv("OAUTH_OIDC_TOKEN_URL", "https://idp.example/token", 1);
    pdata = NULL;
    assert(auth_usecase_oauth_providers(pool, &pdata, &pres) == 0 && pdata != NULL);
    parr = csilk_json_get(pdata, "providers");
    assert(parr && csilk_json_array_size(parr) == 1);
    const csilk_json_t* oidc_p = csilk_json_array_get(parr, 0);
    assert(strcmp(csilk_json_get_string(oidc_p, "id"), "oidc") == 0);
    const char* oidc_url = csilk_json_get_string(oidc_p, "auth_url");
    char        st[128] = {0}, ch[128] = {0}, meth[16] = {0}, non[128] = {0};
    assert(extract_query_param(oidc_url, "state", st, sizeof(st)) && strlen(st) >= 32);
    assert(extract_query_param(oidc_url, "code_challenge", ch, sizeof(ch)) && strlen(ch) >= 40);
    assert(extract_query_param(oidc_url, "code_challenge_method", meth, sizeof(meth)) &&
           strcmp(meth, "S256") == 0);
    assert(extract_query_param(oidc_url, "nonce", non, sizeof(non)) && strlen(non) >= 32);
    csilk_json_free(pdata);
    unsetenv("OAUTH_OIDC_CLIENT_ID");
    unsetenv("OAUTH_OIDC_AUTH_URL");
    unsetenv("OAUTH_OIDC_TOKEN_URL");

    printf("PASS: test_oidc_id_token_and_provider_gating\n");
}

typedef struct {
    int        listen_fd;
    int        port;
    int        max_reqs;
    const char* jwks_json;
    const char* id_token;
    char       last_token_body[1024];
} mock_oidc_srv_t;

static void*
mock_oidc_server_thread(void* arg)
{
    mock_oidc_srv_t* srv = (mock_oidc_srv_t*)arg;
    for (int i = 0; i < srv->max_reqs; i++) {
        int cfd = accept(srv->listen_fd, NULL, NULL);
        if (cfd < 0) {
            break;
        }
        char    req[4096] = {0};
        ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
        if (n > 0) {
            req[n] = '\0';
        }
        const char* body = srv->jwks_json;
        char        tok_json[4096];
        if (strncmp(req, "POST /token ", 12) == 0) {
            const char* split = strstr(req, "\r\n\r\n");
            if (split) {
                snprintf(srv->last_token_body, sizeof(srv->last_token_body), "%s", split + 4);
            }
            snprintf(tok_json,
                     sizeof(tok_json),
                     "{\"access_token\":\"tok_1\",\"id_token\":\"%s\"}",
                     srv->id_token);
            body = tok_json;
        }
        char resp[4608];
        snprintf(resp,
                 sizeof(resp),
                 "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                 "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                 strlen(body),
                 body);
        (void)send(cfd, resp, strlen(resp), 0);
        close(cfd);
    }
    return NULL;
}

static void
test_oidc_pkce_and_nonce_e2e(csilk_db_pool_t* pool)
{
    signal(SIGPIPE, SIG_IGN);
    EVP_PKEY* pkey = EVP_RSA_gen(2048);
    assert(pkey != NULL);
    BIGNUM* bn_n = NULL;
    BIGNUM* bn_e = NULL;
    assert(EVP_PKEY_get_bn_param(pkey, OSSL_PKEY_PARAM_RSA_N, &bn_n) == 1);
    assert(EVP_PKEY_get_bn_param(pkey, OSSL_PKEY_PARAM_RSA_E, &bn_e) == 1);
    uint8_t n_bytes[512], e_bytes[64];
    int     n_len = BN_bn2bin(bn_n, n_bytes);
    int     e_len = BN_bn2bin(bn_e, e_bytes);
    char    n_b64[1024] = {0}, e_b64[128] = {0};
    csilk_base64url_encode(n_bytes, (size_t)n_len, n_b64);
    csilk_base64url_encode(e_bytes, (size_t)e_len, e_b64);
    BN_free(bn_n);
    BN_free(bn_e);

    char jwks[2048];
    snprintf(jwks,
             sizeof(jwks),
             "{\"keys\":[{\"kty\":\"RSA\",\"use\":\"sig\",\"alg\":\"RS256\",\"kid\":\"k1\","
             "\"n\":\"%s\",\"e\":\"%s\"}]}",
             n_b64,
             e_b64);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    int opt = 1;
    (void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in sin = {0};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0;
    assert(bind(lfd, (struct sockaddr*)&sin, sizeof(sin)) == 0);
    assert(listen(lfd, 8) == 0);
    socklen_t slen = sizeof(sin);
    assert(getsockname(lfd, (struct sockaddr*)&sin, &slen) == 0);
    int port = ntohs(sin.sin_port);

    char auth_u[128], tok_u[128], jwks_u[128];
    snprintf(auth_u, sizeof(auth_u), "http://127.0.0.1:%d/auth", port);
    snprintf(tok_u, sizeof(tok_u), "http://127.0.0.1:%d/token", port);
    snprintf(jwks_u, sizeof(jwks_u), "http://127.0.0.1:%d/jwks", port);
    setenv("OAUTH_OIDC_CLIENT_ID", "oidc_e2e_cid", 1);
    setenv("OAUTH_OIDC_CLIENT_SECRET", "oidc_e2e_csec", 1);
    setenv("OAUTH_OIDC_AUTH_URL", auth_u, 1);
    setenv("OAUTH_OIDC_TOKEN_URL", tok_u, 1);
    setenv("OAUTH_OIDC_JWKS_URL", jwks_u, 1);
    setenv("OAUTH_OIDC_ISSUER", "https://idp.local", 1);
    setenv("OAUTH_OIDC_ALLOW_LOCAL", "1", 1);
    unsetenv("MINEFOLIO_TEST_OAUTH_MOCK");
    auth_oauth_mock_reset();

    char state1[128] = {0}, chal1[128] = {0}, nonce1[128] = {0};
    issue_provider_params(
        pool, "oidc", state1, sizeof(state1), chal1, sizeof(chal1), nonce1, sizeof(nonce1));

    char id_tok1[4096], pay1[1024];
    snprintf(pay1,
             sizeof(pay1),
             "{\"iss\":\"https://idp.local\",\"sub\":\"oidc_pkce_sub_1\","
             "\"aud\":\"oidc_e2e_cid\",\"nonce\":\"%s\",\"exp\":%lld,"
             "\"preferred_username\":\"oidc_pkce_user\"}",
             nonce1,
             (long long)time(NULL) + 300);
    make_signed_jwt(pkey, "{\"alg\":\"RS256\",\"kid\":\"k1\"}", pay1, id_tok1, sizeof(id_tok1));

    mock_oidc_srv_t srv = {
        .listen_fd = lfd, .port = port, .max_reqs = 4, .jwks_json = jwks, .id_token = id_tok1};
    pthread_t th;
    assert(pthread_create(&th, NULL, mock_oidc_server_thread, &srv) == 0);

    oauth_callback_cmd_t ok_cb = {.provider = "oidc", .code = "auth_code_1", .state = state1};
    csilk_json_t*        out_data = NULL;
    auth_usecase_result_t res = {0};
    assert(auth_usecase_oauth_callback(pool, &ok_cb, &out_data, &res) == 0);
    assert(res.code == 0 && out_data != NULL);
    csilk_json_free(out_data);
    out_data = NULL;

    /* Verify PKCE code_verifier was posted and its S256 digest equals auth_url code_challenge */
    char* cv_pos = strstr(srv.last_token_body, "code_verifier=");
    assert(cv_pos != NULL);
    cv_pos += strlen("code_verifier=");
    char  posted_ver[128] = {0};
    size_t vi = 0;
    while (cv_pos[vi] && cv_pos[vi] != '&' && vi + 1 < sizeof(posted_ver)) {
        posted_ver[vi] = cv_pos[vi];
        vi++;
    }
    uint8_t digest[SHA256_DIGEST_LENGTH];
    SHA256((const unsigned char*)posted_ver, strlen(posted_ver), digest);
    char computed_chal[128] = {0};
    csilk_base64url_encode(digest, sizeof(digest), computed_chal);
    assert(strcmp(computed_chal, chal1) == 0);

    /* Next OIDC login with wrong nonce in id_token MUST be rejected with 1001 */
    char state2[128] = {0}, chal2[128] = {0}, nonce2[128] = {0};
    issue_provider_params(
        pool, "oidc", state2, sizeof(state2), chal2, sizeof(chal2), nonce2, sizeof(nonce2));
    oauth_callback_cmd_t bad_nonce_cb = {
        .provider = "oidc", .code = "auth_code_2", .state = state2};
    memset(&res, 0, sizeof(res));
    assert(auth_usecase_oauth_callback(pool, &bad_nonce_cb, &out_data, &res) != 0);
    assert(res.code == 1001);

    pthread_join(th, NULL);
    close(lfd);
    EVP_PKEY_free(pkey);
    unsetenv("OAUTH_OIDC_CLIENT_ID");
    unsetenv("OAUTH_OIDC_CLIENT_SECRET");
    unsetenv("OAUTH_OIDC_AUTH_URL");
    unsetenv("OAUTH_OIDC_TOKEN_URL");
    unsetenv("OAUTH_OIDC_JWKS_URL");
    unsetenv("OAUTH_OIDC_ISSUER");
    unsetenv("OAUTH_OIDC_ALLOW_LOCAL");
    printf("PASS: test_oidc_pkce_and_nonce_e2e\n");
}

int main(void) {
    printf("=== Running test_oauth_security ===\n");
    unlink("/tmp/test_oauth_security.db");
    setenv("MINEFOLIO_DB_DSN", "/tmp/test_oauth_security.db", 1);
    setenv("DB_DRIVER", "sqlite", 1);
    setenv("JWT_SECRET", "test_secret_for_oauth_unit_tests_123456", 1);

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    /* 1. 缺少授权码 code：必须被 1002 拒绝 */
    oauth_callback_cmd_t spoof_cmd = {
        .provider = "github",
        .code = NULL,
        .username = "target_user",
    };
    csilk_json_t* out_data = NULL;
    auth_usecase_result_t res = {0};
    int rc = auth_usecase_oauth_callback(pool, &spoof_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1002);
    printf("PASS: test_oauth_callback_rejects_client_oauth_id_without_code\n");

    setenv("OAUTH_GITHUB_CLIENT_ID", "gh_test_cid_oauth_sec", 1);

    /* 2. 在未配置提供商 Client Secret 且非 Mock 模式下：携带有效 state 仍必须报错 1002 */
    unsetenv("MINEFOLIO_TEST_OAUTH_MOCK");
    auth_oauth_mock_reset(); /* 启动期固化：mock 关闭 */
    char state_buf[128] = {0};
    char chal_buf[128] = {0};
    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    oauth_callback_cmd_t real_no_cfg = {
        .provider = "github",
        .code = "github_code_abc123",
        .state = state_buf,
    };
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &real_no_cfg, &out_data, &res);
    assert(rc != 0 && res.code == 1002);
    printf("PASS: test_oauth_callback_rejects_unconfigured_provider\n");

    /* 3. 启用测试 Mock 模式（改变环境变量后必须重新固化，模拟新进程启动） */
    setenv("MINEFOLIO_TEST_OAUTH_MOCK", "1", 1);
    auth_oauth_mock_reset();

    /* 3.0 缺失 / 伪造 state 必须报错 1001 */
    oauth_callback_cmd_t no_state_cmd = {
        .provider = "github",
        .code = "mock_code_user99",
        .state = NULL,
    };
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &no_state_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1001);

    oauth_callback_cmd_t unknown_state_cmd = {
        .provider = "github",
        .code = "mock_code_user99",
        .state = "nonexistent_state_value",
    };
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &unknown_state_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1001);
    printf("PASS: test_oauth_callback_rejects_missing_or_unknown_state\n");

    /* 3.0b 过期 state 必须报错 1001 */
    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE oauth_auth_states SET expires_at = 1 WHERE state = ?",
               (const char*[]){state_buf, NULL}) == 0);
    oauth_callback_cmd_t exp_state_cmd = {
        .provider = "github",
        .code = "mock_code_user99",
        .state = state_buf,
    };
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &exp_state_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1001);
    printf("PASS: test_oauth_callback_rejects_expired_state\n");

    /* 3.0c provider mismatch state MUST fail with 1001 */
    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    oauth_callback_cmd_t mismatch_state_cmd = {
        .provider = "oidc",
        .code = "mock_code_user99",
        .state = state_buf,
    };
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &mismatch_state_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1001);
    printf("PASS: test_oauth_callback_rejects_provider_mismatch_state\n");

    /* 3.1 失败的 Mock Code（携带有效 state）：必须报错 1002 */
    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    oauth_callback_cmd_t mock_fail_cmd = {
        .provider = "github",
        .code = "mock_invalid_code",
        .state = state_buf,
    };
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &mock_fail_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1002);
    printf("PASS: test_oauth_callback_mock_invalid_code_fails\n");

    /* 3.2 合法的 Mock Code + 有效 state：必须成功并返回登录令牌，且同一 state 不可重放 */
    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    oauth_callback_cmd_t mock_ok_cmd = {
        .provider = "github",
        .code = "mock_code_user99",
        .state = state_buf,
        .username = "gh_user99",
    };
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &mock_ok_cmd, &out_data, &res);
    assert(rc == 0 && res.code == 0 && out_data != NULL);

    const char* token = csilk_json_get_string(out_data, "token");
    assert(token != NULL && token[0] != '\0');
    csilk_json_free(out_data);
    out_data = NULL;

    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &mock_ok_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1001);
    printf("PASS: test_oauth_callback_mock_valid_code_succeeds_and_state_single_use\n");

    /* 3.3 再次以新 state + 相同 Mock Code 登录：应正常匹配现有账户 */
    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &mock_ok_cmd, &out_data, &res);
    assert(rc == 0 && res.code == 0 && out_data != NULL);
    csilk_json_free(out_data);
    printf("PASS: test_oauth_callback_mock_subsequent_login_succeeds\n");

    /* 4. 注册开放门禁：ENABLE_REGISTRATION=0 且已有用户时拒绝后续注册 */
    setenv("ENABLE_REGISTRATION", "0", 1);
    register_user_cmd_t reg_closed = {
        .username = "late_comer",
        .plain_password = "Password123!",
    };
    csilk_json_t* reg_data = NULL;
    auth_usecase_result_t reg_res = {0};
    int reg_rc = auth_usecase_register(pool, &reg_closed, NULL, &reg_data, &reg_res);
    assert(reg_rc != 0 && reg_res.code == 1004);
    printf("PASS: test_register_rejected_when_disabled_with_existing_users\n");

    /* 4b. 注册开放门禁：ENABLE_REGISTRATION=0 时 OAuth 新用户注册同样必须被 1004 拒绝 */
    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    oauth_callback_cmd_t oauth_closed_cmd = {
        .provider = "github",
        .code = "mock_code_new_blocked",
        .state = state_buf,
        .username = "gh_blocked_user",
    };
    out_data = NULL;
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &oauth_closed_cmd, &out_data, &res);
    assert(rc != 0 && res.code == 1004 && out_data == NULL);
    printf("PASS: test_oauth_callback_new_user_rejected_when_registration_disabled\n");

    /* 5. 恢复开放注册（默认），验证新用户名可注册成功 */
    setenv("ENABLE_REGISTRATION", "1", 1);
    register_user_cmd_t reg_open = {
        .username = "late_comer2",
        .plain_password = "Password123!",
    };
    reg_data = NULL;
    memset(&reg_res, 0, sizeof(reg_res));
    reg_rc = auth_usecase_register(pool, &reg_open, NULL, &reg_data, &reg_res);
    assert(reg_rc == 0 && reg_res.code == 0);
    csilk_json_free(reg_data);
    printf("PASS: test_register_allowed_when_open_with_existing_users\n");

    /* 6. 已启用 2FA 的 OAuth 老用户回调必须返回 require_2fa=true + temp_token，禁止直接下发正式 JWT */
    mf_user_t gh_user = {0};
    assert(mf_auth_repo_find_by_username(pool, "gh_user99", &gh_user) == 0);
    assert(mf_auth_repo_set_totp_secret(pool, gh_user.id, "JBSWY3DPEHPK3PXP") == 0);
    assert(mf_auth_repo_enable_totp(pool, gh_user.id, "[\"OAUTHBACKUP1\"]") == 0);

    issue_provider_params(
        pool, "github", state_buf, sizeof(state_buf), chal_buf, sizeof(chal_buf), NULL, 0);
    out_data = NULL;
    memset(&res, 0, sizeof(res));
    rc = auth_usecase_oauth_callback(pool, &mock_ok_cmd, &out_data, &res);
    assert(rc == 0 && res.code == 0 && out_data != NULL);
    assert(csilk_json_as_bool(csilk_json_get(out_data, "require_2fa"), false) == true);
    const char* oauth_temp_tok = csilk_json_get_string(out_data, "temp_token");
    assert(oauth_temp_tok != NULL && strlen(oauth_temp_tok) > 10);
    assert(csilk_json_get(out_data, "token") == NULL);

    verify_2fa_login_cmd_t oauth_2fa_cmd = {
        .temp_token = oauth_temp_tok,
        .code = "OAUTHBACKUP1",
    };
    csilk_json_t* oauth_2fa_data = NULL;
    auth_usecase_result_t oauth_2fa_res = {0};
    assert(auth_usecase_2fa_verify_login(pool, &oauth_2fa_cmd, &oauth_2fa_data, &oauth_2fa_res) == 0);
    assert(oauth_2fa_res.code == 0 && oauth_2fa_data != NULL);
    assert(csilk_json_get_string(oauth_2fa_data, "token") != NULL);
    csilk_json_free(oauth_2fa_data);
    csilk_json_free(out_data);
    out_data = NULL;
    printf("PASS: test_oauth_callback_requires_2fa_when_enabled\n");

    unsetenv("OAUTH_GITHUB_CLIENT_ID");
    test_oidc_id_token_and_provider_gating(pool);
    test_oidc_pkce_and_nonce_e2e(pool);
    csilk_db_pool_free(pool);
    unlink("/tmp/test_oauth_security.db");
    printf("=== All test_oauth_security tests passed ===\n");
    return 0;
}
