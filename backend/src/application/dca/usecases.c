/**
 * @file usecases.c
 * @brief 定投计划用例编排实现 (Application DCA Use Cases)
 */

#include "application/dca/usecases.h"
#include "application/account/usecases.h"
#include "domain/dca/rules.h"
#include "domain/dca/repository.h"
#include "infrastructure/repositories/dca_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "core/ledger/ledger_engine.h"
#include "common/db.h"
#include "common/response.h"
#include <stdio.h>
#include <string.h>

/* ===== Internal helpers ===== */

/**
 * @brief 向 JSON 对象添加收益率和止盈状态
 */
static void
add_profit_fields(csilk_json_t* item)
{
    double target_curr_val = db_get_num(item, "target_current_value");
    double total_invested = db_get_num(item, "total_invested_amount");
    double target_profit_rate = db_get_num(item, "target_profit_rate");

    double profit_rate = mf_dca_rule_calc_profit_rate(target_curr_val, total_invested);
    bool   profit_target_reached = mf_dca_rule_check_profit_target(profit_rate, target_profit_rate);

    csilk_json_add_number(item, "profit_rate", profit_rate);
    csilk_json_add_bool(item, "profit_target_reached", profit_target_reached);
}

/* ===== Use case implementations ===== */

csilk_json_t*
dca_usecase_list_plans(void*       pool,
                       int64_t     user_id,
                       int64_t     ledger_id,
                       int64_t     page,
                       int64_t     page_size,
                       const char* status,
                       int64_t*    out_total)
{
    csilk_json_t* list =
        mf_dca_repo_plan_list(pool, user_id, ledger_id, page, page_size, status, out_total);
    if (!list) {
        return csilk_json_array();
    }

    size_t count = csilk_json_array_size(list);
    for (size_t i = 0; i < count; i++) {
        add_profit_fields(csilk_json_array_get(list, i));
    }
    return list;
}

csilk_json_t*
dca_usecase_plan_summary(void* pool, int64_t user_id, int64_t ledger_id)
{
    return mf_dca_repo_plan_summary(pool, user_id, ledger_id);
}

csilk_json_t*
dca_usecase_get_plan(
    void* pool, int64_t user_id, int64_t ledger_id, int64_t id, dca_usecase_result_t* out_res)
{
    csilk_json_t* res = mf_dca_repo_plan_get(pool, user_id, ledger_id, id);
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "Plan not found");
        return NULL;
    }

    add_profit_fields(csilk_json_array_get(res, 0));
    return res;
}

static int
dca_validate_asset_perm(void*                 pool,
                        int64_t               user_id,
                        int64_t               req_ledger_id,
                        int64_t               asset_id,
                        dca_usecase_result_t* out_res,
                        int64_t*              out_asset_ledger_id)
{
    if (out_asset_ledger_id) {
        *out_asset_ledger_id = 0;
    }
    if (asset_id <= 0) {
        return 0;
    }
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    if (!asset_exists(db_pool, user_id, asset_id)) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "关联资产不存在");
        return -1;
    }
    int64_t alid = 0, aaid = 0;
    if (asset_get_ledger_and_account(db_pool, asset_id, &alid, &aaid) == 0) {
        if (out_asset_ledger_id) {
            *out_asset_ledger_id = alid;
        }
        if (alid > 0 && req_ledger_id > 0 && alid != req_ledger_id) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 不支持跨账本操作");
            return -1;
        }
        if (alid > 0 || req_ledger_id > 0 || aaid > 0) {
            int64_t chk_lid = alid > 0 ? alid : req_ledger_id;
            if (account_usecase_check_permission(
                    pool, chk_lid, user_id, aaid, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                out_res->code = 1004;
                snprintf(
                    out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无记账权限");
                return -1;
            }
        }
    }
    return 0;
}

int64_t
dca_usecase_create_plan(void* pool, const create_dca_plan_cmd_t* cmd, dca_usecase_result_t* out_res)
{
    decimal_t amt_dec = decimal_zero();
    mf_parse_decimal_str_or_double(cmd->amount_str, cmd->amount, 4, &amt_dec);
    if (!mf_dca_rule_validate_plan_required(cmd->target_asset_id,
                                            cmd->funding_asset_id,
                                            cmd->name,
                                            decimal_is_positive(amt_dec) ? 1.0 : 0.0) ||
        !decimal_is_positive(amt_dec)) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "Missing required plan fields (target_asset_id, funding_asset_id, name, amount)");
        return -1;
    }

    int64_t t_lid = 0, f_lid = 0;
    if (dca_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, cmd->target_asset_id, out_res, &t_lid) != 0 ||
        dca_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, cmd->funding_asset_id, out_res, &f_lid) != 0) {
        return -1;
    }
    if (t_lid > 0 && f_lid > 0 && t_lid != f_lid) {
        out_res->code = 1004;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "Forbidden: 目标资产与资金账户必须属于同一账本");
        return -1;
    }

    mf_dca_plan_t plan = {0};
    plan.user_id = cmd->user_id;
    plan.ledger_id = (cmd->ledger_id > 0) ? cmd->ledger_id : (t_lid > 0 ? t_lid : f_lid);
    plan.target_asset_id = cmd->target_asset_id;
    plan.funding_asset_id = cmd->funding_asset_id;
    strncpy(plan.name, cmd->name, sizeof(plan.name) - 1);
    if (cmd->frequency) {
        strncpy(plan.frequency, cmd->frequency, sizeof(plan.frequency) - 1);
    }
    plan.day_of_period = cmd->day_of_period;
    decimal_t tpr_dec = decimal_zero();
    decimal_t tta_dec = decimal_zero();
    mf_parse_decimal_str_or_double(
        cmd->target_profit_rate_str, cmd->target_profit_rate, 6, &tpr_dec);
    mf_parse_decimal_str_or_double(
        cmd->target_total_amount_str, cmd->target_total_amount, 4, &tta_dec);
    decimal_to_string(amt_dec, plan.amount_str, sizeof(plan.amount_str));
    decimal_to_string(tpr_dec, plan.target_profit_rate_str, sizeof(plan.target_profit_rate_str));
    decimal_to_string(tta_dec, plan.target_total_amount_str, sizeof(plan.target_total_amount_str));
    plan.amount = decimal_to_double(amt_dec);
    plan.target_profit_rate = decimal_to_double(tpr_dec);
    plan.target_total_amount = decimal_to_double(tta_dec);
    plan.target_total_periods = cmd->target_total_periods;
    if (cmd->note) {
        strncpy(plan.note, cmd->note, sizeof(plan.note) - 1);
    }

    int64_t id = mf_dca_repo_plan_create(pool, cmd->user_id, &plan);
    if (id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Failed to create DCA plan");
    }
    return id;
}

static int
dca_validate_existing_plan_write_perm(
    void* pool, int64_t user_id, int64_t ledger_id, int64_t plan_id, dca_usecase_result_t* out_res)
{
    csilk_json_t* plan_arr = mf_dca_repo_plan_get(pool, user_id, ledger_id, plan_id);
    if (!plan_arr || csilk_json_array_size(plan_arr) == 0) {
        if (plan_arr) {
            csilk_json_free(plan_arr);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "Plan not found");
        return -1;
    }
    csilk_json_t* row = csilk_json_array_get(plan_arr, 0);
    int64_t       old_target = (int64_t)db_get_int(row, "target_asset_id");
    int64_t       old_funding = (int64_t)db_get_int(row, "funding_asset_id");
    int           rc = 0;
    if (dca_validate_asset_perm(pool, user_id, ledger_id, old_target, out_res, NULL) != 0 ||
        dca_validate_asset_perm(pool, user_id, ledger_id, old_funding, out_res, NULL) != 0) {
        rc = -1;
    }
    csilk_json_free(plan_arr);
    return rc;
}

int
dca_usecase_update_plan(void* pool, const update_dca_plan_cmd_t* cmd, dca_usecase_result_t* out_res)
{
    if (dca_validate_existing_plan_write_perm(
            pool, cmd->user_id, cmd->ledger_id, cmd->id, out_res) != 0) {
        return -1;
    }

    int64_t t_lid = 0, f_lid = 0;
    if (dca_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, cmd->target_asset_id, out_res, &t_lid) != 0 ||
        dca_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, cmd->funding_asset_id, out_res, &f_lid) != 0) {
        return -1;
    }
    if (t_lid > 0 && f_lid > 0 && t_lid != f_lid) {
        out_res->code = 1004;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "Forbidden: 目标资产与资金账户必须属于同一账本");
        return -1;
    }

    mf_dca_plan_t plan = {0};
    plan.ledger_id = (cmd->ledger_id > 0) ? cmd->ledger_id : (t_lid > 0 ? t_lid : f_lid);
    plan.target_asset_id = cmd->target_asset_id;
    plan.funding_asset_id = cmd->funding_asset_id;
    if (cmd->name) {
        strncpy(plan.name, cmd->name, sizeof(plan.name) - 1);
    }
    if (cmd->frequency) {
        strncpy(plan.frequency, cmd->frequency, sizeof(plan.frequency) - 1);
    }
    plan.day_of_period = cmd->day_of_period;
    decimal_t amt_dec = decimal_zero();
    decimal_t tpr_dec = decimal_zero();
    decimal_t tta_dec = decimal_zero();
    mf_parse_decimal_str_or_double(cmd->amount_str, cmd->amount, 4, &amt_dec);
    mf_parse_decimal_str_or_double(
        cmd->target_profit_rate_str, cmd->target_profit_rate, 6, &tpr_dec);
    mf_parse_decimal_str_or_double(
        cmd->target_total_amount_str, cmd->target_total_amount, 4, &tta_dec);
    decimal_to_string(amt_dec, plan.amount_str, sizeof(plan.amount_str));
    decimal_to_string(tpr_dec, plan.target_profit_rate_str, sizeof(plan.target_profit_rate_str));
    decimal_to_string(tta_dec, plan.target_total_amount_str, sizeof(plan.target_total_amount_str));
    plan.amount = decimal_to_double(amt_dec);
    plan.target_profit_rate = decimal_to_double(tpr_dec);
    plan.target_total_amount = decimal_to_double(tta_dec);
    plan.target_total_periods = cmd->target_total_periods;
    if (cmd->note) {
        strncpy(plan.note, cmd->note, sizeof(plan.note) - 1);
    }

    int rc = mf_dca_repo_plan_update(pool, cmd->user_id, cmd->ledger_id, cmd->id, &plan);
    if (rc != 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Failed to update DCA plan");
    }
    return rc;
}

int
dca_usecase_set_plan_status(void*                 pool,
                            int64_t               user_id,
                            int64_t               ledger_id,
                            int64_t               id,
                            const char*           status,
                            dca_usecase_result_t* out_res)
{
    if (!mf_dca_rule_validate_status(status)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Invalid status");
        return -1;
    }

    if (dca_validate_existing_plan_write_perm(pool, user_id, ledger_id, id, out_res) != 0) {
        return -1;
    }

    int rc = mf_dca_repo_plan_set_status(pool, user_id, ledger_id, id, status);
    if (rc != 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Failed to set DCA plan status");
    }
    return rc;
}

int
dca_usecase_delete_plan(
    void* pool, int64_t user_id, int64_t ledger_id, int64_t id, dca_usecase_result_t* out_res)
{
    if (dca_validate_existing_plan_write_perm(pool, user_id, ledger_id, id, out_res) != 0) {
        return -1;
    }

    int rc = mf_dca_repo_plan_delete(pool, user_id, ledger_id, id);
    if (rc != 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Failed to delete DCA plan");
    }
    return rc;
}

csilk_json_t*
dca_usecase_list_executions(void* pool, int64_t user_id, int64_t ledger_id, int64_t plan_id)
{
    csilk_json_t* list = mf_dca_repo_execution_list_by_plan(pool, user_id, ledger_id, plan_id);
    return list ? list : csilk_json_array();
}

csilk_json_t*
dca_usecase_list_pending(void* pool, int64_t user_id, int64_t ledger_id)
{
    csilk_json_t* list = mf_dca_repo_execution_list_pending(pool, user_id, ledger_id);
    return list ? list : csilk_json_array();
}

int
dca_usecase_confirm_execution(void*                              pool,
                              const confirm_dca_execution_cmd_t* cmd,
                              dca_confirm_result_t*              out_res)
{
    csilk_json_t* exec_arr =
        mf_dca_repo_execution_get(pool, cmd->user_id, cmd->ledger_id, cmd->exec_id);
    if (!exec_arr || csilk_json_array_size(exec_arr) == 0) {
        if (exec_arr) {
            csilk_json_free(exec_arr);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "Execution not found");
        return -1;
    }

    csilk_json_t* exec = csilk_json_array_get(exec_arr, 0);
    const char*   status = csilk_json_get_string(exec, "status");
    if (status && strcmp(status, "pending") != 0) {
        csilk_json_free(exec_arr);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Task is not in pending status");
        return -1;
    }

    int64_t target_asset_id = (int64_t)db_get_int(exec, "target_asset_id");
    int64_t funding_asset_id = (int64_t)db_get_int(exec, "funding_asset_id");
    int64_t exec_lid = (int64_t)db_get_int(exec, "ledger_id");
    int64_t t_lid = 0, f_lid = 0;
    {
        dca_usecase_result_t perm_res = {0};
        if (dca_validate_asset_perm(
                pool, cmd->user_id, cmd->ledger_id, target_asset_id, &perm_res, &t_lid) != 0 ||
            dca_validate_asset_perm(
                pool, cmd->user_id, cmd->ledger_id, funding_asset_id, &perm_res, &f_lid) != 0) {
            csilk_json_free(exec_arr);
            out_res->code = perm_res.code;
            snprintf(out_res->message, sizeof(out_res->message), "%s", perm_res.message);
            return -1;
        }
    }
    char cur_str[16] = "CNY";
    asset_get_currency(pool, target_asset_id, cur_str, sizeof(cur_str));
    currency_t target_cur = currency_from_str(cur_str);

    const char* period_date = csilk_json_get_string(exec, "period_date");
    money_t     planned_m = db_get_money(exec, "planned_amount", target_cur);
    price_t     target_nv_p = db_get_price(exec, "target_net_value", target_cur);

    /* Calculate quantity */
    money_t actual_m = planned_m;
    if (cmd->actual_amount_str && cmd->actual_amount_str[0]) {
        money_t parsed_m = money_zero(target_cur);
        if (money_from_string(cmd->actual_amount_str, target_cur, &parsed_m) != DECIMAL_OK ||
            !money_is_positive(parsed_m)) {
            csilk_json_free(exec_arr);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "定投金额必须大于 0");
            return -1;
        }
        actual_m = parsed_m;
    } else if (cmd->actual_amount < 0.0 || cmd->actual_amount > 0.0) {
        money_t parsed_m = money_zero(target_cur);
        if (money_from_double(cmd->actual_amount, target_cur, &parsed_m) != DECIMAL_OK ||
            !money_is_positive(parsed_m)) {
            csilk_json_free(exec_arr);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "定投金额必须大于 0");
            return -1;
        }
        actual_m = parsed_m;
    }
    if (!money_is_positive(actual_m)) {
        csilk_json_free(exec_arr);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "定投金额必须大于 0");
        return -1;
    }

    price_t price_p =
        decimal_is_positive(target_nv_p.unit_price) ? target_nv_p : price_zero(target_cur);
    if (cmd->executed_price_str && cmd->executed_price_str[0]) {
        price_t parsed_p = price_zero(target_cur);
        if (price_from_string(cmd->executed_price_str, target_cur, &parsed_p) != DECIMAL_OK ||
            !decimal_is_positive(parsed_p.unit_price)) {
            csilk_json_free(exec_arr);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "成交价格必须大于 0");
            return -1;
        }
        price_p = parsed_p;
    } else if (cmd->executed_price < 0.0 || cmd->executed_price > 0.0) {
        price_t parsed_p = price_zero(target_cur);
        if (price_from_double(cmd->executed_price, 8, target_cur, &parsed_p) != DECIMAL_OK ||
            !decimal_is_positive(parsed_p.unit_price)) {
            csilk_json_free(exec_arr);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "成交价格必须大于 0");
            return -1;
        }
        price_p = parsed_p;
    }
    if (!decimal_is_positive(price_p.unit_price)) {
        csilk_json_free(exec_arr);
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "缺少有效成交价格，请填写成交价格或先同步标的净值");
        return -1;
    }
    quantity_t qty_q;
    if (money_div_price(actual_m, price_p, 8, ROUND_HALF_UP, &qty_q) != DECIMAL_OK ||
        !quantity_is_positive(qty_q)) {
        csilk_json_free(exec_arr);
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "计算成交份额失败，请检查金额与成交价格");
        return -1;
    }
    double actual_amount = money_to_double(actual_m);
    double executed_price = price_to_double(price_p);
    double executed_quantity = quantity_to_double(qty_q);
    char   actual_amt_str[64], exec_price_str[64], exec_qty_str[64];
    money_to_string(actual_m, actual_amt_str, sizeof(actual_amt_str));
    price_to_string_fixed(price_p, 8, exec_price_str, sizeof(exec_price_str));
    quantity_to_string_fixed(qty_q, 8, exec_qty_str, sizeof(exec_qty_str));

    /* Execute Transaction within db_tx_scope block */
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_dca_scope", &scope) != 0) {
        csilk_json_free(exec_arr);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    char tx_date[32];
    snprintf(tx_date, sizeof(tx_date), "%s 09:30:00", period_date ? period_date : "2026-08-28");

    int64_t     eff_lid = (exec_lid > 0)
                              ? exec_lid
                              : (cmd->ledger_id > 0 ? cmd->ledger_id : (t_lid > 0 ? t_lid : f_lid));
    ledger_tx_t ltx = {.id = 0,
                       .user_id = cmd->user_id,
                       .ledger_id = eff_lid,
                       .asset_id = target_asset_id,
                       .linked_asset_id = funding_asset_id,
                       .category_id = 0,
                       .type = LEDGER_TX_BUY,
                       .type_str = "buy",
                       .amount = actual_m,
                       .price = price_p,
                       .quantity = qty_q,
                       .fee = money_zero(target_cur),
                       .tx_date = tx_date,
                       .note = "定投计划自动买入",
                       .parent_tx_id = 0};

    int apply_rc = ledger_apply_tx(pool, &ltx);
    if (apply_rc != 0) {
        db_tx_scope_rollback(pool, &scope);
        csilk_json_free(exec_arr);
        out_res->code = 1002;
        if (apply_rc == LEDGER_ERR_FX_UNAVAILABLE) {
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "币种 %s 缺少可用汇率，请先同步或维护该币种汇率",
                     currency_code(&target_cur));
        } else {
            snprintf(out_res->message, sizeof(out_res->message), "定投执行失败");
        }
        return -1;
    }

    int64_t tx_id = ltx.id;

    /* Update execution record */
    if (mf_dca_repo_execution_update_confirmed_str(
            pool, cmd->exec_id, actual_amt_str, exec_price_str, exec_qty_str, tx_id) != 0) {
        db_tx_scope_rollback(pool, &scope);
        csilk_json_free(exec_arr);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "更新定投执行状态失败");
        return -1;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        csilk_json_free(exec_arr);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }
    csilk_json_free(exec_arr);

    out_res->code = 0;
    out_res->transaction_id = tx_id;
    out_res->actual_amount = actual_amount;
    out_res->executed_price = executed_price;
    out_res->executed_quantity = executed_quantity;
    return 0;
}

int
dca_usecase_skip_execution(
    void* pool, int64_t user_id, int64_t ledger_id, int64_t exec_id, dca_usecase_result_t* out_res)
{
    csilk_json_t* exec_arr = mf_dca_repo_execution_get(pool, user_id, ledger_id, exec_id);
    if (!exec_arr || csilk_json_array_size(exec_arr) == 0) {
        if (exec_arr) {
            csilk_json_free(exec_arr);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "Execution not found");
        return -1;
    }
    csilk_json_t* exec = csilk_json_array_get(exec_arr, 0);
    int64_t       target_asset_id = (int64_t)db_get_int(exec, "target_asset_id");
    int64_t       funding_asset_id = (int64_t)db_get_int(exec, "funding_asset_id");
    if (dca_validate_asset_perm(pool, user_id, ledger_id, target_asset_id, out_res, NULL) != 0 ||
        dca_validate_asset_perm(pool, user_id, ledger_id, funding_asset_id, out_res, NULL) != 0) {
        csilk_json_free(exec_arr);
        return -1;
    }
    csilk_json_free(exec_arr);

    int rc = mf_dca_repo_execution_update_status(pool, user_id, ledger_id, exec_id, "skipped");
    if (rc != 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Failed to skip execution");
    }
    return rc;
}
