#include "application/asset/usecases.h"
#include "application/portfolio/usecases.h"
#include "domain/asset/entity.h"
#include "domain/asset/rules.h"
#include "domain/asset/performance.h"
#include "domain/portfolio/rules.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "common/balance.h"
#include "common/db.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "core/ledger/ledger_engine.h"
#include "application/account/usecases.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "common/ledger_utils.h"
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 解析目标账户 id：account_id > 0 时校验归属（user）；account_id <= 0 时
   兜底「默认账户」（幂等创建），保证无 account_id 的旧调用路径仍可创建资产。 */
static int64_t
asset_resolve_account_id(csilk_db_pool_t* pool,
                         int64_t          user_id,
                         int64_t          ledger_id,
                         int64_t          account_id)
{
    if (account_id > 0) {
        csilk_json_t* ac = account_get(pool, user_id, account_id);
        int           ok =
            ac && csilk_json_array_size(ac) > 0 &&
            (ledger_id <= 0 || db_get_int(csilk_json_array_get(ac, 0), "ledger_id") == ledger_id);
        if (ac) {
            csilk_json_free(ac);
        }
        return ok ? account_id : 0;
    }
    if (ledger_id <= 0) {
        ledger_id = ledger_get_default(pool, user_id);
    }
    if (ledger_id <= 0) {
        return 0;
    }
    return account_create_default(pool, user_id, ledger_id);
}

int
asset_usecase_create(void* pool, const create_asset_cmd_t* cmd, asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || !cmd->name || cmd->category_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "name 和 category_id 为必填");
        return -1;
    }

    const char* currency = (cmd->currency && cmd->currency[0]) ? cmd->currency : "CNY";
    currency_t  cur = currency_from_str(currency);

    char* asset_type =
        asset_get_category_type((csilk_db_pool_t*)pool, cmd->user_id, cmd->category_id);

    mf_asset_t asset = {0};
    asset.user_id = cmd->user_id;
    asset.category_id = cmd->category_id;
    snprintf(asset.name, sizeof(asset.name), "%s", cmd->name);
    if (cmd->account_no) {
        snprintf(asset.account_no, sizeof(asset.account_no), "%s", cmd->account_no);
    }
    if (asset_type) {
        snprintf(asset.asset_type, sizeof(asset.asset_type), "%s", asset_type);
    }
    asset.currency = cur;
    if (cmd->note) {
        snprintf(asset.note, sizeof(asset.note), "%s", cmd->note);
    }
    if (cmd->symbol) {
        snprintf(asset.symbol, sizeof(asset.symbol), "%s", cmd->symbol);
    }
    if (cmd->quote_source) {
        snprintf(asset.quote_source, sizeof(asset.quote_source), "%s", cmd->quote_source);
    }
    if (cmd->cost_method && cmd->cost_method[0]) {
        snprintf(asset.cost_method, sizeof(asset.cost_method), "%s", cmd->cost_method);
    } else {
        snprintf(asset.cost_method, sizeof(asset.cost_method), "weighted_average");
    }

    money_from_double(cmd->current_value, cur, &asset.current_value);
    quantity_from_double(cmd->quantity, 4, &asset.quantity);
    money_from_double(cmd->cost_basis, cur, &asset.cost_basis);
    price_from_double(cmd->net_value, 4, cur, &asset.net_value);

    if (cmd->has_unit_cost && cmd->unit_cost > 0.0 && !money_is_positive(asset.cost_basis) &&
        quantity_is_positive(asset.quantity)) {
        price_t uc_p;
        money_t total_cb;
        price_from_double(cmd->unit_cost, 4, cur, &uc_p);
        if (price_times_quantity(uc_p, asset.quantity, &total_cb) == DECIMAL_OK) {
            asset.cost_basis = total_cb;
        }
    }

    /* 业务规则：投资品市值与成本自动推导 */
    mf_asset_rule_derive_investment_values(&asset);

    /* 领域规则验证 */
    char err_buf[256] = {0};
    if (mf_asset_rule_validate(&asset, err_buf, sizeof(err_buf)) != 0) {
        if (asset_type) {
            free(asset_type);
        }
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "%s", err_buf);
        return -1;
    }
    if (asset_type) {
        free(asset_type);
    }
    /* 账户维度：account_id > 0 需校验归属（查不到 → 1002）；account_id <= 0 兜底「默认账户」 */
    int64_t resolved_account_id = asset_resolve_account_id(
        (csilk_db_pool_t*)pool, cmd->user_id, cmd->ledger_id, cmd->account_id);
    if (cmd->account_id > 0 && resolved_account_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "账户不存在或不属于该用户");
        return -1;
    }
    if (resolved_account_id > 0) {
        if (account_usecase_check_permission(pool,
                                             cmd->ledger_id,
                                             cmd->user_id,
                                             resolved_account_id,
                                             MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无操作权限");
            return -1;
        }
    }

    int64_t id = asset_insert((csilk_db_pool_t*)pool,
                              asset.user_id,
                              asset.category_id,
                              resolved_account_id,
                              asset.name,
                              asset.account_no,
                              money_to_double(asset.current_value),
                              currency,
                              asset.note,
                              quantity_to_double(asset.quantity),
                              money_to_double(asset.cost_basis),
                              price_to_double(asset.net_value),
                              asset.symbol,
                              asset.quote_source,
                              asset.cost_method);
    if (id <= 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "创建失败");
        return -1;
    }

    if (mf_asset_is_investment_type_str(asset.asset_type) &&
        decimal_is_positive(asset.net_value.unit_price)) {
        char      today_str[16];
        time_t    now_t = time(NULL);
        struct tm tm_now;
        localtime_r(&now_t, &tm_now);
        strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);
        mf_market_repo_record_price_history_ex(
            pool, id, today_str, asset.net_value, price_zero(cur), cur, false, "initial");
    }

    out_res->code = 0;
    out_res->id = id;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
asset_usecase_update(void* pool, const update_asset_cmd_t* cmd, asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || cmd->id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少 id");
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    if (!asset_exists(db_pool, cmd->user_id, cmd->id)) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }

    csilk_json_t* cur = asset_get_raw(db_pool, cmd->user_id, cmd->id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }

    int64_t cur_ledger_id = 0, cur_account_id = 0;
    if (asset_get_ledger_and_account(db_pool, cmd->id, &cur_ledger_id, &cur_account_id) == 0 &&
        (cur_account_id > 0 || cur_ledger_id > 0)) {
        if (account_usecase_check_permission(
                pool, cur_ledger_id, cmd->user_id, cur_account_id, MF_ACCOUNT_ACTION_WRITE_TX) !=
            0) {
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无操作权限");
            return -1;
        }
    }

    const csilk_json_t* cr = csilk_json_array_get(cur, 0);
    const char* name = (cmd->name && cmd->name[0]) ? cmd->name : csilk_json_get_string(cr, "name");
    const char* account_no =
        cmd->account_no ? cmd->account_no : csilk_json_get_string(cr, "account_no");
    const char* currency =
        (cmd->currency && cmd->currency[0]) ? cmd->currency : csilk_json_get_string(cr, "currency");
    const char* note = cmd->note ? cmd->note : csilk_json_get_string(cr, "note");
    const char* symbol = cmd->symbol ? cmd->symbol : csilk_json_get_string(cr, "symbol");
    const char* quote_source =
        cmd->quote_source ? cmd->quote_source : csilk_json_get_string(cr, "quote_source");
    const char* asset_type = csilk_json_get_string(cr, "asset_type");

    /* RF-2: 成本结转方法变更检查与防篡改规则（延迟到事务作用域内执行写操作） */
    int need_update_cost_method = 0;
    if (cmd->cost_method && cmd->cost_method[0] != '\0') {
        if (!mf_asset_rule_is_valid_cost_method(cmd->cost_method)) {
            csilk_json_free(cur);
            out_res->code = 1002;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "无效的成本结转方法: 仅支持 weighted_average 或 fifo");
            return -1;
        }

        const char* cur_method = csilk_json_get_string(cr, "cost_method");
        if (!cur_method || cur_method[0] == '\0') {
            cur_method = "weighted_average";
        }

        if (strcmp(cmd->cost_method, cur_method) != 0) {
            int tx_cnt = asset_count_transactions(db_pool, cmd->user_id, cmd->id);
            if (tx_cnt > 0) {
                csilk_json_free(cur);
                out_res->code = 1004;
                snprintf(out_res->message,
                         sizeof(out_res->message),
                         "资产已存在交易记录，禁止变更成本结转方法");
                return -1;
            }
            need_update_cost_method = 1;
        }
    }

    int is_investment = mf_asset_is_investment_type_str(asset_type);

    /* 账户重挂：body 携带 account_id 时生效；>0 须属于该用户否则 1002，<=0 沿资产账本兜底默认账户 */
    int64_t reattach_acct = 0;
    int     need_reattach = 0;
    if (cmd->has_account_id) {
        int64_t asset_ledger = asset_get_ledger_id(db_pool, cmd->user_id, cmd->id);
        reattach_acct =
            asset_resolve_account_id(db_pool, cmd->user_id, asset_ledger, cmd->account_id);
        if (cmd->account_id > 0 && reattach_acct <= 0) {
            csilk_json_free(cur);
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "账户不存在或不属于该用户");
            return -1;
        }
        if (reattach_acct > 0) {
            if (account_usecase_check_permission(
                    pool, asset_ledger, cmd->user_id, reattach_acct, MF_ACCOUNT_ACTION_WRITE_TX) !=
                0) {
                csilk_json_free(cur);
                out_res->code = 1004;
                snprintf(
                    out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无操作权限");
                return -1;
            }
        }
        need_reattach = 1;
    }

    if (is_investment &&
        (cmd->has_net_value || cmd->has_quantity || cmd->has_cost_basis || cmd->has_unit_cost)) {
        double old_qty = db_get_num(cr, "quantity");
        double old_cost = db_get_num(cr, "cost_basis");
        double old_net = db_get_num(cr, "net_value");
        double old_current = db_get_num(cr, "current_value");

        double new_qty = cmd->has_quantity ? cmd->quantity : old_qty;
        double new_net = cmd->has_net_value ? cmd->net_value : old_net;
        double new_cost = cmd->has_cost_basis ? cmd->cost_basis : old_cost;

        /* Pre-compute values before starting the transaction scope */
        currency_t asset_currency = currency_from_str(currency);

        quantity_t qty_obj;
        quantity_from_double(new_qty, 4, &qty_obj);

        if (cmd->has_unit_cost && !cmd->has_cost_basis && cmd->unit_cost >= 0.0 && new_qty > 0.0) {
            price_t uc_obj;
            money_t uc_total;
            price_from_double(cmd->unit_cost, 4, asset_currency, &uc_obj);
            if (price_times_quantity(uc_obj, qty_obj, &uc_total) == DECIMAL_OK) {
                new_cost = money_to_double(uc_total);
            }
        }

        price_t net_obj;
        price_from_double(new_net, 4, asset_currency, &net_obj);

        /* Multiply: money_t (2 decimal places) = price_times_quantity(net_obj, qty_obj, &new_val_m) */
        money_t new_val_m;
        if (price_times_quantity(net_obj, qty_obj, &new_val_m) != DECIMAL_OK) {
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "金额计算溢出");
            return -1;
        }

        money_t old_val_m;
        money_from_double(old_current, asset_currency, &old_val_m);

        money_t delta_m;
        if (money_sub(new_val_m, old_val_m, &delta_m) != DECIMAL_OK) {
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "金额计算溢出");
            return -1;
        }

        db_tx_scope_t scope;
        if (db_tx_scope_begin(db_pool, "mf_asset_update_investment", &scope) != 0) {
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
            return -1;
        }

        if (need_update_cost_method &&
            asset_update_cost_method(db_pool, cmd->user_id, cmd->id, cmd->cost_method) != 0) {
            db_tx_scope_rollback(db_pool, &scope);
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "更新成本结转方法失败");
            return -1;
        }

        if (!money_is_zero(delta_m)) {
            int b_rc = balance_apply_delta_m(db_pool,
                                             cmd->id,
                                             cmd->user_id,
                                             delta_m,
                                             "asset_netvalue",
                                             cmd->id,
                                             "net_value update");
            if (b_rc != 0) {
                db_tx_scope_rollback(db_pool, &scope);
                csilk_json_free(cur);
                out_res->code = (b_rc == -1) ? 1002 : 1004;
                snprintf(out_res->message, sizeof(out_res->message), "更新资产余额失败");
                return -1;
            }
        }

        double updated_current = money_to_double(new_val_m);
        if (!asset_update_position(db_pool, cmd->user_id, cmd->id, new_net, new_qty, new_cost) ||
            !asset_update_basic(db_pool,
                                cmd->user_id,
                                cmd->id,
                                name,
                                account_no,
                                updated_current,
                                currency,
                                note,
                                symbol,
                                quote_source)) {
            db_tx_scope_rollback(db_pool, &scope);
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "更新资产持仓或基本信息失败");
            return -1;
        }

        if (need_reattach &&
            asset_update_account(db_pool, cmd->user_id, cmd->id, reattach_acct) != 0) {
            db_tx_scope_rollback(db_pool, &scope);
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "账户重挂失败");
            return -1;
        }

        if (ledger_snapshot_invalidate_from(db_pool, cmd->user_id, cmd->id, "1970-01-01") != 0) {
            db_tx_scope_rollback(db_pool, &scope);
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "失效账本快照失败");
            return -1;
        }

        if (cmd->has_net_value && new_net > 0.0) {
            char      today_str[16];
            time_t    now_t = time(NULL);
            struct tm tm_now;
            localtime_r(&now_t, &tm_now);
            strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);

            price_t p_prev = price_zero(asset_currency);
            if (mf_market_repo_get_day_prev_price(db_pool, cmd->id, today_str, &p_prev) != 0 &&
                mf_market_repo_get_prev_price(db_pool, cmd->id, today_str, &p_prev, NULL, 0) != 0 &&
                old_net > 0.0 && fabs(new_net - old_net) > 1e-9) {
                price_from_double(old_net, 4, asset_currency, &p_prev);
            }
            mf_market_repo_record_price_history_ex(
                db_pool, cmd->id, today_str, net_obj, p_prev, asset_currency, false, "manual");
            if (new_qty > 0.0 && decimal_is_positive(p_prev.unit_price)) {
                portfolio_usecase_record_asset_daily_pnl(db_pool,
                                                         cmd->user_id,
                                                         cur_ledger_id,
                                                         cmd->id,
                                                         today_str,
                                                         qty_obj,
                                                         p_prev,
                                                         net_obj,
                                                         asset_currency,
                                                         false);
            }
        }

        if (db_tx_scope_commit(db_pool, &scope) != 0) {
            db_tx_scope_rollback(db_pool, &scope);
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
            return -1;
        }
        csilk_json_free(cur);
        out_res->code = 0;
        snprintf(out_res->message, sizeof(out_res->message), "ok");
        return 0;
    }

    /* 普通资产更新（含 cost_method / 基本信息 / adjustment 流水 / 账户重挂，全量纳入同一事务） */
    db_tx_scope_t scope;
    if (db_tx_scope_begin(db_pool, "mf_asset_update_basic", &scope) != 0) {
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        return -1;
    }

    if (need_update_cost_method &&
        asset_update_cost_method(db_pool, cmd->user_id, cmd->id, cmd->cost_method) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "更新成本结转方法失败");
        return -1;
    }

    double upd_current_val =
        (cmd->current_value != 0.0) ? cmd->current_value : db_get_num(cr, "current_value");
    if (!asset_update_basic(db_pool,
                            cmd->user_id,
                            cmd->id,
                            name,
                            account_no,
                            upd_current_val,
                            currency,
                            note,
                            symbol,
                            quote_source)) {
        db_tx_scope_rollback(db_pool, &scope);
        csilk_json_free(cur);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "更新失败");
        return -1;
    }

    if (need_reattach && asset_update_account(db_pool, cmd->user_id, cmd->id, reattach_acct) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "账户重挂失败");
        return -1;
    }

    if (db_tx_scope_commit(db_pool, &scope) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        return -1;
    }

    csilk_json_free(cur);
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
asset_usecase_delete(void* pool, const delete_asset_cmd_t* cmd, asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || cmd->id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少 id");
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;

    int64_t del_ledger = 0, del_acct = 0;
    if (asset_get_ledger_and_account(db_pool, cmd->id, &del_ledger, &del_acct) == 0 &&
        (del_acct > 0 || del_ledger > 0)) {
        if (account_usecase_check_permission(
                pool, del_ledger, cmd->user_id, del_acct, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无操作权限");
            return -1;
        }
    }

    int has_tx = 0;
    if (asset_has_transactions(db_pool, cmd->user_id, cmd->id, &has_tx) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询关联交易失败");
        return -1;
    }
    if (has_tx) {
        out_res->code = 1004;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "该资产存在关联交易记录，无法直接删除，请先清理交易或归档资产");
        return -1;
    }

    if (!asset_delete(db_pool, cmd->user_id, cmd->id)) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在或删除失败");
        return -1;
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
asset_usecase_get(
    void* pool, int64_t user_id, int64_t caller_user_id, int64_t id, csilk_json_t** out_json)
{
    if (!out_json) {
        return -1;
    }
    *out_json = NULL;

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    csilk_json_t*    result = asset_get(db_pool, user_id, caller_user_id, id);
    if (!result || csilk_json_array_size(result) == 0) {
        if (result) {
            csilk_json_free(result);
        }
        return 1003;
    }

    const csilk_json_t* row = csilk_json_array_get(result, 0);
    bool                mask_bal = csilk_json_get_bool(row, "is_balance_masked");
    bool                mask_acc = csilk_json_get_bool(row, "is_account_no_masked");
    csilk_json_t*       resp = csilk_json_object();
    csilk_json_add_number(resp, "id", db_get_num(row, "id"));
    csilk_json_add_number(resp, "ledger_id", db_get_num(row, "ledger_id"));
    csilk_json_add_number(resp, "category_id", db_get_num(row, "category_id"));
    csilk_json_add_string(resp, "name", csilk_json_get_string(row, "name"));
    csilk_json_add_string(resp, "account_no", csilk_json_get_string(row, "account_no"));
    csilk_json_add_bool(resp, "is_account_no_masked", mask_acc);
    csilk_json_add_number(resp, "current_value", db_get_num(row, "current_value"));
    csilk_json_add_bool(resp, "is_balance_masked", mask_bal);
    csilk_json_add_string(resp, "currency", csilk_json_get_string(row, "currency"));
    csilk_json_add_string(resp, "note", csilk_json_get_string(row, "note"));
    csilk_json_add_string(resp, "category_name", csilk_json_get_string(row, "category_name"));
    csilk_json_add_number(resp, "account_id", db_get_num(row, "account_id"));
    csilk_json_add_string(resp, "account_name", csilk_json_get_string(row, "account_name"));
    csilk_json_add_string(resp, "institution", csilk_json_get_string(row, "institution"));
    csilk_json_add_string(resp, "asset_type", csilk_json_get_string(row, "asset_type"));
    csilk_json_add_number(resp, "quantity", db_get_num(row, "quantity"));
    csilk_json_add_number(resp, "cost_basis", db_get_num(row, "cost_basis"));
    csilk_json_add_number(resp, "net_value", db_get_num(row, "net_value"));
    csilk_json_add_string(resp, "created_at", csilk_json_get_string(row, "created_at"));
    csilk_json_add_string(resp, "updated_at", csilk_json_get_string(row, "updated_at"));

    csilk_json_t* tx_rows = asset_transactions(db_pool, user_id, caller_user_id, id);
    csilk_json_t* transactions = csilk_json_array();
    if (tx_rows) {
        size_t n = csilk_json_array_size(tx_rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* tr = csilk_json_array_get(tx_rows, i);
            csilk_json_t* item = csilk_json_object();
            csilk_json_add_number(item, "id", db_get_num(tr, "id"));
            csilk_json_add_number(item, "asset_id", db_get_num(tr, "asset_id"));
            csilk_json_add_string(
                item, "transaction_type", csilk_json_get_string(tr, "transaction_type"));
            if (mask_bal) {
                csilk_json_add_number(item, "amount", 0.0);
                csilk_json_add_number(item, "quantity", 0.0);
                csilk_json_add_number(item, "price_per_unit", 0.0);
                csilk_json_add_bool(item, "is_balance_masked", true);
            } else {
                csilk_json_add_number(item, "amount", db_get_num(tr, "amount"));
                csilk_json_add_number(item, "quantity", db_get_num(tr, "quantity"));
                csilk_json_add_number(item, "price_per_unit", db_get_num(tr, "price_per_unit"));
                csilk_json_add_bool(item, "is_balance_masked", false);
            }
            csilk_json_add_string(item, "currency", csilk_json_get_string(tr, "currency"));
            csilk_json_add_string(
                item, "transaction_date", csilk_json_get_string(tr, "transaction_date"));
            csilk_json_add_string(item, "note", csilk_json_get_string(tr, "note"));
            csilk_json_add_string(item, "created_at", csilk_json_get_string(tr, "created_at"));
            csilk_json_array_append(transactions, item);
        }
        csilk_json_free(tx_rows);
    }
    csilk_json_add_array(resp, "transactions", transactions);

    /* ── 扩展：区间收益 + 当日涨跌 + 组合权重 ─────────────────── */

    /* 1. 区间收益（1M/3M/6M/1Y/ALL）：从价格历史序列计算 */
    int64_t aid64 = db_get_int(row, "id");
    /* 取过去 365 天的价格序列 */
    char today_str[16], year_ago_str[16];
    {
        time_t    now_t = time(NULL);
        struct tm tm_now;
        localtime_r(&now_t, &tm_now);
        strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);
        time_t    year_ago = now_t - 365 * 86400;
        struct tm tm_y;
        localtime_r(&year_ago, &tm_y);
        strftime(year_ago_str, sizeof(year_ago_str), "%Y-%m-%d", &tm_y);
    }
    csilk_json_t* price_rows =
        mf_market_repo_price_history_range(db_pool, user_id, aid64, year_ago_str, today_str);
    if (price_rows && csilk_json_array_size(price_rows) >= 1) {
        size_t            pn = csilk_json_array_size(price_rows);
        mf_price_point_t* series = (mf_price_point_t*)calloc(pn, sizeof(mf_price_point_t));
        if (series) {
            for (size_t i = 0; i < pn; i++) {
                const csilk_json_t* pr = csilk_json_array_get(price_rows, i);
                const char*         pd = csilk_json_get_string(pr, "price_date");
                const char*         cur = csilk_json_get_string(pr, "currency");
                currency_t          c = cur ? currency_from_str(cur) : currency_from_str("CNY");
                if (pd) {
                    snprintf(series[i].date, sizeof(series[i].date), "%s", pd);
                }
                double pv = db_get_num(pr, "price");
                price_from_double(pv, 4, c, &series[i].price);
            }
            if (pn >= 2) {
                mf_interval_returns_t rets;
                memset(&rets, 0, sizeof(rets));
                if (mf_interval_returns_from_series(series, pn, today_str, &rets) == 0) {
                    csilk_json_t* ret_obj = csilk_json_object();
                    csilk_json_add_number(ret_obj, "ret_1m", rets.ret_1m);
                    csilk_json_add_bool(ret_obj, "valid_1m", rets.valid_1m ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_3m", rets.ret_3m);
                    csilk_json_add_bool(ret_obj, "valid_3m", rets.valid_3m ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_6m", rets.ret_6m);
                    csilk_json_add_bool(ret_obj, "valid_6m", rets.valid_6m ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_1y", rets.ret_1y);
                    csilk_json_add_bool(ret_obj, "valid_1y", rets.valid_1y ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_all", rets.ret_all);
                    csilk_json_add_bool(ret_obj, "valid_all", rets.valid_all ? 1 : 0);
                    csilk_json_add_object(resp, "interval_returns", ret_obj);
                } else {
                    csilk_json_add_object(resp, "interval_returns", NULL);
                }
            }

            /* 2. 当日涨跌与当日盈亏（基于最新净值与上一净值日净值） */
            if (!mask_bal) {
                const csilk_json_t* last_pr = csilk_json_array_get(price_rows, pn - 1);
                const char*         last_cur_s = csilk_json_get_string(last_pr, "currency");
                currency_t last_cur = currency_from_str(last_cur_s ? last_cur_s : "CNY");
                double     last_prev_p = db_get_num(last_pr, "prev_price");
                bool       last_est = db_get_int(last_pr, "is_estimated") != 0;
                const char* last_date = csilk_json_get_string(last_pr, "price_date");

                price_t prev_nv = price_zero(last_cur);
                if (last_prev_p > 0.0) {
                    price_from_double(last_prev_p, 4, last_cur, &prev_nv);
                } else if (pn >= 2) {
                    prev_nv = series[pn - 2].price;
                }

                if (last_date && last_date[0]) {
                    csilk_json_add_string(resp, "nav_date", last_date);
                }
                csilk_json_add_bool(resp, "is_estimated", last_est);

                if (decimal_is_positive(prev_nv.unit_price)) {
                    csilk_json_add_number(resp, "prev_net_value", price_to_double(prev_nv));

                    mf_price_point_t pair_pts[2];
                    memset(pair_pts, 0, sizeof(pair_pts));
                    pair_pts[0].price = prev_nv;
                    pair_pts[1] = series[pn - 1];

                    money_t daily_change;
                    double  daily_pct = 0.0;
                    if (mf_daily_change_from_series(pair_pts, 2, &daily_change, &daily_pct) == 0) {
                        csilk_json_t* daily_obj = csilk_json_object();
                        char          chg_str[64];
                        money_to_string(daily_change, chg_str, sizeof(chg_str));
                        csilk_json_add_string(daily_obj, "change", chg_str);
                        csilk_json_add_number(daily_obj, "pct", daily_pct);
                        csilk_json_add_object(resp, "daily_change", daily_obj);
                    }

                    double cur_qty_d = db_get_num(row, "quantity");
                    double cur_nv_d = db_get_num(row, "net_value");
                    if (cur_qty_d > 0.0 && last_date && last_date[0]) {
                        mf_holding_item_t hit = {0};
                        hit.asset_id = aid64;
                        hit.currency = last_cur;
                        quantity_from_double(cur_qty_d, 4, &hit.quantity);
                        price_from_double(
                            cur_nv_d > 0.0 ? cur_nv_d : price_to_double(series[pn - 1].price),
                            4,
                            last_cur,
                            &hit.net_value);
                        hit.prev_net_value = prev_nv;
                        snprintf(hit.nav_date, sizeof(hit.nav_date), "%.*s", 10, last_date);
                        hit.is_estimated = last_est;

                        csilk_json_t* day_rows = portfolio_repo_get_asset_day_trades(
                            db_pool, user_id, aid64, hit.nav_date);
                        size_t                      day_cnt = day_rows ? csilk_json_array_size(day_rows) : 0;
                        mf_portfolio_trade_event_t* day_events =
                            day_cnt > 0 ? (mf_portfolio_trade_event_t*)calloc(
                                              day_cnt, sizeof(mf_portfolio_trade_event_t))
                                        : NULL;
                        if (day_rows && day_cnt > 0 && day_events) {
                            for (size_t di = 0; di < day_cnt; di++) {
                                const csilk_json_t* dr = csilk_json_array_get(day_rows, di);
                                day_events[di].asset_id = aid64;
                                const char* dtp = csilk_json_get_string(dr, "transaction_type");
                                if (dtp) {
                                    snprintf(
                                        day_events[di].type, sizeof(day_events[di].type), "%s", dtp);
                                }
                                const char* dtd = csilk_json_get_string(dr, "transaction_date");
                                if (dtd && dtd[0]) {
                                    snprintf(day_events[di].tx_date,
                                             sizeof(day_events[di].tx_date),
                                             "%.*s",
                                             10,
                                             dtd);
                                }
                                const char* dcur_s = csilk_json_get_string(dr, "currency");
                                currency_t  dcur =
                                    (dcur_s && dcur_s[0]) ? currency_from_str(dcur_s) : last_cur;
                                day_events[di].quantity = db_get_quantity(dr, "quantity");
                                day_events[di].amount = db_get_money(dr, "amount", dcur);
                                day_events[di].price = db_get_price(dr, "price_per_unit", dcur);
                                day_events[di].fee = db_get_money(dr, "fee", dcur);
                            }
                        }
                        if (day_rows) {
                            csilk_json_free(day_rows);
                        }
                        mf_portfolio_rule_calc_daily_pnl(&hit, 1, day_events, day_cnt, today_str);
                        free(day_events);
                        if (hit.has_daily_pnl) {
                            csilk_json_add_number(
                                resp,
                                "daily_pnl",
                                mf_round_to_decimals(money_to_double(hit.daily_pnl), 2));
                        }
                    }
                }
            }

            free(series);
        }
    }
    if (price_rows) {
        csilk_json_free(price_rows);
    }

    /* 3. 组合权重（占该资产所属账本全部非负债资产市值比例，按本位币折算） */
    if (mask_bal) {
        csilk_json_add_number(resp, "portfolio_weight", 0.0);
    } else {
        int64_t ledger_id = db_get_int(row, "ledger_id");
        if (ledger_id <= 0) {
            ledger_id = ledger_get_default(db_pool, user_id);
        }
        currency_t  base_cur = currency_from_str("CNY");
        const char* self_cur_str = csilk_json_get_string(row, "currency");
        currency_t  self_cur = currency_from_str(self_cur_str ? self_cur_str : "CNY");
        money_t     self_val_m = db_get_money(row, "current_value", self_cur);
        money_t     self_base = exchange_rate_convert_m(self_val_m, base_cur);

        csilk_json_t* all_rows = asset_list_values_with_type(db_pool, user_id, ledger_id);

        money_t total_mkt_base = money_zero(base_cur);
        if (all_rows) {
            size_t tn = csilk_json_array_size(all_rows);
            for (size_t i = 0; i < tn; i++) {
                const csilk_json_t* item = csilk_json_array_get(all_rows, i);
                const char*         cur_s = csilk_json_get_string(item, "currency");
                currency_t          item_cur = currency_from_str(cur_s ? cur_s : "CNY");
                money_t             item_val = db_get_money(item, "current_value", item_cur);
                money_t             item_base = exchange_rate_convert_m(item_val, base_cur);
                money_t             sum;
                if (money_add(total_mkt_base, item_base, &sum) == DECIMAL_OK) {
                    total_mkt_base = sum;
                }
            }
            csilk_json_free(all_rows);
        }

        double weight = 0.0;
        if (!money_is_zero(total_mkt_base) && !money_is_negative(total_mkt_base) &&
            !money_is_zero(self_base) && !money_is_negative(self_base)) {
            decimal_t w_dec;
            if (decimal_div(self_base.amount, total_mkt_base.amount, 6, ROUND_HALF_UP, &w_dec) ==
                DECIMAL_OK) {
                weight = decimal_to_double(w_dec);
            }
        }
        csilk_json_add_number(resp, "portfolio_weight", weight);
    }

    csilk_json_free(result);

    *out_json = resp;
    return 0;
}

int
asset_usecase_query(void*                       pool,
                    const query_asset_filter_t* filter,
                    csilk_json_t**              out_list,
                    int64_t*                    out_total)
{
    if (!out_list || !out_total || !filter) {
        return -1;
    }
    *out_list = asset_list((csilk_db_pool_t*)pool,
                           filter->user_id,
                           filter->caller_user_id,
                           filter->ledger_id,
                           filter->page,
                           filter->page_size,
                           filter->category_id,
                           filter->account_id,
                           out_total);
    return (*out_list != NULL) ? 0 : -1;
}

int
asset_usecase_query_logs(void*                           pool,
                         const query_asset_log_filter_t* filter,
                         csilk_json_t**                  out_list,
                         int64_t*                        out_total)
{
    if (!out_list || !out_total || !filter) {
        return -1;
    }
    *out_list = asset_balance_logs_list((csilk_db_pool_t*)pool,
                                        filter->user_id,
                                        filter->caller_user_id,
                                        filter->page,
                                        filter->page_size,
                                        filter->asset_id,
                                        out_total);
    return (*out_list != NULL) ? 0 : -1;
}

int
asset_usecase_validate_rebuild_single(void*                   pool,
                                      int64_t                 user_id,
                                      int64_t                 id,
                                      asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* cur = asset_get_raw((csilk_db_pool_t*)pool, user_id, id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }
    csilk_json_free(cur);
    return 0;
}

int
asset_usecase_rebuild_single(void*                   pool,
                             int64_t                 user_id,
                             int64_t                 id,
                             csilk_json_t**          out_data,
                             asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    csilk_json_t*    cur = asset_get_raw(db_pool, user_id, id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }

    const csilk_json_t* row = csilk_json_array_get(cur, 0);
    const char*         asset_type = csilk_json_get_string(row, "asset_type");
    int                 is_investment = mf_asset_is_investment_type_str(asset_type);
    csilk_json_free(cur);

    csilk_json_t* data = csilk_json_object();

    if (is_investment) {
        ledger_position_state_t pos_state = {0};
        if (ledger_rebuild_position(db_pool, user_id, id, &pos_state) != 0) {
            csilk_json_free(data);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "持仓重建失败");
            return -1;
        }
        char q_buf[64], c_buf[64], nv_buf[64], cv_buf[64], rp_buf[64], up_buf[64];
        quantity_to_string(pos_state.quantity, q_buf, sizeof(q_buf));
        money_to_string(pos_state.cost_basis, c_buf, sizeof(c_buf));
        price_to_string(pos_state.net_value, nv_buf, sizeof(nv_buf));
        money_to_string(pos_state.current_value, cv_buf, sizeof(cv_buf));
        money_to_string(pos_state.realized_pnl, rp_buf, sizeof(rp_buf));
        money_to_string(pos_state.unrealized_pnl, up_buf, sizeof(up_buf));

        csilk_json_add_number(data, "asset_id", (double)id);
        csilk_json_add_string(data, "quantity", q_buf);
        csilk_json_add_string(data, "cost_basis", c_buf);
        csilk_json_add_string(data, "net_value", nv_buf);
        csilk_json_add_string(data, "current_value", cv_buf);
        csilk_json_add_string(data, "realized_pnl", rp_buf);
        csilk_json_add_string(data, "unrealized_pnl", up_buf);
    } else {
        ledger_account_state_t acc_state = {0};
        if (ledger_rebuild_account(db_pool, user_id, id, &acc_state) != 0) {
            csilk_json_free(data);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "账户余额重建失败");
            return -1;
        }
        char bal_buf[64];
        money_to_string(acc_state.balance, bal_buf, sizeof(bal_buf));

        csilk_json_add_number(data, "asset_id", (double)id);
        csilk_json_add_string(data, "balance", bal_buf);
        csilk_json_add_number(data, "tx_count", (double)acc_state.tx_count);
    }

    if (out_data) {
        *out_data = data;
    } else {
        csilk_json_free(data);
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
asset_usecase_rebuild_all(void* pool, int64_t user_id, asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    if (ledger_rebuild_portfolio(db_pool, user_id) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "组合账本重建失败");
        return -1;
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
