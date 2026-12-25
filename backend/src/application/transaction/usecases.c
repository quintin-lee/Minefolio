#include "application/transaction/usecases.h"
#include "application/transaction/internal.h"
#include "domain/transaction/rules.h"
#include "domain/transaction/repository.h"
#include "core/ledger/ledger_engine.h"
#include "core/financial/currency.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "infrastructure/repositories/transfer_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/category_repo_impl.h"
#include "application/account/usecases.h"
#include "application/portfolio/usecases.h"
#include "services/market/exchange_rate_service.h"
#include "common/tx_types.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool
tx_internal_is_investment_asset_type(const char* asset_type)
{
    return asset_type && (strcmp(asset_type, "stock") == 0 || strcmp(asset_type, "fund") == 0 ||
                          strcmp(asset_type, "bond") == 0 || strcmp(asset_type, "crypto") == 0);
}

bool
tx_internal_is_daily_pnl_tx_type(const char* tp)
{
    return tp && (strcmp(tp, "buy") == 0 || strcmp(tp, "sell") == 0 || strcmp(tp, "income") == 0 ||
                  strcmp(tp, "dividend") == 0 || strcmp(tp, "interest") == 0 ||
                  strcmp(tp, "split") == 0 || strcmp(tp, "reverse_split") == 0 ||
                  strcmp(tp, "stock_dividend") == 0 || strcmp(tp, "drip") == 0);
}

int
tx_internal_validate_asset_compatibility(csilk_db_pool_t*       pool,
                                int64_t     user_id,
                                const char* type,
                                int64_t     asset_id,
                                int64_t     linked_asset_id,
                                char*       err_buf,
                                size_t      err_len)
{
    if (!type) {
        return 0;
    }
    if (strcmp(type, "transfer_out") == 0) {
        char asset_type[64] = {0};
        if (tx_asset_get_type(
                pool, user_id, asset_id, asset_type, sizeof(asset_type)) != 0) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "标的资产不存在");
            }
            return -1;
        }
        if (tx_internal_is_investment_asset_type(asset_type)) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "投资持仓资产不支持直接划转，请使用买入/卖出交易");
            }
            return -1;
        }
        if (linked_asset_id > 0) {
            char linked_type[64] = {0};
            if (tx_asset_get_type(pool,
                                  user_id,
                                  linked_asset_id,
                                  linked_type,
                                  sizeof(linked_type)) == 0 &&
                tx_internal_is_investment_asset_type(linked_type)) {
                if (err_buf && err_len) {
                    snprintf(err_buf, err_len, "投资持仓资产不支持直接划转，请使用买入/卖出交易");
                }
                return -1;
            }
        }
        return 0;
    }
    bool require_investment_target =
        (strcmp(type, "sell") == 0) || (strcmp(type, "buy") == 0) ||
        (strcmp(type, "split") == 0) || (strcmp(type, "reverse_split") == 0) ||
        (strcmp(type, "stock_dividend") == 0) || (strcmp(type, "drip") == 0);
    if (!require_investment_target) {
        return 0;
    }

    char asset_type[64] = {0};
    if (tx_asset_get_type(
            pool, user_id, asset_id, asset_type, sizeof(asset_type)) != 0) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "标的资产不存在");
        }
        return -1;
    }
    if (!tx_internal_is_investment_asset_type(asset_type)) {
        if (err_buf && err_len) {
            snprintf(err_buf,
                     err_len,
                     "卖出或建仓交易的标的资产必须为投资类资产（股票/基金/债券/"
                     "加密货币），不可选择资金账户");
        }
        return -1;
    }

    if (linked_asset_id > 0) {
        char linked_type[64] = {0};
        if (tx_asset_get_type(pool,
                              user_id,
                              linked_asset_id,
                              linked_type,
                              sizeof(linked_type)) == 0 &&
            tx_internal_is_investment_asset_type(linked_type)) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "关联资金账户不能为投资标的资产");
            }
            return -1;
        }
    }
    return 0;
}

int
tx_usecase_create(csilk_db_pool_t* pool, const create_tx_cmd_t* cmd, tx_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || cmd->user_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "无效的用户上下文");
        return -1;
    }

    const tx_type_t* ttype = tx_type_lookup(cmd->type ? cmd->type : "");
    if (!ttype) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "未知交易类型");
        return -1;
    }
    if (cmd->type && strcmp(cmd->type, "transfer_in") == 0) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "划转转入记录由系统自动配对生成，请使用划转转出或专用转账接口");
        return -1;
    }

    if (cmd->source_type && strcmp(cmd->source_type, "income") != 0 &&
        strcmp(cmd->source_type, "expense") != 0) {
        out_res->code = 1002;
        snprintf(
            out_res->message, sizeof(out_res->message), "source_type 必须为 income 或 expense");
        return -1;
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
        int64_t existing_id = tx_find_id_by_idempotency_key(pool, cmd->user_id, idem_key);
        if (existing_id > 0) {
            out_res->code = 0;
            out_res->created_id = existing_id;
            snprintf(out_res->message, sizeof(out_res->message), "OK");
            return 0;
        }
    }

    const char* currency = (cmd->currency && cmd->currency[0]) ? cmd->currency : "CNY";
    currency_t  cur = currency_from_str(currency);
    money_t     amt_m = money_zero(cur);
    if (cmd->amount_str && cmd->amount_str[0]) {
        if (money_from_string(cmd->amount_str, cur, &amt_m) != DECIMAL_OK) {
            amt_m = money_zero(cur);
        }
    }

    quantity_t qty_q = quantity_zero();
    if (cmd->quantity_str && cmd->quantity_str[0]) {
        if (quantity_from_string(cmd->quantity_str, &qty_q) != DECIMAL_OK ||
            quantity_is_negative(qty_q)) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "交易数量无效");
            return -1;
        }
    }
    price_t price_p = price_zero(cur);
    if (cmd->price_str && cmd->price_str[0]) {
        if (price_from_string(cmd->price_str, cur, &price_p) != DECIMAL_OK ||
            decimal_is_negative(price_p.unit_price)) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "交易单价无效");
            return -1;
        }
    }
    money_t fee_m = money_zero(cur);
    if (cmd->fee_str && cmd->fee_str[0]) {
        if (money_from_string(cmd->fee_str, cur, &fee_m) != DECIMAL_OK ||
            money_is_negative(fee_m)) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "手续费无效或不能为负数");
            return -1;
        }
    }

    ledger_tx_type_t parsed_ltype = ledger_tx_type_from_str(cmd->type);
    bool             is_corp_action = ledger_tx_type_is_corporate_action(parsed_ltype);
    bool             allows_zero_amt =
        (parsed_ltype == LEDGER_TX_SPLIT || parsed_ltype == LEDGER_TX_REVERSE_SPLIT ||
         parsed_ltype == LEDGER_TX_STOCK_DIVIDEND);
    if (parsed_ltype == LEDGER_TX_DRIP && money_is_zero(amt_m) &&
        decimal_is_positive(price_p.unit_price) && quantity_is_positive(qty_q)) {
        price_times_quantity(price_p, qty_q, &amt_m);
    }

    if (cmd->asset_id <= 0 || !cmd->type || (!allows_zero_amt && !money_is_positive(amt_m)) ||
        !cmd->date) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "asset_id、transaction_type、amount、transaction_date 为必填");
        return -1;
    }

    int64_t eff_linked_id = is_corp_action ? 0 : cmd->linked_asset_id;
    if (strcmp(cmd->type, "transfer_out") == 0 && eff_linked_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "划转转出交易必须指定目标关联资产");
        return -1;
    }
    if (eff_linked_id > 0 && eff_linked_id == cmd->asset_id) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "关联资金账户不能与投资目标资产相同");
        return -1;
    }

    /* 校验标的资产存在性 */
    if (!tx_asset_exists(pool, cmd->user_id, cmd->asset_id)) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "标的资产不存在");
        return -1;
    }

    int64_t acct_ledger_id = 0, acct_id = 0;
    asset_get_ledger_and_account(pool, cmd->asset_id, &acct_ledger_id, &acct_id);
    if (cmd->ledger_id > 0 && acct_ledger_id > 0 && acct_ledger_id != cmd->ledger_id) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "标的资产不属于当前账本");
        return -1;
    }
    if (acct_id > 0 || acct_ledger_id > 0) {
        int64_t chk_lid = acct_ledger_id > 0 ? acct_ledger_id : cmd->ledger_id;
        int     perm_chk = account_usecase_check_permission(
            pool, chk_lid, cmd->user_id, acct_id, MF_ACCOUNT_ACTION_WRITE_TX);
        if (perm_chk != 0) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 目标账户无记账权限");
            return -1;
        }
    }

    if (eff_linked_id > 0) {
        if (!tx_asset_exists(pool, cmd->user_id, eff_linked_id)) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "关联资金账户无效");
            return -1;
        }
        int64_t linked_ledger_id = 0, linked_acct_id = 0;
        asset_get_ledger_and_account(
            pool, eff_linked_id, &linked_ledger_id, &linked_acct_id);
        if (cmd->ledger_id > 0 && linked_ledger_id > 0 && linked_ledger_id != cmd->ledger_id) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "关联资金账户不属于当前账本");
            return -1;
        }
        if (acct_ledger_id > 0 && linked_ledger_id > 0 && acct_ledger_id != linked_ledger_id) {
            out_res->code = 1002;
            snprintf(
                out_res->message, sizeof(out_res->message), "标的资产与关联资金账户不属于同一账本");
            return -1;
        }
        if (linked_acct_id > 0 || linked_ledger_id > 0) {
            int64_t chk_lid = linked_ledger_id > 0 ? linked_ledger_id : cmd->ledger_id;
            int     perm_chk = account_usecase_check_permission(
                pool, chk_lid, cmd->user_id, linked_acct_id, MF_ACCOUNT_ACTION_WRITE_TX);
            if (perm_chk != 0) {
                out_res->code = 1004;
                snprintf(out_res->message,
                         sizeof(out_res->message),
                         "Forbidden: 关联资金账户无记账权限");
                return -1;
            }
        }
    }

    {
        char compat_err[256] = {0};
        if (tx_internal_validate_asset_compatibility(pool,
                                            cmd->user_id,
                                            cmd->type,
                                            cmd->asset_id,
                                            eff_linked_id,
                                            compat_err,
                                            sizeof(compat_err)) != 0) {
            out_res->code = 1002;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "%s",
                     compat_err[0] ? compat_err : "交易资产类型不匹配");
            return -1;
        }
    }

    /* 构造领域实体并执行领域规则校验 */
    mf_transaction_t domain_tx = {0};
    domain_tx.user_id = cmd->user_id;
    domain_tx.asset_id = cmd->asset_id;
    domain_tx.account_id = eff_linked_id;
    domain_tx.amount = qty_q;
    domain_tx.price = price_p;
    domain_tx.fee = fee_m;
    snprintf(domain_tx.type, sizeof(domain_tx.type), "%s", cmd->type);
    snprintf(domain_tx.fee_currency, sizeof(domain_tx.fee_currency), "%s", currency);
    if (cmd->note) {
        snprintf(domain_tx.note, sizeof(domain_tx.note), "%s", cmd->note);
    }
    if (cmd->date) {
        snprintf(domain_tx.tx_time, sizeof(domain_tx.tx_time), "%s", cmd->date);
    }

    char rule_err[256] = {0};
    if (mf_tx_rule_validate(&domain_tx, rule_err, sizeof(rule_err)) != 0) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "%s",
                 rule_err[0] ? rule_err : "业务规则校验失败");
        return -1;
    }

    if (cmd->category_id > 0 &&
        mf_category_repo_exists(pool, cmd->user_id, cmd->ledger_id, cmd->category_id) <= 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "分类不存在或无权访问");
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_tx_create", &scope) != 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    ledger_tx_t ltx = {
        .id = 0,
        .user_id = cmd->user_id,
        .ledger_id = cmd->ledger_id,
        .asset_id = cmd->asset_id,
        .linked_asset_id = eff_linked_id,
        .category_id = cmd->category_id,
        .type = ledger_tx_type_from_str(cmd->type),
        .type_str = cmd->type,
        .amount = amt_m,
        .price = price_p,
        .quantity = qty_q,
        .fee = fee_m,
        .tx_date = cmd->date,
        .note = cmd->note,
        .parent_tx_id = 0,
        .idempotency_key = idem_key,
        .is_opening = (strcmp(cmd->type, "buy") == 0) ? cmd->is_opening : false,
    };

    char bal_err[256] = {0};
    if (tx_internal_validate_buy_funding_balance(
            pool, cmd->user_id, cmd->type, eff_linked_id, amt_m, fee_m, cmd->date, cmd->allow_overdraft, bal_err, sizeof(bal_err)) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "%s", bal_err[0] ? bal_err : "关联资金账户余额不足");
        return -1;
    }

    int apply_rc = ledger_apply_tx(pool, &ltx);
    if (apply_rc != 0) {
        db_tx_scope_rollback(pool, &scope);
        if (idem_key) {
            int64_t existing_id = tx_find_id_by_idempotency_key(pool, cmd->user_id, idem_key);
            if (existing_id > 0) {
                out_res->code = 0;
                out_res->created_id = existing_id;
                snprintf(out_res->message, sizeof(out_res->message), "OK");
                return 0;
            }
        }
        out_res->code = 1002;
        if (apply_rc == LEDGER_ERR_FX_UNAVAILABLE) {
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "币种 %s 缺少可用汇率，请先同步或维护该币种汇率",
                     currency_code(&cur));
        } else {
            snprintf(out_res->message, sizeof(out_res->message), "持有份额不足或资产处理失败");
        }
        return -1;
    }

    /* 更新交易对基准货币 (CNY) 的 Point-in-Time 历史汇率 */
    double fx_rate = exchange_rate_get_historical_or_latest(pool, cur, cmd->date);
    if (tx_update_fx_rate(pool, cmd->user_id, ltx.id, fx_rate) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "更新交易汇率失败");
        return -1;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }
    if (cmd->asset_id > 0 && tx_internal_is_daily_pnl_tx_type(cmd->type) && cmd->date &&
        strlen(cmd->date) >= 10) {
        char ymd[16];
        snprintf(ymd, sizeof(ymd), "%.10s", cmd->date);
        portfolio_usecase_rebuild_asset_daily_pnl(pool, cmd->user_id, cmd->asset_id, ymd, NULL);
    }
    out_res->code = 0;
    out_res->created_id = ltx.id;
    snprintf(out_res->message, sizeof(out_res->message), "OK");
    return 0;
}

int
tx_usecase_delete(csilk_db_pool_t* pool, const delete_tx_cmd_t* cmd, tx_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || cmd->user_id <= 0 || cmd->tx_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "无效的删除参数");
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_tx_delete", &scope) != 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    /* 0. 查询该笔交易的类型与关联属性 */
    csilk_json_t* tx_rows = tx_get_raw(pool, cmd->user_id, cmd->tx_id);
    if (!tx_rows || csilk_json_array_size(tx_rows) == 0) {
        if (tx_rows) {
            csilk_json_free(tx_rows);
        }
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "交易不存在");
        return -1;
    }

    csilk_json_t* tx_row = csilk_json_array_get(tx_rows, 0);
    const char*   type = csilk_json_get_string(tx_row, "transaction_type");
    int64_t       tx_ledger_id = (int64_t)db_get_int(tx_row, "ledger_id");
    int64_t       parent_tx_id = (int64_t)db_get_int(tx_row, "parent_tx_id");
    int64_t       asset_id = (int64_t)db_get_int(tx_row, "asset_id");
    int64_t       linked_asset_id = (int64_t)db_get_int(tx_row, "linked_asset_id");
    if (cmd->ledger_id > 0 && tx_ledger_id > 0 && tx_ledger_id != cmd->ledger_id) {
        csilk_json_free(tx_rows);
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "交易不存在");
        return -1;
    }
    if (parent_tx_id > 0 && type && strcmp(type, "fee") == 0) {
        csilk_json_free(tx_rows);
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "子手续费交易请随关联交易一并修改或删除");
        return -1;
    }
    double        amount = db_get_num(tx_row, "amount");
    const char*   tx_date_s = csilk_json_get_string(tx_row, "transaction_date");
    char          del_type_buf[32] = {0};
    char          del_ymd[16] = {0};
    if (type) {
        snprintf(del_type_buf, sizeof(del_type_buf), "%s", type);
    }
    if (tx_date_s && strlen(tx_date_s) >= 10) {
        snprintf(del_ymd, sizeof(del_ymd), "%.10s", tx_date_s);
    }

    /* 校验关联账户记账权限 */
    {
        int64_t check_assets[2] = {asset_id, linked_asset_id};
        for (int i = 0; i < 2; i++) {
            if (check_assets[i] <= 0) {
                continue;
            }
            int64_t alid = 0, aaid = 0;
            if (asset_get_ledger_and_account(
                    pool, check_assets[i], &alid, &aaid) == 0 &&
                (aaid > 0 || alid > 0)) {
                if (account_usecase_check_permission(
                        pool, alid, cmd->user_id, aaid, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                    csilk_json_free(tx_rows);
                    db_tx_scope_rollback(pool, &scope);
                    out_res->code = 1004;
                    snprintf(out_res->message,
                             sizeof(out_res->message),
                             "Forbidden: 关联账户无记账权限");
                    return -1;
                }
            }
        }
    }

    int is_transfer_out = (type && strcmp(type, "transfer_out") == 0);
    int is_transfer_in = (type && strcmp(type, "transfer_in") == 0);

    /* 转账配对不变式：
       - 权威配对键是 parent_tx_id：创建路径恒定将 transfer_in.parent_tx_id 写为
         transfer_out.id（见 application/transfer/usecases.c 记录 in 交易处）。
         删除时优先据此定位主/子单（下方 parent_tx_id=? / main_out_id=parent_tx_id）。
       - 仅在「历史遗留行」（引入 parent_tx_id 之前落库、值 <= 0）时，才退化到
         (transaction_type + asset_id + linked_asset_id + amount) 属性匹配兜底。
       - transfers 辅助表在 V014 引入显式双向外键 (from_tx_id, to_tx_id) 建立强关联：
         删除时优先按外键 (from_tx_id=? OR to_tx_id=?) 精准删除；
         若无受影响记录（历史未回填外键的遗留行），才退化到属性匹配兜底。
       去掉上述兜底会孤立遗留 transfer_in、漏回滚余额，故此处维持现状。 */
    if (is_transfer_out) {
        /* 1. transfer_out 作为转账主单，执行状态回滚 (同时还原转出和转入资产余额) */
        if (ledger_reverse_tx(pool, cmd->user_id, cmd->tx_id) != 0) {
            csilk_json_free(tx_rows);
            db_tx_scope_rollback(pool, &scope);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "删除回滚失败");
            return -1;
        }

        /* 2. 先清理 transfers 辅助流水 (子表)，优先精准按外键删除，兼容兜底历史遗留行 */
        if (transfer_repo_delete_paired(
                pool, cmd->user_id, cmd->tx_id, asset_id, linked_asset_id, amount) != 0) {
            csilk_json_free(tx_rows);
            db_tx_scope_rollback(pool, &scope);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "删除配对转账记录失败");
            return -1;
        }

        /* 3. 清理配对的 transfer_in 子单 (优先权威 parent_tx_id，未关联时才兜底) */
        if (tx_delete_transfer_in_by_parent(
                pool, cmd->user_id, cmd->tx_id, linked_asset_id, asset_id, amount) != 0) {
            csilk_json_free(tx_rows);
            db_tx_scope_rollback(pool, &scope);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "删除转入子单失败");
            return -1;
        }

        /* 4. 物理删除 transfer_out 主记录 */
        if (!tx_delete(pool, cmd->user_id, cmd->tx_id)) {
            csilk_json_free(tx_rows);
            db_tx_scope_rollback(pool, &scope);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "删除失败");
            return -1;
        }
    } else if (is_transfer_in) {
        /* 若删除的是 transfer_in: 寻找配对的 transfer_out 主单执行回滚 */
        int64_t main_out_id = parent_tx_id;

        if (main_out_id <= 0) {
            // 没有 parent_tx_id，尝试按对等属性查找 transfer_out
            main_out_id = tx_find_transfer_out_by_match(
                pool, cmd->user_id, linked_asset_id, asset_id, amount);
        }

        if (main_out_id > 0) {
            if (ledger_reverse_tx(pool, cmd->user_id, main_out_id) != 0) {
                csilk_json_free(tx_rows);
                db_tx_scope_rollback(pool, &scope);
                out_res->code = 1004;
                snprintf(out_res->message, sizeof(out_res->message), "删除回滚失败");
                return -1;
            }
            // 先清理 transfers 辅助流水 (子表)，优先按主单或子单 ID 精准删除
            if (transfer_repo_delete_paired(
                    pool, cmd->user_id, main_out_id, linked_asset_id, asset_id, amount) != 0) {
                csilk_json_free(tx_rows);
                db_tx_scope_rollback(pool, &scope);
                out_res->code = 1004;
                snprintf(out_res->message, sizeof(out_res->message), "删除配对转账记录失败");
                return -1;
            }

            // 删除主单及所有子单
            if (tx_delete_by_id_or_parent(pool, cmd->user_id, main_out_id) != 0) {
                csilk_json_free(tx_rows);
                db_tx_scope_rollback(pool, &scope);
                out_res->code = 1004;
                snprintf(out_res->message, sizeof(out_res->message), "删除关联转账主单失败");
                return -1;
            }
            // 若旧行未通过 parent_tx_id 关联到主单，则补充删除当前 transfer_in
            if (parent_tx_id <= 0 && !tx_delete(pool, cmd->user_id, cmd->tx_id)) {
                csilk_json_free(tx_rows);
                db_tx_scope_rollback(pool, &scope);
                out_res->code = 1004;
                snprintf(out_res->message, sizeof(out_res->message), "删除失败");
                return -1;
            }
        } else {
            // 单独存在的 transfer_in，直接单笔回滚
            if (ledger_reverse_tx(pool, cmd->user_id, cmd->tx_id) != 0) {
                csilk_json_free(tx_rows);
                db_tx_scope_rollback(pool, &scope);
                out_res->code = 1004;
                snprintf(out_res->message, sizeof(out_res->message), "删除回滚失败");
                return -1;
            }
            if (transfer_repo_delete_paired(pool, cmd->user_id, cmd->tx_id, 0, 0, 0.0) != 0 ||
                !tx_delete(pool, cmd->user_id, cmd->tx_id)) {
                csilk_json_free(tx_rows);
                db_tx_scope_rollback(pool, &scope);
                out_res->code = 1004;
                snprintf(out_res->message, sizeof(out_res->message), "删除失败");
                return -1;
            }
        }
    } else {
        /* 普通交易 */
        if (ledger_reverse_tx(pool, cmd->user_id, cmd->tx_id) != 0) {
            csilk_json_free(tx_rows);
            db_tx_scope_rollback(pool, &scope);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "删除回滚失败");
            return -1;
        }

        if (!tx_delete(pool, cmd->user_id, cmd->tx_id)) {
            csilk_json_free(tx_rows);
            db_tx_scope_rollback(pool, &scope);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "删除失败");
            return -1;
        }
    }

    csilk_json_free(tx_rows);
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }
    if (asset_id > 0 && tx_internal_is_daily_pnl_tx_type(del_type_buf) && del_ymd[0]) {
        portfolio_usecase_rebuild_asset_daily_pnl(pool, cmd->user_id, asset_id, del_ymd, NULL);
    }
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "OK");
    return 0;
}

int
tx_usecase_query(csilk_db_pool_t* pool, const query_tx_filter_t* filter, tx_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!filter || filter->user_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "无效的用户上下文");
        return -1;
    }

    char        aid_str[32] = {0};
    char        cid_str[32] = {0};
    const char* aid_ptr = NULL;
    const char* cid_ptr = NULL;
    if (filter->asset_id > 0) {
        snprintf(aid_str, sizeof(aid_str), "%lld", (long long)filter->asset_id);
        aid_ptr = aid_str;
    }
    if (filter->category_id > 0) {
        snprintf(cid_str, sizeof(cid_str), "%lld", (long long)filter->category_id);
        cid_ptr = cid_str;
    }

    int64_t       total = 0;
    csilk_json_t* list = tx_list_since(pool,
                                       filter->user_id,
                                       filter->ledger_id,
                                       filter->page,
                                       filter->page_size,
                                       aid_ptr,
                                       cid_ptr,
                                       filter->type,
                                       filter->source_type,
                                       filter->start_date,
                                       filter->end_date,
                                       filter->updated_since,
                                       &total);

    out_res->code = 0;
    out_res->total = total;
    out_res->data_payload = list;
    snprintf(out_res->message, sizeof(out_res->message), "OK");
    return 0;
}

int
tx_usecase_monthly(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* month, tx_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (user_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "无效的用户上下文");
        return -1;
    }

    if (!month || strlen(month) != 7 || month[4] != '-') {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "month 参数格式错误 (YYYY-MM)");
        return -1;
    }
    for (int i = 0; i < 7; i++) {
        if (i != 4 && (month[i] < '0' || month[i] > '9')) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "month 参数格式错误 (YYYY-MM)");
            return -1;
        }
    }

    char pattern[16];
    snprintf(pattern, sizeof(pattern), "%.4s-%.2s%%", month, month + 5);

    csilk_json_t* res = tx_monthly(pool, user_id, ledger_id, pattern);
    if (!res) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "查询失败");
        return -1;
    }

    csilk_json_t* resp = csilk_json_object();
    if (csilk_json_array_size(res) > 0) {
        const csilk_json_t* row = csilk_json_array_get(res, 0);
        csilk_json_add_number(resp, "total_volume", db_get_num(row, "total_volume"));
        csilk_json_add_number(resp, "inflows", db_get_num(row, "inflows"));
        csilk_json_add_number(resp, "outflows", db_get_num(row, "outflows"));
        csilk_json_add_number(resp, "count", db_get_num(row, "count"));
    } else {
        csilk_json_add_number(resp, "total_volume", 0);
        csilk_json_add_number(resp, "inflows", 0);
        csilk_json_add_number(resp, "outflows", 0);
        csilk_json_add_number(resp, "count", 0);
    }
    csilk_json_free(res);

    out_res->code = 0;
    out_res->data_payload = resp;
    snprintf(out_res->message, sizeof(out_res->message), "OK");
    return 0;
}
