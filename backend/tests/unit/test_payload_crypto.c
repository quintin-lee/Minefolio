#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "common/ctx.h"
#include "common/request_body.h"
#include "common/response.h"
#include "common/sse.h"
#include "config/key_manager.h"
#include "config/secret.h"
#include "csilk/app/app.h"
#include "csilk/core/primitives/codec.h"
#include "csilk/csilk.h"
#include "middlewares/cors_middleware.h"
#include "middlewares/payload_crypto_middleware.h"
#include "middlewares/payload_crypto_state.h"

typedef struct {
    csilk_app_t*    app;
    csilk_server_t* srv;
    int             port;
    pthread_t       thread;
    atomic_int      exited;
} crypto_test_srv_t;

typedef struct {
    int    status;
    char   headers[2048];
    char*  body;
    size_t body_len;
} http_resp_t;

typedef struct {
    char kid[32];
    char n[512];
    char e[64];
} pubkey_info_t;

static int
pick_loopback_port(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    assert(s >= 0);
    int opt = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in sin = {
        .sin_family = AF_INET,
        .sin_addr = {.s_addr = htonl(INADDR_LOOPBACK)},
        .sin_port = 0,
    };
    assert(bind(s, (struct sockaddr*)&sin, sizeof(sin)) == 0);
    socklen_t len = sizeof(sin);
    assert(getsockname(s, (struct sockaddr*)&sin, &len) == 0);
    int port = ntohs(sin.sin_port);
    close(s);
    assert(port > 0);
    return port;
}

static int
connect_loopback(int port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in sin = {
        .sin_family = AF_INET,
        .sin_addr = {.s_addr = htonl(INADDR_LOOPBACK)},
        .sin_port = htons((uint16_t)port),
    };
    if (connect(s, (struct sockaddr*)&sin, sizeof(sin)) != 0) {
        close(s);
        return -1;
    }
    return s;
}

static http_resp_t
send_raw_http(int            port,
              const char*    method,
              const char*    path,
              const char*    extra_headers,
              const uint8_t* body,
              size_t         body_len)
{
    char hdr[4096];
    int  hlen = snprintf(hdr,
                         sizeof(hdr),
                         "%s %s HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\nContent-Length: %zu\r\n%s\r\n",
                         method,
                         path,
                         body_len,
                         extra_headers ? extra_headers : "");
    assert(hlen > 0 && (size_t)hlen < sizeof(hdr));

    int fd = connect_loopback(port);
    assert(fd >= 0);
    size_t sent = 0;
    while (sent < (size_t)hlen) {
        ssize_t n = send(fd, hdr + sent, (size_t)hlen - sent, 0);
        if (n < 0 && errno == EINTR) continue;
        assert(n > 0);
        sent += (size_t)n;
    }
    sent = 0;
    while (body && sent < body_len) {
        ssize_t n = send(fd, body + sent, body_len - sent, 0);
        if (n < 0 && errno == EINTR) continue;
        assert(n > 0);
        sent += (size_t)n;
    }

    size_t   cap = 16384, total = 0;
    uint8_t* raw = (uint8_t*)malloc(cap);
    assert(raw != NULL);
    for (;;) {
        if (total + 4096 > cap) {
            cap *= 2;
            raw = (uint8_t*)realloc(raw, cap);
            assert(raw != NULL);
        }
        ssize_t n = recv(fd, raw + total, cap - total - 1, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        total += (size_t)n;
    }
    close(fd);
    raw[total] = '\0';

    const char* sep = NULL;
    for (size_t i = 0; i + 3 < total; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            sep = (const char*)(raw + i);
            break;
        }
    }
    assert(sep != NULL);

    http_resp_t resp = {0};
    size_t      hbytes = (size_t)(sep - (const char*)raw);
    assert(hbytes < sizeof(resp.headers));
    memcpy(resp.headers, raw, hbytes);
    resp.status = atoi(strchr(resp.headers, ' ') + 1);
    resp.body_len = total - hbytes - 4;
    resp.body = (char*)malloc(resp.body_len + 1);
    assert(resp.body != NULL);
    if (resp.body_len > 0) memcpy(resp.body, sep + 4, resp.body_len);
    resp.body[resp.body_len] = '\0';
    free(raw);
    return resp;
}

static bool
resp_has_header_ci(const http_resp_t* resp, const char* name, const char* substr)
{
    size_t      nlen = strlen(name);
    const char* p = resp->headers;
    while (*p) {
        const char* nl = strstr(p, "\r\n");
        size_t      llen = nl ? (size_t)(nl - p) : strlen(p);
        if (llen > nlen + 1 && strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
            const char* val = p + nlen + 1;
            while (*val == ' ' || *val == '\t') val++;
            if (!substr) return true;
            char   tmp[512];
            size_t vlen = (size_t)((p + llen) - val);
            if (vlen >= sizeof(tmp)) vlen = sizeof(tmp) - 1;
            memcpy(tmp, val, vlen);
            tmp[vlen] = '\0';
            return strstr(tmp, substr) != NULL;
        }
        if (!nl) break;
        p = nl + 2;
    }
    return false;
}

static char*
decode_chunked_body(const char* raw, size_t raw_len)
{
    char*  out = (char*)malloc(raw_len + 1);
    size_t out_len = 0, pos = 0;
    while (pos < raw_len) {
        const char* crlf = strstr(raw + pos, "\r\n");
        if (!crlf) break;
        size_t chunk_sz = (size_t)strtoul(raw + pos, NULL, 16);
        pos = (size_t)(crlf - raw) + 2;
        if (chunk_sz == 0) break;
        assert(pos + chunk_sz <= raw_len);
        memcpy(out + out_len, raw + pos, chunk_sz);
        out_len += chunk_sz;
        pos += chunk_sz + 2;
    }
    out[out_len] = '\0';
    return out;
}

static void
handler_echo_post(csilk_ctx_t* c)
{
    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "invalid json");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    const char*   note = csilk_json_get_string(body, "note");
    const char*   amount = csilk_json_get_string(body, "amount");
    csilk_json_add_string(data, "echo_note", note ? note : "");
    csilk_json_add_string(data, "echo_amount", amount ? amount : "");
    csilk_json_free(body);
    respond_ok(c, data);
}

static void
handler_search_get(csilk_ctx_t* c)
{
    csilk_json_t* data = csilk_json_object();
    const char*   aid = csilk_ctx_get_query(c, "asset_id");
    const char*   kw = csilk_ctx_get_query(c, "keyword");
    csilk_json_add_string(data, "asset_id", aid ? aid : "");
    csilk_json_add_string(data, "keyword", kw ? kw : "");
    respond_ok(c, data);
}

static _Thread_local char   g_mp_filename[128];
static _Thread_local char   g_mp_ctype[64];
static _Thread_local size_t g_mp_bytes_len = 0;

static void
test_mp_part_cb(csilk_multipart_part_t* part)
{
    if (!part || !part->filename[0]) return;
    snprintf(g_mp_filename, sizeof(g_mp_filename), "%s", part->filename);
    snprintf(g_mp_ctype, sizeof(g_mp_ctype), "%s", part->content_type);
    g_mp_bytes_len = part->data_len;
}

static void
handler_upload_binary(csilk_ctx_t* c)
{
    g_mp_filename[0] = '\0';
    g_mp_ctype[0] = '\0';
    g_mp_bytes_len = 0;
    size_t      raw_len = 0;
    const char* raw_ptr = mf_get_body(c, &raw_len);
    assert(raw_ptr != NULL && raw_len > 0);
    assert(mf_multipart_parse(c, test_mp_part_cb) == 0);
    assert(strcmp(g_mp_filename, "receipt.png") == 0);
    assert(strcmp(g_mp_ctype, "image/png") == 0);
    assert(g_mp_bytes_len == 6);
    csilk_ctx_set_header(c, "Content-Type", "text/csv");
    csilk_string(c, 200, "col1,col2\n1,2\n");
}

static void
handler_sse_stream(csilk_ctx_t* c)
{
    csilk_json_t* body = mf_bind_json(c);
    assert(body != NULL);
    assert(strcmp(csilk_json_get_string(body, "prompt"), "hello sse") == 0);
    csilk_json_free(body);

    csilk_ctx_set_async(c, 1);
    assert(mf_sse_init(c) >= 0);
    assert(mf_sse_send(c, "delta", "{\"content\":\"第一段\"}") >= 0);
    assert(mf_sse_send(c, NULL, NULL) >= 0);
    assert(mf_sse_send(c, "done", "{\"finish_reason\":\"stop\"}") >= 0);
    mf_sse_end(c);
}

static void*
srv_thread_fn(void* arg)
{
    crypto_test_srv_t* s = (crypto_test_srv_t*)arg;
    (void)csilk_app_run(s->app, s->port);
    atomic_store_explicit(&s->exited, 1, memory_order_release);
    return NULL;
}

static void
start_test_server(crypto_test_srv_t* s)
{
    memset(s, 0, sizeof(*s));
    s->port = pick_loopback_port();
    s->app = csilk_app_new(NULL);
    csilk_config_t* cfg = csilk_app_config(s->app);
    csilk_server_config_t scfg = cfg->server;
    scfg.worker_threads = 1;
    scfg.idle_timeout_ms = 5000;
    csilk_app_set_server_config(s->app, scfg);
    free(cfg);

    csilk_app_use(s->app, cors_middleware_wrapper);
    csilk_app_options(s->app, "/api/*path", cors_preflight_handler);
    csilk_app_use_group(s->app, "/api", payload_crypto_middleware);

    csilk_app_get(s->app, "/api/auth/public-key", auth_public_key);
    csilk_app_post(s->app, "/api/test/echo", handler_echo_post);
    csilk_app_post(s->app, "/api/test/other", handler_echo_post);
    csilk_app_get(s->app, "/api/test/search", handler_search_get);
    csilk_app_post(s->app, "/api/test/upload", handler_upload_binary);
    csilk_app_post(s->app, "/api/test/sse", handler_sse_stream);

    s->srv = csilk_app_server(s->app);
    assert(pthread_create(&s->thread, NULL, srv_thread_fn, s) == 0);
    for (int i = 0; i < 100; i++) {
        if (atomic_load_explicit(&s->exited, memory_order_acquire) != 0) break;
        int fd = connect_loopback(s->port);
        if (fd >= 0) {
            close(fd);
            break;
        }
        nanosleep(&(struct timespec){0, 10000000L}, NULL);
    }
}

static void
rsa_oaep_encrypt_jwk(const pubkey_info_t* pk, const uint8_t* pt, size_t pt_len, char* out, size_t cap)
{
    uint8_t n_b[512], e_b[64];
    int     nl = csilk_base64url_decode(pk->n, n_b, sizeof(n_b));
    int     el = csilk_base64url_decode(pk->e, e_b, sizeof(e_b));
    BIGNUM *bn = BN_bin2bn(n_b, nl, NULL), *be = BN_bin2bn(e_b, el, NULL);
    OSSL_PARAM_BLD* bld = OSSL_PARAM_BLD_new();
    OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_N, bn);
    OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_E, be);
    OSSL_PARAM*   params = OSSL_PARAM_BLD_to_param(bld);
    EVP_PKEY_CTX* fctx = EVP_PKEY_CTX_new_from_name(NULL, "RSA", NULL);
    EVP_PKEY*     pkey = NULL;
    assert(EVP_PKEY_fromdata_init(fctx) == 1);
    assert(EVP_PKEY_fromdata(fctx, &pkey, EVP_PKEY_PUBLIC_KEY, params) == 1);
    OSSL_PARAM_BLD_free(bld);
    OSSL_PARAM_free(params);
    EVP_PKEY_CTX_free(fctx);
    BN_free(bn);
    BN_free(be);

    EVP_PKEY_CTX* ectx = EVP_PKEY_CTX_new(pkey, NULL);
    assert(EVP_PKEY_encrypt_init(ectx) == 1);
    assert(EVP_PKEY_CTX_set_rsa_padding(ectx, RSA_PKCS1_OAEP_PADDING) == 1);
    assert(EVP_PKEY_CTX_set_rsa_oaep_md(ectx, EVP_sha256()) == 1);
    assert(EVP_PKEY_CTX_set_rsa_mgf1_md(ectx, EVP_sha256()) == 1);
    uint8_t ct[512];
    size_t  ct_len = sizeof(ct);
    assert(EVP_PKEY_encrypt(ectx, ct, &ct_len, pt, pt_len) == 1);
    EVP_PKEY_CTX_free(ectx);
    EVP_PKEY_free(pkey);
    assert(((ct_len + 2) / 3) * 4 + 1 <= cap);
    csilk_base64url_encode(ct, ct_len, out);
}

static pubkey_info_t
fetch_pubkey(int port)
{
    http_resp_t   r = send_raw_http(port, "GET", "/api/auth/public-key", NULL, NULL, 0);
    csilk_json_t* root = csilk_json_parse(r.body);
    free(r.body);
    assert(r.status == 200 && csilk_json_get(root, "code") != NULL &&
           csilk_json_get_int(root, "code") == 0);
    const csilk_json_t* data = csilk_json_get(root, "data");
    const csilk_json_t* jwk = csilk_json_get(data, "public_key");
    assert(csilk_json_get_int(data, "enc_version") == 1 &&
           strcmp(csilk_json_get_string(data, "alg"), "RSA-OAEP-256+A256GCM") == 0 &&
           csilk_json_get_int(data, "server_time") > 0 &&
           strcmp(csilk_json_get_string(jwk, "kty"), "RSA") == 0);
    pubkey_info_t info = {0};
    snprintf(info.kid, sizeof(info.kid), "%s", csilk_json_get_string(data, "kid"));
    snprintf(info.n, sizeof(info.n), "%s", csilk_json_get_string(jwk, "n"));
    snprintf(info.e, sizeof(info.e), "%s", csilk_json_get_string(jwk, "e"));
    assert(strlen(info.kid) == 16);
    csilk_json_free(root);
    return info;
}

static void
make_headers(const pubkey_info_t* pk,
             const uint8_t        dek[32],
             int64_t              ts,
             const char*          nonce,
             const char*          extra,
             char*                out,
             size_t               cap,
             char*                ts_out,
             size_t               ts_cap)
{
    char ek[512];
    rsa_oaep_encrypt_jwk(pk, dek, 32, ek, sizeof(ek));
    snprintf(ts_out, ts_cap, "%lld", (long long)ts);
    int n = snprintf(out,
                     cap,
                     "X-Enc-Version: 1\r\nX-Enc-Kid: %s\r\nX-Enc-Key: %s\r\nX-Enc-Ts: %s\r\nX-Enc-Nonce: %s\r\n%s",
                     pk->kid,
                     ek,
                     ts_out,
                     nonce,
                     extra ? extra : "");
    assert(n > 0 && (size_t)n < cap);
}

static void
make_auth_header_extra(const uint8_t dek[32], const char* method, const char* path,
                       int64_t ts, const char* nonce, const char* kid, char* out, size_t cap)
{
    uint8_t iv[12], buf[28];
    assert(RAND_bytes(iv, sizeof(iv)) == 1);
    memcpy(buf, iv, 12);
    char aad[512];
    int al = snprintf(aad, sizeof(aad), "v1|hdr|%s|%s|%lld|%s|%s", method, path, (long long)ts, nonce, kid);
    assert(al > 0 && (size_t)al < sizeof(aad));
    size_t cl = 0;
    assert(mf_aes_gcm_encrypt(dek, iv, (uint8_t*)aad, (size_t)al, (const uint8_t*)"", 0, buf + 12, &cl) == 0 && cl == 16);
    char b64[64];
    csilk_base64url_encode(buf, sizeof(buf), b64);
    assert(snprintf(out, cap, "X-Enc-Auth: %s\r\n", b64) < (int)cap);
}

static void
enc_json_body(const uint8_t dek[32],
              const char*   method,
              const char*   path,
              const char*   ts_str,
              const char*   nonce,
              const char*   kid,
              const char*   plain,
              char*         out,
              size_t        cap)
{
    uint8_t iv[12];
    assert(RAND_bytes(iv, sizeof(iv)) == 1);
    char     aad[512];
    int      al = snprintf(aad, sizeof(aad), "v1|req|%s|%s|%s|%s|%s", method, path, ts_str, nonce, kid);
    size_t   pl = strlen(plain), cl = 0;
    uint8_t* ct = (uint8_t*)malloc(pl + 16);
    assert(mf_aes_gcm_encrypt(dek, iv, (uint8_t*)aad, (size_t)al, (uint8_t*)plain, pl, ct, &cl) == 0);
    char  iv_b[32];
    char* ct_b = (char*)malloc(((cl + 2) / 3) * 4 + 1);
    csilk_base64url_encode(iv, 12, iv_b);
    csilk_base64url_encode(ct, cl, ct_b);
    free(ct);
    snprintf(out, cap, "{\"iv\":\"%s\",\"ct\":\"%s\"}", iv_b, ct_b);
    free(ct_b);
}

static csilk_json_t*
dec_json_resp(const http_resp_t* r,
              const uint8_t      dek[32],
              const char*        method,
              const char*        path,
              const char*        ts,
              const char*        nonce)
{
    assert(r->status == 200 && resp_has_header_ci(r, "X-Enc-Version", "1") &&
           resp_has_header_ci(r, "Content-Type", "application/vnd.minefolio.enc+json"));
    csilk_json_t* env = csilk_json_parse(r->body);
    uint8_t       iv[12];
    assert(csilk_base64url_decode(csilk_json_get_string(env, "iv"), iv, 12) == 12);
    const char* ct_b = csilk_json_get_string(env, "ct");
    size_t      ccap = (strlen(ct_b) * 3) / 4 + 4;
    uint8_t*    ct = (uint8_t*)malloc(ccap);
    int         cl = csilk_base64url_decode(ct_b, ct, ccap);
    csilk_json_free(env);
    char aad[512];
    int  al = snprintf(aad, sizeof(aad), "v1|res|%s|%s|%s|%s", method, path, ts, nonce);
    char*  pt = (char*)malloc((size_t)cl);
    size_t pl = 0;
    assert(mf_aes_gcm_decrypt(dek, iv, (uint8_t*)aad, (size_t)al, ct, (size_t)cl, (uint8_t*)pt, &pl) == 0);
    free(ct);
    pt[pl] = '\0';
    csilk_json_t* parsed = csilk_json_parse(pt);
    free(pt);
    return parsed;
}

static void
test_happy_and_sse(const crypto_test_srv_t* s)
{
    pubkey_info_t pk = fetch_pubkey(s->port);
    uint8_t       dek[32];
    char          hdrs[2048], ts[32], body[2048];

    /* 1. POST JSON */
    assert(RAND_bytes(dek, 32) == 1);
    make_headers(&pk, dek, (int64_t)time(NULL), "n_post", "Content-Type: application/vnd.minefolio.enc+json\r\n", hdrs, sizeof(hdrs), ts, sizeof(ts));
    enc_json_body(dek, "POST", "/api/test/echo", ts, "n_post", pk.kid, "{\"note\":\"黄金定投\",\"amount\":\"1234.56\"}", body, sizeof(body));
    http_resp_t r = send_raw_http(s->port, "POST", "/api/test/echo", hdrs, (uint8_t*)body, strlen(body));
    assert(resp_has_header_ci(&r, "Access-Control-Expose-Headers", "X-Enc-Version"));
    csilk_json_t* d1 = dec_json_resp(&r, dek, "POST", "/api/test/echo", ts, "n_post");
    free(r.body);
    assert(strcmp(csilk_json_get_string(csilk_json_get(d1, "data"), "echo_note"), "黄金定投") == 0);
    csilk_json_free(d1);

    /* 2. GET X-Enc-Query */
    assert(RAND_bytes(dek, 32) == 1);
    uint8_t qiv[12], qbuf[268];
    assert(RAND_bytes(qiv, 12) == 1);
    memcpy(qbuf, qiv, 12);
    snprintf(ts, sizeof(ts), "%lld", (long long)time(NULL));
    const char* qs = "asset_id=42&keyword=%E9%BB%84%E9%87%91ETF";
    char        aad[512], qb64[512], extra[600];
    int         al = snprintf(aad, sizeof(aad), "v1|qry|GET|/api/test/search|%s|n_qry|%s", ts, pk.kid);
    size_t      qcl = 0;
    assert(mf_aes_gcm_encrypt(dek, qiv, (uint8_t*)aad, (size_t)al, (uint8_t*)qs, strlen(qs), qbuf + 12, &qcl) == 0);
    csilk_base64url_encode(qbuf, 12 + qcl, qb64);
    snprintf(extra, sizeof(extra), "X-Enc-Query: %s\r\n", qb64);
    make_headers(&pk, dek, strtoll(ts, NULL, 10), "n_qry", extra, hdrs, sizeof(hdrs), ts, sizeof(ts));
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    csilk_json_t* d2 = dec_json_resp(&r, dek, "GET", "/api/test/search", ts, "n_qry");
    free(r.body);
    assert(strcmp(csilk_json_get_string(csilk_json_get(d2, "data"), "keyword"), "黄金ETF") == 0);
    csilk_json_free(d2);

    /* 3. Binary MFEC upload + CSV download */
    static const uint8_t mp[] = "------MFTestBoundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"receipt.png\"\r\nContent-Type: image/png\r\n\r\nPNG\x00\x01\x02\r\n------MFTestBoundary--\r\n";
    uint8_t              biv[12], bin[512];
    assert(RAND_bytes(dek, 32) == 1 && RAND_bytes(biv, 12) == 1);
    make_headers(&pk, dek, (int64_t)time(NULL), "n_bin", "Content-Type: application/vnd.minefolio.enc-bin\r\nX-Enc-Orig-Type: multipart/form-data; boundary=----MFTestBoundary\r\n", hdrs, sizeof(hdrs), ts, sizeof(ts));
    al = snprintf(aad, sizeof(aad), "v1|req|POST|/api/test/upload|%s|n_bin|%s", ts, pk.kid);
    memcpy(bin, "MFEC\x01", 5);
    memcpy(bin + 5, biv, 12);
    size_t bcl = 0;
    assert(mf_aes_gcm_encrypt(dek, biv, (uint8_t*)aad, (size_t)al, mp, sizeof(mp) - 1, bin + 17, &bcl) == 0);
    r = send_raw_http(s->port, "POST", "/api/test/upload", hdrs, bin, 17 + bcl);
    assert(r.status == 200 && resp_has_header_ci(&r, "Content-Type", "application/vnd.minefolio.enc-bin") && resp_has_header_ci(&r, "X-Enc-Orig-Type", "text/csv"));
    al = snprintf(aad, sizeof(aad), "v1|res|POST|/api/test/upload|%s|n_bin", ts);
    uint8_t csv_pt[128];
    size_t  csv_pl = 0;
    assert(mf_aes_gcm_decrypt(dek, (uint8_t*)r.body + 5, (uint8_t*)aad, (size_t)al, (uint8_t*)r.body + 17, r.body_len - 17, csv_pt, &csv_pl) == 0);
    free(r.body);
    csv_pt[csv_pl] = '\0';
    assert(strcmp((char*)csv_pt, "col1,col2\n1,2\n") == 0);

    /* 4. Encrypted SSE frame stream */
    assert(RAND_bytes(dek, 32) == 1);
    make_headers(&pk, dek, (int64_t)time(NULL), "n_sse", "Content-Type: application/vnd.minefolio.enc+json\r\n", hdrs, sizeof(hdrs), ts, sizeof(ts));
    enc_json_body(dek, "POST", "/api/test/sse", ts, "n_sse", pk.kid, "{\"prompt\":\"hello sse\"}", body, sizeof(body));
    r = send_raw_http(s->port, "POST", "/api/test/sse", hdrs, (uint8_t*)body, strlen(body));
    assert(r.status == 200 && resp_has_header_ci(&r, "Content-Type", "text/event-stream") && resp_has_header_ci(&r, "X-Enc-Version", "1"));
    char* sse_text = resp_has_header_ci(&r, "Transfer-Encoding", "chunked") ? decode_chunked_body(r.body, r.body_len) : strdup(r.body);
    free(r.body);
    assert(strstr(sse_text, ": keepalive\n\n") != NULL);

    int         frame_idx = 0;
    const char* cursor = sse_text;
    while ((cursor = strstr(cursor, "data: ")) != NULL) {
        cursor += 6;
        const char*   eol = strchr(cursor, '\n');
        size_t        len = eol ? (size_t)(eol - cursor) : strlen(cursor);
        csilk_json_t* env = csilk_json_parse_len(cursor, len);
        assert(env != NULL);
        frame_idx++;
        assert(csilk_json_get_int(env, "seq") == frame_idx);
        uint8_t siv[12], sct[512];
        assert(csilk_base64url_decode(csilk_json_get_string(env, "iv"), siv, 12) == 12);
        int scl = csilk_base64url_decode(csilk_json_get_string(env, "ct"), sct, sizeof(sct));
        csilk_json_free(env);
        al = snprintf(aad, sizeof(aad), "v1|sse|POST|/api/test/sse|%s|n_sse|%d", ts, frame_idx);
        char   spt[512];
        size_t spl = 0;
        assert(mf_aes_gcm_decrypt(dek, siv, (uint8_t*)aad, (size_t)al, sct, (size_t)scl, (uint8_t*)spt, &spl) == 0);
        spt[spl] = '\0';
        csilk_json_t* inner = csilk_json_parse(spt);
        if (frame_idx == 1) {
            assert(strcmp(csilk_json_get_string(inner, "event"), "delta") == 0);
            assert(strcmp(csilk_json_get_string(csilk_json_get(inner, "data"), "content"), "第一段") == 0);
        } else {
            assert(strcmp(csilk_json_get_string(inner, "event"), "done") == 0);
        }
        csilk_json_free(inner);
    }
    assert(frame_idx == 2);
    free(sse_text);
}

static void
test_rotation_modes_and_failures(const crypto_test_srv_t* s)
{
    pubkey_info_t old_pk = fetch_pubkey(s->port);
    assert(auth_key_rotate(300) == 0);
    pubkey_info_t new_pk = fetch_pubkey(s->port);
    assert(strcmp(old_pk.kid, new_pk.kid) != 0);

    uint8_t dek[32];
    char    hdrs[2048], ts[32], body[2048];

    /* Old kid works in grace window */
    assert(RAND_bytes(dek, 32) == 1);
    make_headers(&old_pk, dek, (int64_t)time(NULL), "n_old", "Content-Type: application/vnd.minefolio.enc+json\r\n", hdrs, sizeof(hdrs), ts, sizeof(ts));
    enc_json_body(dek, "POST", "/api/test/echo", ts, "n_old", old_pk.kid, "{\"note\":\"grace\",\"amount\":\"1\"}", body, sizeof(body));
    http_resp_t r = send_raw_http(s->port, "POST", "/api/test/echo", hdrs, (uint8_t*)body, strlen(body));
    csilk_json_t* d = dec_json_resp(&r, dek, "POST", "/api/test/echo", ts, "n_old");
    free(r.body);
    assert(csilk_json_get_int(d, "code") == 0);
    csilk_json_free(d);

    /* Unknown kid -> 1010, skew -> 1011, replay -> 1011 */
    pubkey_info_t bad_pk = new_pk;
    snprintf(bad_pk.kid, sizeof(bad_pk.kid), "0000000000000000");
    make_headers(&bad_pk, dek, (int64_t)time(NULL), "n_badk", NULL, hdrs, sizeof(hdrs), ts, sizeof(ts));
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    csilk_json_t* j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 1010);
    csilk_json_free(j);

    make_headers(&new_pk, dek, (int64_t)time(NULL) - 120, "n_skew", NULL, hdrs, sizeof(hdrs), ts, sizeof(ts));
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 1011);
    csilk_json_free(j);

    int64_t now_ts = (int64_t)time(NULL);
    char    auth_extra[128];
    make_auth_header_extra(dek, "GET", "/api/test/search", now_ts, "n_rep", new_pk.kid, auth_extra, sizeof(auth_extra));
    make_headers(&new_pk, dek, now_ts, "n_rep", auth_extra, hdrs, sizeof(hdrs), ts, sizeof(ts));
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    d = dec_json_resp(&r, dek, "GET", "/api/test/search", ts, "n_rep");
    free(r.body);
    csilk_json_free(d);
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 1011);
    csilk_json_free(j);

    /* Bodyless request without X-Enc-Query or X-Enc-Auth -> 1013 and nonce NOT cached */
    make_headers(&new_pk, dek, now_ts, "n_noauth", NULL, hdrs, sizeof(hdrs), ts, sizeof(ts));
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 1013);
    csilk_json_free(j);
    assert(!mf_nonce_is_seen(new_pk.kid, "n_noauth"));

    /* Bodyless request with tampered path vs X-Enc-Auth -> 1013 */
    make_auth_header_extra(dek, "GET", "/api/test/other", now_ts, "n_badpath", new_pk.kid, auth_extra, sizeof(auth_extra));
    make_headers(&new_pk, dek, now_ts, "n_badpath", auth_extra, hdrs, sizeof(hdrs), ts, sizeof(ts));
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 1013);
    csilk_json_free(j);
    assert(!mf_nonce_is_seen(new_pk.kid, "n_badpath"));

    /* Mode checks: required -> 1012, off -> 0 */
    config_secret_set_test_override("API_ENCRYPTION", "required");
    r = send_raw_http(s->port, "POST", "/api/test/echo", "Content-Type: application/json\r\n", (uint8_t*)"{\"note\":\"p\"}", 12);
    j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 1012);
    csilk_json_free(j);
    (void)fetch_pubkey(s->port);

    config_secret_set_test_override("API_ENCRYPTION", "off");
    r = send_raw_http(s->port, "POST", "/api/test/echo", "Content-Type: application/json\r\n", (uint8_t*)"{\"note\":\"p\"}", 12);
    j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get(j, "code") != NULL && csilk_json_get_int(j, "code") == 0);
    csilk_json_free(j);
    config_secret_set_test_override("API_ENCRYPTION", "optional");

    /* Tamper -> 1013 and 10 failures -> 429 */
    payload_crypto_reset_state();
    for (int i = 0; i < 10; i++) {
        char nonce[32];
        snprintf(nonce, sizeof(nonce), "n_tamp_%d", i);
        make_headers(&new_pk, dek, (int64_t)time(NULL), nonce, "Content-Type: application/vnd.minefolio.enc+json\r\n", hdrs, sizeof(hdrs), ts, sizeof(ts));
        enc_json_body(dek, "POST", "/api/test/echo", ts, nonce, new_pk.kid, "{\"note\":\"x\"}", body, sizeof(body));
        r = send_raw_http(s->port, "POST", "/api/test/other", hdrs, (uint8_t*)body, strlen(body));
        j = csilk_json_parse(r.body);
        free(r.body);
        assert(csilk_json_get_int(j, "code") == 1013);
        csilk_json_free(j);
    }
    make_headers(&new_pk, dek, (int64_t)time(NULL), "n_blk", NULL, hdrs, sizeof(hdrs), ts, sizeof(ts));
    r = send_raw_http(s->port, "GET", "/api/test/search", hdrs, NULL, 0);
    assert(r.status == 429 && resp_has_header_ci(&r, "Retry-After", "60"));
    j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 429);
    csilk_json_free(j);
}

static void
test_cors_preflight_idempotency_key(const crypto_test_srv_t* s)
{
    http_resp_t r = send_raw_http(
        s->port,
        "OPTIONS",
        "/api/daily-expenses",
        "Origin: http://localhost\r\n"
        "Access-Control-Request-Method: POST\r\n"
        "Access-Control-Request-Headers: Idempotency-Key, X-Ledger-Id\r\n",
        NULL,
        0);
    assert(r.status == 204 || r.status == 200);
    assert(resp_has_header_ci(&r, "Access-Control-Allow-Headers", "Idempotency-Key"));
    assert(resp_has_header_ci(&r, "Access-Control-Allow-Headers", "X-Ledger-Id"));
    free(r.body);
}

static void
test_replay_cache_and_empty_body_defense(const crypto_test_srv_t* s)
{
    payload_crypto_reset_state();
    pubkey_info_t pk = fetch_pubkey(s->port);
    uint8_t       dek[32];
    assert(RAND_bytes(dek, sizeof(dek)) == 1);
    char hdrs[1024], ts[32], body[1024];
    make_headers(&pk, dek, (int64_t)time(NULL), "n_good_after_fail",
                 "Content-Type: application/vnd.minefolio.enc+json\r\n",
                 hdrs, sizeof(hdrs), ts, sizeof(ts));
    enc_json_body(dek, "POST", "/api/test/echo", ts, "n_good_after_fail", pk.kid,
                  "{\"note\":\"ok\"}", body, sizeof(body));
    http_resp_t r = send_raw_http(s->port, "POST", "/api/test/other", hdrs, (uint8_t*)body, strlen(body));
    csilk_json_t* j = csilk_json_parse(r.body);
    free(r.body);
    assert(csilk_json_get_int(j, "code") == 1013);
    csilk_json_free(j);
    assert(!mf_nonce_is_seen(pk.kid, "n_good_after_fail"));

    /* Empty encrypted plaintext must NOT fall back to outer JSON envelope */
    char empty_env[1024];
    make_headers(&pk, dek, (int64_t)time(NULL), "n_empty_pt",
                 "Content-Type: application/vnd.minefolio.enc+json\r\n",
                 hdrs, sizeof(hdrs), ts, sizeof(ts));
    enc_json_body(dek, "POST", "/api/test/echo", ts, "n_empty_pt", pk.kid, "", empty_env, sizeof(empty_env));
    size_t elen = strlen(empty_env);
    assert(elen > 2 && empty_env[elen - 1] == '}');
    snprintf(empty_env + elen - 1, sizeof(empty_env) - elen + 1, ",\"note\":\"forged\"}");
    r = send_raw_http(s->port, "POST", "/api/test/echo", hdrs, (uint8_t*)empty_env, strlen(empty_env));
    csilk_json_t* dec_j = dec_json_resp(&r, dek, "POST", "/api/test/echo", ts, "n_empty_pt");
    free(r.body);
    assert(csilk_json_get_int(dec_j, "code") != 0);
    csilk_json_free(dec_j);

    /* Nonce cache must fail closed once all 32 ways in a bucket are full and unexpired */
    payload_crypto_reset_state();
    int inserted = 0;
    for (int i = 0; i < 20000; i++) {
        char nn[48];
        snprintf(nn, sizeof(nn), "fill_%d", i);
        if (mf_nonce_check_and_insert(pk.kid, nn)) {
            inserted++;
        } else {
            break;
        }
    }
    assert(inserted < 20000 && inserted >= 32);
    payload_crypto_reset_state();
}

int
main(void)
{
    signal(SIGPIPE, SIG_IGN);
    config_secret_set_test_mode(true);
    config_secret_set_test_override("API_ENCRYPTION", "optional");
    payload_crypto_reset_state();
    assert(auth_key_init() == 0);

    crypto_test_srv_t srv;
    start_test_server(&srv);
    test_cors_preflight_idempotency_key(&srv);
    test_happy_and_sse(&srv);
    test_rotation_modes_and_failures(&srv);
    test_replay_cache_and_empty_body_defense(&srv);

    csilk_server_stop(srv.srv);
    pthread_join(srv.thread, NULL);
    csilk_app_free(srv.app);
    config_secret_clear_test_overrides();
    config_secret_set_test_mode(false);
    printf("PASS: test_payload_crypto completed successfully\n");
    return 0;
}
