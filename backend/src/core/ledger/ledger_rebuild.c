#include "common/db_params.h"
#include "core/ledger/ledger_internal.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "common/balance.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

/**
 * @file ledger_rebuild.c
 * @brief 事件溯源状态重建：从交易/审计日志重算持仓与账户余额
 *
 * 设计目标：保证「原始状态 == 重建状态」（original state == rebuild state）。
 * 持仓重建支持两阶段增量：若存在检查点快照，则从快照状态出发，只重放快照
 * 之后的交易；否则从零重放全部买卖。FIFO 资产因批次剩余量无法从快照完整恢复，
 * 强制全量重放。账户余额重建则重放 asset_balance_logs 审计日志。
 */

/* =========================================================================
 * 状态重算与事件溯源重建 (State Rebuild / Event Sourcing Engine)
 * ========================================================================= */

/**
 * @brief 按时间顺序把买卖交易重放到持仓状态上
 *
 * 对每笔交易：
 * - 跳过 exclude_tx_id（用于删除交易前的「排除该笔」重算）；
 * - 买入：调用 ledger_calc_buy_position 累加份额与成本；FIFO 资产额外重建 lot；
 *   若单价非零则更新 latest_price；
 * - 卖出：FIFO 资产优先用 ledger_calc_sell_position_fifo；若因历史数据缺 lot
 *   而失败，退回到加权平均法；累加已实现盈亏。
 *
 * 注意：FIFO 路径会写 transaction_lots，调用方必须处于事务中。
 *
 * @param pool           数据库连接池
 * @param user_id        资产所有者用户 ID
 * @param asset_id       资产 ID
 * @param cur            资产币种
 * @param is_fifo        是否 FIFO 成本法
 * @param exclude_tx_id  重放时跳过的交易 ID（<=0 表示不跳过）
 * @param tx_rows        按日期/id 升序排列的交易行数组
 * @param curr_qty       输入输出：当前持仓份额
 * @param curr_cost      输入输出：当前成本基础
 * @param latest_price   输入输出：最近有效成交单价
 * @param cum_realized   输入输出：累计已实现盈亏
 * @return 0 成功；-1 算术错误或 lot 创建失败
 */
static int
replay_position_transactions(csilk_db_pool_t* pool,
                             int64_t          user_id,
                             int64_t          asset_id,
                             currency_t       cur,
                             bool             is_fifo,
                             int64_t          exclude_tx_id,
                             csilk_json_t*    tx_rows,
                             quantity_t*      curr_qty,
                             money_t*         curr_cost,
                             price_t*         latest_price,
                             money_t*         cum_realized)
{
    size_t n = csilk_json_array_size(tx_rows);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* r = csilk_json_array_get(tx_rows, i);
        int64_t       tx_id = db_get_int(r, "id");
        if (exclude_tx_id > 0 && tx_id == exclude_tx_id) {
            continue;
        }

        const char* type = csilk_json_get_string(r, "transaction_type");
        const char* tx_cur_str = csilk_json_get_string(r, "currency");
        currency_t  tx_cur = (tx_cur_str && tx_cur_str[0]) ? currency_from_str(tx_cur_str) : cur;
        decimal_t   fx_rate = db_get_decimal(r, "fx_rate_to_cny");
        if (!decimal_is_positive(fx_rate)) {
            fx_rate = decimal_zero();
        } else if (tx_cur_str && tx_cur_str[0] && strcasecmp(tx_cur_str, "CNY") != 0 &&
                   strcasecmp(tx_cur_str, "RMB") != 0 && decimal_cmp(fx_rate, decimal_one()) == 0) {
            fx_rate = decimal_zero();
        }
        price_t     p = db_get_price(r, "price_per_unit", tx_cur);
        quantity_t  q = db_get_quantity(r, "quantity");
        money_t     f = db_get_money(r, "fee", tx_cur);
        money_t     amt = db_get_money(r, "amount", tx_cur);
        const char* tx_date = csilk_json_get_string(r, "transaction_date");
        if (!tx_date || !tx_date[0]) {
            tx_date = "1970-01-01 00:00:00";
        }
        if (balance_convert_money_fx_checked(pool, amt, cur, fx_rate, tx_date, &amt) != 0 ||
            balance_convert_money_fx_checked(pool, f, cur, fx_rate, tx_date, &f) != 0 ||
            balance_convert_price_fx_checked(pool, p, cur, fx_rate, tx_date, &p) != 0) {
            return -1;
        }

        if (type && strcmp(type, "buy") == 0) {
            if (!money_is_zero(amt)) {
                money_t tmp;
                if (quantity_add(*curr_qty, q, curr_qty) != DECIMAL_OK ||
                    money_add(*curr_cost, amt, &tmp) != DECIMAL_OK ||
                    money_add(tmp, f, curr_cost) != DECIMAL_OK) {
                    return -1;
                }
            } else if (ledger_calc_buy_position(
                           *curr_qty, *curr_cost, q, p, f, curr_qty, curr_cost) != 0) {
                return -1;
            }
            if (is_fifo) {
                if (ledger_internal_create_buy_lot(
                        pool, user_id, asset_id, tx_id, tx_date, amt, p, q, f) <= 0) {
                    return -1;
                }
            }
            if (!decimal_is_zero(p.unit_price)) {
                *latest_price = p;
            }
        } else if (type && strcmp(type, "sell") == 0) {
            money_t cost_red, real_pnl;
            int     rc;
            if (is_fifo) {
                rc = ledger_calc_sell_position_fifo(
                    pool, user_id, asset_id, q, p, f, curr_qty, curr_cost, &cost_red, &real_pnl);
                if (rc != 0) {
                    // 历史 FIFO 数据可能缺 lot 记录：退回加权平均成本法
                    rc = ledger_calc_sell_position(
                        *curr_qty, *curr_cost, q, p, f, curr_qty, curr_cost, &cost_red, &real_pnl);
                }
            } else {
                rc = ledger_calc_sell_position(
                    *curr_qty, *curr_cost, q, p, f, curr_qty, curr_cost, &cost_red, &real_pnl);
            }
            if (rc != 0) {
                return -1;
            }
            if (money_add(*cum_realized, real_pnl, cum_realized) != DECIMAL_OK) {
                return -1;
            }
        } else if (type && (strcmp(type, "split") == 0 || strcmp(type, "reverse_split") == 0)) {
            bool is_rev = (strcmp(type, "reverse_split") == 0);
            if (ledger_calc_split_position(*curr_qty,
                                           *curr_cost,
                                           *latest_price,
                                           q.units,
                                           is_rev,
                                           curr_qty,
                                           curr_cost,
                                           latest_price) != 0) {
                return -1;
            }
            if (is_fifo && tx_lots_scale_by_asset(pool, user_id, asset_id, q.units, is_rev) != 0) {
                return -1;
            }
        } else if (type && strcmp(type, "stock_dividend") == 0) {
            if (ledger_calc_stock_dividend_position(
                    *curr_qty, *curr_cost, *latest_price, q, curr_qty, curr_cost, latest_price) !=
                0) {
                return -1;
            }
            if (is_fifo &&
                tx_lot_create(
                    pool, user_id, asset_id, tx_id, tx_date, q, price_zero(cur), money_zero(cur)) <=
                    0) {
                return -1;
            }
            if (!decimal_is_positive(latest_price->unit_price) &&
                decimal_is_positive(p.unit_price)) {
                *latest_price = p;
            }
        } else if (type && strcmp(type, "drip") == 0) {
            if (ledger_calc_drip_position(
                    *curr_qty, *curr_cost, q, p, amt, f, curr_qty, curr_cost) != 0) {
                return -1;
            }
            if (is_fifo && ledger_internal_create_buy_lot(
                               pool, user_id, asset_id, tx_id, tx_date, amt, p, q, f) <= 0) {
                return -1;
            }
            if (!decimal_is_zero(p.unit_price)) {
                *latest_price = p;
            }
        }
    }
    return 0;
}

/**
 * @brief 重算并物化投资资产的持仓状态（支持排除指定交易 / 增量快照）
 *
 * 完整流程：
 * 1. 校验参数、开启保存点、解析资产所有者；
 * 2. 读取资产元数据（币种、原始份额/成本/净值、成本法、类别），
 *    仅 stock/fund/bond/crypto 四类参与持仓重算；
 * 3. 两阶段增量决策：exclude_tx_id<=0 且非 FIFO 时尝试取最新快照作为起点；
 *    FIFO 资产强制删除全部 lot 并从零重放；
 * 4. 按「快照检查点之后」或「全部历史」查询买卖交易，调用
 *    replay_position_transactions 重放；无交易且无快照时保留原始基线；
 * 5. 用最新单价计算市值与浮动盈亏；
 * 6. UPDATE assets 的 quantity/cost_basis/net_value/current_value；
 * 7. 可选填充 out_state，提交保存点。
 *
 * @param pool           数据库连接池
 * @param user_id        调用方用户 ID（权限通过所有者解析校验）
 * @param asset_id       目标投资资产 ID
 * @param out_state      输出重算后的持仓状态（可选，可传 NULL）
 * @param exclude_tx_id  重放时排除的交易 ID（<=0 表示全部重放）
 * @return 0 成功；<0 参数非法、权限不足、重放/数据库失败（已回滚）
 */
int
ledger_rebuild_position_ex(csilk_db_pool_t*         pool,
                           int64_t                  user_id,
                           int64_t                  asset_id,
                           ledger_position_state_t* out_state,
                           int64_t                  exclude_tx_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_ledger_rebuild_pos", &scope) != 0) {
        return -1;
    }

    int64_t owner_id = user_id;
    if (ledger_internal_resolve_asset_owner(pool, asset_id, user_id, true, &owner_id, NULL) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    // 1. Fetch asset metadata, quantity, cost_basis, net_value & currency (FOR UPDATE on PG)
    const char*   a_sql = db_is_postgres()
                              ? "SELECT a.currency, CAST(a.quantity AS TEXT) AS quantity, "
                                "CAST(a.cost_basis AS TEXT) AS cost_basis, "
                                "CAST(a.net_value AS TEXT) AS net_value, "
                                "CAST(a.current_value AS TEXT) AS current_value, "
                                "a.cost_method, c.asset_type "
                                "FROM assets a JOIN categories c ON a.category_id=c.id "
                                "WHERE a.id=? AND a.user_id=? FOR UPDATE OF a"
                              : "SELECT a.currency, CAST(a.quantity AS TEXT) AS quantity, "
                                "CAST(a.cost_basis AS TEXT) AS cost_basis, "
                                "CAST(a.net_value AS TEXT) AS net_value, "
                                "CAST(a.current_value AS TEXT) AS current_value, "
                                "a.cost_method, c.asset_type "
                                "FROM assets a JOIN categories c ON a.category_id=c.id "
                                "WHERE a.id=? AND a.user_id=?";
    csilk_json_t* a_rows = csilk_db_query_param_json_typed(
        pool,
        a_sql,
        (const csilk_db_param_t[]){
            db_param_i64(asset_id), db_param_i64(owner_id), csilk_db_params_end()});
    if (!a_rows || csilk_json_array_size(a_rows) == 0) {
        if (a_rows) {
            csilk_json_free(a_rows);
        }
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    const csilk_json_t* a_obj = csilk_json_array_get(a_rows, 0);
    const char*         atype_str = csilk_json_get_string(a_obj, "asset_type");
    bool                is_inv =
        (atype_str && (strcmp(atype_str, "stock") == 0 || strcmp(atype_str, "fund") == 0 ||
                       strcmp(atype_str, "bond") == 0 || strcmp(atype_str, "crypto") == 0));
    if (!is_inv) {
        csilk_json_free(a_rows);
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    const char* cur_str = csilk_json_get_string(a_obj, "currency");
    currency_t  cur = currency_from_str(cur_str);
    quantity_t  orig_qty = db_get_quantity(a_obj, "quantity");
    money_t     orig_cost = db_get_money(a_obj, "cost_basis", cur);
    price_t     orig_net = db_get_price(a_obj, "net_value", cur);
    const char* cm_str = csilk_json_get_string(a_obj, "cost_method");
    bool        is_fifo = (cm_str && strcmp(cm_str, "fifo") == 0);
    csilk_json_free(a_rows);

    // 2. Check for latest checkpoint snapshot (Two-stage incremental rebuild)
    // 注意：FIFO 资产的批次剩余量未完整物化到无批次断点，恢复快照会破坏 transaction_lots 状态，
    // 因此 FIFO 资产（除非显式无快照）始终执行全量批次重放。
    csilk_json_t* snap = NULL;
    if (exclude_tx_id <= 0 && !is_fifo) {
        ledger_snapshot_get_latest(pool, owner_id, asset_id, NULL, &snap);
    }
    bool had_snapshot = (snap != NULL);

    if (is_fifo && tx_lots_delete_by_asset(pool, owner_id, asset_id) != 0) {
        if (snap) {
            csilk_json_free(snap);
        }
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    quantity_t curr_qty;
    money_t    curr_cost;
    price_t    latest_price;
    money_t    cum_realized;

    csilk_json_t* tx_rows = NULL;

    if (had_snapshot) {
        curr_qty = db_get_quantity(snap, "quantity");
        curr_cost = db_get_money(snap, "cost_basis", cur);
        latest_price = db_get_price(snap, "net_value", cur);
        cum_realized = db_get_money(snap, "realized_pnl", cur);

        char        ckpt_date_buf[32] = {0};
        const char* ckpt_date = csilk_json_get_string(snap, "tx_checkpoint_date");
        if (!ckpt_date || !ckpt_date[0]) {
            const char* snap_date = csilk_json_get_string(snap, "snapshot_date");
            if (snap_date && strlen(snap_date) >= 10) {
                snprintf(ckpt_date_buf, sizeof(ckpt_date_buf), "%.10s 23:59:59", snap_date);
                ckpt_date = ckpt_date_buf;
            } else {
                ckpt_date = "";
            }
        }
        int64_t ckpt_id = db_get_int(snap, "tx_checkpoint_id");
        char    ckpt_id_str[32];
        snprintf(ckpt_id_str, sizeof(ckpt_id_str), "%lld", (long long)ckpt_id);

        const csilk_db_param_t sub_params[] = {db_param_i64(asset_id),
                                               db_param_text(ckpt_date),
                                               db_param_text(ckpt_date),
                                               db_param_text(ckpt_id_str),
                                               csilk_db_params_end()};
        tx_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, transaction_type, CAST(amount AS TEXT) AS amount, "
            "CAST(price_per_unit AS TEXT) AS price_per_unit, "
            "CAST(quantity AS TEXT) AS quantity, CAST(fee AS TEXT) AS fee, currency, "
            "CAST(fx_rate_to_cny AS TEXT) AS fx_rate_to_cny, transaction_date "
            "FROM transactions WHERE asset_id=? AND transaction_type IN ('buy', "
            "'sell', 'split', 'reverse_split', 'stock_dividend', 'drip') "
            "AND (transaction_date > ? OR (transaction_date = ? AND id > ?)) "
            "ORDER BY transaction_date ASC, id ASC",
            sub_params);

        csilk_json_free(snap);
    } else {
        curr_qty = quantity_zero();
        curr_cost = money_zero(cur);
        latest_price = price_zero(cur);
        cum_realized = money_zero(cur);

        tx_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, transaction_type, CAST(amount AS TEXT) AS amount, "
            "CAST(price_per_unit AS TEXT) AS price_per_unit, "
            "CAST(quantity AS TEXT) AS quantity, CAST(fee AS TEXT) AS fee, currency, "
            "CAST(fx_rate_to_cny AS TEXT) AS fx_rate_to_cny, transaction_date "
            "FROM transactions WHERE asset_id=? AND transaction_type IN ('buy', "
            "'sell', 'split', 'reverse_split', 'stock_dividend', 'drip') "
            "ORDER BY transaction_date ASC, id ASC",
            (const csilk_db_param_t[]){db_param_i64(asset_id), csilk_db_params_end()});
    }

    if (!tx_rows) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (csilk_json_array_size(tx_rows) > 0) {
        int replay_rc = replay_position_transactions(pool,
                                                     owner_id,
                                                     asset_id,
                                                     cur,
                                                     is_fifo,
                                                     exclude_tx_id,
                                                     tx_rows,
                                                     &curr_qty,
                                                     &curr_cost,
                                                     &latest_price,
                                                     &cum_realized);
        csilk_json_free(tx_rows);
        if (replay_rc != 0) {
            db_tx_scope_rollback(pool, &scope);
            return -1;
        }
    } else {
        csilk_json_free(tx_rows);
        // No transactions found: if no snapshot was present, preserve baseline initial quantity and
        // cost basis
        if (!had_snapshot && exclude_tx_id <= 0) {
            curr_qty = orig_qty;
            curr_cost = orig_cost;
            latest_price = orig_net;
        }
    }

    if (decimal_is_zero(latest_price.unit_price) && !decimal_is_zero(orig_net.unit_price)) {
        latest_price = orig_net;
    }

    money_t curr_mkt_val;
    if (price_times_quantity(latest_price, curr_qty, &curr_mkt_val) != DECIMAL_OK) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    money_t curr_unrealized;
    if (ledger_calc_unrealized_pnl(curr_qty, latest_price, curr_cost, &curr_unrealized) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    // 3. Update assets table with rebuilt state (typed SQL preserves fixed-point text & precision)
    char qty_str[64], cost_str[64], nv_str[64], cv_str[64];
    quantity_to_string_fixed(curr_qty, 8, qty_str, sizeof(qty_str));
    money_to_string(curr_cost, cost_str, sizeof(cost_str));
    price_to_string_fixed(latest_price, 8, nv_str, sizeof(nv_str));
    money_to_string(curr_mkt_val, cv_str, sizeof(cv_str));

    const csilk_db_param_t upd_params[] = {
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = qty_str  },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = cost_str },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = nv_str   },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = cv_str   },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = owner_id},
        csilk_db_params_end(),
    };
    if (csilk_db_exec_param_typed(
            pool,
            "UPDATE assets SET quantity=?, cost_basis=?, net_value=?, "
            "current_value=?, updated_at=CURRENT_TIMESTAMP WHERE id=? AND user_id=?",
            upd_params) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    if (out_state) {
        out_state->asset_id = asset_id;
        out_state->quantity = curr_qty;
        out_state->cost_basis = curr_cost;
        out_state->net_value = latest_price;
        out_state->current_value = curr_mkt_val;
        out_state->realized_pnl = cum_realized;
        out_state->unrealized_pnl = curr_unrealized;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    return 0;
}

/**
 * @brief 重算投资资产持仓（全量，不排除任何交易）
 *
 * 是 ledger_rebuild_position_ex 的便利封装，exclude_tx_id 传 0。
 *
 * @param pool      数据库连接池
 * @param user_id   用户 ID
 * @param asset_id  资产 ID
 * @param out_state 输出状态（可选）
 * @return 0 成功；<0 失败
 */
int
ledger_rebuild_position(csilk_db_pool_t*         pool,
                        int64_t                  user_id,
                        int64_t                  asset_id,
                        ledger_position_state_t* out_state)
{
    return ledger_rebuild_position_ex(pool, user_id, asset_id, out_state, 0);
}

/**
 * @brief 从余额审计日志重建资金/负债账户的当前余额
 *
 * 流程：
 * 1. 读取资产币种与原始 current_value 作为基线；
 * 2. 按 created_at、id 升序重放 asset_balance_logs 的 delta；
 * 3. 兼容历史数据：若首条日志 source_type 不是 "init"，则用
 *    base = first.balance_after - first.delta 反推期初余额，再从首条开始累加；
 * 4. 无任何日志时保留原始 current_value；
 * 5. UPDATE assets.current_value，可选填充 out_state。
 *
 * @param pool      数据库连接池
 * @param user_id   用户 ID
 * @param asset_id  目标资金资产 ID
 * @param out_state 输出账户状态（包含余额与日志条数，可选）
 * @return 0 成功；<0 参数非法、权限不足或数据库错误
 */
int
ledger_rebuild_account(csilk_db_pool_t*        pool,
                       int64_t                 user_id,
                       int64_t                 asset_id,
                       ledger_account_state_t* out_state)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_ledger_rebuild_acc", &scope) != 0) {
        return -1;
    }

    int64_t owner_id = user_id;
    if (ledger_internal_resolve_asset_owner(pool, asset_id, user_id, true, &owner_id, NULL) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    // 1. Fetch asset currency, baseline current_value & category liability flag
    const char* acc_sql =
        db_is_postgres()
            ? "SELECT a.currency, CAST(a.current_value AS TEXT) AS current_value, c.asset_type "
              "FROM assets a JOIN categories c ON a.category_id=c.id "
              "WHERE a.id=? AND a.user_id=? FOR UPDATE OF a"
            : "SELECT a.currency, CAST(a.current_value AS TEXT) AS current_value, c.asset_type "
              "FROM assets a JOIN categories c ON a.category_id=c.id "
              "WHERE a.id=? AND a.user_id=?";
    csilk_json_t* a_rows = csilk_db_query_param_json_typed(
        pool,
        acc_sql,
        (const csilk_db_param_t[]){
            db_param_i64(asset_id), db_param_i64(owner_id), csilk_db_params_end()});

    if (!a_rows || csilk_json_array_size(a_rows) == 0) {
        if (a_rows) {
            csilk_json_free(a_rows);
        }
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    csilk_json_t* a_obj = csilk_json_array_get(a_rows, 0);
    const char*   cur_str = csilk_json_get_string(a_obj, "currency");
    currency_t    cur = currency_from_str(cur_str);
    money_t       orig_current_val = db_get_money(a_obj, "current_value", cur);
    csilk_json_free(a_rows);

    // 2. Replay all balance audit logs ordered by auto-increment id (PG CURRENT_TIMESTAMP is tx-start)
    csilk_json_t* log_rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT CAST(delta AS TEXT) AS delta, CAST(balance_after AS TEXT) AS balance_after, "
        "source_type FROM asset_balance_logs WHERE asset_id=? ORDER BY id ASC",
        (const csilk_db_param_t[]){db_param_i64(asset_id), csilk_db_params_end()});
    if (!log_rows) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    money_t cum_bal = money_zero(cur);
    int64_t tx_count = 0;

    if (csilk_json_array_size(log_rows) > 0) {
        size_t n = csilk_json_array_size(log_rows);
        tx_count = (int64_t)n;

        // Check if the earliest log is an explicit 'init' baseline
        csilk_json_t* first_row = csilk_json_array_get(log_rows, 0);
        const char*   first_source = csilk_json_get_string(first_row, "source_type");
        if (!first_source || strcmp(first_source, "init") != 0) {
            // Legacy database or pre-existing asset without explicit init log:
            // Calculate base balance before first recorded transaction: base = balance_after -
            // delta
            money_t first_after = db_get_money(first_row, "balance_after", cur);
            money_t first_delta = db_get_money(first_row, "delta", cur);
            if (money_sub(first_after, first_delta, &cum_bal) != DECIMAL_OK) {
                csilk_json_free(log_rows);
                db_tx_scope_rollback(pool, &scope);
                return -1;
            }
        }

        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(log_rows, i);
            money_t       d = db_get_money(r, "delta", cur);
            if (money_add(cum_bal, d, &cum_bal) != DECIMAL_OK) {
                csilk_json_free(log_rows);
                db_tx_scope_rollback(pool, &scope);
                return -1;
            }
        }
        csilk_json_free(log_rows);
    } else {
        csilk_json_free(log_rows);
        // No logs found: preserve original current_value
        cum_bal = orig_current_val;
    }

    // 3. Update assets current_value (typed SQL)
    char bal_str[64];
    money_to_string(cum_bal, bal_str, sizeof(bal_str));
    const csilk_db_param_t acc_upd_params[] = {
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = bal_str  },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = owner_id},
        csilk_db_params_end(),
    };
    if (csilk_db_exec_param_typed(pool,
                                  "UPDATE assets SET current_value=?, updated_at=CURRENT_TIMESTAMP "
                                  "WHERE id=? AND user_id=?",
                                  acc_upd_params) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    if (out_state) {
        out_state->asset_id = asset_id;
        out_state->balance = cum_bal;
        out_state->tx_count = tx_count;
    }
    return 0;
}

/**
 * @brief 全局重算用户所有资产（投资类走持仓重建，其余走账户重建）
 *
 * 在同一保存点内遍历用户全部资产。单个资产若有不一致的历史流
 * （如支撑买入已被回滚的卖出）导致重建失败，记录警告并跳过，
 * 保留其最后已知状态，以保证整个组合重建有界、不会因单个脏数据中断。
 *
 * @param pool    数据库连接池
 * @param user_id 用户 ID
 * @return 0 成功（含跳过项）；<0 参数非法或提交失败
 */
int
ledger_rebuild_portfolio_in_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_ledger_rebuild_port", &scope) != 0) {
        return -1;
    }

    csilk_json_t* assets = NULL;
    if (ledger_id > 0) {
        assets = csilk_db_query_param_json_typed(
            pool,
            "SELECT a.id, c.asset_type FROM assets a "
            "JOIN categories c ON a.category_id=c.id "
            "WHERE a.ledger_id=? AND ("
            "(a.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=a.ledger_id)) OR "
            "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=a.ledger_id AND _l.owner_id=?) OR "
            "EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id=a.ledger_id AND "
            "_lm.user_id=? AND _lm.role IN ('owner','editor'))) "
            "AND (a.account_id IS NULL OR a.account_id<=0 OR "
            "EXISTS (SELECT 1 FROM ledgers _lo WHERE _lo.id=a.ledger_id AND _lo.owner_id=?) OR "
            "NOT EXISTS (SELECT 1 FROM account_permissions _ap WHERE _ap.account_id=a.account_id "
            "AND _ap.user_id=? AND _ap.permission_level IN ('none','viewer')))",
            (const csilk_db_param_t[]){db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    } else {
        assets = csilk_db_query_param_json_typed(
            pool,
            "SELECT a.id, c.asset_type FROM assets a "
            "JOIN categories c ON a.category_id=c.id "
            "WHERE a.user_id=?",
            (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    }

    if (!assets) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    size_t n = csilk_json_array_size(assets);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* r = csilk_json_array_get(assets, i);
        int64_t       aid = db_get_int(r, "id");
        const char*   atype = csilk_json_get_string(r, "asset_type");
        bool is_inv = (atype && (strcmp(atype, "stock") == 0 || strcmp(atype, "fund") == 0 ||
                                 strcmp(atype, "bond") == 0 || strcmp(atype, "crypto") == 0));
        int  reb_rc = is_inv ? ledger_rebuild_position(pool, user_id, aid, NULL)
                             : ledger_rebuild_account(pool, user_id, aid, NULL);
        if (reb_rc != 0) {
            /* An individual asset may have an inconsistent historical stream
             * (e.g. a sell whose supporting buy was reversed). Skip it so the
             * portfolio rebuild remains bounded; the asset keeps its last
             * known state. */
            CSILK_LOG_W("ledger_rebuild_portfolio: asset %lld rebuild failed rc=%d, skipping",
                        (long long)aid,
                        reb_rc);
            continue;
        }
    }
    csilk_json_free(assets);
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    return 0;
}

int
ledger_rebuild_portfolio(csilk_db_pool_t* pool, int64_t user_id)
{
    return ledger_rebuild_portfolio_in_ledger(pool, user_id, 0);
}
