/**
 * @file usecases.c
 * @brief 日常收支用例编排实现 (Application Daily Expense Use Cases)
 */

#include "application/daily_expense/usecases.h"
#include "domain/daily_expense/rules.h"
#include "domain/daily_expense/repository.h"
#include "infrastructure/repositories/daily_expense_repo_impl.h"
#include "infrastructure/repositories/category_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "application/account/usecases.h"
#include "application/insight/usecases.h"
#include "common/balance.h"
#include "core/financial/money.h"
#include "core/financial/currency.h"
#include "core/ledger/ledger_engine.h"
#include "services/market/exchange_rate_service.h"
#include "common/db.h"
#include "common/response.h"
#include <stdio.h>
#include <string.h>

/* ===== Internal helpers ===== */

/* Asset existence pre-check inside an open transaction: rolls back and reports
 * 1002 on missing asset. Unifies SQLite/PostgreSQL behavior — PG enforces the
 * daily_expenses.asset_id FK at write time (500), while SQLite lets the write
 * through and fails later in apply_balance (1002). */
static int
check_asset_exists(csilk_db_pool_t*                           pool,
                   int64_t                         user_id,
                   int64_t                         asset_id,
                   daily_expense_usecase_result_t* out_res)
{
    if (asset_exists(pool, user_id, asset_id)) {
        return 0;
    }
    out_res->code = 1002;
    snprintf(out_res->message, sizeof(out_res->message), "资产无效");
    return -1;
}

static int
apply_balance_m(csilk_db_pool_t*       pool,
                int64_t     user_id,
                int64_t     asset_id,
                money_t     amt_m,
                const char* type,
                int64_t     expense_id,
                const char* note,
                const char* expense_date)
{
    int is_income = (strcmp(type, "income") == 0);
    return ledger_apply_expense_dated(
        pool, user_id, asset_id, amt_m, is_income, expense_id, note, expense_date);
}

static int
reverse_balance(csilk_db_pool_t*       pool,
                int64_t     user_id,
                int64_t     asset_id,
                double      amount,
                const char* currency,
                const char* type,
                int64_t     expense_id,
                const char* note,
                const char* expense_date)
{
    int        is_income = (strcmp(type, "income") == 0);
    currency_t cur = currency_from_str(currency);
    money_t    amt_m;
    money_from_double(amount, cur, &amt_m);
    return ledger_reverse_expense_dated(
        pool, user_id, asset_id, amt_m, is_income, expense_id, note, expense_date);
}

static int
process_tags(csilk_db_pool_t* pool, int64_t user_id, int64_t expense_id, const csilk_json_t* tags)
{
    if (!tags || !csilk_json_is_array(tags)) {
        return 0;
    }
    size_t n = csilk_json_array_size(tags);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* tag_obj = csilk_json_array_get(tags, i);
        int64_t             tag_id = db_get_int(tag_obj, "id");
        const char*         name = csilk_json_get_string(tag_obj, "name");
        const char*         color = csilk_json_get_string(tag_obj, "color");

        int64_t tid = mf_daily_expense_repo_get_or_create_tag(pool, user_id, tag_id, name, color);
        if (tid <= 0) {
            continue;
        }
        if (mf_daily_expense_repo_tag_insert(pool, expense_id, tid) != 0) {
            return -1;
        }
    }
    return 0;
}

/* ===== Use case implementations ===== */

int
daily_expense_usecase_create(csilk_db_pool_t*                             pool,
                             const create_daily_expense_cmd_t* cmd,
                             const csilk_json_t*               tags,
                             daily_expense_usecase_result_t*   out_res)
{
    const char* cur = cmd->currency && cmd->currency[0] ? cmd->currency : "CNY";
    currency_t  cur_t = currency_from_str(cur);
    money_t     amt_m = money_zero(cur_t);
    mf_parse_money_str(cmd->amount_str, cur_t, &amt_m);

    if (!mf_daily_expense_rule_validate_required(cmd->category_id,
                                                 cmd->asset_id,
                                                 cmd->expense_type,
                                                 money_is_positive(amt_m) ? 1.0 : 0.0,
                                                 cmd->expense_date)) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "asset_id、category_id、expense_type、amount、expense_date 为必填");
        return -1;
    }

    if (!mf_daily_expense_rule_validate_type(cmd->expense_type)) {
        out_res->code = 1002;
        snprintf(
            out_res->message, sizeof(out_res->message), "expense_type 必须为 income 或 expense");
        return -1;
    }

    if (cmd->category_id > 0 &&
        mf_category_repo_exists(pool, cmd->user_id, cmd->ledger_id, cmd->category_id) <= 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "分类不存在或无权访问");
        return -1;
    }

    if (check_asset_exists(pool, cmd->user_id, cmd->asset_id, out_res) != 0) {
        return -1;
    }

    int64_t acct_lid = 0, acct_id = 0;
    asset_get_ledger_and_account(pool, cmd->asset_id, &acct_lid, &acct_id);
    if (cmd->ledger_id > 0 && acct_lid > 0 && acct_lid != cmd->ledger_id) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 不能跨账本关联资产");
        return -1;
    }
    if (acct_id > 0 || acct_lid > 0) {
        int64_t chk_lid = acct_lid > 0 ? acct_lid : cmd->ledger_id;
        int     perm_chk = account_usecase_check_permission(
            pool, chk_lid, cmd->user_id, acct_id, MF_ACCOUNT_ACTION_WRITE_TX);
        if (perm_chk != 0) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无记账权限");
            return -1;
        }
    }

    char        idem_buf[128] = {0};
    const char* idem_key = NULL;
    if (cmd->idempotency_key && cmd->idempotency_key[0]) {
        if (strlen(cmd->idempotency_key) >= sizeof(idem_buf)) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "Idempotency-Key 过长");
            return -1;
        }
        snprintf(idem_buf, sizeof(idem_buf), "%s", cmd->idempotency_key);
        idem_key = idem_buf;
        int64_t existing_id =
            mf_daily_expense_repo_find_id_by_idempotency_key(pool, cmd->user_id, idem_key);
        if (existing_id > 0) {
            out_res->code = 0;
            out_res->id = existing_id;
            snprintf(out_res->message, sizeof(out_res->message), "OK");
            return 0;
        }
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_expense_create", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    char amt_str[64];
    money_to_string(amt_m, amt_str, sizeof(amt_str));

    int64_t expense_id = mf_daily_expense_repo_insert_str_key(pool,
                                                              cmd->user_id,
                                                              cmd->ledger_id,
                                                              cmd->category_id,
                                                              cmd->asset_id,
                                                              cmd->expense_type,
                                                              amt_str,
                                                              cmd->currency,
                                                              cmd->expense_date,
                                                              cmd->note,
                                                              idem_key);
    if (expense_id <= 0) {
        db_tx_scope_rollback(pool, &scope);
        if (idem_key) {
            int64_t existing_id =
                mf_daily_expense_repo_find_id_by_idempotency_key(pool, cmd->user_id, idem_key);
            if (existing_id > 0) {
                out_res->code = 0;
                out_res->id = existing_id;
                snprintf(out_res->message, sizeof(out_res->message), "OK");
                return 0;
            }
        }
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "创建失败");
        return -1;
    }

    if (apply_balance_m(pool,
                        cmd->user_id,
                        cmd->asset_id,
                        amt_m,
                        cmd->expense_type,
                        expense_id,
                        cmd->note,
                        cmd->expense_date) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "资产无效");
        return -1;
    }

    if (process_tags(pool, cmd->user_id, expense_id, tags) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "创建失败");
        return -1;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }
    if (cmd->expense_type && strcmp(cmd->expense_type, "expense") == 0) {
        (void)insight_usecase_notify_realtime(pool, cmd->user_id, cmd->ledger_id, NULL, NULL);
    }
    out_res->id = expense_id;
    out_res->code = 0;
    return 0;
}

int
daily_expense_usecase_update(csilk_db_pool_t*                             pool,
                             const update_daily_expense_cmd_t* cmd,
                             const csilk_json_t*               tags,
                             daily_expense_usecase_result_t*   out_res)
{
    const char* cur = cmd->currency && cmd->currency[0] ? cmd->currency : "CNY";
    currency_t  cur_t = currency_from_str(cur);
    money_t     amt_m = money_zero(cur_t);
    mf_parse_money_str(cmd->amount_str, cur_t, &amt_m);

    if (!mf_daily_expense_rule_validate_required(cmd->category_id,
                                                 cmd->asset_id,
                                                 cmd->expense_type,
                                                 money_is_positive(amt_m) ? 1.0 : 0.0,
                                                 cmd->expense_date)) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "asset_id、category_id、expense_type、amount、expense_date 为必填");
        return -1;
    }

    if (!mf_daily_expense_rule_validate_type(cmd->expense_type)) {
        out_res->code = 1002;
        snprintf(
            out_res->message, sizeof(out_res->message), "expense_type 必须为 income 或 expense");
        return -1;
    }

    /* Check existence */
    if (mf_daily_expense_repo_exists(pool, cmd->user_id, cmd->ledger_id, cmd->id) != 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "记录不存在");
        return -1;
    }

    /* Get old snapshot for balance rollback */
    mf_daily_expense_snapshot_t old = {0};
    if (mf_daily_expense_repo_get_snapshot(pool, cmd->user_id, cmd->ledger_id, cmd->id, &old) !=
        0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询失败");
        return -1;
    }

    if (cmd->category_id > 0 &&
        mf_category_repo_exists(pool, cmd->user_id, cmd->ledger_id, cmd->category_id) <= 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "分类不存在或无权访问");
        return -1;
    }

    if (check_asset_exists(pool, cmd->user_id, cmd->asset_id, out_res) != 0) {
        return -1;
    }

    int64_t acct_lid = 0, acct_id = 0;
    asset_get_ledger_and_account(pool, cmd->asset_id, &acct_lid, &acct_id);
    if (cmd->ledger_id > 0 && acct_lid > 0 && acct_lid != cmd->ledger_id) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 不能跨账本关联资产");
        return -1;
    }
    if (acct_id > 0 || acct_lid > 0) {
        int64_t chk_lid = acct_lid > 0 ? acct_lid : cmd->ledger_id;
        int     perm_chk = account_usecase_check_permission(
            pool, chk_lid, cmd->user_id, acct_id, MF_ACCOUNT_ACTION_WRITE_TX);
        if (perm_chk != 0) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无记账权限");
            return -1;
        }
    }

    if (old.asset_id > 0 && old.asset_id != cmd->asset_id) {
        int64_t old_lid = 0, old_acct_id = 0;
        asset_get_ledger_and_account(pool, old.asset_id, &old_lid, &old_acct_id);
        if (old_acct_id > 0 || old_lid > 0) {
            int64_t chk_lid = old_lid > 0 ? old_lid : cmd->ledger_id;
            if (account_usecase_check_permission(
                    pool, chk_lid, cmd->user_id, old_acct_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                out_res->code = 1004;
                snprintf(
                    out_res->message, sizeof(out_res->message), "Forbidden: 原关联账户无记账权限");
                return -1;
            }
        }
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_expense_update", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    /* 1. Reverse old balance */
    if (reverse_balance(pool,
                        cmd->user_id,
                        old.asset_id,
                        old.amount,
                        old.currency,
                        old.expense_type,
                        cmd->id,
                        old.note,
                        old.expense_date) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "回滚旧收支失败");
        return -1;
    }

    /* 2. Update record */
    char amt_str[64];
    money_to_string(amt_m, amt_str, sizeof(amt_str));
    if (mf_daily_expense_repo_update_str(pool,
                                         cmd->user_id,
                                         cmd->ledger_id,
                                         cmd->id,
                                         cmd->category_id,
                                         cmd->asset_id,
                                         cmd->expense_type,
                                         amt_str,
                                         cur,
                                         cmd->expense_date,
                                         cmd->note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "更新失败");
        return -1;
    }

    /* 3. Apply new balance */
    if (apply_balance_m(pool,
                        cmd->user_id,
                        cmd->asset_id,
                        amt_m,
                        cmd->expense_type,
                        cmd->id,
                        cmd->note,
                        cmd->expense_date) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "资产无效");
        return -1;
    }

    /* 4. Rebind tags (only if tags parameter was provided) */
    if (tags) {
        mf_daily_expense_repo_tag_delete_all(pool, cmd->id);
        if (process_tags(pool, cmd->user_id, cmd->id, tags) != 0) {
            db_tx_scope_rollback(pool, &scope);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "更新失败");
            return -1;
        }
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }
    out_res->code = 0;
    return 0;
}

int
daily_expense_usecase_delete(csilk_db_pool_t*                           pool,
                             int64_t                         user_id,
                             int64_t                         ledger_id,
                             int64_t                         id,
                             daily_expense_usecase_result_t* out_res)
{
    /* Get snapshot for balance rollback */
    mf_daily_expense_snapshot_t old = {0};
    if (mf_daily_expense_repo_get_snapshot(pool, user_id, ledger_id, id, &old) != 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "记录不存在");
        return -1;
    }

    if (old.asset_id > 0) {
        int64_t old_lid = 0, old_acct_id = 0;
        asset_get_ledger_and_account(pool, old.asset_id, &old_lid, &old_acct_id);
        if (old_acct_id > 0 || old_lid > 0) {
            int64_t chk_lid = old_lid > 0 ? old_lid : ledger_id;
            if (account_usecase_check_permission(
                    pool, chk_lid, user_id, old_acct_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                out_res->code = 1004;
                snprintf(
                    out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无记账权限");
                return -1;
            }
        }
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_expense_delete", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    /* 1. Delete tags */
    mf_daily_expense_repo_tag_delete_all(pool, id);

    /* 2. Reverse balance */
    if (reverse_balance(pool,
                        user_id,
                        old.asset_id,
                        old.amount,
                        old.currency,
                        old.expense_type,
                        id,
                        old.note,
                        old.expense_date) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "删除失败");
        return -1;
    }

    /* 3. Delete record */
    if (mf_daily_expense_repo_delete(pool, user_id, ledger_id, id) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "删除失败");
        return -1;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }
    out_res->code = 0;
    return 0;
}
