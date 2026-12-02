#include "infrastructure/repositories/im_bot_repo_internal.h"

csilk_json_t*
mf_im_bot_instance_list_paged(
    csilk_db_pool_t* pool, int64_t user_id, int64_t page, int64_t page_size, int64_t* out_total)
{
    if (!pool || user_id <= 0) {
        if (out_total) {
            *out_total = 0;
        }
        return csilk_json_array();
    }
    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }
    if (page_size > 500) {
        page_size = 500;
    }
    int64_t offset = (page - 1) * page_size;

    char uid[32], lim_s[32], off_s[32];
    mf_im_id_str(user_id, uid, sizeof(uid));
    snprintf(lim_s, sizeof(lim_s), "%lld", (long long)page_size);
    snprintf(off_s, sizeof(off_s), "%lld", (long long)offset);

    if (out_total) {
        csilk_json_t* c_rows = csilk_db_query_param_json(
            pool,
            "SELECT COUNT(*) AS cnt FROM im_bot_instances WHERE mf_user_id=?",
            (const char*[]){uid, NULL});
        *out_total = (c_rows && csilk_json_array_size(c_rows) > 0)
                         ? db_get_int(csilk_json_array_get(c_rows, 0), "cnt")
                         : 0;
        if (c_rows) {
            csilk_json_free(c_rows);
        }
    }

    csilk_json_t* res = mf_im_instance_query(pool,
                                             "mf_user_id=? ORDER BY id DESC LIMIT ? OFFSET ?",
                                             (const char*[]){uid, lim_s, off_s, NULL});
    return res ? res : csilk_json_array();
}

csilk_json_t*
mf_im_bot_instance_list(csilk_db_pool_t* pool, int64_t user_id)
{
    return mf_im_bot_instance_list_paged(pool, user_id, 1, 500, NULL);
}

csilk_json_t*
mf_im_bot_instance_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return NULL;
    }
    char uid[32], sid[32];
    mf_im_id_str(user_id, uid, sizeof(uid));
    mf_im_id_str(id, sid, sizeof(sid));
    return mf_im_instance_one(pool, "mf_user_id=? AND id=?", (const char*[]){uid, sid, NULL});
}

csilk_json_t*
mf_im_bot_instance_get_any(csilk_db_pool_t* pool, int64_t id)
{
    if (!pool || id <= 0) {
        return NULL;
    }
    char sid[32];
    mf_im_id_str(id, sid, sizeof(sid));
    return mf_im_instance_one(pool, "id=?", (const char*[]){sid, NULL});
}

csilk_json_t*
mf_im_bot_instance_list_all(csilk_db_pool_t* pool)
{
    if (!pool) {
        return csilk_json_array();
    }
    csilk_json_t* res = mf_im_instance_query(pool, "1=1 ORDER BY id", (const char*[]){NULL});
    return res ? res : csilk_json_array();
}

int64_t
mf_im_bot_instance_create(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          const char*      platform,
                          const char*      adapter)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    const char* plat = (platform && platform[0]) ? platform : "wechat";
    const char* adp = (adapter && adapter[0]) ? adapter : "ilink";
    char        uid[32];
    mf_im_id_str(user_id, uid, sizeof(uid));

    csilk_json_t* exists = csilk_db_query_param_json(
        pool,
        "SELECT id FROM im_bot_instances WHERE mf_user_id=? AND platform=? AND adapter=? LIMIT 1",
        (const char*[]){uid, plat, adp, NULL});
    if (exists) {
        size_t n = csilk_json_is_array(exists) ? csilk_json_array_size(exists) : 0;
        csilk_json_free(exists);
        if (n > 0) {
            return -2;
        }
    }

    csilk_json_t* res = csilk_db_query_param_json(
        pool,
        "INSERT INTO im_bot_instances (mf_user_id, platform, adapter, status) "
        "VALUES (?, ?, ?, 'pending_login') RETURNING id",
        (const char*[]){uid, plat, adp, NULL});
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        csilk_json_t* again =
            csilk_db_query_param_json(pool,
                                      "SELECT id FROM im_bot_instances WHERE mf_user_id=? AND "
                                      "platform=? AND adapter=? LIMIT 1",
                                      (const char*[]){uid, plat, adp, NULL});
        int64_t rc = -1;
        if (again && csilk_json_is_array(again) && csilk_json_array_size(again) > 0) {
            rc = -2;
        }
        if (again) {
            csilk_json_free(again);
        }
        return rc;
    }
    int64_t id = db_get_int(csilk_json_array_get(res, 0), "id");
    csilk_json_free(res);
    return id;
}

int
mf_im_bot_instance_relogin(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    char uid[32], sid[32];
    mf_im_id_str(user_id, uid, sizeof(uid));
    mf_im_id_str(id, sid, sizeof(sid));
    csilk_json_t* res = csilk_db_query_param_json(
        pool,
        "UPDATE im_bot_instances SET status='pending_login', login_epoch=login_epoch+1, "
        "qr_content=NULL, qr_expires_at=NULL, pending_verify_code=NULL, "
        "pending_verify_expires_at=NULL, verify_attempts=0, last_error=NULL, "
        "updated_at=CURRENT_TIMESTAMP WHERE id=? AND mf_user_id=? RETURNING id",
        (const char*[]){sid, uid, NULL});
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -3;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_im_bot_instance_set_enabled(csilk_db_pool_t* pool, int64_t user_id, int64_t id, int enabled)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    char uid[32], sid[32];
    mf_im_id_str(user_id, uid, sizeof(uid));
    mf_im_id_str(id, sid, sizeof(sid));
    const char* sql =
        enabled ? "UPDATE im_bot_instances SET enabled=1, status='pending_login', "
                  "login_epoch=login_epoch+1, "
                  "qr_content=NULL, qr_expires_at=NULL, pending_verify_code=NULL, "
                  "pending_verify_expires_at=NULL, verify_attempts=0, last_error=NULL, "
                  "updated_at=CURRENT_TIMESTAMP WHERE id=? AND mf_user_id=? RETURNING id"
                : "UPDATE im_bot_instances SET enabled=0, status='disabled', qr_content=NULL, "
                  "qr_expires_at=NULL, pending_verify_code=NULL, pending_verify_expires_at=NULL, "
                  "updated_at=CURRENT_TIMESTAMP WHERE id=? AND mf_user_id=? RETURNING id";
    csilk_json_t* res = csilk_db_query_param_json(pool, sql, (const char*[]){sid, uid, NULL});
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -3;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_im_bot_instance_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    char uid[32], sid[32];
    mf_im_id_str(user_id, uid, sizeof(uid));
    mf_im_id_str(id, sid, sizeof(sid));
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "im_instance_delete", &scope) != 0) {
        return -1;
    }
    csilk_json_t* row = csilk_db_query_param_json(
        pool,
        "SELECT platform, im_user_id FROM im_bot_instances WHERE id=? AND mf_user_id=? LIMIT 1",
        (const char*[]){sid, uid, NULL});
    if (!row || !csilk_json_is_array(row) || csilk_json_array_size(row) == 0) {
        if (row) {
            csilk_json_free(row);
        }
        db_tx_scope_rollback(pool, &scope);
        return -3;
    }
    char          plat[64] = "wechat";
    char          old[256] = {0};
    csilk_json_t* r0 = csilk_json_array_get(row, 0);
    const char*   plat_ptr = csilk_json_get_string(r0, "platform");
    if (plat_ptr && plat_ptr[0]) {
        snprintf(plat, sizeof(plat), "%s", plat_ptr);
    }
    const char* old_ptr = csilk_json_get_string(r0, "im_user_id");
    if (old_ptr && old_ptr[0]) {
        snprintf(old, sizeof(old), "%s", old_ptr);
    }
    csilk_json_free(row);

    if (old[0]) {
        csilk_db_exec_param(pool,
                            "DELETE FROM im_bot_bindings WHERE platform=? AND im_user_id=? "
                            "AND mf_user_id=?",
                            (const char*[]){plat, old, uid, NULL});
    }
    csilk_json_t* deleted = csilk_db_query_param_json(
        pool,
        "DELETE FROM im_bot_instances WHERE id=? AND mf_user_id=? RETURNING id",
        (const char*[]){sid, uid, NULL});
    int rc = 0;
    if (!deleted || !csilk_json_is_array(deleted) || csilk_json_array_size(deleted) == 0) {
        rc = -3;
    }
    if (deleted) {
        csilk_json_free(deleted);
    }
    if (rc == 0 && db_tx_scope_commit(pool, &scope) != 0) {
        return -1;
    }
    if (rc != 0) {
        db_tx_scope_rollback(pool, &scope);
    }
    return rc;
}

int
mf_im_bot_instance_submit_verify_code(csilk_db_pool_t* pool,
                                      int64_t          user_id,
                                      int64_t          id,
                                      const char*      code)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    if (!mf_im_valid_digits(code, 4, 8)) {
        return -2;
    }
    char uid[32], sid[32];
    mf_im_id_str(user_id, uid, sizeof(uid));
    mf_im_id_str(id, sid, sizeof(sid));
    const char*      exp = db_is_postgres() ? "(CURRENT_TIMESTAMP + INTERVAL '120 seconds')"
                                            : "datetime('now','+120 seconds')";
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_appendf(
        &qb,
        "UPDATE im_bot_instances SET pending_verify_code=?, pending_verify_expires_at=%s, "
        "verify_attempts=verify_attempts+1, updated_at=CURRENT_TIMESTAMP "
        "WHERE id=? AND mf_user_id=? AND enabled=1 "
        "AND status IN ('pending_login','qr_ready','scanned','need_verifycode') "
        "AND verify_attempts<10 RETURNING id",
        exp);
    mf_sql_bind_str(&qb, code);
    mf_sql_bind_i64(&qb, id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        csilk_json_t* chk = csilk_db_query_param_json(
            pool,
            "SELECT status, enabled, verify_attempts FROM im_bot_instances "
            "WHERE id=? AND mf_user_id=? LIMIT 1",
            (const char*[]){sid, uid, NULL});
        if (!chk || !csilk_json_is_array(chk) || csilk_json_array_size(chk) == 0) {
            if (chk) {
                csilk_json_free(chk);
            }
            return -3;
        }
        csilk_json_t* row = csilk_json_array_get(chk, 0);
        const char*   st = csilk_json_get_string(row, "status");
        int           en = db_get_bool(row, "enabled");
        int64_t       attempts = db_get_int(row, "verify_attempts");
        int           waiting = en && st &&
                      (strcmp(st, "pending_login") == 0 || strcmp(st, "qr_ready") == 0 ||
                       strcmp(st, "scanned") == 0 || strcmp(st, "need_verifycode") == 0);
        csilk_json_free(chk);
        if (waiting && attempts >= 10) {
            return -4;
        }
        return -3;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_im_bot_instance_consume_verify_code(csilk_db_pool_t* pool, int64_t id, char* out, size_t out_cap)
{
    if (!pool || id <= 0 || !out || out_cap == 0) {
        return -1;
    }
    out[0] = 0;
    char sid[32];
    mf_im_id_str(id, sid, sizeof(sid));
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "im_instance_consume_pin", &scope) != 0) {
        return -1;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_appendf(&qb,
                   "SELECT pending_verify_code FROM im_bot_instances "
                   "WHERE id=? AND enabled=1 AND pending_verify_code IS NOT NULL "
                   "AND pending_verify_expires_at > CURRENT_TIMESTAMP LIMIT 1%s",
                   db_is_postgres() ? " FOR UPDATE" : "");
    mf_sql_bind_i64(&qb, id);
    if (!mf_sql_ok(&qb)) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        db_tx_scope_rollback(pool, &scope);
        return 0;
    }
    const char* code = csilk_json_get_string(csilk_json_array_get(res, 0), "pending_verify_code");
    if (!code || !code[0]) {
        csilk_json_free(res);
        db_tx_scope_rollback(pool, &scope);
        return 0;
    }
    snprintf(out, out_cap, "%s", code);
    csilk_json_free(res);
    csilk_json_t* cleared = csilk_db_query_param_json(
        pool,
        "UPDATE im_bot_instances SET pending_verify_code=NULL, pending_verify_expires_at=NULL, "
        "updated_at=CURRENT_TIMESTAMP WHERE id=? RETURNING id",
        (const char*[]){sid, NULL});
    int rc = 1;
    if (!cleared || !csilk_json_is_array(cleared) || csilk_json_array_size(cleared) == 0) {
        rc = -1;
    }
    if (cleared) {
        csilk_json_free(cleared);
    }
    if (rc == 1 && db_tx_scope_commit(pool, &scope) != 0) {
        out[0] = 0;
        return -1;
    }
    if (rc != 1) {
        out[0] = 0;
        db_tx_scope_rollback(pool, &scope);
    }
    return rc;
}

int
mf_im_bot_instance_update_status(csilk_db_pool_t* pool,
                                 int64_t          id,
                                 const char*      status,
                                 const char*      qr_content,
                                 const char*      qr_expires_at,
                                 const char*      last_error)
{
    if (!pool || id <= 0 || !status || !status[0]) {
        return -1;
    }
    char sid[32];
    mf_im_id_str(id, sid, sizeof(sid));
    const char*   drv = csilk_db_pool_get_driver_name(pool);
    const bool    is_pg = drv && strcmp(drv, "postgres") == 0;
    const char*   qr_exp_cast = is_pg ? "NULLIF(?,'')::timestamptz" : "NULLIF(?,'')";
    const char*   eff_qr_exp = "";
    if (qr_expires_at) {
        const char* p = qr_expires_at;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            p++;
        }
        if (*p >= '0' && *p <= '9') {
            eff_qr_exp = p;
        }
    }
    csilk_json_t* res = NULL;
    if (strcmp(status, "session_expired") == 0 || strcmp(status, "expired") == 0 ||
        strcmp(status, "error") == 0) {
        res = csilk_db_query_param_json(
            pool,
            "UPDATE im_bot_instances SET status=?, qr_content=NULL, qr_expires_at=NULL, "
            "pending_verify_code=NULL, pending_verify_expires_at=NULL, verify_attempts=0, "
            "last_error=NULLIF(?,''), last_seen_at=CURRENT_TIMESTAMP, "
            "updated_at=CURRENT_TIMESTAMP WHERE id=? RETURNING id",
            (const char*[]){status, last_error ? last_error : "", sid, NULL});
    } else if (strcmp(status, "scanned") == 0 || strcmp(status, "need_verifycode") == 0) {
        char             sql[512];
        mf_sql_builder_t qb;
        mf_sql_init(&qb, sql, sizeof(sql));
        mf_sql_appendf(&qb,
                       "UPDATE im_bot_instances SET status=?, "
                       "qr_content=COALESCE(NULLIF(?,''), qr_content), "
                       "qr_expires_at=COALESCE(%s, qr_expires_at), "
                       "last_error=NULLIF(?,''), last_seen_at=CURRENT_TIMESTAMP, "
                       "updated_at=CURRENT_TIMESTAMP WHERE id=? RETURNING id",
                       qr_exp_cast);
        mf_sql_bind_str(&qb, status);
        mf_sql_bind_str(&qb, qr_content ? qr_content : "");
        mf_sql_bind_str(&qb, eff_qr_exp);
        mf_sql_bind_str(&qb, last_error ? last_error : "");
        mf_sql_bind_i64(&qb, id);
        res = mf_sql_ok(&qb) ? csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb))
                             : NULL;
    } else {
        /* PostgreSQL 的 qr_expires_at 为 TIMESTAMPTZ，文本参数必须显式 ::timestamptz 转型 */
        char             sql[512];
        mf_sql_builder_t qb;
        mf_sql_init(&qb, sql, sizeof(sql));
        mf_sql_appendf(&qb,
                       "UPDATE im_bot_instances SET status=?, qr_content=NULLIF(?,''), "
                       "qr_expires_at=%s, last_error=NULLIF(?,''), "
                       "last_seen_at=CURRENT_TIMESTAMP, updated_at=CURRENT_TIMESTAMP "
                       "WHERE id=? RETURNING id",
                       qr_exp_cast);
        mf_sql_bind_str(&qb, status);
        mf_sql_bind_str(&qb, qr_content ? qr_content : "");
        mf_sql_bind_str(&qb, eff_qr_exp);
        mf_sql_bind_str(&qb, last_error ? last_error : "");
        mf_sql_bind_i64(&qb, id);
        res = mf_sql_ok(&qb) ? csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb))
                             : NULL;
    }
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -3;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_im_bot_instance_activate(csilk_db_pool_t* pool,
                            int64_t          id,
                            const char*      ilink_bot_id,
                            const char*      ilink_user_id,
                            char*            err_buf,
                            size_t           err_cap)
{
    if (err_buf && err_cap > 0) {
        err_buf[0] = 0;
    }
    if (!pool || id <= 0 || !ilink_bot_id || !ilink_bot_id[0] || !ilink_user_id ||
        !ilink_user_id[0]) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "invalid parameters");
        }
        return -1;
    }
    char sid[32], new_im[512], old_im[512];
    mf_im_id_str(id, sid, sizeof(sid));
    snprintf(new_im, sizeof(new_im), "ilink:%s", ilink_user_id);
    old_im[0] = 0;

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "im_instance_activate", &scope) != 0) {
        return -1;
    }
    char             sql[700];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_appendf(&qb,
                   "SELECT platform, mf_user_id, im_user_id, capability FROM im_bot_instances "
                   "WHERE id=? LIMIT 1%s",
                   db_is_postgres() ? " FOR UPDATE" : "");
    mf_sql_bind_i64(&qb, id);
    if (!mf_sql_ok(&qb)) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    csilk_json_t* row = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!row || !csilk_json_is_array(row) || csilk_json_array_size(row) == 0) {
        if (row) {
            csilk_json_free(row);
        }
        db_tx_scope_rollback(pool, &scope);
        return -3;
    }
    csilk_json_t* r0 = csilk_json_array_get(row, 0);
    char          plat[64] = "wechat";
    const char*   plat_ptr = csilk_json_get_string(r0, "platform");
    if (plat_ptr && plat_ptr[0]) {
        snprintf(plat, sizeof(plat), "%s", plat_ptr);
    }
    int64_t     owner = db_get_int(r0, "mf_user_id");
    const char* old_ptr = csilk_json_get_string(r0, "im_user_id");
    if (old_ptr && old_ptr[0]) {
        snprintf(old_im, sizeof(old_im), "%s", old_ptr);
    }
    char        cap_buf[32] = "readonly";
    const char* cap_ptr = csilk_json_get_string(r0, "capability");
    if (cap_ptr && cap_ptr[0]) {
        snprintf(cap_buf, sizeof(cap_buf), "%s", cap_ptr);
    }
    csilk_json_free(row);
    if (owner <= 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    csilk_json_t* conflict =
        csilk_db_query_param_json(pool,
                                  "SELECT id FROM im_bot_instances WHERE platform=? AND id<>? "
                                  "AND (im_user_id=? OR ilink_bot_id=?) LIMIT 1",
                                  (const char*[]){plat, sid, new_im, ilink_bot_id, NULL});
    if (conflict && csilk_json_is_array(conflict) && csilk_json_array_size(conflict) > 0) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "该微信账号已绑定其他实例");
        }
        csilk_json_free(conflict);
        db_tx_scope_rollback(pool, &scope);
        return -2;
    }
    if (conflict) {
        csilk_json_free(conflict);
    }

    char    scope_buf[32] = {0};
    int64_t bound = mf_im_bot_repo_lookup(pool, plat, new_im, scope_buf, sizeof(scope_buf));
    if (bound > 0 && bound != owner) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "该微信账号已绑定其他用户");
        }
        db_tx_scope_rollback(pool, &scope);
        return -3;
    }
    if (old_im[0] && strcmp(old_im, new_im) != 0) {
        bound = mf_im_bot_repo_lookup(pool, plat, old_im, scope_buf, sizeof(scope_buf));
        if (bound > 0 && bound != owner) {
            if (err_buf && err_cap > 0) {
                snprintf(err_buf, err_cap, "原微信账号已绑定其他用户");
            }
            db_tx_scope_rollback(pool, &scope);
            return -3;
        }
    }

    if (mf_im_bot_repo_upsert(pool, plat, new_im, owner, cap_buf) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    bound = mf_im_bot_repo_lookup(pool, plat, new_im, scope_buf, sizeof(scope_buf));
    if (bound != owner) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "绑定写入失败");
        }
        db_tx_scope_rollback(pool, &scope);
        return -3;
    }
    if (old_im[0] && strcmp(old_im, new_im) != 0) {
        char owner_str[32];
        mf_im_id_str(owner, owner_str, sizeof(owner_str));
        csilk_db_exec_param(
            pool,
            "DELETE FROM im_bot_bindings WHERE platform=? AND im_user_id=? AND mf_user_id=?",
            (const char*[]){plat, old_im, owner_str, NULL});
    }

    bool        switched_wechat = (old_im[0] && strcmp(old_im, new_im) != 0);
    const char* activate_sql =
        switched_wechat
            ? "UPDATE im_bot_instances SET ilink_bot_id=?, ilink_user_id=?, im_user_id=?, "
              "status='active', enabled=1, qr_content=NULL, qr_expires_at=NULL, "
              "pending_verify_code=NULL, pending_verify_expires_at=NULL, verify_attempts=0, "
              "last_error=NULL, last_inbound_at=NULL, updated_at=CURRENT_TIMESTAMP "
              "WHERE id=? RETURNING id"
            : "UPDATE im_bot_instances SET ilink_bot_id=?, ilink_user_id=?, im_user_id=?, "
              "status='active', enabled=1, qr_content=NULL, qr_expires_at=NULL, "
              "pending_verify_code=NULL, pending_verify_expires_at=NULL, verify_attempts=0, "
              "last_error=NULL, updated_at=CURRENT_TIMESTAMP WHERE id=? RETURNING id";
    csilk_json_t* updated = csilk_db_query_param_json(
        pool, activate_sql, (const char*[]){ilink_bot_id, ilink_user_id, new_im, sid, NULL});
    int rc = 0;
    if (!updated || !csilk_json_is_array(updated) || csilk_json_array_size(updated) == 0) {
        rc = -1;
    }
    if (updated) {
        csilk_json_free(updated);
    }
    if (rc == 0 && db_tx_scope_commit(pool, &scope) != 0) {
        return -1;
    }
    if (rc != 0) {
        db_tx_scope_rollback(pool, &scope);
    }
    return rc;
}

csilk_json_t*
mf_im_bot_instance_get_by_user(csilk_db_pool_t* pool,
                               int64_t          user_id,
                               const char*      platform,
                               const char*      adapter)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    const char* plat = (platform && platform[0]) ? platform : "wechat";
    const char* adp = (adapter && adapter[0]) ? adapter : "ilink";
    char        uid[32];
    mf_im_id_str(user_id, uid, sizeof(uid));
    return mf_im_instance_one(pool,
                              "mf_user_id=? AND platform=? AND adapter=? LIMIT 1",
                              (const char*[]){uid, plat, adp, NULL});
}
