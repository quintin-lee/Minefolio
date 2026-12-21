#include "application/transaction/usecases.h"
#include "application/transaction/internal.h"
#include "domain/transaction/rules.h"
#include "domain/transaction/repository.h"
#include "core/ledger/ledger_engine.h"
#include "core/financial/currency.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "infrastructure/repositories/transfer_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "application/account/usecases.h"
#include "application/portfolio/usecases.h"
#include "services/market/exchange_rate_service.h"
#include "common/balance.h"
#include "common/tx_types.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
tx_internal_validate_buy_funding_balance(void*       pool,
                                         int64_t     user_id,
                                         const char* type,
                                         int64_t     linked_asset_id,
                                         money_t     amount,
                                         money_t     fee,
                                         const char* tx_date,
                                         bool        allow_overdraft,
                                         char*       err_buf,
                                         size_t      err_len)
{
    if (allow_overdraft || !pool || user_id <= 0 || !type || strcmp(type, "buy") != 0 ||
        linked_asset_id <= 0) {
        return 0;
    }

    csilk_json_t* rows = asset_get_raw((csilk_db_pool_t*)pool, user_id, linked_asset_id);
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 0;
    }

    const csilk_json_t* row = csilk_json_array_get(rows, 0);
    const char*         asset_type = csilk_json_get_string(row, "asset_type");
    if (balance_direction(asset_type) < 0) {
        csilk_json_free(rows);
        return 0;
    }

    const char* linked_name = csilk_json_get_string(row, "name");
    const char* linked_cur_str = csilk_json_get_string(row, "currency");
    currency_t  linked_cur =
        currency_from_str((linked_cur_str && linked_cur_str[0]) ? linked_cur_str : "CNY");
    money_t linked_bal = db_get_money(row, "current_value", linked_cur);

    money_t total_debit = amount;
    if (money_is_positive(fee)) {
        money_t sum_m;
        if (money_add(amount, fee, &sum_m) != DECIMAL_OK) {
            csilk_json_free(rows);
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "买入金额与手续费计算溢出");
            }
            return -1;
        }
        total_debit = sum_m;
    }

    decimal_t fx_dec = decimal_zero();
    if (exchange_rate_get_historical_or_latest_dec(
            (csilk_db_pool_t*)pool, total_debit.currency, tx_date, &fx_dec) != 0 ||
        !decimal_is_positive(fx_dec)) {
        csilk_json_free(rows);
        return 0;
    }

    money_t debit_linked;
    if (balance_convert_money_fx_checked(
            (csilk_db_pool_t*)pool, total_debit, linked_cur, fx_dec, tx_date, &debit_linked) != 0) {
        csilk_json_free(rows);
        return 0;
    }

    money_t balance_after;
    if (money_sub(linked_bal, debit_linked, &balance_after) != DECIMAL_OK) {
        csilk_json_free(rows);
        return 0;
    }

    if (money_is_negative(balance_after)) {
        char bal_str[64], debit_str[64], after_str[64];
        money_to_string(linked_bal, bal_str, sizeof(bal_str));
        money_to_string(debit_linked, debit_str, sizeof(debit_str));
        money_to_string(balance_after, after_str, sizeof(after_str));
        const char* cur_code = currency_code(&linked_cur);
        if (err_buf && err_len > 0) {
            snprintf(
                err_buf,
                err_len,
                "关联资金账户「%s」余额不足（当前 %s %s，本次买入需扣款 %s %s，扣款后余额将为 %s %s）；如需透支买入请确认并传入 allow_overdraft",
                (linked_name && linked_name[0]) ? linked_name : "",
                bal_str,
                cur_code,
                debit_str,
                cur_code,
                after_str,
                cur_code);
        }
        csilk_json_free(rows);
        return -1;
    }

    csilk_json_free(rows);
    return 0;
}

int
tx_usecase_update(void* pool, const update_tx_cmd_t* cmd, tx_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || cmd->user_id <= 0 || cmd->tx_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "无效的更新参数");
        return -1;
    }
    decimal_t chk_d = decimal_zero();
    if ((cmd->amount_str && cmd->amount_str[0] &&
         (decimal_from_string(cmd->amount_str, &chk_d) != DECIMAL_OK ||
          decimal_is_negative(chk_d))) ||
        (cmd->price_str && cmd->price_str[0] &&
         (decimal_from_string(cmd->price_str, &chk_d) != DECIMAL_OK ||
          decimal_is_negative(chk_d))) ||
        (cmd->quantity_str && cmd->quantity_str[0] &&
         (decimal_from_string(cmd->quantity_str, &chk_d) != DECIMAL_OK ||
          decimal_is_negative(chk_d))) ||
        (cmd->fee_str && cmd->fee_str[0] &&
         (decimal_from_string(cmd->fee_str, &chk_d) != DECIMAL_OK || decimal_is_negative(chk_d)))) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "交易金额、价格和数量不能为负数");
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin((csilk_db_pool_t*)pool, "mf_tx_update", &scope) != 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    csilk_json_t* old_rows = tx_get_old((csilk_db_pool_t*)pool, cmd->user_id, cmd->tx_id);
    if (!old_rows || csilk_json_array_size(old_rows) == 0) {
        if (old_rows) {
            csilk_json_free(old_rows);
        }
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "未找到交易记录");
        return -1;
    }
    const csilk_json_t* old_row = csilk_json_array_get(old_rows, 0);

    int64_t     old_asset_id = db_get_int(old_row, "asset_id");
    int64_t     old_ledger_id = db_get_int(old_row, "ledger_id");
    int64_t     old_parent_tx_id = db_get_int(old_row, "parent_tx_id");
    const char* old_type = csilk_json_get_string(old_row, "transaction_type");
    if (!old_type || strlen(old_type) == 0) {
        old_type = csilk_json_get_string(old_row, "type");
    }
    if (cmd->ledger_id > 0 && old_ledger_id > 0 && old_ledger_id != cmd->ledger_id) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "未找到交易记录");
        return -1;
    }
    if (old_parent_tx_id > 0 && old_type && strcmp(old_type, "fee") == 0) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "子手续费交易请通过主交易修改");
        return -1;
    }
    const char* old_date = csilk_json_get_string(old_row, "transaction_date");
    char        old_type_buf[32] = {0};
    char        old_ymd[16] = {0};
    if (old_type) {
        snprintf(old_type_buf, sizeof(old_type_buf), "%s", old_type);
    }
    if (old_date && strlen(old_date) >= 10) {
        snprintf(old_ymd, sizeof(old_ymd), "%.10s", old_date);
    }
    const char* type = (cmd->type && cmd->type[0]) ? cmd->type : old_type;

    if ((old_type &&
         (strcmp(old_type, "transfer_out") == 0 || strcmp(old_type, "transfer_in") == 0)) ||
        (type && (strcmp(type, "transfer_out") == 0 || strcmp(type, "transfer_in") == 0))) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(
            out_res->message, sizeof(out_res->message), "转账记录不支持局部编辑，请删除后重新创建");
        return -1;
    }

    const tx_type_t* ttype = tx_type_lookup(type ? type : "");
    if (!ttype) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "未知交易类型");
        return -1;
    }

    const char* currency = (cmd->currency && cmd->currency[0])
                               ? cmd->currency
                               : csilk_json_get_string(old_row, "currency");
    if (!currency) {
        currency = "CNY";
    }

    currency_t cur = currency_from_str(currency);
    money_t    amt_m = money_zero(cur);
    if (cmd->amount_str && cmd->amount_str[0]) {
        if (money_from_string(cmd->amount_str, cur, &amt_m) != DECIMAL_OK) {
            amt_m = money_zero(cur);
        }
    } else {
        amt_m = db_get_money(old_row, "amount", cur);
    }
    price_t price_p = price_zero(cur);
    if (cmd->price_str && cmd->price_str[0]) {
        price_t parsed_p = price_zero(cur);
        if (price_from_string(cmd->price_str, cur, &parsed_p) != DECIMAL_OK ||
            decimal_is_negative(parsed_p.unit_price)) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "交易单价无效或不能为负数");
            return -1;
        }
        price_p = parsed_p;
    } else {
        price_p = db_get_price(old_row, "price_per_unit", cur);
    }
    quantity_t qty_q = quantity_zero();
    if (cmd->quantity_str && cmd->quantity_str[0]) {
        quantity_t parsed_q = quantity_zero();
        if (quantity_from_string(cmd->quantity_str, &parsed_q) != DECIMAL_OK ||
            quantity_is_negative(parsed_q)) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "交易数量无效或不能为负数");
            return -1;
        }
        qty_q = parsed_q;
    } else {
        qty_q = db_get_quantity(old_row, "quantity");
    }
    money_t fee_m = money_zero(cur);
    if (cmd->fee_str && cmd->fee_str[0]) {
        if (money_from_string(cmd->fee_str, cur, &fee_m) != DECIMAL_OK ||
            money_is_negative(fee_m)) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "手续费无效或不能为负数");
            return -1;
        }
    } else {
        fee_m = db_get_money(old_row, "fee", cur);
    }

    const char* date = (cmd->date && cmd->date[0])
                           ? cmd->date
                           : csilk_json_get_string(old_row, "transaction_date");
    const char* note = cmd->note ? cmd->note : csilk_json_get_string(old_row, "note");

    ledger_tx_type_t upd_ltype = ledger_tx_type_from_str(type);
    bool             allows_zero_amt =
        (upd_ltype == LEDGER_TX_SPLIT || upd_ltype == LEDGER_TX_REVERSE_SPLIT ||
         upd_ltype == LEDGER_TX_STOCK_DIVIDEND);
    if (upd_ltype == LEDGER_TX_DRIP && money_is_zero(amt_m) &&
        decimal_is_positive(price_p.unit_price) && quantity_is_positive(qty_q)) {
        price_times_quantity(price_p, qty_q, &amt_m);
    }

    if (!allows_zero_amt && !money_is_positive(amt_m)) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "交易金额必须大于 0");
        return -1;
    }

    if (cmd->asset_id < 0 || (cmd->has_asset_id && cmd->asset_id <= 0)) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "asset_id 必须为正整数");
        return -1;
    }
    if (cmd->linked_asset_id < 0) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "linked_asset_id 不能为负数");
        return -1;
    }

    int64_t target_asset_id = (cmd->asset_id > 0) ? cmd->asset_id : old_asset_id;
    if (target_asset_id <= 0) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "无效的资产账户 ID");
        return -1;
    }

    bool type_supports_linked =
        (strcmp(type, "buy") == 0 || strcmp(type, "sell") == 0 || strcmp(type, "fee") == 0);
    int64_t target_linked_id = 0;
    if (type_supports_linked) {
        if (cmd->has_linked_asset_id) {
            target_linked_id = (cmd->linked_asset_id > 0) ? cmd->linked_asset_id : 0;
        } else {
            target_linked_id = (cmd->linked_asset_id > 0)
                                   ? cmd->linked_asset_id
                                   : (int64_t)db_get_int(old_row, "linked_asset_id");
        }
    }
    int64_t target_cat_id =
        (cmd->category_id > 0) ? cmd->category_id : (int64_t)db_get_int(old_row, "category_id");
    int64_t target_ledger_id =
        (cmd->ledger_id > 0) ? cmd->ledger_id : (int64_t)db_get_int(old_row, "ledger_id");

    if (target_linked_id > 0 && target_linked_id == target_asset_id) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "关联资金账户不能与投资目标资产相同");
        return -1;
    }

    /* 校验目标资产存在性 */
    if (!tx_asset_exists(pool, cmd->user_id, target_asset_id)) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "目标资产不存在");
        return -1;
    }

    int64_t acct_ledger_id = 0, acct_id = 0;
    asset_get_ledger_and_account(
        (csilk_db_pool_t*)pool, target_asset_id, &acct_ledger_id, &acct_id);
    if ((cmd->ledger_id > 0 && acct_ledger_id > 0 && acct_ledger_id != cmd->ledger_id) ||
        (old_ledger_id > 0 && acct_ledger_id > 0 && acct_ledger_id != old_ledger_id)) {
        csilk_json_free(old_rows);
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "标的资产不属于当前账本");
        return -1;
    }

    if (target_linked_id > 0) {
        if (!tx_asset_exists(pool, cmd->user_id, target_linked_id)) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "关联资金账户无效");
            return -1;
        }
        int64_t linked_ledger_id = 0, linked_acct_id = 0;
        asset_get_ledger_and_account(
            (csilk_db_pool_t*)pool, target_linked_id, &linked_ledger_id, &linked_acct_id);
        if (cmd->ledger_id > 0 && linked_ledger_id > 0 && linked_ledger_id != cmd->ledger_id) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "关联资金账户不属于当前账本");
            return -1;
        }
        if (acct_ledger_id > 0 && linked_ledger_id > 0 && acct_ledger_id != linked_ledger_id) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(
                out_res->message, sizeof(out_res->message), "标的资产与关联资金账户不属于同一账本");
            return -1;
        }
    }

    {
        char compat_err[256] = {0};
        if (tx_internal_validate_asset_compatibility(pool,
                                            cmd->user_id,
                                            type,
                                            target_asset_id,
                                            target_linked_id,
                                            compat_err,
                                            sizeof(compat_err)) != 0) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "%s",
                     compat_err[0] ? compat_err : "交易资产类型不匹配");
            return -1;
        }
    }

    /* 校验原资产与目标资产所在账户的记账权限 (MF_ACCOUNT_ACTION_WRITE_TX) */
    {
        int64_t old_linked_id = (int64_t)db_get_int(old_row, "linked_asset_id");
        int64_t check_assets[4] = {old_asset_id, old_linked_id, target_asset_id, target_linked_id};
        for (int i = 0; i < 4; i++) {
            if (check_assets[i] <= 0) {
                continue;
            }
            int64_t alid = 0, aaid = 0;
            if (asset_get_ledger_and_account(
                    (csilk_db_pool_t*)pool, check_assets[i], &alid, &aaid) == 0 &&
                (aaid > 0 || alid > 0)) {
                int64_t chk_lid = alid > 0 ? alid : target_ledger_id;
                if (account_usecase_check_permission(
                        pool, chk_lid, cmd->user_id, aaid, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                    csilk_json_free(old_rows);
                    db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
                    out_res->code = 1004;
                    snprintf(out_res->message,
                             sizeof(out_res->message),
                             "Forbidden: 关联账户无记账权限");
                    return -1;
                }
            }
        }
    }

    mf_transaction_t domain_tx = {0};
    domain_tx.id = cmd->tx_id;
    domain_tx.user_id = cmd->user_id;
    domain_tx.asset_id = target_asset_id;
    domain_tx.account_id = target_linked_id;
    domain_tx.amount = qty_q;
    domain_tx.price = price_p;
    domain_tx.fee = fee_m;
    snprintf(domain_tx.type, sizeof(domain_tx.type), "%s", type);
    snprintf(domain_tx.fee_currency, sizeof(domain_tx.fee_currency), "%s", currency);
    if (note) {
        snprintf(domain_tx.note, sizeof(domain_tx.note), "%s", note);
    }
    if (date) {
        snprintf(domain_tx.tx_time, sizeof(domain_tx.tx_time), "%s", date);
    }
    {
        char rule_err[256] = {0};
        if (mf_tx_rule_validate(&domain_tx, rule_err, sizeof(rule_err)) != 0) {
            csilk_json_free(old_rows);
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            out_res->code = 1002;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "%s",
                     rule_err[0] ? rule_err : "业务规则校验失败");
            return -1;
        }
    }

    /* 1. 回滚原有交易 */
    if (ledger_reverse_tx((csilk_db_pool_t*)pool, cmd->user_id, cmd->tx_id) != 0) {
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        csilk_json_free(old_rows);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "原交易回滚失败");
        return -1;
    }

    /* 2. 应用新交易状态 */
    {
        char bal_err[256] = {0};
        if (tx_internal_validate_buy_funding_balance(pool,
                                                     cmd->user_id,
                                                     type,
                                                     target_linked_id,
                                                     amt_m,
                                                     fee_m,
                                                     date,
                                                     cmd->allow_overdraft,
                                                     bal_err,
                                                     sizeof(bal_err)) != 0) {
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            csilk_json_free(old_rows);
            out_res->code = 1002;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "%s",
                     bal_err[0] ? bal_err : "关联资金账户余额不足");
            return -1;
        }
    }

    bool target_is_opening =
        (strcmp(type, "buy") == 0)
            ? (cmd->has_is_opening ? cmd->is_opening : (db_get_int(old_row, "is_opening") != 0))
            : false;

    ledger_tx_t ltx = {
        .id = cmd->tx_id,
        .user_id = cmd->user_id,
        .ledger_id = target_ledger_id,
        .asset_id = target_asset_id,
        .linked_asset_id = target_linked_id,
        .category_id = target_cat_id,
        .type = ledger_tx_type_from_str(type),
        .type_str = type,
        .amount = amt_m,
        .price = price_p,
        .quantity = qty_q,
        .fee = fee_m,
        .tx_date = date,
        .note = note,
        .parent_tx_id = 0,
        .is_opening = target_is_opening,
    };

    int apply_rc = ledger_apply_tx((csilk_db_pool_t*)pool, &ltx);
    if (apply_rc != 0) {
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        csilk_json_free(old_rows);
        out_res->code = 1002;
        if (apply_rc == LEDGER_ERR_FX_UNAVAILABLE) {
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "币种 %s 缺少可用汇率，请先同步或维护该币种汇率",
                     currency_code(&cur));
        } else {
            snprintf(
                out_res->message, sizeof(out_res->message), "新交易处理失败或持有份额不足");
        }
        return -1;
    }

    /* 更新交易对基准货币 (CNY) 的 Point-in-Time 历史汇率 */
    double fx_rate = exchange_rate_get_historical_or_latest((csilk_db_pool_t*)pool, cur, date);
    if (tx_update_fx_rate(pool, cmd->user_id, cmd->tx_id, fx_rate) != 0) {
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        csilk_json_free(old_rows);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "更新交易汇率失败");
        return -1;
    }

    if (db_tx_scope_commit((csilk_db_pool_t*)pool, &scope) != 0) {
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        csilk_json_free(old_rows);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }
    char new_type_buf[32] = {0};
    char new_ymd[16] = {0};
    if (type) {
        snprintf(new_type_buf, sizeof(new_type_buf), "%s", type);
    }
    if (date && strlen(date) >= 10) {
        snprintf(new_ymd, sizeof(new_ymd), "%.10s", date);
    }
    csilk_json_free(old_rows);

    bool old_affects = (old_asset_id > 0 && tx_internal_is_daily_pnl_tx_type(old_type_buf) && old_ymd[0]);
    bool new_affects = (target_asset_id > 0 && tx_internal_is_daily_pnl_tx_type(new_type_buf) && new_ymd[0]);
    if (old_asset_id == target_asset_id) {
        if (old_affects || new_affects) {
            const char* from_d = (old_ymd[0] && new_ymd[0])
                                     ? (strcmp(old_ymd, new_ymd) <= 0 ? old_ymd : new_ymd)
                                     : (old_ymd[0] ? old_ymd : new_ymd);
            portfolio_usecase_rebuild_asset_daily_pnl(
                pool, cmd->user_id, target_asset_id, from_d, NULL);
        }
    } else {
        if (old_affects) {
            portfolio_usecase_rebuild_asset_daily_pnl(
                pool, cmd->user_id, old_asset_id, old_ymd, NULL);
        }
        if (new_affects) {
            portfolio_usecase_rebuild_asset_daily_pnl(
                pool, cmd->user_id, target_asset_id, new_ymd, NULL);
        }
    }
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "OK");
    return 0;
}
