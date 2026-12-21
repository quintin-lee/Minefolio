/**
 * @file ai_news_service.c
 * @brief AI 每日金融资讯分析与持仓影响评估服务（两阶段解耦与持仓脱敏隔离）。
 *
 * 架构：
 *   Stage 1: 全局宏观大盘摘要生成 (market_news_digests) —— 每日全站运行 1 次，零个人隐私；
 *   Stage 2: 用户持仓隔离与脱敏映射 (ai_news_reports) —— 绑定 user_id + ledger_id，绝对金额脱敏为百分比。
 */
#include "services/ai/ai_news_service.h"
#include "services/ai/ai_news_service_internal.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

csilk_json_t*
ai_news_list_ledger_paged(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t          ledger_id,
                          int              limit,
                          int              offset,
                          int64_t*         out_total,
                          int*             out_has_more)
{
    if (out_has_more) {
        *out_has_more = 0;
    }
    if (out_total) {
        *out_total = 0;
    }
    if (!pool || user_id <= 0) {
        return csilk_json_array();
    }
    if (limit <= 0 || limit > 30) {
        limit = 7;
    }
    if (offset < 0) {
        offset = 0;
    }
    int64_t       total = 0;
    csilk_json_t* c_rows = NULL;
    if (ledger_id > 0) {
        c_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=? AND ledger_id=?",
            (const csilk_db_param_t[]){
                db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
    } else {
        c_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=?",
            (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    }
    if (c_rows && csilk_json_array_size(c_rows) > 0) {
        total = db_get_int(csilk_json_array_get(c_rows, 0), "cnt");
    }
    if (c_rows) {
        csilk_json_free(c_rows);
    }
    if (out_total) {
        *out_total = total;
    }

    csilk_json_t* rows = NULL;
    if (ledger_id > 0) {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, "
            "       holdings_snapshot, affected_assets, model_used, token_cost, status, "
            "error_msg, created_at "
            "FROM ai_news_reports WHERE user_id=? AND ledger_id=? "
            "ORDER BY report_date DESC LIMIT ? OFFSET ?",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       db_param_i64(limit),
                                       db_param_i64(offset),
                                       csilk_db_params_end()});
    } else {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, "
            "       holdings_snapshot, affected_assets, model_used, token_cost, status, "
            "error_msg, created_at "
            "FROM ai_news_reports WHERE user_id=? "
            "ORDER BY report_date DESC LIMIT ? OFFSET ?",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(limit),
                                       db_param_i64(offset),
                                       csilk_db_params_end()});
    }

    int returned = (rows && csilk_json_is_array(rows)) ? (int)csilk_json_array_size(rows) : 0;
    if (out_has_more) {
        *out_has_more = ((int64_t)offset + (int64_t)returned < total) ? 1 : 0;
    }
    return rows ? rows : csilk_json_array();
}

csilk_json_t*
ai_news_list_ledger(csilk_db_pool_t* pool,
                    int64_t          user_id,
                    int64_t          ledger_id,
                    int              limit,
                    int              offset,
                    int*             out_has_more)
{
    return ai_news_list_ledger_paged(pool, user_id, ledger_id, limit, offset, NULL, out_has_more);
}

csilk_json_t*
ai_news_list(csilk_db_pool_t* pool, int64_t user_id, int limit, int offset, int* out_has_more)
{
    return ai_news_list_ledger(pool, user_id, 0, limit, offset, out_has_more);
}

csilk_json_t*
ai_news_get_by_date_ledger(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           int64_t          ledger_id,
                           const char*      report_date)
{
    if (!pool || user_id <= 0 || !report_date || !report_date[0]) {
        return NULL;
    }
    if (ledger_id > 0) {
        return csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, analysis, "
            "       holdings_snapshot, affected_assets, sources, model_used, token_cost, status, "
            "error_msg, created_at "
            "FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=? LIMIT 1",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       db_param_text(report_date),
                                       csilk_db_params_end()});
    }
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, analysis, "
        "       holdings_snapshot, affected_assets, sources, model_used, token_cost, status, "
        "error_msg, created_at "
        "FROM ai_news_reports WHERE user_id=? AND report_date=? LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(report_date), csilk_db_params_end()});
}

csilk_json_t*
ai_news_get_by_date(csilk_db_pool_t* pool, int64_t user_id, const char* report_date)
{
    return ai_news_get_by_date_ledger(pool, user_id, 0, report_date);
}

int64_t
ai_news_trigger_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    int64_t resolved_lid = resolve_user_ledger_id(pool, user_id, ledger_id);
    char    date_str[32];
    get_local_date_str(date_str, sizeof(date_str));
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    int acq = ai_news_worker_try_acquire(user_id, resolved_lid);
    if (acq == -1) {
        return -1;
    }
    if (acq == -2) {
        return -2;
    }
    if (acq == 1) {
        csilk_json_t* existing = csilk_db_query_param_json_typed(
            pool,
            "SELECT id FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=?",
            (const csilk_db_param_t[]){db_param_text(uid_str),
                                       db_param_i64(resolved_lid),
                                       db_param_text(date_str),
                                       csilk_db_params_end()});
        int64_t existing_id = -1;
        if (existing && csilk_json_array_size(existing) > 0) {
            existing_id = db_get_int(csilk_json_array_get(existing, 0), "id");
        }
        if (existing) {
            csilk_json_free(existing);
        }
        return (existing_id > 0) ? existing_id : -3;
    }

    /* 插入或重置当日对应账本的 pending 记录 */
    csilk_db_exec_param_typed(
        pool,
        "INSERT INTO ai_news_reports (user_id, ledger_id, report_date, title, status) "
        "VALUES (?, ?, ?, '正在生成今日市场脉搏…', 'pending') "
        "ON CONFLICT(user_id, ledger_id, report_date) DO UPDATE SET "
        "title='正在生成今日市场脉搏…', summary='', status='pending', error_msg='', "
        "created_at=CURRENT_TIMESTAMP",
        (const csilk_db_param_t[]){db_param_text(uid_str),
                                   db_param_i64(resolved_lid),
                                   db_param_text(date_str),
                                   csilk_db_params_end()});

    csilk_json_t* row = csilk_db_query_param_json_typed(
        pool,
        "SELECT id FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=?",
        (const csilk_db_param_t[]){db_param_text(uid_str),
                                   db_param_i64(resolved_lid),
                                   db_param_text(date_str),
                                   csilk_db_params_end()});

    int64_t report_id = -1;
    if (row && csilk_json_array_size(row) > 0) {
        report_id = db_get_int(csilk_json_array_get(row, 0), "id");
    }
    if (row) {
        csilk_json_free(row);
    }

    if (report_id > 0) {
        news_worker_arg_t* arg = (news_worker_arg_t*)malloc(sizeof(news_worker_arg_t));
        if (arg) {
            arg->pool = pool;
            arg->user_id = user_id;
            arg->ledger_id = resolved_lid;
            arg->report_id = report_id;
            if (!ai_news_worker_submit(arg)) {
                /* ai_news_worker_submit 失败时不内部 release，仅由此处单点释放并发槽位 */
                ai_news_worker_release(user_id, resolved_lid);
                char id_str[32];
                snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
                csilk_db_exec_param(
                    pool,
                    "UPDATE ai_news_reports SET status='error', error_msg=? WHERE id=? AND "
                    "user_id=?",
                    (const char*[]){"worker pool full or shutting down", id_str, uid_str, NULL});
            }
        } else {
            ai_news_worker_release(user_id, resolved_lid);
            char id_str[32];
            snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
            csilk_db_exec_param(
                pool,
                "UPDATE ai_news_reports SET status='error', error_msg=? WHERE id=? AND "
                "user_id=?",
                (const char*[]){"out of memory", id_str, uid_str, NULL});
        }
    } else {
        ai_news_worker_release(user_id, resolved_lid);
    }
    return report_id;
}

int64_t
ai_news_trigger(csilk_db_pool_t* pool, int64_t user_id)
{
    return ai_news_trigger_ledger(pool, user_id, 0);
}

int
ai_news_delete_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t report_id)
{
    if (!pool || user_id <= 0 || report_id <= 0) {
        return -1;
    }
    csilk_json_t* existing = NULL;
    if (ledger_id > 0) {
        existing = csilk_db_query_param_json_typed(
            pool,
            "SELECT id FROM ai_news_reports WHERE id=? AND user_id=? AND ledger_id=? LIMIT 1",
            (const csilk_db_param_t[]){db_param_i64(report_id),
                                       db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       csilk_db_params_end()});
    } else {
        existing = csilk_db_query_param_json_typed(
            pool,
            "SELECT id FROM ai_news_reports WHERE id=? AND user_id=? LIMIT 1",
            (const csilk_db_param_t[]){
                db_param_i64(report_id), db_param_i64(user_id), csilk_db_params_end()});
    }
    if (!existing) {
        return -1;
    }
    size_t cnt = csilk_json_array_size(existing);
    csilk_json_free(existing);
    if (cnt == 0) {
        return 1;
    }

    int rc = 0;
    if (ledger_id > 0) {
        rc = csilk_db_exec_param_typed(
            pool,
            "DELETE FROM ai_news_reports WHERE id=? AND user_id=? AND ledger_id=?",
            (const csilk_db_param_t[]){db_param_i64(report_id),
                                       db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       csilk_db_params_end()});
    } else {
        rc = csilk_db_exec_param_typed(pool,
                                       "DELETE FROM ai_news_reports WHERE id=? AND user_id=?",
                                       (const csilk_db_param_t[]){db_param_i64(report_id),
                                                                  db_param_i64(user_id),
                                                                  csilk_db_params_end()});
    }
    return (rc == 0) ? 0 : -1;
}

int
ai_news_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t report_id)
{
    return ai_news_delete_ledger(pool, user_id, 0, report_id);
}

int
ai_news_recover_stale_pending(csilk_db_pool_t* pool)
{
    if (!pool) {
        return -1;
    }
    static const char sql[] =
        "UPDATE ai_news_reports SET status='error', error_msg=? WHERE status='pending'";
    static const char msg[] = "上次分析因服务中断未能完成，请点击「立即生成」重试";
    csilk_stmt_t* stmt = NULL;
    if (csilk_stmt_prepare(pool, sql, &stmt) != 0 || !stmt) {
        return -1;
    }
    if (csilk_stmt_bind_text(stmt, 1, msg) != 0) {
        csilk_stmt_close(stmt);
        return -1;
    }
    int64_t affected = 0;
    int     rc = csilk_stmt_execute(stmt, &affected);
    csilk_stmt_close(stmt);
    if (rc != 0) {
        return -1;
    }
    if (affected > 0) {
        CSILK_LOG_W("ai_news_recover_stale_pending: recovered %lld stale pending report(s)",
                    (long long)affected);
    }
    return (int)affected;
}
