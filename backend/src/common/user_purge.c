/**
 * @file user_purge.c
 * @brief 共享用户全量数据预览、安全校验及原子级联清理实现
 */

#include "common/user_purge_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char* table;
    const char* count_sql;
    const char* delete_sql;
    int         param_count;
} purge_table_spec_t;

static const purge_table_spec_t k_purge_tables[] = {
    {"dca_executions",
     "SELECT COUNT(*) AS v FROM dca_executions WHERE user_id = ?",
     "DELETE FROM dca_executions WHERE user_id = ? OR plan_id IN ("
     "SELECT id FROM dca_plans WHERE user_id = ? OR target_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR funding_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)) OR transaction_id IN ("
     "SELECT id FROM transactions WHERE user_id = ?)",
     5},
    {"dca_plans",
     "SELECT COUNT(*) AS v FROM dca_plans WHERE user_id = ?",
     "DELETE FROM dca_plans WHERE user_id = ? OR target_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR funding_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     3},
    {"cashflow_schedules",
     "SELECT COUNT(*) AS v FROM cashflow_schedules WHERE user_id = ?",
     "DELETE FROM cashflow_schedules WHERE user_id = ? OR source_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR target_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     3},
    {"asset_balance_logs",
     "SELECT COUNT(*) AS v FROM asset_balance_logs WHERE user_id = ?",
     "DELETE FROM asset_balance_logs WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     2},
    {"transaction_lots",
     "SELECT COUNT(*) AS v FROM transaction_lots WHERE user_id = ?",
     "DELETE FROM transaction_lots WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR buy_tx_id IN ("
     "SELECT id FROM transactions WHERE user_id = ?)",
     3},
    {"ledger_snapshots",
     "SELECT COUNT(*) AS v FROM ledger_snapshots WHERE user_id = ?",
     "DELETE FROM ledger_snapshots WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     2},
    {"transfers",
     "SELECT COUNT(*) AS v FROM transfers WHERE user_id = ?",
     "DELETE FROM transfers WHERE user_id = ? OR from_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR to_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR from_tx_id IN ("
     "SELECT id FROM transactions WHERE user_id = ?) OR to_tx_id IN ("
     "SELECT id FROM transactions WHERE user_id = ?)",
     5},
    {"transactions",
     "SELECT COUNT(*) AS v FROM transactions WHERE user_id = ?",
     "DELETE FROM transactions WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     2},
    {"expense_tags",
     "SELECT COUNT(*) AS v FROM expense_tags WHERE expense_id IN ("
     "SELECT id FROM daily_expenses WHERE user_id = ?) OR tag_id IN ("
     "SELECT id FROM tags WHERE user_id = ?)",
     "DELETE FROM expense_tags WHERE expense_id IN ("
     "SELECT id FROM daily_expenses WHERE user_id = ?) OR tag_id IN ("
     "SELECT id FROM tags WHERE user_id = ?)",
     2},
    {"daily_expenses",
     "SELECT COUNT(*) AS v FROM daily_expenses WHERE user_id = ?",
     "DELETE FROM daily_expenses WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     2},
    {"tags", "SELECT COUNT(*) AS v FROM tags WHERE user_id = ?", "DELETE FROM tags WHERE user_id = ?", 1},
    {"budgets",
     "SELECT COUNT(*) AS v FROM budgets WHERE user_id = ?",
     "DELETE FROM budgets WHERE user_id = ? OR category_id IN ("
     "SELECT id FROM categories WHERE user_id = ?)",
     2},
    {"asset_price_history",
     "SELECT COUNT(*) AS v FROM asset_price_history WHERE asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     "DELETE FROM asset_price_history WHERE asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",
     1},
    {"assets",
     "SELECT COUNT(*) AS v FROM assets WHERE user_id = ?",
     "DELETE FROM assets WHERE user_id = ? OR account_id IN ("
     "SELECT id FROM accounts WHERE user_id = ?)",
     2},
    {"account_permissions",
     "SELECT COUNT(*) AS v FROM account_permissions WHERE user_id = ?",
     "DELETE FROM account_permissions WHERE user_id = ? OR account_id IN ("
     "SELECT id FROM accounts WHERE user_id = ?) OR ledger_id IN ("
     "SELECT id FROM ledgers WHERE owner_id = ?)",
     3},
    {"accounts",
     "SELECT COUNT(*) AS v FROM accounts WHERE user_id = ?",
     "DELETE FROM accounts WHERE user_id = ?",
     1},
    {"import_rules",
     "SELECT COUNT(*) AS v FROM import_rules WHERE user_id = ?",
     "DELETE FROM import_rules WHERE user_id = ? OR category_id IN ("
     "SELECT id FROM categories WHERE user_id = ?)",
     2},
    {"categories",
     "SELECT COUNT(*) AS v FROM categories WHERE user_id = ?",
     "DELETE FROM categories WHERE user_id = ?",
     1},
    {"category_seed_state",
     "SELECT COUNT(*) AS v FROM category_seed_state WHERE user_id = ?",
     "DELETE FROM category_seed_state WHERE user_id = ?",
     1},
    {"tag_seed_state",
     "SELECT COUNT(*) AS v FROM tag_seed_state WHERE user_id = ?",
     "DELETE FROM tag_seed_state WHERE user_id = ?",
     1},
    {"savings_goals",
     "SELECT COUNT(*) AS v FROM savings_goals WHERE user_id = ?",
     "DELETE FROM savings_goals WHERE user_id = ?",
     1},
    {"mcp_server_tool",
     "SELECT COUNT(*) AS v FROM mcp_server_tool WHERE user_id = ?",
     "DELETE FROM mcp_server_tool WHERE user_id = ? OR server_id IN ("
     "SELECT id FROM mcp_server WHERE user_id = ?)",
     2},
    {"mcp_server",
     "SELECT COUNT(*) AS v FROM mcp_server WHERE user_id = ?",
     "DELETE FROM mcp_server WHERE user_id = ?",
     1},
    {"ai_session_summaries",
     "SELECT COUNT(*) AS v FROM ai_session_summaries WHERE user_id = ?",
     "DELETE FROM ai_session_summaries WHERE user_id = ? OR session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",
     2},
    {"ai_traces",
     "SELECT COUNT(*) AS v FROM ai_traces WHERE user_id = ?",
     "DELETE FROM ai_traces WHERE user_id = ? OR session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",
     2},
    {"ai_messages",
     "SELECT COUNT(*) AS v FROM ai_messages WHERE session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",
     "DELETE FROM ai_messages WHERE session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",
     1},
    {"ai_sessions",
     "SELECT COUNT(*) AS v FROM ai_sessions WHERE user_id = ?",
     "DELETE FROM ai_sessions WHERE user_id = ?",
     1},
    {"ai_consumed_nonces",
     "SELECT COUNT(*) AS v FROM ai_consumed_nonces WHERE user_id = ?",
     "DELETE FROM ai_consumed_nonces WHERE user_id = ?",
     1},
    {"ai_skills",
     "SELECT COUNT(*) AS v FROM ai_skills WHERE user_id = ?",
     "DELETE FROM ai_skills WHERE user_id = ?",
     1},
    {"ai_news_reports",
     "SELECT COUNT(*) AS v FROM ai_news_reports WHERE user_id = ?",
     "DELETE FROM ai_news_reports WHERE user_id = ?",
     1},
    {"ai_insight_dismissals",
     "SELECT COUNT(*) AS v FROM ai_insight_dismissals WHERE user_id = ?",
     "DELETE FROM ai_insight_dismissals WHERE user_id = ?",
     1},
    {"ai_insight_push_prefs",
     "SELECT COUNT(*) AS v FROM ai_insight_push_prefs WHERE user_id = ?",
     "DELETE FROM ai_insight_push_prefs WHERE user_id = ?",
     1},
    {"ai_user_memories",
     "SELECT COUNT(*) AS v FROM ai_user_memories WHERE user_id = ?",
     "DELETE FROM ai_user_memories WHERE user_id = ?",
     1},
    {"im_push_outbox",
     "SELECT COUNT(*) AS v FROM im_push_outbox WHERE mf_user_id = ?",
     "DELETE FROM im_push_outbox WHERE mf_user_id = ? OR instance_id IN ("
     "SELECT id FROM im_bot_instances WHERE mf_user_id = ?)",
     2},
    {"im_pending_actions",
     "SELECT COUNT(*) AS v FROM im_pending_actions WHERE user_id = ?",
     "DELETE FROM im_pending_actions WHERE user_id = ?",
     1},
    {"im_bot_instances",
     "SELECT COUNT(*) AS v FROM im_bot_instances WHERE mf_user_id = ?",
     "DELETE FROM im_bot_instances WHERE mf_user_id = ?",
     1},
    {"im_bot_bindings",
     "SELECT COUNT(*) AS v FROM im_bot_bindings WHERE mf_user_id = ?",
     "DELETE FROM im_bot_bindings WHERE mf_user_id = ?",
     1},
    {"job_run_logs",
     "SELECT COUNT(*) AS v FROM job_run_logs WHERE user_id = ?",
     "DELETE FROM job_run_logs WHERE user_id = ? OR job_id IN ("
     "SELECT id FROM scheduled_jobs WHERE user_id = ?)",
     2},
    {"scheduled_jobs",
     "SELECT COUNT(*) AS v FROM scheduled_jobs WHERE user_id = ?",
     "DELETE FROM scheduled_jobs WHERE user_id = ?",
     1},
    {"user_notification_channels",
     "SELECT COUNT(*) AS v FROM user_notification_channels WHERE user_id = ?",
     "DELETE FROM user_notification_channels WHERE user_id = ?",
     1},
    {"async_tasks",
     "SELECT COUNT(*) AS v FROM async_tasks WHERE user_id = ?",
     "DELETE FROM async_tasks WHERE user_id = ?",
     1},
    {"ledger_members",
     "SELECT COUNT(*) AS v FROM ledger_members WHERE user_id = ?",
     "DELETE FROM ledger_members WHERE user_id = ? OR ledger_id IN ("
     "SELECT id FROM ledgers WHERE owner_id = ?)",
     2},
    {"ledgers",
     "SELECT COUNT(*) AS v FROM ledgers WHERE owner_id = ?",
     "DELETE FROM ledgers WHERE owner_id = ?",
     1},
};

int
mf_user_purge_query_i64(csilk_db_pool_t* pool,
                        const char*      sql,
                        const char**     params,
                        int64_t*         out_val)
{
    if (!pool || !sql || !out_val) {
        return -1;
    }
    *out_val = 0;
    csilk_json_t* rows = csilk_db_query_param_json(pool, sql, params);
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
mf_user_purge_exec_checked(csilk_db_pool_t* pool,
                           const char*      label,
                           const char*      sql,
                           const char**     params,
                           char*            err_buf,
                           size_t           err_sz)
{
    int rc = csilk_db_exec_param(pool, sql, params);
    if (rc != 0) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "数据库清理步骤 [%s] 执行失败 (rc=%d)", label ? label : "sql", rc);
        }
        return -1;
    }
    return 0;
}

static void
fill_uid_params(const char** out_params, const char* uid_str, int count)
{
    for (int i = 0; i < count; i++) {
        out_params[i] = uid_str;
    }
    out_params[count] = NULL;
}

int
mf_user_purge_find_user(csilk_db_pool_t* pool,
                        const char*      username_or_null,
                        int64_t          user_id,
                        int64_t*         out_id,
                        char*            out_username,
                        size_t           uname_sz,
                        char*            out_role,
                        size_t           role_sz,
                        bool*            out_disabled)
{
    if (!pool) {
        return -1;
    }
    csilk_json_t* rows = NULL;
    if (user_id > 0) {
        char id_str[32];
        snprintf(id_str, sizeof(id_str), "%lld", (long long)user_id);
        rows = csilk_db_query_param_json(
            pool,
            "SELECT id, username, COALESCE(role, 'user') AS role, COALESCE(disabled, 0) AS disabled "
            "FROM users WHERE id = ?",
            (const char*[]){id_str, NULL});
    } else if (username_or_null && username_or_null[0]) {
        rows = csilk_db_query_param_json(
            pool,
            "SELECT id, username, COALESCE(role, 'user') AS role, COALESCE(disabled, 0) AS disabled "
            "FROM users WHERE upper(username) = upper(?)",
            (const char*[]){username_or_null, NULL});
    } else {
        return -1;
    }

    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) == 0) {
        csilk_json_free(rows);
        return 1;
    }

    const csilk_json_t* r = csilk_json_array_get(rows, 0);
    if (out_id) {
        *out_id = csilk_json_as_int64(csilk_json_get(r, "id"), 0);
    }
    if (out_username && uname_sz > 0) {
        const char* u = csilk_json_get_string(r, "username");
        snprintf(out_username, uname_sz, "%s", u ? u : "");
    }
    if (out_role && role_sz > 0) {
        const char* rl = csilk_json_get_string(r, "role");
        snprintf(out_role, role_sz, "%s", (rl && rl[0]) ? rl : "user");
    }
    if (out_disabled) {
        *out_disabled = (csilk_json_as_int64(csilk_json_get(r, "disabled"), 0) != 0);
    }
    csilk_json_free(rows);
    return 0;
}

static int
append_ledger_conflict(mf_user_purge_report_t*               report,
                       const mf_user_purge_ledger_conflict_t* c)
{
    mf_user_purge_ledger_conflict_t* next = (mf_user_purge_ledger_conflict_t*)realloc(
        report->shared_ledgers,
        (report->shared_ledger_count + 1) * sizeof(mf_user_purge_ledger_conflict_t));
    if (!next) {
        return -1;
    }
    report->shared_ledgers = next;
    report->shared_ledgers[report->shared_ledger_count++] = *c;
    return 0;
}

static int
inspect_ledger_conflicts(csilk_db_pool_t*        pool,
                         int64_t                 target_uid,
                         mf_user_purge_report_t* report,
                         char*                   err_buf,
                         size_t                  err_sz)
{
    char uid[32];
    snprintf(uid, sizeof(uid), "%lld", (long long)target_uid);

    /* 1. 目标用户作为 owner 的账本 */
    csilk_json_t* owned = csilk_db_query_param_json(
        pool, "SELECT id, name, owner_id FROM ledgers WHERE owner_id = ? ORDER BY id", (const char*[]){uid, NULL});
    if (!owned) {
        snprintf(err_buf, err_sz, "查询用户拥有的账本失败");
        return -1;
    }
    size_t on = csilk_json_array_size(owned);
    for (size_t i = 0; i < on; i++) {
        const csilk_json_t* row = csilk_json_array_get(owned, i);
        int64_t             lid = csilk_json_as_int64(csilk_json_get(row, "id"), 0);
        const char*         lname = csilk_json_get_string(row, "name");
        char                ls[32];
        snprintf(ls, sizeof(ls), "%lld", (long long)lid);

        mf_user_purge_ledger_conflict_t c = {0};
        c.ledger_id = lid;
        c.is_owner = true;
        c.owner_id = target_uid;
        snprintf(c.name, sizeof(c.name), "%s", lname ? lname : "");

        if (mf_user_purge_query_i64(pool,
                                    "SELECT COUNT(*) AS v FROM ledger_members WHERE ledger_id = ? AND user_id != ?",
                                    (const char*[]){ls, uid, NULL},
                                    &c.other_members) != 0 ||
            mf_user_purge_query_i64(pool,
                                    "SELECT COUNT(*) AS v FROM accounts WHERE ledger_id = ? AND user_id != ?",
                                    (const char*[]){ls, uid, NULL},
                                    &c.other_accounts) != 0 ||
            mf_user_purge_query_i64(pool,
                                    "SELECT COUNT(*) AS v FROM assets WHERE ledger_id = ? AND user_id != ?",
                                    (const char*[]){ls, uid, NULL},
                                    &c.other_assets) != 0 ||
            mf_user_purge_query_i64(
                pool,
                "SELECT (SELECT COUNT(*) FROM transactions WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM daily_expenses WHERE ledger_id = ? AND user_id != ?) AS v",
                (const char*[]){ls, uid, ls, uid, NULL},
                &c.other_txs) != 0) {
            csilk_json_free(owned);
            snprintf(err_buf, err_sz, "统计共享账本成员数据失败");
            return -1;
        }
        if (c.other_members > 0 || c.other_accounts > 0 || c.other_assets > 0 || c.other_txs > 0) {
            if (append_ledger_conflict(report, &c) != 0) {
                csilk_json_free(owned);
                return -1;
            }
        }
    }
    csilk_json_free(owned);

    /* 2. 目标用户以非 owner 身份参与且存在跨用户外键引用的他人账本 */
    csilk_json_t* others = csilk_db_query_param_json(
        pool,
        "SELECT DISTINCT l.id, l.name, l.owner_id FROM ledgers l "
        "WHERE l.owner_id != ? AND ("
        "  l.id IN (SELECT ledger_id FROM ledger_members WHERE user_id = ?) "
        "  OR l.id IN (SELECT ledger_id FROM accounts WHERE user_id = ?) "
        "  OR l.id IN (SELECT ledger_id FROM categories WHERE user_id = ?) "
        "  OR l.id IN (SELECT ledger_id FROM assets WHERE user_id = ?)) ORDER BY l.id",
        (const char*[]){uid, uid, uid, uid, uid, NULL});
    if (!others) {
        snprintf(err_buf, err_sz, "查询参与的共享账本失败");
        return -1;
    }
    size_t mn = csilk_json_array_size(others);
    for (size_t i = 0; i < mn; i++) {
        const csilk_json_t* row = csilk_json_array_get(others, i);
        int64_t             lid = csilk_json_as_int64(csilk_json_get(row, "id"), 0);
        int64_t             oid = csilk_json_as_int64(csilk_json_get(row, "owner_id"), 0);
        const char*         lname = csilk_json_get_string(row, "name");
        char                ls[32];
        snprintf(ls, sizeof(ls), "%lld", (long long)lid);

        mf_user_purge_ledger_conflict_t c = {0};
        c.ledger_id = lid;
        c.is_owner = false;
        c.owner_id = oid;
        snprintf(c.name, sizeof(c.name), "%s", lname ? lname : "");

        if (mf_user_purge_query_i64(
                pool,
                "SELECT COUNT(*) AS v FROM assets a WHERE a.ledger_id = ? AND a.user_id != ? "
                "AND (a.account_id IN (SELECT id FROM accounts WHERE user_id = ?) "
                "OR a.category_id IN (SELECT id FROM categories WHERE user_id = ?))",
                (const char*[]){ls, uid, uid, uid, NULL},
                &c.other_assets) != 0 ||
            mf_user_purge_query_i64(
                pool,
                "SELECT ("
                "(SELECT COUNT(*) FROM transactions t WHERE t.ledger_id = ? AND t.user_id != ? "
                " AND (t.asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR t.linked_asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR t.category_id IN (SELECT id FROM categories WHERE user_id = ?))) + "
                "(SELECT COUNT(*) FROM daily_expenses e WHERE e.ledger_id = ? AND e.user_id != ? "
                " AND (e.asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR e.category_id IN (SELECT id FROM categories WHERE user_id = ?))) + "
                "(SELECT COUNT(*) FROM budgets b WHERE b.ledger_id = ? AND b.user_id != ? "
                " AND b.category_id IN (SELECT id FROM categories WHERE user_id = ?)) + "
                "(SELECT COUNT(*) FROM categories ch WHERE ch.ledger_id = ? AND ch.user_id != ? "
                " AND ch.parent_id IN (SELECT id FROM categories WHERE user_id = ?))"
                ") AS v",
                (const char*[]){ls, uid, uid, uid, uid, ls, uid, uid, uid, ls, uid, uid, ls, uid, uid, NULL},
                &c.other_txs) != 0) {
            csilk_json_free(others);
            snprintf(err_buf, err_sz, "检查非拥有账本跨用户引用失败");
            return -1;
        }
        if (c.other_assets > 0 || c.other_txs > 0) {
            if (append_ledger_conflict(report, &c) != 0) {
                csilk_json_free(others);
                return -1;
            }
        }
    }
    csilk_json_free(others);
    return 0;
}

int
mf_user_purge_inspect(csilk_db_pool_t*        pool,
                      int64_t                 target_uid,
                      mf_user_purge_report_t* out_report,
                      char*                   err_buf,
                      size_t                  err_sz)
{
    if (!pool || target_uid <= 0 || !out_report) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "参数无效");
        }
        return -1;
    }
    memset(out_report, 0, sizeof(*out_report));

    int fr = mf_user_purge_find_user(pool,
                                     NULL,
                                     target_uid,
                                     &out_report->user_id,
                                     out_report->username,
                                     sizeof(out_report->username),
                                     out_report->role,
                                     sizeof(out_report->role),
                                     &out_report->disabled);
    if (fr == 1) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "目标用户 ID=%lld 不存在", (long long)target_uid);
        }
        return -3;
    }
    if (fr != 0) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "查询目标用户信息失败");
        }
        return -1;
    }

    if (mf_user_purge_query_i64(
            pool,
            "SELECT COUNT(*) AS v FROM users WHERE COALESCE(role, 'user') = 'admin' "
            "AND COALESCE(disabled, 0) = 0",
            (const char*[]){NULL},
            &out_report->active_admin_count) != 0) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "统计活跃管理员数量失败");
        }
        return -1;
    }
    out_report->is_last_active_admin = (strcmp(out_report->role, "admin") == 0 &&
                                        !out_report->disabled &&
                                        out_report->active_admin_count <= 1);

    size_t n_tables = sizeof(k_purge_tables) / sizeof(k_purge_tables[0]);
    out_report->tables = (mf_user_purge_table_stat_t*)calloc(n_tables, sizeof(mf_user_purge_table_stat_t));
    if (!out_report->tables) {
        return -1;
    }
    out_report->table_count = n_tables;

    char uid[32];
    snprintf(uid, sizeof(uid), "%lld", (long long)target_uid);
    for (size_t i = 0; i < n_tables; i++) {
        out_report->tables[i].table = k_purge_tables[i].table;
        int64_t     cnt = 0;
        const char* p2[] = {uid, uid, NULL};
        const char* p1[] = {uid, NULL};
        const char** use_p = (strcmp(k_purge_tables[i].table, "expense_tags") == 0) ? p2 : p1;
        if (mf_user_purge_query_i64(pool, k_purge_tables[i].count_sql, use_p, &cnt) != 0) {
            if (err_buf && err_sz > 0) {
                snprintf(err_buf, err_sz, "统计表 %s 关联行数失败", k_purge_tables[i].table);
            }
            mf_user_purge_report_free(out_report);
            return -1;
        }
        out_report->tables[i].row_count = cnt;
        out_report->total_related_rows += cnt;
    }

    if (inspect_ledger_conflicts(pool, target_uid, out_report, err_buf, err_sz) != 0) {
        mf_user_purge_report_free(out_report);
        return -1;
    }
    return 0;
}

void
mf_user_purge_report_free(mf_user_purge_report_t* report)
{
    if (!report) {
        return;
    }
    free(report->tables);
    free(report->shared_ledgers);
    memset(report, 0, sizeof(*report));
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

    mf_user_purge_report_t report = {0};
    int                    irc = mf_user_purge_inspect(pool, target_uid, &report, err_buf, err_sz);
    if (irc != 0) {
        return irc;
    }

    if (!eff.skip_admin_guard && !eff.force_last_admin && report.is_last_active_admin) {
        snprintf(err_buf, err_sz, "拒绝删除系统中最后一个活跃管理员 '%s'（可加 --force-last-admin 强制执行）", report.username);
        mf_user_purge_report_free(&report);
        return -2;
    }

    if (eff.transfer_ledgers_to_uid > 0) {
        if (eff.transfer_ledgers_to_uid == target_uid) {
            snprintf(err_buf, err_sz, "共享账本过户接收人不能与待删用户相同");
            mf_user_purge_report_free(&report);
            return -2;
        }
        int64_t rec_id = 0;
        int     rr = mf_user_purge_find_user(pool, NULL, eff.transfer_ledgers_to_uid, &rec_id, NULL, 0, NULL, 0, NULL);
        if (rr != 0 || rec_id <= 0) {
            snprintf(err_buf, err_sz, "过户接收用户 ID=%lld 不存在", (long long)eff.transfer_ledgers_to_uid);
            mf_user_purge_report_free(&report);
            return -3;
        }
    }

    for (size_t i = 0; i < report.shared_ledger_count; i++) {
        const mf_user_purge_ledger_conflict_t* c = &report.shared_ledgers[i];
        if (c->is_owner) {
            if (eff.transfer_ledgers_to_uid > 0 && c->other_members > 0) {
                continue;
            }
            if (c->other_accounts > 0 || c->other_assets > 0 || c->other_txs > 0) {
                snprintf(err_buf,
                         err_sz,
                         "用户拥有的共享账本「%s」(id=%lld) 中包含其他成员资产/交易（accounts=%lld, assets=%lld, txs=%lld），"
                         "请使用 --transfer-ledgers-to <username> 过户后再删除",
                         c->name,
                         (long long)c->ledger_id,
                         (long long)c->other_accounts,
                         (long long)c->other_assets,
                         (long long)c->other_txs);
                mf_user_purge_report_free(&report);
                return -2;
            }
            if (!eff.force_shared_ledgers) {
                snprintf(err_buf,
                         err_sz,
                         "用户拥有的账本「%s」(id=%lld) 尚有 %lld 位其他成员，请先移交或传 --force-shared-ledgers / --transfer-ledgers-to",
                         c->name,
                         (long long)c->ledger_id,
                         (long long)c->other_members);
                mf_user_purge_report_free(&report);
                return -2;
            }
        } else if (!eff.reassign_member_refs) {
            snprintf(err_buf,
                     err_sz,
                     "用户在他人共享账本「%s」(id=%lld) 中被其他成员引用（assets=%lld, refs=%lld），"
                     "请传 --reassign-member-refs 将被引用实体过户给账本拥有者后再删除",
                     c->name,
                     (long long)c->ledger_id,
                     (long long)c->other_assets,
                     (long long)c->other_txs);
            mf_user_purge_report_free(&report);
            return -2;
        }
    }

    csilk_db_tx_scope_t scope = {0};
    if (csilk_db_tx_scope_begin(pool, "mf_user_purge", &scope) != 0) {
        snprintf(err_buf, err_sz, "开启用户清理事务失败");
        mf_user_purge_report_free(&report);
        return -1;
    }

    char uid[32];
    snprintf(uid, sizeof(uid), "%lld", (long long)target_uid);

    for (size_t i = 0; i < report.shared_ledger_count; i++) {
        const mf_user_purge_ledger_conflict_t* c = &report.shared_ledgers[i];
        char                                   ls[32];
        snprintf(ls, sizeof(ls), "%lld", (long long)c->ledger_id);

        if (c->is_owner && eff.transfer_ledgers_to_uid > 0 && c->other_members > 0) {
            char tus[32];
            snprintf(tus, sizeof(tus), "%lld", (long long)eff.transfer_ledgers_to_uid);
            if (mf_user_purge_transfer_ledger_data(pool,
                                                   c->ledger_id,
                                                   target_uid,
                                                   report.username,
                                                   eff.transfer_ledgers_to_uid,
                                                   false,
                                                   err_buf,
                                                   err_sz) != 0 ||
                mf_user_purge_exec_checked(
                    pool,
                    "transfer ledger owner",
                    "UPDATE ledgers SET owner_id = ?, is_default = 0, updated_at = CURRENT_TIMESTAMP WHERE id = ?",
                    (const char*[]){tus, ls, NULL},
                    err_buf,
                    err_sz) != 0) {
                csilk_db_tx_scope_rollback(pool, &scope);
                mf_user_purge_report_free(&report);
                return -1;
            }

            int64_t mem_cnt = 0;
            if (mf_user_purge_query_i64(
                    pool,
                    "SELECT COUNT(*) AS v FROM ledger_members WHERE ledger_id = ? AND user_id = ?",
                    (const char*[]){ls, tus, NULL},
                    &mem_cnt) != 0) {
                csilk_db_tx_scope_rollback(pool, &scope);
                mf_user_purge_report_free(&report);
                return -1;
            }
            if (mem_cnt > 0) {
                if (mf_user_purge_exec_checked(
                        pool,
                        "promote recipient ledger_members role",
                        "UPDATE ledger_members SET role = 'owner' WHERE ledger_id = ? AND user_id = ?",
                        (const char*[]){ls, tus, NULL},
                        err_buf,
                        err_sz) != 0) {
                    csilk_db_tx_scope_rollback(pool, &scope);
                    mf_user_purge_report_free(&report);
                    return -1;
                }
            } else if (mf_user_purge_exec_checked(
                           pool,
                           "insert recipient ledger_members owner",
                           "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
                           (const char*[]){ls, tus, NULL},
                           err_buf,
                           err_sz) != 0) {
                csilk_db_tx_scope_rollback(pool, &scope);
                mf_user_purge_report_free(&report);
                return -1;
            }

            if (mf_user_purge_exec_checked(
                    pool,
                    "remove old owner from transferred ledger",
                    "DELETE FROM ledger_members WHERE ledger_id = ? AND user_id = ?",
                    (const char*[]){ls, uid, NULL},
                    err_buf,
                    err_sz) != 0 ||
                mf_user_purge_exec_checked(
                    pool,
                    "remove old owner account_permissions",
                    "DELETE FROM account_permissions WHERE ledger_id = ? AND user_id = ?",
                    (const char*[]){ls, uid, NULL},
                    err_buf,
                    err_sz) != 0) {
                csilk_db_tx_scope_rollback(pool, &scope);
                mf_user_purge_report_free(&report);
                return -1;
            }
        } else if (!c->is_owner && eff.reassign_member_refs) {
            if (mf_user_purge_transfer_ledger_data(pool,
                                                   c->ledger_id,
                                                   target_uid,
                                                   report.username,
                                                   c->owner_id,
                                                   true,
                                                   err_buf,
                                                   err_sz) != 0) {
                csilk_db_tx_scope_rollback(pool, &scope);
                mf_user_purge_report_free(&report);
                return -1;
            }
        }
    }

    if (mf_user_purge_exec_checked(pool,
                                   "clear self-ref category parent",
                                   "UPDATE categories SET parent_id = NULL WHERE user_id = ?",
                                   (const char*[]){uid, NULL},
                                   err_buf,
                                   err_sz) != 0 ||
        mf_user_purge_exec_checked(pool,
                                   "clear self-ref transaction parent",
                                   "UPDATE transactions SET parent_tx_id = NULL WHERE user_id = ?",
                                   (const char*[]){uid, NULL},
                                   err_buf,
                                   err_sz) != 0) {
        csilk_db_tx_scope_rollback(pool, &scope);
        mf_user_purge_report_free(&report);
        return -1;
    }

    size_t n_tables = sizeof(k_purge_tables) / sizeof(k_purge_tables[0]);
    for (size_t i = 0; i < n_tables; i++) {
        const char* params[8];
        fill_uid_params(params, uid, k_purge_tables[i].param_count);
        if (mf_user_purge_exec_checked(
                pool, k_purge_tables[i].table, k_purge_tables[i].delete_sql, params, err_buf, err_sz) !=
            0) {
            csilk_db_tx_scope_rollback(pool, &scope);
            mf_user_purge_report_free(&report);
            return -1;
        }
    }

    csilk_json_t* del_res = csilk_db_query_param_json(
        pool, "DELETE FROM users WHERE id = ? RETURNING id", (const char*[]){uid, NULL});
    int           ok = (del_res && csilk_json_array_size(del_res) > 0);
    if (del_res) {
        csilk_json_free(del_res);
    }
    if (!ok) {
        csilk_db_tx_scope_rollback(pool, &scope);
        snprintf(err_buf, err_sz, "删除 users 主记录失败");
        mf_user_purge_report_free(&report);
        return -1;
    }

    if (csilk_db_tx_scope_commit(pool, &scope) != 0) {
        csilk_db_tx_scope_rollback(pool, &scope);
        snprintf(err_buf, err_sz, "提交用户清理事务失败（已完整回滚）");
        mf_user_purge_report_free(&report);
        return -1;
    }

    if (out_before_opt) {
        *out_before_opt = report;
    } else {
        mf_user_purge_report_free(&report);
    }
    return 0;
}
