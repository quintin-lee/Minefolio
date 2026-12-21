/**
 * @file user_purge_transfer.c
 * @brief 共享账本数据安全过户与跨用户外键重绑辅助实现
 */

#include "common/user_purge_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
query_id_str_list(csilk_db_pool_t*        pool,
                  const char*             sql,
                  const csilk_db_param_t* params,
                  int64_t**               out_ids,
                  size_t*                 out_cnt)
{
    *out_ids = NULL;
    *out_cnt = 0;
    csilk_json_t* rows = csilk_db_query_param_json_typed(pool, sql, params);
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        int64_t* ids = (int64_t*)calloc(n, sizeof(int64_t));
        if (!ids) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            ids[i] = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(rows, i), "id"), 0);
        }
        *out_ids = ids;
        *out_cnt = n;
    }
    csilk_json_free(rows);
    return 0;
}

static int
transfer_accounts_in_ledger(csilk_db_pool_t* pool,
                            int64_t          ledger_id,
                            int64_t          from_uid,
                            const char*      from_username,
                            int64_t          to_uid,
                            bool             only_cross_refs,
                            char*            err_buf,
                            size_t           err_sz)
{
    const char* sql = only_cross_refs ? "SELECT a.id, a.name FROM accounts a "
                                        "WHERE a.ledger_id = ? AND a.user_id = ? "
                                        "AND EXISTS (SELECT 1 FROM assets ast WHERE ast.account_id "
                                        "= a.id AND ast.user_id != ?) "
                                        "ORDER BY a.id"
                                      : "SELECT a.id, a.name FROM accounts a WHERE a.ledger_id = ? "
                                        "AND a.user_id = ? ORDER BY a.id";

    const csilk_db_param_t p2[] = {
        db_param_i64(ledger_id), db_param_i64(from_uid), csilk_db_params_end()};
    const csilk_db_param_t p3[] = {db_param_i64(ledger_id),
                                   db_param_i64(from_uid),
                                   db_param_i64(from_uid),
                                   csilk_db_params_end()};
    csilk_json_t* rows = csilk_db_query_param_json_typed(pool, sql, only_cross_refs ? p3 : p2);
    if (!rows) {
        snprintf(err_buf, err_sz, "查询待过户账户失败");
        return -1;
    }

    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        int64_t             aid = csilk_json_as_int64(csilk_json_get(r, "id"), 0);
        const char*         aname = csilk_json_get_string(r, "name");
        if (aid <= 0 || !aname) {
            continue;
        }

        char candidate[256];
        snprintf(candidate, sizeof(candidate), "%s", aname);
        const char* tag = (from_username && from_username[0]) ? from_username : "transferred";
        int         suffix = 0;
        while (suffix < 10000) {
            int64_t clash = 0;
            if (mf_user_purge_query_i64(
                    pool,
                    "SELECT COUNT(*) AS v FROM accounts WHERE user_id = ? AND ledger_id = ? "
                    "AND name = ? AND id != ?",
                    (const csilk_db_param_t[]){db_param_i64(to_uid),
                                               db_param_i64(ledger_id),
                                               db_param_text(candidate),
                                               db_param_i64(aid),
                                               csilk_db_params_end()},
                    &clash) != 0) {
                csilk_json_free(rows);
                snprintf(err_buf, err_sz, "校验过户账户名称唯一性失败");
                return -1;
            }
            if (clash == 0) {
                break;
            }
            suffix++;
            if (suffix == 1) {
                snprintf(candidate, sizeof(candidate), "%.180s (%.32s)", aname, tag);
            } else {
                snprintf(candidate, sizeof(candidate), "%.180s (%.32s #%d)", aname, tag, suffix);
            }
        }
        if (suffix >= 10000) {
            csilk_json_free(rows);
            snprintf(err_buf, err_sz, "过户账户名称重名次数过多");
            return -1;
        }

        if (mf_user_purge_exec_checked(pool,
                                       "transfer account owner",
                                       "UPDATE accounts SET user_id = ?, name = ? WHERE id = ?",
                                       (const csilk_db_param_t[]){db_param_i64(to_uid),
                                                                  db_param_text(candidate),
                                                                  db_param_i64(aid),
                                                                  csilk_db_params_end()},
                                       err_buf,
                                       err_sz) != 0) {
            csilk_json_free(rows);
            return -1;
        }
    }
    csilk_json_free(rows);
    return 0;
}

static int
transfer_tags_for_ledger_expenses(csilk_db_pool_t* pool,
                                  int64_t          ledger_id,
                                  int64_t          from_uid,
                                  int64_t          to_uid,
                                  char*            err_buf,
                                  size_t           err_sz)
{
    csilk_json_t* rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT DISTINCT t.id, t.name, COALESCE(t.color, '') AS color "
        "FROM tags t "
        "JOIN expense_tags et ON et.tag_id = t.id "
        "JOIN daily_expenses e ON e.id = et.expense_id "
        "WHERE t.user_id = ? AND e.user_id = ? AND e.ledger_id = ?",
        (const csilk_db_param_t[]){db_param_i64(from_uid),
                                   db_param_i64(from_uid),
                                   db_param_i64(ledger_id),
                                   csilk_db_params_end()});
    if (!rows) {
        snprintf(err_buf, err_sz, "查询过户消费标签失败");
        return -1;
    }

    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        int64_t             src_tid = csilk_json_as_int64(csilk_json_get(r, "id"), 0);
        const char*         tname = csilk_json_get_string(r, "name");
        const char*         tcolor = csilk_json_get_string(r, "color");
        if (src_tid <= 0 || !tname) {
            continue;
        }

        csilk_json_t* dst = csilk_db_query_param_json_typed(
            pool,
            "SELECT id FROM tags WHERE user_id = ? AND name = ? LIMIT 1",
            (const csilk_db_param_t[]){
                db_param_i64(to_uid), db_param_text(tname), csilk_db_params_end()});
        if (!dst) {
            csilk_json_free(rows);
            snprintf(err_buf, err_sz, "查询接收人同名标签失败");
            return -1;
        }
        int64_t dst_tid = 0;
        if (csilk_json_array_size(dst) > 0) {
            dst_tid = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(dst, 0), "id"), 0);
        }
        csilk_json_free(dst);

        if (dst_tid <= 0) {
            int64_t outside_cnt = 0;
            if (mf_user_purge_query_i64(
                    pool,
                    "SELECT COUNT(*) AS v FROM expense_tags et "
                    "JOIN daily_expenses e ON e.id = et.expense_id "
                    "WHERE et.tag_id = ? AND e.user_id = ? AND COALESCE(e.ledger_id, 0) != ?",
                    (const csilk_db_param_t[]){db_param_i64(src_tid),
                                               db_param_i64(from_uid),
                                               db_param_i64(ledger_id),
                                               csilk_db_params_end()},
                    &outside_cnt) != 0) {
                csilk_json_free(rows);
                snprintf(err_buf, err_sz, "检查标签跨账本引用失败");
                return -1;
            }
            if (outside_cnt == 0) {
                if (mf_user_purge_exec_checked(pool,
                                               "transfer tag owner",
                                               "UPDATE tags SET user_id = ? WHERE id = ?",
                                               (const csilk_db_param_t[]){db_param_i64(to_uid),
                                                                          db_param_i64(src_tid),
                                                                          csilk_db_params_end()},
                                               err_buf,
                                               err_sz) != 0) {
                    csilk_json_free(rows);
                    return -1;
                }
                continue;
            }
            csilk_json_t* ins = csilk_db_query_param_json_typed(
                pool,
                "INSERT INTO tags (user_id, name, color) VALUES (?, ?, ?) RETURNING id",
                (const csilk_db_param_t[]){db_param_i64(to_uid),
                                           db_param_text(tname),
                                           db_param_text(tcolor),
                                           csilk_db_params_end()});
            if (!ins || csilk_json_array_size(ins) == 0) {
                if (ins) {
                    csilk_json_free(ins);
                }
                csilk_json_free(rows);
                snprintf(err_buf, err_sz, "为接收人复制标签失败");
                return -1;
            }
            dst_tid = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(ins, 0), "id"), 0);
            csilk_json_free(ins);
        }

        if (mf_user_purge_exec_checked(pool,
                                       "copy expense_tags to target tag",
                                       "INSERT INTO expense_tags (expense_id, tag_id) "
                                       "SELECT et.expense_id, ? FROM expense_tags et "
                                       "JOIN daily_expenses e ON e.id = et.expense_id "
                                       "WHERE et.tag_id = ? AND e.user_id = ? AND e.ledger_id = ? "
                                       "AND NOT EXISTS (SELECT 1 FROM expense_tags et2 WHERE "
                                       "et2.expense_id = et.expense_id "
                                       "AND et2.tag_id = ?)",
                                       (const csilk_db_param_t[]){db_param_i64(dst_tid),
                                                                  db_param_i64(src_tid),
                                                                  db_param_i64(from_uid),
                                                                  db_param_i64(ledger_id),
                                                                  db_param_i64(dst_tid),
                                                                  csilk_db_params_end()},
                                       err_buf,
                                       err_sz) != 0 ||
            mf_user_purge_exec_checked(
                pool,
                "delete old expense_tags link",
                "DELETE FROM expense_tags WHERE tag_id = ? AND expense_id IN ("
                "SELECT id FROM daily_expenses WHERE user_id = ? AND ledger_id = ?)",
                (const csilk_db_param_t[]){db_param_i64(src_tid),
                                           db_param_i64(from_uid),
                                           db_param_i64(ledger_id),
                                           csilk_db_params_end()},
                err_buf,
                err_sz) != 0) {
            csilk_json_free(rows);
            return -1;
        }
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_user_purge_transfer_ledger_data(csilk_db_pool_t* pool,
                                   int64_t          ledger_id,
                                   int64_t          from_uid,
                                   const char*      from_username,
                                   int64_t          to_uid,
                                   bool             only_cross_referenced_root_entities,
                                   char*            err_buf,
                                   size_t           err_sz)
{
    if (!pool || ledger_id <= 0 || from_uid <= 0 || to_uid <= 0 || from_uid == to_uid) {
        snprintf(err_buf, err_sz, "账本过户参数无效");
        return -1;
    }

    const csilk_db_param_t ls_p = db_param_i64(ledger_id);
    const csilk_db_param_t fus_p = db_param_i64(from_uid);
    const csilk_db_param_t tus_p = db_param_i64(to_uid);

    if (only_cross_referenced_root_entities) {
        /* 必须先过户被他人引用的成员资产，再过户其依赖的 accounts 与 categories */
        if (mf_user_purge_exec_checked(
                pool,
                "transfer cross-referenced member assets",
                "UPDATE assets SET user_id = ? "
                "WHERE ledger_id = ? AND user_id = ? AND ("
                "  EXISTS (SELECT 1 FROM transactions t WHERE t.user_id != ? AND (t.asset_id = "
                "assets.id OR t.linked_asset_id = assets.id)) "
                "  OR EXISTS (SELECT 1 FROM daily_expenses e WHERE e.user_id != ? AND e.asset_id = "
                "assets.id) "
                "  OR EXISTS (SELECT 1 FROM dca_plans d WHERE d.user_id != ? AND "
                "(d.target_asset_id = assets.id OR d.funding_asset_id = assets.id)) "
                "  OR EXISTS (SELECT 1 FROM cashflow_schedules c WHERE c.user_id != ? AND "
                "(c.source_asset_id = assets.id OR c.target_asset_id = assets.id)) "
                "  OR EXISTS (SELECT 1 FROM recurring_bills rb WHERE rb.user_id != ? AND "
                "(rb.funding_asset_id = assets.id OR rb.liability_asset_id = assets.id)) "
                "  OR EXISTS (SELECT 1 FROM transfers tr WHERE tr.user_id != ? AND "
                "(tr.from_asset_id = assets.id OR tr.to_asset_id = assets.id))"
                ")",
                (const csilk_db_param_t[]){tus_p,
                                           ls_p,
                                           fus_p,
                                           fus_p,
                                           fus_p,
                                           fus_p,
                                           fus_p,
                                           fus_p,
                                           fus_p,
                                           csilk_db_params_end()},
                err_buf,
                err_sz) != 0 ||
            transfer_accounts_in_ledger(
                pool, ledger_id, from_uid, from_username, to_uid, true, err_buf, err_sz) != 0 ||
            mf_user_purge_transfer_categories(
                pool, ledger_id, from_uid, to_uid, true, err_buf, err_sz) != 0) {
            return -1;
        }
        return 0;
    }

    if (mf_user_purge_transfer_categories(
            pool, ledger_id, from_uid, to_uid, false, err_buf, err_sz) != 0 ||
        transfer_accounts_in_ledger(
            pool, ledger_id, from_uid, from_username, to_uid, false, err_buf, err_sz) != 0) {
        return -1;
    }

    /* 完整共享账本过户：保留账本内全部目标用户资产、交易、消费、标签、预算与状态 */
    if (transfer_tags_for_ledger_expenses(pool, ledger_id, from_uid, to_uid, err_buf, err_sz) !=
        0) {
        return -1;
    }

    /* 先搜集账本内全部资产 ID，覆盖目标用户在其他成员资产上的余额日志/持仓/快照 */
    int64_t* asset_ids = NULL;
    size_t   asset_cnt = 0;
    if (query_id_str_list(pool,
                          "SELECT id FROM assets WHERE ledger_id = ?",
                          (const csilk_db_param_t[]){ls_p, csilk_db_params_end()},
                          &asset_ids,
                          &asset_cnt) != 0) {
        snprintf(err_buf, err_sz, "查询待过户资产列表失败");
        return -1;
    }

    for (size_t i = 0; i < asset_cnt; i++) {
        const csilk_db_param_t aid_p = db_param_i64(asset_ids[i]);
        const char*            asset_sub_sqls[] = {
            "UPDATE asset_balance_logs SET user_id = ? WHERE asset_id = ? AND user_id = ?",
            "UPDATE transaction_lots SET user_id = ? WHERE asset_id = ? AND user_id = ?",
            NULL};
        for (int j = 0; asset_sub_sqls[j]; j++) {
            if (mf_user_purge_exec_checked(
                    pool,
                    "transfer asset sub-table owner",
                    asset_sub_sqls[j],
                    (const csilk_db_param_t[]){tus_p, aid_p, fus_p, csilk_db_params_end()},
                    err_buf,
                    err_sz) != 0) {
                free(asset_ids);
                return -1;
            }
        }
        /* ledger_snapshots 有 UNIQUE(user_id, asset_id, snapshot_date) */
        if (mf_user_purge_exec_checked(
                pool,
                "dedup snapshot before transfer",
                "DELETE FROM ledger_snapshots WHERE asset_id = ? AND user_id = ? AND EXISTS ("
                "SELECT 1 FROM ledger_snapshots s2 WHERE s2.asset_id = ledger_snapshots.asset_id "
                "AND s2.snapshot_date = ledger_snapshots.snapshot_date AND s2.user_id = ?)",
                (const csilk_db_param_t[]){aid_p, fus_p, tus_p, csilk_db_params_end()},
                err_buf,
                err_sz) != 0 ||
            mf_user_purge_exec_checked(
                pool,
                "transfer ledger_snapshots owner",
                "UPDATE ledger_snapshots SET user_id = ? WHERE asset_id = ? AND user_id = ?",
                (const csilk_db_param_t[]){tus_p, aid_p, fus_p, csilk_db_params_end()},
                err_buf,
                err_sz) != 0) {
            free(asset_ids);
            return -1;
        }
    }
    free(asset_ids);

    /* 兜底转移因 buy_tx_id 绑定在当前账本内交易上的持仓批与 dca_executions */
    if (mf_user_purge_exec_checked(
            pool,
            "transfer ledger tx transaction_lots owner",
            "UPDATE transaction_lots SET user_id = ? WHERE user_id = ? AND buy_tx_id IN ("
            "SELECT id FROM transactions WHERE ledger_id = ?)",
            (const csilk_db_param_t[]){tus_p, fus_p, ls_p, csilk_db_params_end()},
            err_buf,
            err_sz) != 0 ||
        mf_user_purge_exec_checked(
            pool,
            "transfer dca_executions owner",
            "UPDATE dca_executions SET user_id = ? WHERE user_id = ? AND ("
            "plan_id IN (SELECT id FROM dca_plans WHERE ledger_id = ?) OR "
            "transaction_id IN (SELECT id FROM transactions WHERE ledger_id = ?))",
            (const csilk_db_param_t[]){tus_p, fus_p, ls_p, ls_p, csilk_db_params_end()},
            err_buf,
            err_sz) != 0 ||
        mf_user_purge_exec_checked(
            pool,
            "transfer recurring_bill_occurrences owner",
            "UPDATE recurring_bill_occurrences SET user_id = ? WHERE user_id = ? AND "
            "bill_id IN (SELECT id FROM recurring_bills WHERE ledger_id = ?)",
            (const csilk_db_param_t[]){tus_p, fus_p, ls_p, csilk_db_params_end()},
            err_buf,
            err_sz) != 0) {
        return -1;
    }

    const char* ledger_updates[] = {
        "UPDATE dca_plans SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE cashflow_schedules SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE recurring_bills SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE transfers SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE transactions SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE daily_expenses SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE assets SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE async_tasks SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        NULL};
    for (int i = 0; ledger_updates[i]; i++) {
        if (mf_user_purge_exec_checked(
                pool,
                "transfer ledger-scoped records",
                ledger_updates[i],
                (const csilk_db_param_t[]){tus_p, ls_p, fus_p, csilk_db_params_end()},
                err_buf,
                err_sz) != 0) {
            return -1;
        }
    }

    /* 有唯一约束的账本级状态表先删冲突再过户 */
    const char* dedup_and_transfer[][2] = {
        {"DELETE FROM budgets WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM budgets b2 WHERE b2.ledger_id = budgets.ledger_id AND "
         "b2.category_id = budgets.category_id AND b2.user_id = ?)",                   "UPDATE budgets SET user_id = ? WHERE ledger_id = ? AND user_id = ?"              },
        {"DELETE FROM category_seed_state WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM category_seed_state c2 WHERE c2.ledger_id = category_seed_state.ledger_id "
         "AND c2.user_id = ?)",                                                        "UPDATE category_seed_state SET user_id = ? WHERE ledger_id = ? AND user_id = ?"  },
        {"DELETE FROM ai_news_reports WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_news_reports r2 WHERE r2.ledger_id = ai_news_reports.ledger_id AND "
         "r2.report_date = ai_news_reports.report_date AND r2.user_id = ?)",           "UPDATE ai_news_reports SET user_id = ? WHERE ledger_id = ? AND user_id = ?"      },
        {"DELETE FROM ai_insight_dismissals WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_insight_dismissals d2 WHERE d2.ledger_id = "
         "ai_insight_dismissals.ledger_id "
         "AND d2.fingerprint = ai_insight_dismissals.fingerprint AND d2.user_id = ?)", "UPDATE ai_insight_dismissals SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {"DELETE FROM ai_insight_push_prefs WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_insight_push_prefs p2 WHERE p2.ledger_id = "
         "ai_insight_push_prefs.ledger_id "
         "AND p2.user_id = ?)",                                                        "UPDATE ai_insight_push_prefs SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {"DELETE FROM ai_user_memories WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_user_memories m2 WHERE m2.ledger_id = ai_user_memories.ledger_id AND "
         "m2.memory_key = ai_user_memories.memory_key AND m2.user_id = ?)",            "UPDATE ai_user_memories SET user_id = ? WHERE ledger_id = ? AND user_id = ?"     },
        {NULL,                                                                                  NULL                                                                              }
    };
    for (int i = 0; dedup_and_transfer[i][0]; i++) {
        if (mf_user_purge_exec_checked(
                pool,
                "dedup ledger unique state",
                dedup_and_transfer[i][0],
                (const csilk_db_param_t[]){ls_p, fus_p, tus_p, csilk_db_params_end()},
                err_buf,
                err_sz) != 0 ||
            mf_user_purge_exec_checked(
                pool,
                "transfer ledger unique state",
                dedup_and_transfer[i][1],
                (const csilk_db_param_t[]){tus_p, ls_p, fus_p, csilk_db_params_end()},
                err_buf,
                err_sz) != 0) {
            return -1;
        }
    }

    return 0;
}
