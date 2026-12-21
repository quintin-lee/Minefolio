/** @file im_bot_repo_impl.c @brief IM 机器人绑定与实例仓储 (im_bot_bindings / im_bot_instances) */
#include "common/db_params.h"

#include "infrastructure/repositories/im_bot_repo_internal.h"

void
mf_im_id_str(int64_t id, char* out, size_t cap)
{
    snprintf(out, cap, "%lld", (long long)id);
}

csilk_json_t*
mf_im_instance_query(csilk_db_pool_t* pool, const char* where, const char* const* params)
{
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_appendf(&qb, "SELECT " IM_INSTANCE_COLS " FROM im_bot_instances WHERE %s", where);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json(pool, mf_sql_str(&qb), (const char**)params);
}

csilk_json_t*
mf_im_instance_one(csilk_db_pool_t* pool, const char* where, const char* const* params)
{
    csilk_json_t* res = mf_im_instance_query(pool, where, params);
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return NULL;
    }
    csilk_json_t* copy = csilk_json_copy(csilk_json_array_get(res, 0));
    csilk_json_free(res);
    return copy;
}

int
mf_im_valid_digits(const char* code, size_t min_len, size_t max_len)
{
    if (!code) {
        return 0;
    }
    size_t n = strlen(code);
    if (n < min_len || n > max_len) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        if (!isdigit((unsigned char)code[i])) {
            return 0;
        }
    }
    return 1;
}

int64_t
mf_im_bot_repo_lookup(csilk_db_pool_t* pool,
                      const char*      platform,
                      const char*      im_user_id,
                      char*            scope_out,
                      size_t           scope_sz)
{
    if (!pool || !platform || !platform[0] || !im_user_id || !im_user_id[0]) {
        return 0;
    }
    csilk_json_t* res =
        csilk_db_query_param_json(pool,
                                  "SELECT mf_user_id, scope FROM im_bot_bindings "
                                  "WHERE platform=? AND im_user_id=? AND enabled=1 LIMIT 1",
                                  (const char*[]){platform, im_user_id, NULL});
    int64_t mf_user_id = 0;
    if (res && csilk_json_is_array(res) && csilk_json_array_size(res) > 0) {
        csilk_json_t* row = csilk_json_array_get(res, 0);
        mf_user_id = db_get_int(row, "mf_user_id");
        if (scope_out && scope_sz > 0) {
            const char* scope = csilk_json_get_string(row, "scope");
            snprintf(scope_out, scope_sz, "%s", scope ? scope : "readonly");
        }
    }
    if (res) {
        csilk_json_free(res);
    }
    return mf_user_id;
}

int
mf_im_bot_repo_upsert(csilk_db_pool_t* pool,
                      const char*      platform,
                      const char*      im_user_id,
                      int64_t          mf_user_id,
                      const char*      scope)
{
    if (!pool || !platform || platform[0] == 0 || !im_user_id || im_user_id[0] == 0 ||
        mf_user_id <= 0) {
        return -1;
    }
    const char*   eff_scope = (scope && scope[0]) ? scope : "readonly";
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO im_bot_bindings (platform, im_user_id, mf_user_id, scope, enabled) "
        "VALUES (?, ?, ?, ?, 1) "
        "ON CONFLICT(platform, im_user_id) DO UPDATE SET scope = excluded.scope, enabled = 1 "
        "WHERE im_bot_bindings.mf_user_id = excluded.mf_user_id RETURNING id",
        (const csilk_db_param_t[]){db_param_text(platform),
                                   db_param_text(im_user_id),
                                   db_param_i64(mf_user_id),
                                   db_param_text(eff_scope),
                                   csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    int rc = csilk_json_array_size(res) > 0 ? 0 : -1;
    csilk_json_free(res);
    return rc;
}

csilk_json_t*
mf_im_bot_repo_list_for_user_paged(
    csilk_db_pool_t* pool, int64_t mf_user_id, int64_t page, int64_t page_size, int64_t* out_total)
{
    if (!pool || mf_user_id <= 0) {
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

    if (out_total) {
        csilk_json_t* c_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COUNT(*) AS cnt FROM im_bot_bindings WHERE mf_user_id=?",
            (const csilk_db_param_t[]){db_param_i64(mf_user_id), csilk_db_params_end()});
        *out_total = (c_rows && csilk_json_array_size(c_rows) > 0)
                         ? db_get_int(csilk_json_array_get(c_rows, 0), "cnt")
                         : 0;
        if (c_rows) {
            csilk_json_free(c_rows);
        }
    }

    return csilk_db_query_param_json_typed(
        pool,
        "SELECT platform, im_user_id, scope, enabled, created_at "
        "FROM im_bot_bindings WHERE mf_user_id=? ORDER BY platform, im_user_id LIMIT ? OFFSET ?",
        (const csilk_db_param_t[]){db_param_i64(mf_user_id),
                                   db_param_i64(page_size),
                                   db_param_i64(offset),
                                   csilk_db_params_end()});
}

csilk_json_t*
mf_im_bot_repo_list_for_user(csilk_db_pool_t* pool, int64_t mf_user_id)
{
    return mf_im_bot_repo_list_for_user_paged(pool, mf_user_id, 1, 500, NULL);
}

int
mf_im_bot_repo_unbind(csilk_db_pool_t* pool,
                      const char*      platform,
                      const char*      im_user_id,
                      int64_t          mf_user_id)
{
    if (!pool || !platform || platform[0] == 0 || !im_user_id || im_user_id[0] == 0 ||
        mf_user_id <= 0) {
        return -1;
    }
    int rc = csilk_db_exec_param_typed(
        pool,
        "DELETE FROM im_bot_bindings WHERE platform=? AND im_user_id=? AND mf_user_id=?",
        (const csilk_db_param_t[]){db_param_text(platform),
                                   db_param_text(im_user_id),
                                   db_param_i64(mf_user_id),
                                   csilk_db_params_end()});
    return rc;
}

int
mf_im_bot_repo_set_scope(csilk_db_pool_t* pool,
                         int64_t          mf_user_id,
                         const char*      platform,
                         const char*      im_user_id,
                         const char*      scope)
{
    if (!pool || mf_user_id <= 0 || !platform || !platform[0] || !im_user_id || !im_user_id[0] ||
        !scope || !scope[0]) {
        return -1;
    }
    if (strcmp(scope, "readonly") != 0 && strcmp(scope, "query+confirm") != 0) {
        return -1;
    }
    char uid_str[32];
    mf_im_id_str(mf_user_id, uid_str, sizeof(uid_str));

    db_tx_scope_t tx;
    if (db_tx_scope_begin(pool, "im_binding_set_scope", &tx) != 0) {
        return -1;
    }
    csilk_json_t* updated =
        csilk_db_query_param_json(pool,
                                  "UPDATE im_bot_bindings SET scope=? "
                                  "WHERE platform=? AND im_user_id=? AND mf_user_id=? RETURNING id",
                                  (const char*[]){scope, platform, im_user_id, uid_str, NULL});
    if (!updated) {
        db_tx_scope_rollback(pool, &tx);
        return -1;
    }
    size_t n = csilk_json_is_array(updated) ? csilk_json_array_size(updated) : 0;
    csilk_json_free(updated);
    if (n == 0) {
        db_tx_scope_rollback(pool, &tx);
        return -3;
    }
    if (strcmp(platform, "wechat") == 0) {
        if (csilk_db_exec_param(
                pool,
                "UPDATE im_bot_instances SET capability=?, updated_at=CURRENT_TIMESTAMP "
                "WHERE mf_user_id=? AND platform=? AND im_user_id=?",
                (const char*[]){scope, uid_str, platform, im_user_id, NULL}) != 0) {
            db_tx_scope_rollback(pool, &tx);
            return -1;
        }
    }
    if (db_tx_scope_commit(pool, &tx) != 0) {
        db_tx_scope_rollback(pool, &tx);
        return -1;
    }
    return 0;
}

static int
im_parse_2d(const char* p, int min_v, int max_v)
{
    if (!p || !isdigit((unsigned char)p[0]) || !isdigit((unsigned char)p[1])) {
        return -1;
    }
    int v = (p[0] - '0') * 10 + (p[1] - '0');
    return (v >= min_v && v <= max_v) ? v : -1;
}

static int
im_valid_iso_prefix(const char* ts)
{
    if (!ts) {
        return 0;
    }
    for (int i = 0; i < 4; ++i) {
        if (!isdigit((unsigned char)ts[i])) {
            return 0;
        }
    }
    if (ts[4] != '-' || im_parse_2d(ts + 5, 1, 12) < 0 || ts[7] != '-' ||
        im_parse_2d(ts + 8, 1, 31) < 0) {
        return 0;
    }
    if (ts[10] != 'T' && ts[10] != ' ') {
        return 0;
    }
    if (im_parse_2d(ts + 11, 0, 23) < 0 || ts[13] != ':' || im_parse_2d(ts + 14, 0, 59) < 0 ||
        ts[16] != ':' || im_parse_2d(ts + 17, 0, 59) < 0) {
        return 0;
    }
    const char* p = ts + 19;
    if (*p == '.') {
        ++p;
        if (!isdigit((unsigned char)*p)) {
            return 0;
        }
        while (isdigit((unsigned char)*p)) {
            ++p;
        }
    }
    if (*p == 'Z') {
        ++p;
    } else if (*p == '+' || *p == '-') {
        ++p;
        if (im_parse_2d(p, 0, 23) < 0) {
            return 0;
        }
        p += 2;
        if (*p == ':') {
            ++p;
            if (im_parse_2d(p, 0, 59) < 0) {
                return 0;
            }
            p += 2;
        } else if (isdigit((unsigned char)*p)) {
            if (im_parse_2d(p, 0, 59) < 0) {
                return 0;
            }
            p += 2;
        }
    }
    return *p == '\0';
}

static const char*
im_inbound_expr(csilk_db_pool_t* pool)
{
    const char* drv = csilk_db_pool_get_driver_name(pool);
    const bool  is_pg = drv && strcmp(drv, "postgres") == 0;
    return is_pg ? "COALESCE(NULLIF(?,'')::timestamptz, last_inbound_at)"
                 : "COALESCE(NULLIF(?,''), last_inbound_at)";
}

int
mf_im_bot_instance_touch_inbound(csilk_db_pool_t* pool, int64_t id, const char* last_inbound_at)
{
    if (!pool || id <= 0) {
        return -1;
    }
    char sid[32];
    mf_im_id_str(id, sid, sizeof(sid));
    if (!im_valid_iso_prefix(last_inbound_at)) {
        return csilk_db_exec_param(pool,
                                   "UPDATE im_bot_instances SET last_seen_at=CURRENT_TIMESTAMP, "
                                   "updated_at=CURRENT_TIMESTAMP WHERE id=?",
                                   (const char*[]){sid, NULL});
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_appendf(&qb,
                   "UPDATE im_bot_instances SET last_inbound_at=%s, "
                   "last_seen_at=CURRENT_TIMESTAMP, updated_at=CURRENT_TIMESTAMP WHERE id=?",
                   im_inbound_expr(pool));
    mf_sql_bind_str(&qb, last_inbound_at);
    mf_sql_bind_i64(&qb, id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    return csilk_db_exec_param(pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
mf_im_bot_instance_heartbeat_with_inbound(csilk_db_pool_t* pool,
                                          int64_t          id,
                                          const char*      last_inbound_at,
                                          char*            status_out,
                                          size_t           status_cap,
                                          int64_t*         epoch_out,
                                          int*             enabled_out)
{
    if (!pool || id <= 0) {
        return -1;
    }
    const char*      inb = im_valid_iso_prefix(last_inbound_at) ? last_inbound_at : "";
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_appendf(&qb,
                   "UPDATE im_bot_instances SET last_inbound_at=%s, "
                   "last_seen_at=CURRENT_TIMESTAMP, updated_at=CURRENT_TIMESTAMP "
                   "WHERE id=? RETURNING status, login_epoch, enabled",
                   im_inbound_expr(pool));
    mf_sql_bind_str(&qb, inb);
    mf_sql_bind_i64(&qb, id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!res) {
        return -1;
    }
    if (!csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        csilk_json_free(res);
        return -3;
    }
    csilk_json_t* row = csilk_json_array_get(res, 0);
    if (status_out && status_cap > 0) {
        const char* st = csilk_json_get_string(row, "status");
        snprintf(status_out, status_cap, "%s", st ? st : "");
    }
    if (epoch_out) {
        *epoch_out = db_get_int(row, "login_epoch");
    }
    if (enabled_out) {
        *enabled_out = db_get_bool(row, "enabled") ? 1 : 0;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_im_bot_instance_heartbeat(csilk_db_pool_t* pool,
                             int64_t          id,
                             char*            status_out,
                             size_t           status_cap,
                             int64_t*         epoch_out,
                             int*             enabled_out)
{
    return mf_im_bot_instance_heartbeat_with_inbound(
        pool, id, NULL, status_out, status_cap, epoch_out, enabled_out);
}

int
mf_im_bot_instance_set_capability(csilk_db_pool_t* pool,
                                  int64_t          user_id,
                                  int64_t          id,
                                  const char*      capability)
{
    if (!pool || user_id <= 0 || id <= 0 || !capability || !capability[0]) {
        return -1;
    }
    char id_str[32], uid_str[32];
    mf_im_id_str(id, id_str, sizeof(id_str));
    mf_im_id_str(user_id, uid_str, sizeof(uid_str));

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "im_instance_set_capability", &scope) != 0) {
        return -1;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_appendf(&qb,
                   "SELECT platform, im_user_id FROM im_bot_instances "
                   "WHERE id=? AND mf_user_id=? LIMIT 1%s",
                   db_is_postgres() ? " FOR UPDATE" : "");
    mf_sql_bind_i64(&qb, id);
    mf_sql_bind_i64(&qb, user_id);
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
        return -3; /* not found / not owner */
    }
    csilk_json_t* r0 = csilk_json_array_get(row, 0);
    char          plat[64] = "wechat";
    const char*   plat_ptr = csilk_json_get_string(r0, "platform");
    if (plat_ptr && plat_ptr[0]) {
        snprintf(plat, sizeof(plat), "%s", plat_ptr);
    }
    const char* imu_ptr = csilk_json_get_string(r0, "im_user_id");
    char        im_uid[256] = "";
    if (imu_ptr && imu_ptr[0]) {
        snprintf(im_uid, sizeof(im_uid), "%s", imu_ptr);
    }
    csilk_json_free(row);

    if (csilk_db_exec_param(
            pool,
            "UPDATE im_bot_instances SET capability=?, updated_at=CURRENT_TIMESTAMP "
            "WHERE id=? AND mf_user_id=?",
            (const char*[]){capability, id_str, uid_str, NULL}) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (im_uid[0] &&
        csilk_db_exec_param(
            pool,
            "UPDATE im_bot_bindings SET scope=? WHERE platform=? AND im_user_id=? AND mf_user_id=?",
            (const char*[]){capability, plat, im_uid, uid_str, NULL}) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    return 0;
}
