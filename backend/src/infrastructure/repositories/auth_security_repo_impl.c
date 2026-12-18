#include "infrastructure/repositories/auth_repo_impl.h"
#include "common/db.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
purge_expired_oauth_states(csilk_db_pool_t* db_pool, int64_t now_ts)
{
    char now_s[32];
    snprintf(now_s, sizeof(now_s), "%lld", (long long)now_ts);
    csilk_json_t* del_res = csilk_db_query_param_json(
        db_pool, "DELETE FROM oauth_auth_states WHERE expires_at < ?", (const char*[]){now_s, NULL});
    if (del_res) {
        csilk_json_free(del_res);
    }
}

int
mf_auth_repo_oauth_state_create(void*       pool,
                                const char* state,
                                const char* provider,
                                const char* code_verifier,
                                const char* nonce,
                                int64_t     expires_at,
                                int64_t     now_ts)
{
    if (!pool || !state || !state[0] || !provider || !provider[0] || !code_verifier ||
        !code_verifier[0]) {
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    purge_expired_oauth_states(db_pool, now_ts);

    char exp_s[32], now_s[32];
    snprintf(exp_s, sizeof(exp_s), "%lld", (long long)expires_at);
    snprintf(now_s, sizeof(now_s), "%lld", (long long)now_ts);
    const char* safe_nonce = nonce ? nonce : "";

    csilk_json_t* res = csilk_db_query_param_json(
        db_pool,
        "INSERT INTO oauth_auth_states "
        "(state, provider, code_verifier, nonce, expires_at, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?) RETURNING state",
        (const char*[]){state, provider, code_verifier, safe_nonce, exp_s, now_s, NULL});
    if (!res) {
        return -1;
    }
    int rc = (csilk_json_array_size(res) > 0) ? 0 : -1;
    csilk_json_free(res);
    return rc;
}

int
mf_auth_repo_oauth_state_consume(void*             pool,
                                 const char*       state,
                                 const char*       provider,
                                 int64_t           now_ts,
                                 mf_oauth_state_t* out_state)
{
    if (!pool || !state || !state[0] || !provider || !provider[0]) {
        return -1;
    }

    mf_oauth_state_t local_state = {0};
    mf_oauth_state_t* dst = out_state ? out_state : &local_state;
    memset(dst, 0, sizeof(*dst));

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    csilk_json_t*    res = csilk_db_query_param_json(
        db_pool,
        "DELETE FROM oauth_auth_states WHERE state = ? AND provider = ? "
        "RETURNING state, provider, code_verifier, nonce, expires_at, created_at",
        (const char*[]){state, provider, NULL});
    if (!res) {
        return -1;
    }
    if (csilk_json_array_size(res) == 0) {
        csilk_json_free(res);
        purge_expired_oauth_states(db_pool, now_ts);
        return -1;
    }

    const csilk_json_t* row = csilk_json_array_get(res, 0);
    const char*         s = csilk_json_get_string(row, "state");
    if (s) {
        snprintf(dst->state, sizeof(dst->state), "%s", s);
    }
    s = csilk_json_get_string(row, "provider");
    if (s) {
        snprintf(dst->provider, sizeof(dst->provider), "%s", s);
    }
    s = csilk_json_get_string(row, "code_verifier");
    if (s) {
        snprintf(dst->code_verifier, sizeof(dst->code_verifier), "%s", s);
    }
    s = csilk_json_get_string(row, "nonce");
    if (s) {
        snprintf(dst->nonce, sizeof(dst->nonce), "%s", s);
    }
    dst->expires_at = db_get_int(row, "expires_at");
    dst->created_at = db_get_int(row, "created_at");
    csilk_json_free(res);

    purge_expired_oauth_states(db_pool, now_ts);

    if (dst->expires_at < now_ts) {
        OPENSSL_cleanse(dst, sizeof(*dst));
        return -2;
    }
    if (!out_state) {
        OPENSSL_cleanse(&local_state, sizeof(local_state));
    }
    return 0;
}

int
mf_auth_repo_totp_consume_step(
    void* pool, int64_t user_id, int64_t time_step, int64_t expires_at, int64_t now_ts)
{
    if (!pool || user_id <= 0 || time_step < 0) {
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    char             uid_s[32], step_s[32], exp_s[32], now_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)user_id);
    snprintf(step_s, sizeof(step_s), "%lld", (long long)time_step);
    snprintf(exp_s, sizeof(exp_s), "%lld", (long long)expires_at);
    snprintf(now_s, sizeof(now_s), "%lld", (long long)now_ts);

    csilk_json_t* del_res = csilk_db_query_param_json(
        db_pool, "DELETE FROM totp_used_steps WHERE expires_at < ?", (const char*[]){now_s, NULL});
    if (del_res) {
        csilk_json_free(del_res);
    }

    csilk_json_t* res = csilk_db_query_param_json(
        db_pool,
        "INSERT INTO totp_used_steps (user_id, time_step, expires_at, used_at) "
        "VALUES (?, ?, ?, ?) ON CONFLICT (user_id, time_step) DO NOTHING RETURNING time_step",
        (const char*[]){uid_s, step_s, exp_s, now_s, NULL});
    if (!res) {
        return -1;
    }
    int rc = (csilk_json_array_size(res) > 0) ? 0 : 1;
    csilk_json_free(res);
    return rc;
}

int
mf_auth_repo_totp_clear_user_steps(void* pool, int64_t user_id)
{
    if (!pool || user_id <= 0) {
        return -1;
    }

    char uid_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)user_id);
    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool, "DELETE FROM totp_used_steps WHERE user_id = ?",
        (const char*[]){uid_s, NULL});
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}
