/**
 * @file user_purge.c
 * @brief 共享用户数据事务清理调度实现
 */

#include "common/user_purge_internal.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

int
mf_user_purge_query_i64(csilk_db_pool_t*        pool,
                        const char*             sql,
                        const csilk_db_param_t* params,
                        int64_t*                out_val)
{
    if (!pool || !sql || !out_val) {
        return -1;
    }
    *out_val = 0;
    csilk_json_t* rows = csilk_db_query_param_json_typed(pool, sql, params);
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        const csilk_json_t* r = csilk_json_array_get(rows, 0);
        *out_val = csilk_json_as_int64(csilk_json_get(r, "v"), 0);
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_user_purge_exec_checked(csilk_db_pool_t*        pool,
                           const char*             label,
                           const char*             sql,
                           const csilk_db_param_t* params,
                           char*                   err_buf,
                           size_t                  err_sz)
{
    int rc = csilk_db_exec_param_typed(pool, sql, params);
    if (rc != 0) {
        if (err_buf && err_sz > 0) {
            snprintf(
                err_buf, err_sz, "数据库清理步骤 [%s] 执行失败 (rc=%d)", label ? label : "sql", rc);
        }
        return -1;
    }
    return 0;
}

static void
fill_uid_params(csilk_db_param_t* out_params, int64_t uid, int count)
{
    for (int i = 0; i < count; i++) {
        out_params[i] = db_param_i64(uid);
    }
    out_params[count] = csilk_db_params_end();
}

static int
validate_preconditions(csilk_db_pool_t*               pool,
                       int64_t                        target_uid,
                       const mf_user_purge_options_t* eff,
                       const mf_user_purge_report_t*  report,
                       char*                          err_buf,
                       size_t                         err_sz)
{
    if (!eff->skip_admin_guard && !eff->force_last_admin && report->is_last_active_admin) {
        snprintf(err_buf,
                 err_sz,
                 "拒绝删除系统中最后一个活跃管理员 '%s'（可加 --force-last-admin 强制执行）",
                 report->username);
        return -2;
    }

    if (eff->transfer_ledgers_to_uid > 0) {
        if (eff->transfer_ledgers_to_uid == target_uid) {
            snprintf(err_buf, err_sz, "共享账本过户接收人不能与待删用户相同");
            return -2;
        }
        int64_t rec_id = 0;
        int     rr = mf_user_purge_find_user(
            pool, NULL, eff->transfer_ledgers_to_uid, &rec_id, NULL, 0, NULL, 0, NULL);
        if (rr != 0 || rec_id <= 0) {
            snprintf(err_buf,
                     err_sz,
                     "过户接收用户 ID=%lld 不存在",
                     (long long)eff->transfer_ledgers_to_uid);
            return -3;
        }
    }

    for (size_t i = 0; i < report->shared_ledger_count; i++) {
        const mf_user_purge_ledger_conflict_t* c = &report->shared_ledgers[i];
        if (c->is_owner) {
            bool has_other_data =
                (c->other_accounts > 0 || c->other_assets > 0 || c->other_txs > 0);
            if (eff->transfer_ledgers_to_uid > 0 && (c->other_members > 0 || has_other_data)) {
                continue;
            }
            if (has_other_data) {
                snprintf(err_buf,
                         err_sz,
                         "用户拥有的共享账本「%s」(id=%lld) "
                         "中包含其他成员资产/交易（accounts=%lld, assets=%lld, txs=%lld），"
                         "请使用 --transfer-ledgers-to <username> 过户后再删除",
                         c->name,
                         (long long)c->ledger_id,
                         (long long)c->other_accounts,
                         (long long)c->other_assets,
                         (long long)c->other_txs);
                return -2;
            }
            if (!eff->force_shared_ledgers) {
                snprintf(err_buf,
                         err_sz,
                         "用户拥有的账本「%s」(id=%lld) 尚有 %lld 位其他成员，请先移交或传 "
                         "--force-shared-ledgers / --transfer-ledgers-to",
                         c->name,
                         (long long)c->ledger_id,
                         (long long)c->other_members);
                return -2;
            }
        } else if (!eff->reassign_member_refs) {
            snprintf(
                err_buf,
                err_sz,
                "用户在他人共享账本「%s」(id=%lld) 中被其他成员引用（assets=%lld, refs=%lld），"
                "请传 --reassign-member-refs 将被引用实体过户给账本拥有者后再删除",
                c->name,
                (long long)c->ledger_id,
                (long long)c->other_assets,
                (long long)c->other_txs);
            return -2;
        }
    }
    return 0;
}

static int
transfer_owned_shared_ledger(csilk_db_pool_t* pool,
                             int64_t          ledger_id,
                             int64_t          target_uid,
                             const char*      target_username,
                             int64_t          recipient_uid,
                             char*            err_buf,
                             size_t           err_sz)
{
    if (mf_user_purge_transfer_ledger_data(
            pool, ledger_id, target_uid, target_username, recipient_uid, false, err_buf, err_sz) !=
            0 ||
        mf_user_purge_exec_checked(pool,
                                   "transfer ledger owner",
                                   "UPDATE ledgers SET owner_id = ?, is_default = 0, updated_at = "
                                   "CURRENT_TIMESTAMP WHERE id = ?",
                                   (const csilk_db_param_t[]){db_param_i64(recipient_uid),
                                                              db_param_i64(ledger_id),
                                                              csilk_db_params_end()},
                                   err_buf,
                                   err_sz) != 0) {
        return -1;
    }

    int64_t mem_cnt = 0;
    if (mf_user_purge_query_i64(
            pool,
            "SELECT COUNT(*) AS v FROM ledger_members WHERE ledger_id = ? AND user_id = ?",
            (const csilk_db_param_t[]){
                db_param_i64(ledger_id), db_param_i64(recipient_uid), csilk_db_params_end()},
            &mem_cnt) != 0) {
        return -1;
    }
    if (mem_cnt > 0) {
        if (mf_user_purge_exec_checked(
                pool,
                "promote recipient ledger_members role",
                "UPDATE ledger_members SET role = 'owner' WHERE ledger_id = ? AND user_id = ?",
                (const csilk_db_param_t[]){
                    db_param_i64(ledger_id), db_param_i64(recipient_uid), csilk_db_params_end()},
                err_buf,
                err_sz) != 0) {
            return -1;
        }
    } else if (mf_user_purge_exec_checked(
                   pool,
                   "insert recipient ledger_members owner",
                   "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
                   (const csilk_db_param_t[]){
                       db_param_i64(ledger_id), db_param_i64(recipient_uid), csilk_db_params_end()},
                   err_buf,
                   err_sz) != 0) {
        return -1;
    }

    if (mf_user_purge_exec_checked(pool,
                                   "remove old owner from transferred ledger",
                                   "DELETE FROM ledger_members WHERE ledger_id = ? AND user_id = ?",
                                   (const csilk_db_param_t[]){db_param_i64(ledger_id),
                                                              db_param_i64(target_uid),
                                                              csilk_db_params_end()},
                                   err_buf,
                                   err_sz) != 0 ||
        mf_user_purge_exec_checked(
            pool,
            "remove old owner account_permissions",
            "DELETE FROM account_permissions WHERE ledger_id = ? AND user_id = ?",
            (const csilk_db_param_t[]){
                db_param_i64(ledger_id), db_param_i64(target_uid), csilk_db_params_end()},
            err_buf,
            err_sz) != 0) {
        return -1;
    }
    return 0;
}

typedef struct {
    csilk_db_pool_t*               pool;
    int64_t                        target_uid;
    const mf_user_purge_options_t* eff;
    mf_user_purge_report_t*        out_before_opt;
    char*                          err_buf;
    size_t                         err_sz;
    int                            rc;
} mf_purge_exec_ctx_t;

static int
delete_categories_bottom_up(csilk_db_pool_t* pool, int64_t target_uid, char* err_buf, size_t err_sz)
{
    /* 先将其他成员引用待删分类的 import_rules 置空（保持 schema ON DELETE SET NULL 语义） */
    if (mf_user_purge_exec_checked(
            pool,
            "clear foreign import_rules category ref",
            "UPDATE import_rules SET category_id = NULL WHERE user_id != ? "
            "AND category_id IN (SELECT id FROM categories WHERE user_id = ?)",
            (const csilk_db_param_t[]){
                db_param_i64(target_uid), db_param_i64(target_uid), csilk_db_params_end()},
            err_buf,
            err_sz) != 0) {
        return -1;
    }

    int64_t prev_rem = -1;
    for (int iter = 0; iter < 64; iter++) {
        int64_t rem = 0;
        if (mf_user_purge_query_i64(
                pool,
                "SELECT COUNT(*) AS v FROM categories WHERE user_id = ?",
                (const csilk_db_param_t[]){db_param_i64(target_uid), csilk_db_params_end()},
                &rem) != 0) {
            snprintf(err_buf, err_sz, "统计待删分类剩余行数失败");
            return -1;
        }
        if (rem == 0) {
            return 0;
        }
        if (prev_rem >= 0 && rem >= prev_rem) {
            snprintf(err_buf, err_sz, "分类树存在循环 parent_id 引用，无法完成删除");
            return -1;
        }
        prev_rem = rem;

        /* 自底向上仅删除当前无同属子节点的叶分类，避免触发 V036 parent_id=NULL 唯一索引冲突 */
        if (mf_user_purge_exec_checked(pool,
                                       "delete leaf categories",
                                       "DELETE FROM categories WHERE user_id = ? AND NOT EXISTS ("
                                       "SELECT 1 FROM categories ch WHERE ch.user_id = ? AND "
                                       "ch.parent_id = categories.id)",
                                       (const csilk_db_param_t[]){db_param_i64(target_uid),
                                                                  db_param_i64(target_uid),
                                                                  csilk_db_params_end()},
                                       err_buf,
                                       err_sz) != 0) {
            return -1;
        }
    }
    snprintf(err_buf, err_sz, "分类层级过深，无法完成删除");
    return -1;
}

static int
purge_execute_conn_cb(void* conn, void* user_ctx)
{
    (void)conn;
    mf_purge_exec_ctx_t*           ctx = (mf_purge_exec_ctx_t*)user_ctx;
    csilk_db_pool_t*               pool = ctx->pool;
    int64_t                        target_uid = ctx->target_uid;
    const mf_user_purge_options_t* eff = ctx->eff;
    char*                          err_buf = ctx->err_buf;
    size_t                         err_sz = ctx->err_sz;

    mf_user_purge_report_t report = {0};
    int                    irc = mf_user_purge_inspect(pool, target_uid, &report, err_buf, err_sz);
    if (irc != 0) {
        ctx->rc = irc;
        return irc;
    }

    int vrc = validate_preconditions(pool, target_uid, eff, &report, err_buf, err_sz);
    if (vrc != 0) {
        mf_user_purge_report_free(&report);
        ctx->rc = vrc;
        return vrc;
    }

    csilk_db_tx_scope_t scope = {0};
    if (csilk_db_tx_scope_begin(pool, "mf_user_purge", &scope) != 0) {
        snprintf(err_buf, err_sz, "开启用户清理事务失败");
        mf_user_purge_report_free(&report);
        ctx->rc = -1;
        return -1;
    }

    for (size_t i = 0; i < report.shared_ledger_count; i++) {
        const mf_user_purge_ledger_conflict_t* c = &report.shared_ledgers[i];
        int                                    trc = 0;
        bool has_other_data = (c->other_members > 0 || c->other_accounts > 0 ||
                               c->other_assets > 0 || c->other_txs > 0);
        if (c->is_owner && eff->transfer_ledgers_to_uid > 0 && has_other_data) {
            trc = transfer_owned_shared_ledger(pool,
                                               c->ledger_id,
                                               target_uid,
                                               report.username,
                                               eff->transfer_ledgers_to_uid,
                                               err_buf,
                                               err_sz);
        } else if (!c->is_owner && eff->reassign_member_refs) {
            trc = mf_user_purge_transfer_ledger_data(pool,
                                                     c->ledger_id,
                                                     target_uid,
                                                     report.username,
                                                     c->owner_id,
                                                     true,
                                                     err_buf,
                                                     err_sz);
        }
        if (trc != 0) {
            csilk_db_tx_scope_rollback(pool, &scope);
            mf_user_purge_report_free(&report);
            ctx->rc = -1;
            return -1;
        }
    }

    if (mf_user_purge_exec_checked(
            pool,
            "clear self-ref transaction parent",
            "UPDATE transactions SET parent_tx_id = NULL WHERE user_id = ?",
            (const csilk_db_param_t[]){db_param_i64(target_uid), csilk_db_params_end()},
            err_buf,
            err_sz) != 0) {
        csilk_db_tx_scope_rollback(pool, &scope);
        mf_user_purge_report_free(&report);
        ctx->rc = -1;
        return -1;
    }

    size_t                       n_tables = 0;
    const mf_purge_table_spec_t* specs = mf_user_purge_table_specs(&n_tables);
    for (size_t i = 0; i < n_tables; i++) {
        int step_rc = 0;
        if (strcmp(specs[i].table, "categories") == 0) {
            step_rc = delete_categories_bottom_up(pool, target_uid, err_buf, err_sz);
        } else {
            csilk_db_param_t params[8];
            fill_uid_params(params, target_uid, specs[i].param_count);
            step_rc = mf_user_purge_exec_checked(
                pool, specs[i].table, specs[i].delete_sql, params, err_buf, err_sz);
        }
        if (step_rc != 0) {
            csilk_db_tx_scope_rollback(pool, &scope);
            mf_user_purge_report_free(&report);
            ctx->rc = -1;
            return -1;
        }
    }

    csilk_json_t* del_res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM users WHERE id = ? RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(target_uid), csilk_db_params_end()});
    int ok = (del_res && csilk_json_array_size(del_res) > 0);
    if (del_res) {
        csilk_json_free(del_res);
    }
    if (!ok) {
        csilk_db_tx_scope_rollback(pool, &scope);
        snprintf(err_buf, err_sz, "删除 users 主记录失败");
        mf_user_purge_report_free(&report);
        ctx->rc = -1;
        return -1;
    }

    bool is_sp = scope.is_savepoint;
    char sp_name[64] = {0};
    if (is_sp) {
        snprintf(sp_name, sizeof(sp_name), "%s", scope.name);
    }
    const char* drv = csilk_db_pool_get_driver_name(pool);
    bool        is_pg = (drv && strcasecmp(drv, "postgres") == 0);
    if (!is_sp && is_pg) {
        /* On PostgreSQL, COMMIT on an aborted (25P02) transaction returns
         * PGRES_COMMAND_OK with tag ROLLBACK; probe SELECT 1 first. */
        csilk_json_t* probe = csilk_db_query_json(pool, "SELECT 1");
        if (!probe) {
            (void)csilk_db_tx_scope_rollback(pool, &scope);
            snprintf(err_buf, err_sz, "用户清理事务已处于中止态（已回滚）");
            mf_user_purge_report_free(&report);
            ctx->rc = -1;
            return -1;
        }
        csilk_json_free(probe);
    }

    if (csilk_db_tx_scope_commit(pool, &scope) != 0) {
        /* csilk_db_tx_scope_commit() clears scope.active unconditionally even on
         * failure, so issue explicit rollback SQL before returning the connection. */
        if (is_sp && sp_name[0]) {
            char rb_sql[128];
            snprintf(rb_sql, sizeof(rb_sql), "ROLLBACK TO SAVEPOINT %s;", sp_name);
            (void)csilk_db_exec(pool, rb_sql);
            snprintf(rb_sql, sizeof(rb_sql), "RELEASE SAVEPOINT %s;", sp_name);
            (void)csilk_db_exec(pool, rb_sql);
        } else {
            (void)csilk_db_exec(pool, "ROLLBACK;");
        }
        snprintf(err_buf, err_sz, "提交用户清理事务失败（已完整回滚）");
        mf_user_purge_report_free(&report);
        ctx->rc = -1;
        return -1;
    }

    if (ctx->out_before_opt) {
        *ctx->out_before_opt = report;
    } else {
        mf_user_purge_report_free(&report);
    }
    ctx->rc = 0;
    return 0;
}

int
mf_user_purge_execute(csilk_db_pool_t*               pool,
                      int64_t                        target_uid,
                      const mf_user_purge_options_t* opts,
                      mf_user_purge_report_t*        out_before_opt,
                      char*                          err_buf,
                      size_t                         err_sz)
{
    char local_err[512] = {0};
    if (!err_buf || err_sz == 0) {
        err_buf = local_err;
        err_sz = sizeof(local_err);
    }
    err_buf[0] = '\0';

    mf_user_purge_options_t eff = {0};
    if (opts) {
        eff = *opts;
    }

    mf_purge_exec_ctx_t ctx = {.pool = pool,
                               .target_uid = target_uid,
                               .eff = &eff,
                               .out_before_opt = out_before_opt,
                               .err_buf = err_buf,
                               .err_sz = err_sz,
                               .rc = 0};
    int                 with_rc = csilk_db_with_conn(pool, purge_execute_conn_cb, &ctx);
    if (ctx.rc != 0) {
        return ctx.rc;
    }
    return with_rc;
}
