/**
 * @file payload_crypto_state.c
 * @brief AES-256-GCM 原语、Nonce 防重放缓存及解密失败 IP 惩罚桶实现
 */

#include "middlewares/payload_crypto_state.h"
#include "config/secret.h"
#include "middlewares/payload_crypto_middleware.h"
#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define MF_GCM_IV_LEN 12
#define MF_GCM_TAG_LEN 16
#define MF_NONCE_TTL_SEC 120
#define MF_NONCE_BUCKETS 256
#define MF_NONCE_WAYS 32
#define MF_FAIL_WINDOW_SEC 60
#define MF_FAIL_MAX_COUNT 10
#define MF_FAIL_BUCKET_CAP 1024

static int64_t
mono_sec(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return (int64_t)time(NULL);
    }
    return (int64_t)ts.tv_sec;
}

/* =========================================================================
 * AES-256-GCM Helpers (OpenSSL EVP)
 * ========================================================================= */

int
mf_aes_gcm_encrypt(const uint8_t  key[32],
                   const uint8_t  iv[12],
                   const uint8_t* aad,
                   size_t         aad_len,
                   const uint8_t* pt,
                   size_t         pt_len,
                   uint8_t*       out_ct_and_tag,
                   size_t*        out_len)
{
    if (!key || !iv || !out_ct_and_tag || !out_len || pt_len > (size_t)INT_MAX ||
        aad_len > (size_t)INT_MAX) {
        return -1;
    }

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return -1;
    }

    int len = 0;
    int ct_len = 0;
    int final_len = 0;

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, MF_GCM_IV_LEN, NULL) != 1 ||
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    if (aad && aad_len > 0) {
        if (EVP_EncryptUpdate(ctx, NULL, &len, aad, (int)aad_len) != 1) {
            EVP_CIPHER_CTX_free(ctx);
            return -1;
        }
    }

    if (pt && pt_len > 0) {
        if (EVP_EncryptUpdate(ctx, out_ct_and_tag, &len, pt, (int)pt_len) != 1) {
            EVP_CIPHER_CTX_free(ctx);
            return -1;
        }
        ct_len = len;
    }

    if (EVP_EncryptFinal_ex(ctx, out_ct_and_tag + ct_len, &final_len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }
    ct_len += final_len;

    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, MF_GCM_TAG_LEN, out_ct_and_tag + ct_len) !=
        1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    EVP_CIPHER_CTX_free(ctx);
    *out_len = (size_t)ct_len + MF_GCM_TAG_LEN;
    return 0;
}

int
mf_aes_gcm_decrypt(const uint8_t  key[32],
                   const uint8_t  iv[12],
                   const uint8_t* aad,
                   size_t         aad_len,
                   const uint8_t* ct_and_tag,
                   size_t         ct_and_tag_len,
                   uint8_t*       out_pt,
                   size_t*        out_len)
{
    if (!key || !iv || !ct_and_tag || !out_len || ct_and_tag_len < MF_GCM_TAG_LEN ||
        aad_len > (size_t)INT_MAX) {
        return -1;
    }

    size_t ct_len = ct_and_tag_len - MF_GCM_TAG_LEN;
    if (ct_len > (size_t)INT_MAX || (ct_len > 0 && !out_pt)) {
        return -1;
    }

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return -1;
    }

    int len = 0;
    int pt_len = 0;
    int final_len = 0;

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, MF_GCM_IV_LEN, NULL) != 1 ||
        EVP_DecryptInit_ex(ctx, NULL, NULL, key, iv) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    if (aad && aad_len > 0) {
        if (EVP_DecryptUpdate(ctx, NULL, &len, aad, (int)aad_len) != 1) {
            EVP_CIPHER_CTX_free(ctx);
            return -1;
        }
    }

    if (ct_len > 0) {
        if (EVP_DecryptUpdate(ctx, out_pt, &len, ct_and_tag, (int)ct_len) != 1) {
            EVP_CIPHER_CTX_free(ctx);
            return -1;
        }
        pt_len = len;
    }

    uint8_t tag[MF_GCM_TAG_LEN];
    memcpy(tag, ct_and_tag + ct_len, MF_GCM_TAG_LEN);
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, MF_GCM_TAG_LEN, tag) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    int ok = EVP_DecryptFinal_ex(ctx, out_pt ? (out_pt + pt_len) : NULL, &final_len);
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(tag, sizeof(tag));

    if (ok <= 0) {
        if (out_pt && ct_len > 0) {
            OPENSSL_cleanse(out_pt, ct_len);
        }
        return -1;
    }
    *out_len = (size_t)(pt_len + final_len);
    return 0;
}

/* =========================================================================
 * Nonce Replay Cache (256-bucket x 32-way set-associative)
 * ========================================================================= */

typedef struct {
    bool    active;
    int64_t seen_at;
    char    key[96];
} nonce_slot_t;

static nonce_slot_t    g_nonce_cache[MF_NONCE_BUCKETS][MF_NONCE_WAYS];
static pthread_mutex_t g_nonce_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t  g_nonce_key_once = PTHREAD_ONCE_INIT;
static uint64_t        g_nonce_hash_k0 = 0;
static uint64_t        g_nonce_hash_k1 = 0;

static void
init_nonce_hash_key(void)
{
    uint64_t seed[2] = {0, 0};
    if (RAND_bytes((unsigned char*)seed, (int)sizeof(seed)) != 1) {
        uint64_t now = (uint64_t)time(NULL);
        uint64_t pid = (uint64_t)getpid();
        seed[0] = now ^ (pid << 17) ^ 0x9e3779b97f4a7c15ULL;
        seed[1] = (now << 23) ^ pid ^ 0xbf58476d1ce4e5b9ULL;
    }
    g_nonce_hash_k0 = seed[0];
    g_nonce_hash_k1 = seed[1];
}

static uint32_t
nonce_bucket_idx(const char* s)
{
    pthread_once(&g_nonce_key_once, init_nonce_hash_key);
    /* SplitMix64-keyed mixing seeded with process CSPRNG to prevent offline bucket collisions */
    uint64_t h = g_nonce_hash_k0 ^ 0x9e3779b97f4a7c15ULL;
    for (; *s; s++) {
        h ^= (uint64_t)(uint8_t)*s;
        h += g_nonce_hash_k1;
        h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
        h = (h ^ (h >> 27)) * 0x94d049bb133111ebULL;
        h ^= (h >> 31);
    }
    return (uint32_t)(h & (MF_NONCE_BUCKETS - 1u));
}

bool
mf_nonce_is_seen(const char* kid, const char* nonce)
{
    if (!kid || !nonce) {
        return true;
    }
    char composite[96];
    int  n = snprintf(composite, sizeof(composite), "%s|%s", kid, nonce);
    if (n <= 0 || (size_t)n >= sizeof(composite)) {
        return true;
    }

    uint32_t      bidx = nonce_bucket_idx(composite);
    nonce_slot_t* ways = g_nonce_cache[bidx];
    int64_t       now = mono_sec();
    bool          seen = false;

    pthread_mutex_lock(&g_nonce_mutex);
    for (int i = 0; i < MF_NONCE_WAYS; i++) {
        if (!ways[i].active) {
            continue;
        }
        if ((now - ways[i].seen_at) > MF_NONCE_TTL_SEC) {
            ways[i].active = false;
            continue;
        }
        if (strcmp(ways[i].key, composite) == 0) {
            seen = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_nonce_mutex);
    return seen;
}

bool
mf_nonce_check_and_insert(const char* kid, const char* nonce)
{
    if (!kid || !nonce) {
        return false;
    }
    char composite[96];
    int  n = snprintf(composite, sizeof(composite), "%s|%s", kid, nonce);
    if (n <= 0 || (size_t)n >= sizeof(composite)) {
        return false;
    }

    uint32_t      bidx = nonce_bucket_idx(composite);
    nonce_slot_t* ways = g_nonce_cache[bidx];
    int64_t       now = mono_sec();

    pthread_mutex_lock(&g_nonce_mutex);
    int target_idx = -1;

    for (int i = 0; i < MF_NONCE_WAYS; i++) {
        if (!ways[i].active) {
            if (target_idx < 0) {
                target_idx = i;
            }
            continue;
        }
        if ((now - ways[i].seen_at) > MF_NONCE_TTL_SEC) {
            ways[i].active = false;
            if (target_idx < 0) {
                target_idx = i;
            }
            continue;
        }
        if (strcmp(ways[i].key, composite) == 0) {
            pthread_mutex_unlock(&g_nonce_mutex);
            return false;
        }
    }

    if (target_idx < 0) {
        /* Fail-closed: never evict an unexpired nonce entry */
        pthread_mutex_unlock(&g_nonce_mutex);
        return false;
    }

    ways[target_idx].active = true;
    ways[target_idx].seen_at = now;
    snprintf(ways[target_idx].key, sizeof(ways[target_idx].key), "%s", composite);
    pthread_mutex_unlock(&g_nonce_mutex);
    return true;
}

/* =========================================================================
 * Decrypt-Failure IP Penalty Rate Limiter
 * ========================================================================= */

typedef struct {
    bool    active;
    char    ip[64];
    int64_t ts[MF_FAIL_MAX_COUNT];
    int     head;
    int     count;
    int64_t last_seen;
} fail_bucket_t;

static fail_bucket_t   g_fail_buckets[MF_FAIL_BUCKET_CAP];
static pthread_mutex_t g_fail_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool
should_trust_proxy(void)
{
    char        buf[16] = {0};
    const char* v = config_env_get("TRUST_PROXY", buf, sizeof(buf), NULL);
    if (!v || !v[0]) {
        v = getenv("MINEFOLIO_TRUST_PROXY");
    }
    return v && (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "yes") == 0);
}

static void
sanitize_ip_token(const char* raw, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!raw || !raw[0]) {
        return;
    }
    size_t n = 0;
    for (const char* p = raw; *p && n + 1 < out_cap; p++) {
        unsigned char ch = (unsigned char)*p;
        if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
            (ch >= 'A' && ch <= 'F') || ch == '.' || ch == ':') {
            out[n++] = (char)ch;
        }
    }
    out[n] = '\0';
}

static bool
extract_rightmost_xff_ip(const char* xff, char* out, size_t out_cap)
{
    if (!xff || !xff[0] || !out || out_cap == 0) {
        return false;
    }
    const char* end = xff + strlen(xff);
    while (end > xff && (*(end - 1) == ' ' || *(end - 1) == '\t' || *(end - 1) == ',')) {
        end--;
    }
    if (end == xff) {
        return false;
    }
    const char* start = end;
    while (start > xff && *(start - 1) != ',') {
        start--;
    }
    while (start < end && (*start == ' ' || *start == '\t')) {
        start++;
    }
    size_t raw_len = (size_t)(end - start);
    if (raw_len == 0 || raw_len >= 128) {
        return false;
    }
    char token[128];
    memcpy(token, start, raw_len);
    token[raw_len] = '\0';
    sanitize_ip_token(token, out, out_cap);
    return out[0] != '\0';
}

void
mf_effective_client_ip(csilk_ctx_t* c, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!c) {
        snprintf(out, out_cap, "unknown");
        return;
    }

    bool trust_proxy = should_trust_proxy();
    if (trust_proxy) {
        const char* xreal = csilk_ctx_get_header(c, "X-Real-IP");
        if (xreal && xreal[0]) {
            sanitize_ip_token(xreal, out, out_cap);
            if (out[0]) {
                return;
            }
        }
        const char* xff = csilk_ctx_get_header(c, "X-Forwarded-For");
        if (extract_rightmost_xff_ip(xff, out, out_cap)) {
            return;
        }
    }

    bool has_xff = false;
    bool has_xreal = false;
    char xff_save[256] = {0};
    char xreal_save[128] = {0};
    if (!trust_proxy) {
        const char* orig_xff = csilk_ctx_get_header(c, "X-Forwarded-For");
        if (orig_xff && orig_xff[0]) {
            snprintf(xff_save, sizeof(xff_save), "%s", orig_xff);
            has_xff = true;
            csilk_ctx_set_request_header(c, "X-Forwarded-For", "");
        }
        const char* orig_xreal = csilk_ctx_get_header(c, "X-Real-IP");
        if (orig_xreal && orig_xreal[0]) {
            snprintf(xreal_save, sizeof(xreal_save), "%s", orig_xreal);
            has_xreal = true;
            csilk_ctx_set_request_header(c, "X-Real-IP", "");
        }
    }

    const char* ip = csilk_ctx_get_client_ip(c);
    sanitize_ip_token(ip, out, out_cap);
    if (!out[0]) {
        snprintf(out, out_cap, "unknown");
    }

    if (has_xff) {
        csilk_ctx_set_request_header(c, "X-Forwarded-For", xff_save);
    }
    if (has_xreal) {
        csilk_ctx_set_request_header(c, "X-Real-IP", xreal_save);
    }
}

static void
fail_bucket_prune(fail_bucket_t* b, int64_t now)
{
    while (b->count > 0 && (now - b->ts[b->head]) > MF_FAIL_WINDOW_SEC) {
        b->head = (b->head + 1) % MF_FAIL_MAX_COUNT;
        b->count--;
    }
}

bool
mf_ip_is_penalized(const char* ip)
{
    int64_t now = mono_sec();
    bool    blocked = false;

    pthread_mutex_lock(&g_fail_mutex);
    for (int i = 0; i < MF_FAIL_BUCKET_CAP; i++) {
        fail_bucket_t* b = &g_fail_buckets[i];
        if (!b->active) {
            continue;
        }
        fail_bucket_prune(b, now);
        if (b->count == 0 && (now - b->last_seen) > MF_FAIL_WINDOW_SEC) {
            b->active = false;
            continue;
        }
        if (strcmp(b->ip, ip) == 0) {
            blocked = (b->count >= MF_FAIL_MAX_COUNT);
            break;
        }
    }
    pthread_mutex_unlock(&g_fail_mutex);
    return blocked;
}

void
mf_ip_record_decrypt_failure(const char* ip)
{
    int64_t now = mono_sec();
    pthread_mutex_lock(&g_fail_mutex);
    int empty_idx = -1;
    int victim_idx = 0;

    fail_bucket_t* found = NULL;
    for (int i = 0; i < MF_FAIL_BUCKET_CAP; i++) {
        fail_bucket_t* b = &g_fail_buckets[i];
        if (!b->active) {
            if (empty_idx < 0) {
                empty_idx = i;
            }
            continue;
        }
        fail_bucket_prune(b, now);
        if (b->count == 0 && (now - b->last_seen) > MF_FAIL_WINDOW_SEC) {
            b->active = false;
            if (empty_idx < 0) {
                empty_idx = i;
            }
            continue;
        }
        if (strcmp(b->ip, ip) == 0) {
            found = b;
            break;
        }
        if (!g_fail_buckets[victim_idx].active ||
            b->last_seen < g_fail_buckets[victim_idx].last_seen) {
            victim_idx = i;
        }
    }

    if (!found) {
        int slot = (empty_idx >= 0) ? empty_idx : victim_idx;
        found = &g_fail_buckets[slot];
        memset(found, 0, sizeof(*found));
        found->active = true;
        snprintf(found->ip, sizeof(found->ip), "%s", ip);
    }

    if (found->count < MF_FAIL_MAX_COUNT) {
        int tail = (found->head + found->count) % MF_FAIL_MAX_COUNT;
        found->ts[tail] = now;
        found->count++;
    } else {
        found->ts[found->head] = now;
        found->head = (found->head + 1) % MF_FAIL_MAX_COUNT;
    }
    found->last_seen = now;
    pthread_mutex_unlock(&g_fail_mutex);
}

void
payload_crypto_reset_state(void)
{
    pthread_mutex_lock(&g_nonce_mutex);
    memset(g_nonce_cache, 0, sizeof(g_nonce_cache));
    pthread_mutex_unlock(&g_nonce_mutex);

    pthread_mutex_lock(&g_fail_mutex);
    memset(g_fail_buckets, 0, sizeof(g_fail_buckets));
    pthread_mutex_unlock(&g_fail_mutex);
}
