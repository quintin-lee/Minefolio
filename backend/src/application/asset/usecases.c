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

    char        idem_buf[128] = {0};
    const char* idem_key = NULL;
    if (mf_normalize_idempotency_key(cmd->idempotency_key, idem_buf, sizeof(idem_buf), &idem_key) !=
        0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Idempotency-Key 过长");
        return -1;
    }

    const char* currency = (cmd->currency && cmd->currency[0]) ? cmd->currency : "CNY";
    currency_t  cur = currency_from_str(currency);

    {
        char cid_s[32];
        snprintf(cid_s, sizeof(cid_s), "%lld", (long long)cmd->category_id);
        csilk_json_t* cat_rows = csilk_db_query_param_json(
            (csilk_db_pool_t*)pool,
            "SELECT COALESCE(ledger_id, 0) AS ledger_id FROM categories WHERE id=?",
            (const char*[]){cid_s, NULL});
        if (!cat_rows || csilk_json_array_size(cat_rows) == 0) {
            if (cat_rows) {
                csilk_json_free(cat_rows);
            }
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "资产分类不存在");
            return -1;
        }
        int64_t cat_lid = db_get_int(csilk_json_array_get(cat_rows, 0), "ledger_id");
        csilk_json_free(cat_rows);
        if (cmd->ledger_id > 0 && cat_lid > 0 && cat_lid != cmd->ledger_id) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "资产分类不属于当前账本");
            return -1;
        }
    }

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

    mf_parse_money_str(cmd->current_value_str, cur, &asset.current_value);
    mf_parse_quantity_str(cmd->quantity_str, &asset.quantity);
    mf_parse_money_str(cmd->cost_basis_str, cur, &asset.cost_basis);
    mf_parse_price_str(cmd->net_value_str, cur, &asset.net_value);

    if (cmd->has_unit_cost && (cmd->unit_cost_str && cmd->unit_cost_str[0]) &&
        !money_is_positive(asset.cost_basis) && quantity_is_positive(asset.quantity)) {
        price_t uc_p;
        money_t total_cb;
        mf_parse_price_str(cmd->unit_cost_str, cur, &uc_p);
        if (decimal_is_positive(uc_p.unit_price) &&
            price_times_quantity(uc_p, asset.quantity, &total_cb) == DECIMAL_OK) {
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

    if (idem_key) {
        int64_t existing_id = mf_db_find_id_by_idempotency_key(
            (csilk_db_pool_t*)pool, MF_IDEM_TABLE_ASSETS, cmd->user_id, idem_key);
        if (existing_id > 0) {
            out_res->code = 0;
            out_res->id = existing_id;
            snprintf(out_res->message, sizeof(out_res->message), "ok");
            return 0;
        }
    }

    char cv_str[64], qty_str[64], cb_str[64], nv_str[64];
    money_to_string(asset.current_value, cv_str, sizeof(cv_str));
    quantity_to_string_fixed(asset.quantity, 8, qty_str, sizeof(qty_str));
    money_to_string(asset.cost_basis, cb_str, sizeof(cb_str));
    price_to_string_fixed(asset.net_value, 8, nv_str, sizeof(nv_str));

    int64_t id = asset_insert_str_key((csilk_db_pool_t*)pool,
                                      asset.user_id,
                                      asset.category_id,
                                      resolved_account_id,
                                      asset.name,
                                      asset.account_no,
                                      cv_str,
                                      currency,
                                      asset.note,
                                      qty_str,
                                      cb_str,
                                      nv_str,
                                      asset.symbol,
                                      asset.quote_source,
                                      asset.cost_method,
                                      idem_key);
    if (id <= 0) {
        if (idem_key) {
            int64_t existing_id = mf_db_find_id_by_idempotency_key(
                (csilk_db_pool_t*)pool, MF_IDEM_TABLE_ASSETS, cmd->user_id, idem_key);
            if (existing_id > 0) {
                out_res->code = 0;
                out_res->id = existing_id;
                snprintf(out_res->message, sizeof(out_res->message), "ok");
                return 0;
            }
        }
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
        currency_t asset_currency = currency_from_str(currency);
        quantity_t old_qty_q = db_get_quantity(cr, "quantity");
        money_t    old_cost_m = db_get_money(cr, "cost_basis", asset_currency);
        price_t    old_net_p = db_get_price(cr, "net_value", asset_currency);
        money_t    old_val_m = db_get_money(cr, "current_value", asset_currency);

        quantity_t qty_obj = old_qty_q;
        if (cmd->has_quantity) {
            if (cmd->quantity_str && cmd->quantity_str[0] &&
                quantity_from_string(cmd->quantity_str, &qty_obj) != DECIMAL_OK) {
                csilk_json_free(cur);
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "持仓份额格式无效");
                return -1;
            }
            if (!(cmd->quantity_str && cmd->quantity_str[0])) {
                qty_obj = quantity_zero();
            }
            if (quantity_is_negative(qty_obj)) {
                csilk_json_free(cur);
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "持仓份额不能为负数");
                return -1;
            }
        }

        price_t net_obj = old_net_p;
        if (cmd->has_net_value) {
            if (cmd->net_value_str && cmd->net_value_str[0] &&
                price_from_string(cmd->net_value_str, asset_currency, &net_obj) != DECIMAL_OK) {
                csilk_json_free(cur);
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "最新净值格式无效");
                return -1;
            }
            if (!(cmd->net_value_str && cmd->net_value_str[0])) {
                net_obj = price_zero(asset_currency);
            }
            if (decimal_is_negative(net_obj.unit_price)) {
                csilk_json_free(cur);
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "最新净值不能为负数");
                return -1;
            }
        }

        money_t cost_obj = old_cost_m;
        if (cmd->has_cost_basis) {
            if (cmd->cost_basis_str && cmd->cost_basis_str[0] &&
                money_from_string(cmd->cost_basis_str, asset_currency, &cost_obj) != DECIMAL_OK) {
                csilk_json_free(cur);
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "成本基础格式无效");
                return -1;
            }
            if (!(cmd->cost_basis_str && cmd->cost_basis_str[0])) {
                cost_obj = money_zero(asset_currency);
            }
            if (money_is_negative(cost_obj)) {
                csilk_json_free(cur);
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "成本基础不能为负数");
                return -1;
            }
        } else if (cmd->has_unit_cost && (cmd->unit_cost_str && cmd->unit_cost_str[0])) {
            price_t uc_obj;
            money_t uc_total;
            if (price_from_string(cmd->unit_cost_str, asset_currency, &uc_obj) != DECIMAL_OK ||
                decimal_is_negative(uc_obj.unit_price)) {
                csilk_json_free(cur);
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "单位成本无效或不能为负数");
                return -1;
            }
            if (quantity_is_positive(qty_obj) &&
                price_times_quantity(uc_obj, qty_obj, &uc_total) == DECIMAL_OK) {
                cost_obj = uc_total;
            }
        }

        /* Multiply: money_t (2 decimal places) = price_times_quantity(net_obj, qty_obj, &new_val_m) */
        money_t new_val_m;
        if (price_times_quantity(net_obj, qty_obj, &new_val_m) != DECIMAL_OK) {
            csilk_json_free(cur);
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "金额计算溢出");
            return -1;
        }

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

        char new_net_str[64], new_qty_str[64], new_cost_str[64], upd_cur_str[64];
        price_to_string_fixed(net_obj, 8, new_net_str, sizeof(new_net_str));
        quantity_to_string_fixed(qty_obj, 8, new_qty_str, sizeof(new_qty_str));
        money_to_string(cost_obj, new_cost_str, sizeof(new_cost_str));
        money_to_string(new_val_m, upd_cur_str, sizeof(upd_cur_str));
        if (!asset_update_position_str(
                db_pool, cmd->user_id, cmd->id, new_net_str, new_qty_str, new_cost_str) ||
            !asset_update_basic_str(db_pool,
                                    cmd->user_id,
                                    cmd->id,
                                    name,
                                    account_no,
                                    upd_cur_str,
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

        if (cmd->has_net_value && decimal_is_positive(net_obj.unit_price)) {
            char      today_str[16];
            time_t    now_t = time(NULL);
            struct tm tm_now;
            localtime_r(&now_t, &tm_now);
            strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);

            price_t p_prev = price_zero(asset_currency);
            if (mf_market_repo_get_day_prev_price(db_pool, cmd->id, today_str, &p_prev) != 0 &&
                mf_market_repo_get_prev_price(db_pool, cmd->id, today_str, &p_prev, NULL, 0) != 0 &&
                decimal_is_positive(old_net_p.unit_price) &&
                decimal_cmp(net_obj.unit_price, old_net_p.unit_price) != 0) {
                p_prev = old_net_p;
            }
            db_tx_scope_t pnl_sp;
            if (db_tx_scope_begin(db_pool, "mf_asset_update_pnl_sp", &pnl_sp) == 0) {
                int sp_rc = mf_market_repo_record_price_history_ex(
                    db_pool, cmd->id, today_str, net_obj, p_prev, asset_currency, false, "manual");
                if (sp_rc == 0 && quantity_is_positive(qty_obj) &&
                    decimal_is_positive(p_prev.unit_price)) {
                    (void)portfolio_usecase_record_asset_daily_pnl(db_pool,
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
                if (sp_rc == 0 && db_tx_scope_commit(db_pool, &pnl_sp) == 0) {
                    /* optional daily snapshot recorded */
                } else {
                    db_tx_scope_rollback(db_pool, &pnl_sp);
                }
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

    currency_t upd_cur_t = currency_from_str(currency);
    money_t    old_cash_val_m = db_get_money(cr, "current_value", upd_cur_t);
    money_t    upd_val_m = old_cash_val_m;
    if (cmd->current_value_str && cmd->current_value_str[0]) {
        mf_parse_money_str(cmd->current_value_str, upd_cur_t, &upd_val_m);
    }
    char upd_val_str[64];
    money_to_string(upd_val_m, upd_val_str, sizeof(upd_val_str));
    if (!asset_update_basic_str(db_pool,
                                cmd->user_id,
                                cmd->id,
                                name,
                                account_no,
                                upd_val_str,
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

    if (money_cmp(upd_val_m, old_cash_val_m) != 0 &&
        ledger_snapshot_invalidate_from(db_pool, cmd->user_id, cmd->id, "1970-01-01") != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "失效账本快照失败");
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

static int64_t
asset_count_optional_ref(csilk_db_pool_t*  db_pool,
                         const char*       sp_name,
                         const char*       sql,
                         const char* const params[])
{
    db_tx_scope_t ref_sp;
    if (db_tx_scope_begin(db_pool, sp_name, &ref_sp) != 0) {
        return 0;
    }
    int64_t       cnt = 0;
    csilk_json_t* rows = csilk_db_query_param_json(db_pool, sql, (const char**)params);
    if (rows) {
        if (csilk_json_array_size(rows) > 0) {
            cnt = db_get_int(csilk_json_array_get(rows, 0), "cnt");
        }
        csilk_json_free(rows);
        if (db_tx_scope_commit(db_pool, &ref_sp) != 0) {
            db_tx_scope_rollback(db_pool, &ref_sp);
        }
    } else {
        db_tx_scope_rollback(db_pool, &ref_sp);
    }
    return cnt;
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
    if (asset_get_ledger_and_account(db_pool, cmd->id, &del_ledger, &del_acct) == 0) {
        if (cmd->ledger_id > 0 && del_ledger > 0 && del_ledger != cmd->ledger_id) {
            out_res->code = 1003;
            snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
            return -1;
        }
        if (del_acct > 0 || del_ledger > 0) {
            if (account_usecase_check_permission(
                    pool, del_ledger, cmd->user_id, del_acct, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                out_res->code = 1004;
                snprintf(
                    out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无操作权限");
                return -1;
            }
        }
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(db_pool, "mf_asset_delete", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "开启数据库事务失败");
        return -1;
    }

    int has_tx = 0;
    if (asset_has_transactions(db_pool, cmd->user_id, cmd->id, &has_tx) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询关联交易失败");
        return -1;
    }
    if (has_tx) {
        db_tx_scope_rollback(db_pool, &scope);
        out_res->code = 1004;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "该资产存在关联交易记录，无法直接删除，请先清理交易或归档资产");
        return -1;
    }

    {
        char aid_s[32];
        snprintf(aid_s, sizeof(aid_s), "%lld", (long long)cmd->id);
        int64_t ref_cnt = asset_count_optional_ref(
            db_pool,
            "mf_asset_del_ref_dca",
            "SELECT COUNT(*) AS cnt FROM dca_plans WHERE target_asset_id=? OR funding_asset_id=?",
            (const char*[]){aid_s, aid_s, NULL});
        if (ref_cnt == 0) {
            ref_cnt = asset_count_optional_ref(
                db_pool,
                "mf_asset_del_ref_rec",
                "SELECT COUNT(*) AS cnt FROM recurring_bills "
                "WHERE funding_asset_id=? OR liability_asset_id=?",
                (const char*[]){aid_s, aid_s, NULL});
        }
        if (ref_cnt > 0) {
            db_tx_scope_rollback(db_pool, &scope);
            out_res->code = 1004;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "该资产仍被定投计划或周期账单引用，无法删除");
            return -1;
        }
    }

    if (!asset_delete(db_pool, cmd->user_id, cmd->id)) {
        db_tx_scope_rollback(db_pool, &scope);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在或删除失败");
        return -1;
    }

    if (db_tx_scope_commit(db_pool, &scope) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交删除事务失败");
        return -1;
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
