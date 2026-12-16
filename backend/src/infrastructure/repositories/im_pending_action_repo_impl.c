/** @file im_pending_action_repo_impl.c @brief IM 待确认记账草案仓储 (im_pending_actions, V039/V067) */

#include "infrastructure/repositories/im_bot_repo_internal.h"

int
mf_im_bot_pending_action_insert_v2(csilk_db_pool_t*                     pool,
                                   const mf_im_pending_action_create_t* req)
{
    if (!pool || !req || !req->code || !req->code[0] || !req->draft_token || !req->draft_token[0] ||
        !req->args_json || !req->args_json[0] || req->user_id <= 0 || req->session_id <= 0) {
        return -1;
    }
    char uid[32], sid[32], lid[32], exp[32];
    mf_im_id_str(req->user_id, uid, sizeof(uid));
    mf_im_id_str(req->session_id, sid, sizeof(sid));
    mf_im_id_str(req->ledger_id > 0 ? req->ledger_id : 0, lid, sizeof(lid));
    mf_im_id_str(req->expires_at, exp, sizeof(exp));

    const char* plat = (req->platform && req->platform[0]) ? req->platform : "wechat";
    const char* imu = req->im_user_id ? req->im_user_id : "";
    const char* at = (req->action_type && req->action_type[0]) ? req->action_type : "daily_expense";
    const char* src = (req->source && req->source[0]) ? req->source : "chat";
    const char* sum = (req->summary_json && req->summary_json[0]) ? req->summary_json : "{}";

    return csilk_db_exec_param(
        pool,
        "INSERT INTO im_pending_actions "
        "(code, user_id, session_id, ledger_id, platform, im_user_id, action_type, source, "
        "status, draft_token, args_json, summary_json, expires_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'pending', ?, ?, ?, ?)",
        (const char*[]){req->code,
                        uid,
                        sid,
                        lid,
                        plat,
                        imu,
                        at,
                        src,
                        req->draft_token,
                        req->args_json,
                        sum,
                        exp,
                        NULL});
}

csilk_json_t*
mf_im_bot_pending_action_get_v2(csilk_db_pool_t* pool,
                                const char*      code,
                                int64_t          user_id,
                                const char*      platform_opt,
                                const char*      im_user_id_opt,
                                int64_t          session_id_opt,
                                int64_t          now)
{
    if (!pool || !code || !code[0] || user_id <= 0) {
        return NULL;
    }
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "SELECT code, user_id, session_id, ledger_id, platform, im_user_id, action_type, "
        "source, status, draft_token, args_json, summary_json, expires_at, created_at "
        "FROM im_pending_actions "
        "WHERE code=? AND user_id=? AND status='pending' AND consumed_at IS NULL AND expires_at>?");
    mf_sql_bind_str(&qb, code);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, now);

    if (platform_opt && platform_opt[0]) {
        mf_sql_append(&qb, " AND platform=?");
        mf_sql_bind_str(&qb, platform_opt);
    }
    if (im_user_id_opt && im_user_id_opt[0]) {
        mf_sql_append(&qb, " AND im_user_id=?");
        mf_sql_bind_str(&qb, im_user_id_opt);
    }
    if (session_id_opt > 0) {
        mf_sql_append(&qb, " AND session_id=?");
        mf_sql_bind_i64(&qb, session_id_opt);
    }
    mf_sql_append(&qb, " LIMIT 1");
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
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

csilk_json_t*
mf_im_bot_pending_action_list(csilk_db_pool_t* pool,
                              int64_t          user_id,
                              const char*      platform_opt,
                              const char*      im_user_id_opt,
                              const char*      status_opt,
                              int64_t          now,
                              int64_t          limit)
{
    if (!pool || user_id <= 0) {
        return csilk_json_array();
    }
    int64_t eff_limit = (limit > 0 && limit <= 100) ? limit : 20;

    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    /* 列表接口绝不回传 draft_token，防止旁路重放 */
    mf_sql_append(&qb,
                  "SELECT code, user_id, session_id, ledger_id, platform, im_user_id, "
                  "action_type, source, status, args_json, summary_json, expires_at, created_at "
                  "FROM im_pending_actions WHERE user_id=?");
    mf_sql_bind_i64(&qb, user_id);

    if (platform_opt && platform_opt[0]) {
        mf_sql_append(&qb, " AND platform=?");
        mf_sql_bind_str(&qb, platform_opt);
    }
    if (im_user_id_opt && im_user_id_opt[0]) {
        mf_sql_append(&qb, " AND im_user_id=?");
        mf_sql_bind_str(&qb, im_user_id_opt);
    }
    if (!status_opt || !status_opt[0] || strcmp(status_opt, "pending") == 0) {
        mf_sql_append(&qb, " AND status='pending' AND consumed_at IS NULL AND expires_at>?");
        mf_sql_bind_i64(&qb, now);
    } else if (strcmp(status_opt, "confirmed") == 0 || strcmp(status_opt, "cancelled") == 0) {
        mf_sql_append(&qb, " AND status=?");
        mf_sql_bind_str(&qb, status_opt);
    } else if (strcmp(status_opt, "expired") == 0) {
        mf_sql_append(&qb, " AND status='pending' AND consumed_at IS NULL AND expires_at<=?");
        mf_sql_bind_i64(&qb, now);
    }
    mf_sql_append(&qb, " ORDER BY created_at DESC LIMIT ?");
    mf_sql_bind_i64(&qb, eff_limit);
    if (!mf_sql_ok(&qb)) {
        return csilk_json_array();
    }

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    return (res && csilk_json_is_array(res)) ? res : (res ? (csilk_json_free(res), csilk_json_array()) : csilk_json_array());
}

int
mf_im_bot_pending_action_consume_v2(csilk_db_pool_t* pool,
                                    const char*      code,
                                    int64_t          user_id,
                                    int64_t          session_id_opt)
{
    if (!pool || !code || !code[0] || user_id <= 0) {
        return -1;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE im_pending_actions SET status='confirmed', consumed_at=? "
                  "WHERE code=? AND user_id=? AND status='pending' AND consumed_at IS NULL");
    mf_sql_bind_i64(&qb, (int64_t)time(NULL));
    mf_sql_bind_str(&qb, code);
    mf_sql_bind_i64(&qb, user_id);
    if (session_id_opt > 0) {
        mf_sql_append(&qb, " AND session_id=?");
        mf_sql_bind_i64(&qb, session_id_opt);
    }
    mf_sql_append(&qb, " RETURNING code");
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!res || !csilk_json_is_array(res) || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_im_bot_pending_action_cancel(csilk_db_pool_t* pool,
                                const char*      code,
                                int64_t          user_id,
                                const char*      platform_opt,
                                const char*      im_user_id_opt)
{
    if (!pool || !code || !code[0] || user_id <= 0) {
        return -1;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE im_pending_actions SET status='cancelled', consumed_at=? "
                  "WHERE code=? AND user_id=? AND status='pending' AND consumed_at IS NULL");
    mf_sql_bind_i64(&qb, (int64_t)time(NULL));
    mf_sql_bind_str(&qb, code);
    mf_sql_bind_i64(&qb, user_id);
    if (platform_opt && platform_opt[0]) {
        mf_sql_append(&qb, " AND platform=?");
        mf_sql_bind_str(&qb, platform_opt);
    }
    if (im_user_id_opt && im_user_id_opt[0]) {
        mf_sql_append(&qb, " AND im_user_id=?");
        mf_sql_bind_str(&qb, im_user_id_opt);
    }
    mf_sql_append(&qb, " RETURNING code");
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!res) {
        return -1;
    }
    size_t n = csilk_json_is_array(res) ? csilk_json_array_size(res) : 0;
    csilk_json_free(res);
    return n > 0 ? 0 : -3;
}

int
mf_im_bot_pending_action_insert(csilk_db_pool_t* pool,
                                const char*      code,
                                int64_t          user_id,
                                int64_t          session_id,
                                const char*      action_type,
                                const char*      draft_token,
                                const char*      args_json,
                                int64_t          expires_at)
{
    mf_im_pending_action_create_t req = {
        .code = code,
        .user_id = user_id,
        .session_id = session_id,
        .ledger_id = 0,
        .platform = "wechat",
        .im_user_id = "",
        .action_type = action_type,
        .source = "chat",
        .draft_token = draft_token,
        .args_json = args_json,
        .summary_json = "{}",
        .expires_at = expires_at,
    };
    return mf_im_bot_pending_action_insert_v2(pool, &req);
}

csilk_json_t*
mf_im_bot_pending_action_get(
    csilk_db_pool_t* pool, const char* code, int64_t user_id, int64_t session_id, int64_t now)
{
    if (session_id <= 0) {
        return NULL;
    }
    return mf_im_bot_pending_action_get_v2(pool, code, user_id, NULL, NULL, session_id, now);
}

int
mf_im_bot_pending_action_consume(csilk_db_pool_t* pool,
                                 const char*      code,
                                 int64_t          user_id,
                                 int64_t          session_id)
{
    if (session_id <= 0) {
        return -1;
    }
    return mf_im_bot_pending_action_consume_v2(pool, code, user_id, session_id);
}
