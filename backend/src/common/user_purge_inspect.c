/**
 * @file user_purge_inspect.c
 * @brief 用户关联表清单、只读受影响行数统计与共享账本冲突扫描
 */

#include "common/user_purge_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const mf_purge_table_spec_t k_purge_tables[] = {
    {"dca_executions",
     "SELECT COUNT(*) AS v FROM dca_executions WHERE user_id = ?",             "DELETE FROM dca_executions WHERE user_id = ? OR plan_id IN ("
     "SELECT id FROM dca_plans WHERE user_id = ? OR target_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR funding_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)) OR transaction_id IN ("
     "SELECT id FROM transactions WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?))",                        6},
    {"dca_plans",
     "SELECT COUNT(*) AS v FROM dca_plans WHERE user_id = ?",                  "DELETE FROM dca_plans WHERE user_id = ? OR target_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR funding_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                              3},
    {"cashflow_schedules",
     "SELECT COUNT(*) AS v FROM cashflow_schedules WHERE user_id = ?",         "DELETE FROM cashflow_schedules WHERE user_id = ? OR source_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR target_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                     3},
    {"recurring_bill_occurrences",
     "SELECT COUNT(*) AS v FROM recurring_bill_occurrences WHERE user_id = ?", "DELETE FROM recurring_bill_occurrences WHERE user_id = ? OR bill_id IN ("
     "SELECT id FROM recurring_bills WHERE user_id = ? OR funding_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR liability_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?))",            4},
    {"recurring_bills",
     "SELECT COUNT(*) AS v FROM recurring_bills WHERE user_id = ?",            "DELETE FROM recurring_bills WHERE user_id = ? OR funding_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR liability_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                        3},
    {"asset_balance_logs",
     "SELECT COUNT(*) AS v FROM asset_balance_logs WHERE user_id = ?",         "DELETE FROM asset_balance_logs WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                     2},
    {"transaction_lots",
     "SELECT COUNT(*) AS v FROM transaction_lots WHERE user_id = ?",           "DELETE FROM transaction_lots WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR buy_tx_id IN ("
     "SELECT id FROM transactions WHERE user_id = ?)",                 3},
    {"ledger_snapshots",
     "SELECT COUNT(*) AS v FROM ledger_snapshots WHERE user_id = ?",           "DELETE FROM ledger_snapshots WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                       2},
    {"transfers",
     "SELECT COUNT(*) AS v FROM transfers WHERE user_id = ?",                  "DELETE FROM transfers WHERE user_id = ? OR from_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR to_asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?) OR from_tx_id IN ("
     "SELECT id FROM transactions WHERE user_id = ?) OR to_tx_id IN ("
     "SELECT id FROM transactions WHERE user_id = ?)",                        5},
    {"transactions",
     "SELECT COUNT(*) AS v FROM transactions WHERE user_id = ?",               "DELETE FROM transactions WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                           2},
    {"expense_tags",
     "SELECT COUNT(*) AS v FROM expense_tags WHERE expense_id IN ("
     "SELECT id FROM daily_expenses WHERE user_id = ?) OR tag_id IN ("
     "SELECT id FROM tags WHERE user_id = ?)",                                 "DELETE FROM expense_tags WHERE expense_id IN ("
     "SELECT id FROM daily_expenses WHERE user_id = ?) OR tag_id IN ("
     "SELECT id FROM tags WHERE user_id = ?)",                                               2},
    {"daily_expenses",
     "SELECT COUNT(*) AS v FROM daily_expenses WHERE user_id = ?",             "DELETE FROM daily_expenses WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                         2},
    {"tags",
     "SELECT COUNT(*) AS v FROM tags WHERE user_id = ?",                       "DELETE FROM tags WHERE user_id = ?",
     1                                                                                                                                      },
    {"budgets",
     "SELECT COUNT(*) AS v FROM budgets WHERE user_id = ?",                    "DELETE FROM budgets WHERE user_id = ? OR category_id IN ("
     "SELECT id FROM categories WHERE user_id = ?)",                            2},
    {"holding_daily_pnl",
     "SELECT COUNT(*) AS v FROM holding_daily_pnl WHERE user_id = ?",          "DELETE FROM holding_daily_pnl WHERE user_id = ? OR asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                      2},
    {"asset_price_history",
     "SELECT COUNT(*) AS v FROM asset_price_history WHERE asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                               "DELETE FROM asset_price_history WHERE asset_id IN ("
     "SELECT id FROM assets WHERE user_id = ?)",                                           1},
    {"assets",
     "SELECT COUNT(*) AS v FROM assets WHERE user_id = ?",                     "DELETE FROM assets WHERE user_id = ? OR account_id IN ("
     "SELECT id FROM accounts WHERE user_id = ?)",                               2},
    {"account_permissions",
     "SELECT COUNT(*) AS v FROM account_permissions WHERE user_id = ?",        "DELETE FROM account_permissions WHERE user_id = ? OR account_id IN ("
     "SELECT id FROM accounts WHERE user_id = ?) OR ledger_id IN ("
     "SELECT id FROM ledgers WHERE owner_id = ?)",                  3},
    {"accounts",
     "SELECT COUNT(*) AS v FROM accounts WHERE user_id = ?",                   "DELETE FROM accounts WHERE user_id = ?",
     1                                                                                                                                      },
    {"import_rules",
     "SELECT COUNT(*) AS v FROM import_rules WHERE user_id = ?",               "DELETE FROM import_rules WHERE user_id = ?",
     1                                                                                                                                      },
    {"categories",
     "SELECT COUNT(*) AS v FROM categories WHERE user_id = ?",                 "DELETE FROM categories WHERE user_id = ?",
     1                                                                                                                                      },
    {"category_seed_state",
     "SELECT COUNT(*) AS v FROM category_seed_state WHERE user_id = ?",        "DELETE FROM category_seed_state WHERE user_id = ?",
     1                                                                                                                                      },
    {"tag_seed_state",
     "SELECT COUNT(*) AS v FROM tag_seed_state WHERE user_id = ?",             "DELETE FROM tag_seed_state WHERE user_id = ?",
     1                                                                                                                                      },
    {"savings_goals",
     "SELECT COUNT(*) AS v FROM savings_goals WHERE user_id = ?",              "DELETE FROM savings_goals WHERE user_id = ?",
     1                                                                                                                                      },
    {"mcp_server_tool",
     "SELECT COUNT(*) AS v FROM mcp_server_tool WHERE user_id = ?",            "DELETE FROM mcp_server_tool WHERE user_id = ? OR server_id IN ("
     "SELECT id FROM mcp_server WHERE user_id = ?)",                    2},
    {"mcp_server",
     "SELECT COUNT(*) AS v FROM mcp_server WHERE user_id = ?",                 "DELETE FROM mcp_server WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_session_summaries",
     "SELECT COUNT(*) AS v FROM ai_session_summaries WHERE user_id = ?",       "DELETE FROM ai_session_summaries WHERE user_id = ? OR session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",              2},
    {"ai_traces",
     "SELECT COUNT(*) AS v FROM ai_traces WHERE user_id = ?",                  "DELETE FROM ai_traces WHERE user_id = ? OR session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",                         2},
    {"ai_messages",
     "SELECT COUNT(*) AS v FROM ai_messages WHERE session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",                          "DELETE FROM ai_messages WHERE session_id IN ("
     "SELECT id FROM ai_sessions WHERE user_id = ?)",                                 1},
    {"ai_sessions",
     "SELECT COUNT(*) AS v FROM ai_sessions WHERE user_id = ?",                "DELETE FROM ai_sessions WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_consumed_nonces",
     "SELECT COUNT(*) AS v FROM ai_consumed_nonces WHERE user_id = ?",         "DELETE FROM ai_consumed_nonces WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_skills",
     "SELECT COUNT(*) AS v FROM ai_skills WHERE user_id = ?",                  "DELETE FROM ai_skills WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_news_reports",
     "SELECT COUNT(*) AS v FROM ai_news_reports WHERE user_id = ?",            "DELETE FROM ai_news_reports WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_insight_dismissals",
     "SELECT COUNT(*) AS v FROM ai_insight_dismissals WHERE user_id = ?",      "DELETE FROM ai_insight_dismissals WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_insight_push_prefs",
     "SELECT COUNT(*) AS v FROM ai_insight_push_prefs WHERE user_id = ?",      "DELETE FROM ai_insight_push_prefs WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_memory_sync_outbox",
     "SELECT COUNT(*) AS v FROM ai_memory_sync_outbox WHERE user_id = ?",      "DELETE FROM ai_memory_sync_outbox WHERE user_id = ?",
     1                                                                                                                                      },
    {"ai_user_memories",
     "SELECT COUNT(*) AS v FROM ai_user_memories WHERE user_id = ?",           "DELETE FROM ai_user_memories WHERE user_id = ?",
     1                                                                                                                                      },
    {"im_push_outbox",
     "SELECT COUNT(*) AS v FROM im_push_outbox WHERE mf_user_id = ?",          "DELETE FROM im_push_outbox WHERE mf_user_id = ? OR instance_id IN ("
     "SELECT id FROM im_bot_instances WHERE mf_user_id = ?)",         2},
    {"im_pending_actions",
     "SELECT COUNT(*) AS v FROM im_pending_actions WHERE user_id = ?",         "DELETE FROM im_pending_actions WHERE user_id = ?",
     1                                                                                                                                      },
    {"im_bot_instances",
     "SELECT COUNT(*) AS v FROM im_bot_instances WHERE mf_user_id = ?",        "DELETE FROM im_bot_instances WHERE mf_user_id = ?",
     1                                                                                                                                      },
    {"im_bot_bindings",
     "SELECT COUNT(*) AS v FROM im_bot_bindings WHERE mf_user_id = ?",         "DELETE FROM im_bot_bindings WHERE mf_user_id = ?",
     1                                                                                                                                      },
    {"job_run_logs",
     "SELECT COUNT(*) AS v FROM job_run_logs WHERE user_id = ?",               "DELETE FROM job_run_logs WHERE user_id = ? OR job_id IN ("
     "SELECT id FROM scheduled_jobs WHERE user_id = ?)",                   2},
    {"scheduled_jobs",
     "SELECT COUNT(*) AS v FROM scheduled_jobs WHERE user_id = ?",             "DELETE FROM scheduled_jobs WHERE user_id = ?",
     1                                                                                                                                      },
    {"user_notification_channels",
     "SELECT COUNT(*) AS v FROM user_notification_channels WHERE user_id = ?", "DELETE FROM user_notification_channels WHERE user_id = ?",
     1                                                                                                                                      },
    {"async_tasks",
     "SELECT COUNT(*) AS v FROM async_tasks WHERE user_id = ?",                "DELETE FROM async_tasks WHERE user_id = ?",
     1                                                                                                                                      },
    {"notifications",
     "SELECT COUNT(*) AS v FROM notifications WHERE user_id = ?",              "DELETE FROM notifications WHERE user_id = ?",
     1                                                                                                                                      },
    {"sync_tombstones",
     "SELECT COUNT(*) AS v FROM sync_tombstones WHERE user_id = ?",            "DELETE FROM sync_tombstones WHERE user_id = ? OR ledger_id IN ("
     "SELECT id FROM ledgers WHERE owner_id = ?)",                      2},
    {"ledger_members",
     "SELECT COUNT(*) AS v FROM ledger_members WHERE user_id = ?",             "DELETE FROM ledger_members WHERE user_id = ? OR ledger_id IN ("
     "SELECT id FROM ledgers WHERE owner_id = ?)",                       2},
    {"ledgers",
     "SELECT COUNT(*) AS v FROM ledgers WHERE owner_id = ?",                   "DELETE FROM ledgers WHERE owner_id = ?",
     1                                                                                                                                      },
};

const mf_purge_table_spec_t*
mf_user_purge_table_specs(size_t* out_count)
{
    if (out_count) {
        *out_count = sizeof(k_purge_tables) / sizeof(k_purge_tables[0]);
    }
    return k_purge_tables;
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
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, username, COALESCE(role, 'user') AS role, "
            "COALESCE(disabled, 0) AS disabled "
            "FROM users WHERE id = ?",
            (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    } else if (username_or_null && username_or_null[0]) {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, username, COALESCE(role, 'user') AS role, "
            "COALESCE(disabled, 0) AS disabled "
            "FROM users WHERE upper(username) = upper(?)",
            (const csilk_db_param_t[]){db_param_text(username_or_null), csilk_db_params_end()});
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
append_ledger_conflict(mf_user_purge_report_t* report, const mf_user_purge_ledger_conflict_t* c)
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
    csilk_json_t* owned = csilk_db_query_param_json_typed(
        pool,
        "SELECT id, name, owner_id FROM ledgers WHERE owner_id = ? ORDER BY id",
        (const csilk_db_param_t[]){db_param_i64(target_uid), csilk_db_params_end()});
    if (!owned) {
        snprintf(err_buf, err_sz, "查询用户拥有的账本失败");
        return -1;
    }
    size_t on = csilk_json_array_size(owned);
    for (size_t i = 0; i < on; i++) {
        const csilk_json_t* row = csilk_json_array_get(owned, i);
        int64_t             lid = csilk_json_as_int64(csilk_json_get(row, "id"), 0);
        const char*         lname = csilk_json_get_string(row, "name");

        mf_user_purge_ledger_conflict_t c = {0};
        c.ledger_id = lid;
        c.is_owner = true;
        c.owner_id = target_uid;
        snprintf(c.name, sizeof(c.name), "%s", lname ? lname : "");

        const csilk_db_param_t pair_lu[] = {
            db_param_i64(lid), db_param_i64(target_uid), csilk_db_params_end()};
        if (mf_user_purge_query_i64(
                pool,
                "SELECT COUNT(*) AS v FROM ledger_members WHERE ledger_id = ? AND user_id != ?",
                pair_lu,
                &c.other_members) != 0 ||
            mf_user_purge_query_i64(
                pool,
                "SELECT COUNT(*) AS v FROM accounts WHERE ledger_id = ? AND user_id != ?",
                pair_lu,
                &c.other_accounts) != 0 ||
            mf_user_purge_query_i64(
                pool,
                "SELECT COUNT(*) AS v FROM assets WHERE ledger_id = ? AND user_id != ?",
                pair_lu,
                &c.other_assets) != 0 ||
            mf_user_purge_query_i64(
                pool,
                "SELECT ("
                "(SELECT COUNT(*) FROM transactions WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM daily_expenses WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM dca_plans WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM cashflow_schedules WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM recurring_bills WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM transfers WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM budgets WHERE ledger_id = ? AND user_id != ?) + "
                "(SELECT COUNT(*) FROM categories WHERE ledger_id = ? AND user_id != ?)"
                ") AS v",
                (const csilk_db_param_t[]){db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           db_param_i64(lid),
                                           db_param_i64(target_uid),
                                           csilk_db_params_end()},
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

    csilk_json_t* others = csilk_db_query_param_json_typed(
        pool,
        "SELECT DISTINCT l.id, l.name, l.owner_id FROM ledgers l "
        "WHERE l.owner_id != ? AND ("
        "  l.id IN (SELECT ledger_id FROM ledger_members WHERE user_id = ?) "
        "  OR l.id IN (SELECT ledger_id FROM accounts WHERE user_id = ?) "
        "  OR l.id IN (SELECT ledger_id FROM categories WHERE user_id = ?) "
        "  OR l.id IN (SELECT ledger_id FROM assets WHERE user_id = ?)) ORDER BY l.id",
        (const csilk_db_param_t[]){db_param_i64(target_uid),
                                   db_param_i64(target_uid),
                                   db_param_i64(target_uid),
                                   db_param_i64(target_uid),
                                   db_param_i64(target_uid),
                                   csilk_db_params_end()});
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

        mf_user_purge_ledger_conflict_t c = {0};
        c.ledger_id = lid;
        c.is_owner = false;
        c.owner_id = oid;
        snprintf(c.name, sizeof(c.name), "%s", lname ? lname : "");

        const csilk_db_param_t ls_p = db_param_i64(lid);
        const csilk_db_param_t uid_p = db_param_i64(target_uid);
        if (mf_user_purge_query_i64(
                pool,
                "SELECT COUNT(*) AS v FROM assets a WHERE a.ledger_id = ? AND a.user_id != ? "
                "AND (a.account_id IN (SELECT id FROM accounts WHERE user_id = ?) "
                "OR a.category_id IN (SELECT id FROM categories WHERE user_id = ?))",
                (const csilk_db_param_t[]){ls_p, uid_p, uid_p, uid_p, csilk_db_params_end()},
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
                "(SELECT COUNT(*) FROM dca_plans d WHERE d.ledger_id = ? AND d.user_id != ? "
                " AND (d.target_asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR d.funding_asset_id IN (SELECT id FROM assets WHERE user_id = ?))) + "
                "(SELECT COUNT(*) FROM cashflow_schedules cs WHERE cs.ledger_id = ? AND cs.user_id "
                "!= ? "
                " AND (cs.source_asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR cs.target_asset_id IN (SELECT id FROM assets WHERE user_id = ?))) + "
                "(SELECT COUNT(*) FROM recurring_bills rb WHERE rb.ledger_id = ? AND rb.user_id "
                "!= ? "
                " AND (rb.funding_asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR rb.liability_asset_id IN (SELECT id FROM assets WHERE user_id = ?))) + "
                "(SELECT COUNT(*) FROM transfers tr WHERE tr.ledger_id = ? AND tr.user_id != ? "
                " AND (tr.from_asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR tr.to_asset_id IN (SELECT id FROM assets WHERE user_id = ?) "
                " OR tr.from_tx_id IN (SELECT id FROM transactions WHERE user_id = ?) "
                " OR tr.to_tx_id IN (SELECT id FROM transactions WHERE user_id = ?))) + "
                "(SELECT COUNT(*) FROM budgets b WHERE b.ledger_id = ? AND b.user_id != ? "
                " AND b.category_id IN (SELECT id FROM categories WHERE user_id = ?)) + "
                "(SELECT COUNT(*) FROM categories ch WHERE ch.ledger_id = ? AND ch.user_id != ? "
                " AND ch.parent_id IN (SELECT id FROM categories WHERE user_id = ?))"
                ") AS v",
                (const csilk_db_param_t[]){ls_p,  uid_p,
                                           uid_p, uid_p,
                                           uid_p, ls_p,
                                           uid_p, uid_p,
                                           uid_p, ls_p,
                                           uid_p, uid_p,
                                           uid_p, ls_p,
                                           uid_p, uid_p,
                                           uid_p, ls_p,
                                           uid_p, uid_p,
                                           uid_p, ls_p,
                                           uid_p, uid_p,
                                           uid_p, uid_p,
                                           uid_p, ls_p,
                                           uid_p, uid_p,
                                           ls_p,  uid_p,
                                           uid_p, csilk_db_params_end()},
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
            (const csilk_db_param_t[]){csilk_db_params_end()},
            &out_report->active_admin_count) != 0) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "统计活跃管理员数量失败");
        }
        return -1;
    }
    out_report->is_last_active_admin =
        (strcmp(out_report->role, "admin") == 0 && !out_report->disabled &&
         out_report->active_admin_count <= 1);

    size_t                       n_tables = 0;
    const mf_purge_table_spec_t* specs = mf_user_purge_table_specs(&n_tables);
    out_report->tables =
        (mf_user_purge_table_stat_t*)calloc(n_tables, sizeof(mf_user_purge_table_stat_t));
    if (!out_report->tables) {
        return -1;
    }
    out_report->table_count = n_tables;

    for (size_t i = 0; i < n_tables; i++) {
        out_report->tables[i].table = specs[i].table;
        int64_t                cnt = 0;
        const csilk_db_param_t p2[] = {
            db_param_i64(target_uid), db_param_i64(target_uid), csilk_db_params_end()};
        const csilk_db_param_t  p1[] = {db_param_i64(target_uid), csilk_db_params_end()};
        const csilk_db_param_t* use_p = (strcmp(specs[i].table, "expense_tags") == 0) ? p2 : p1;
        if (mf_user_purge_query_i64(pool, specs[i].count_sql, use_p, &cnt) != 0) {
            if (err_buf && err_sz > 0) {
                snprintf(err_buf, err_sz, "统计表 %s 关联行数失败", specs[i].table);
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
