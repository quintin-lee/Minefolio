#include "core/ledger/ledger_internal.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "common/balance.h"
#include "common/tx_types.h"
#include "common/ledger_utils.h"
#include "services/market/exchange_rate_service.h"
#include "csilk/csilk.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/**
 * @file ledger_engine.c
 * @brief 统一账本核心状态机：交易落库、持仓/余额联动、批次与快照维护
 *
 * 本文件是账本写入路径的核心编排者。ledger_apply_tx() 在一个数据库事务内
 * 依次完成：父交易记录 upsert → 持仓变更 → FIFO lot 建仓 → 手续费子记录 →
 * 目标资产余额 → 关联资金账户余额 → 快照失效。任一步失败即整体回滚，
 * 保证「交易事实」与「账户状态」始终一致。
 */

/* =========================================================================
 * 内部共享与局部辅助函数 (Internal Helpers)
 * ========================================================================= */

/**
 * @brief 解析资产的规范所有者与成本法，并校验调用方访问权限
 *
 * 查询 assets 表取得 user_id/ledger_id/cost_method：
 * - 若调用方不是所有者，需通过共享账本角色（ledger_get_user_role）授权；
 * - require_write=true 时仅 owner/editor 角色可写；
 * - 同时输出该资产是否采用 FIFO 成本法（cost_method == "fifo"）。
 *
 * @param pool            数据库连接池
 * @param asset_id        资产 ID（须为正）
 * @param caller_user_id  调用方用户 ID
 * @param require_write   是否需要写权限
 * @param out_owner_id    输出资产真实所有者 ID（可选）
 * @param out_is_fifo     输出是否为 FIFO 成本法（可选）
 * @return 0 成功；<0 资产不存在、无权限或参数非法
 */
static int
ledger_resolve_asset_meta(csilk_db_pool_t* pool,
                          int64_t          asset_id,
                          int64_t          caller_user_id,
                          bool             require_write,
                          int64_t*         out_owner_id,
                          bool*            out_is_fifo,
                          currency_t*      out_currency)
{
    if (!pool || asset_id <= 0 || caller_user_id <= 0) {
        return -1;
    }
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        csilk_db_params_end(),
    };

    csilk_json_t* rows = csilk_db_query_param_json_typed(
        pool, "SELECT user_id, ledger_id, cost_method, currency FROM assets WHERE id=?", params);
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return -1;
    }
    const csilk_json_t* r = csilk_json_array_get(rows, 0);
    int64_t             owner_id = db_get_int(r, "user_id");
    int64_t             ledger_id = db_get_int(r, "ledger_id");
    const char*         cm = csilk_json_get_string(r, "cost_method");
    bool                is_fifo = (cm && strcmp(cm, "fifo") == 0);
    currency_t          asset_cur = currency_from_str(csilk_json_get_string(r, "currency"));
    csilk_json_free(rows);

    if (ledger_id > 0) {
        const csilk_db_param_t lparams[] = {
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = ledger_id},
            csilk_db_params_end(),
        };
        csilk_json_t* lrows =
            csilk_db_query_param_json_typed(pool, "SELECT owner_id FROM ledgers WHERE id=?", lparams);
        if (!lrows) {
            return -1;
        }
        if (csilk_json_array_size(lrows) > 0) {
            csilk_json_free(lrows);
            char role[32] = {0};
            if (!ledger_get_user_role(pool, ledger_id, caller_user_id, role, sizeof(role)) ||
                !role[0]) {
                return -1;
            }
            if (require_write && strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0) {
                return -1;
            }
        } else {
            csilk_json_free(lrows);
            if (owner_id != caller_user_id) {
                return -1;
            }
        }
    } else if (owner_id != caller_user_id) {
        return -1;
    }

    if (out_owner_id) {
        *out_owner_id = owner_id;
    }
    if (out_is_fifo) {
        *out_is_fifo = is_fifo;
    }
    if (out_currency) {
        *out_currency = asset_cur;
    }
    return 0;
}

int
ledger_internal_resolve_asset_owner(csilk_db_pool_t* pool,
                                    int64_t          asset_id,
                                    int64_t          caller_user_id,
                                    bool             require_write,
                                    int64_t*         out_owner_id,
                                    bool*            out_is_fifo)
{
    return ledger_resolve_asset_meta(
        pool, asset_id, caller_user_id, require_write, out_owner_id, out_is_fifo, NULL);
}

/**
 * @brief 判断指定资产是否启用 FIFO 成本法（只读权限即可查询）
 *
 * 复用 ledger_internal_resolve_asset_owner 的解析逻辑；任何失败都保守返回 false，
 * 使调用方退回到默认的加权平均成本法。
 *
 * @param pool     数据库连接池
 * @param user_id  调用方用户 ID
 * @param asset_id 资产 ID
 * @return true 表示 FIFO 成本法；false 表示加权平均或解析失败
 */
bool
ledger_internal_asset_is_fifo(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    bool is_fifo = false;
    if (ledger_internal_resolve_asset_owner(pool, asset_id, user_id, false, NULL, &is_fifo) != 0) {
        return false;
    }
    return is_fifo;
}

/**
 * @brief 为买入交易创建未平仓 FIFO 批次（lot）
 *
 * 单位成本 = (买入总额 + 手续费) / 买入份额，保留 8 位小数、ROUND_HALF_UP。
 * 若 amount 为零但 price/qty 有效，则先按 price*qty 推导买入总额。
 * 份额必须为正，否则返回 -1。lot 归属于资产所有者（可能不同于调用方）。
 *
 * @param pool     数据库连接池
 * @param user_id  资产所有者用户 ID
 * @param asset_id 资产 ID
 * @param tx_id    买入交易 ID
 * @param tx_date  交易业务日期
 * @param amount   买入金额
 * @param price    买入成交单价
 * @param qty      买入份额
 * @param fee      买入手续费
 * @return 新建 lot 的 ID（>0）；<0 表示参数非法或计算失败
 */
int64_t
ledger_internal_create_buy_lot(csilk_db_pool_t* pool,
                               int64_t          user_id,
                               int64_t          asset_id,
                               int64_t          tx_id,
                               const char*      tx_date,
                               money_t          amount,
                               price_t          price,
                               quantity_t       qty,
                               money_t          fee)
{
    money_t buy_gross = amount;
    if (money_is_zero(buy_gross) && !decimal_is_zero(price.unit_price)) {
        if (price_times_quantity(price, qty, &buy_gross) != DECIMAL_OK) {
            return -1;
        }
    }
    money_t buy_total;
    if (money_add(buy_gross, fee, &buy_total) != DECIMAL_OK) {
        return -1;
    }
    if (quantity_is_zero(qty) || quantity_is_negative(qty)) {
        return -1;
    }

    price_t cost_per_unit;
    if (money_div_quantity(buy_total, qty, 8, ROUND_HALF_UP, &cost_per_unit) != DECIMAL_OK) {
        return -1;
    }

    return tx_lot_create(pool, user_id, asset_id, tx_id, tx_date, qty, cost_per_unit, fee);
}

/**
 * @brief 以可移植的 SQL datetime 格式（YYYY-MM-DD HH:MM:SS）写入当前本地时间
 *
 * 避免直接依赖 SQLite/PG 的 NOW() 方言差异，也避免把带引号的函数名当字符串存储。
 *
 * @param buf 输出缓冲区
 * @param cap 缓冲区容量
 */
void
ledger_internal_format_now_timestamp(char* buf, size_t cap)
{
    time_t    now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(buf, cap, "%Y-%m-%d %H:%M:%S", &tmv);
}

/**
 * @brief 从交易元数据推导写库所需的 direction / linked_direction / source_type
 *
 * - direction：统计方向，取自 tx_type 元数据表（默认 "in"）；
 * - linked_direction：仅在存在关联资金账户时写入（否则空串）；
 * - source_type：存入/转入/利息/分红记为 "income"，其余记为 "expense"。
 *
 * @param tx           交易描述符
 * @param tx_type_str  交易类型字符串
 * @param out_dir      输出统计方向
 * @param out_ldir     输出关联方向
 * @param out_src_type 输出收支来源类型
 */
#include "ledger_engine_internal.h"

int
ledger_internal_reverse_fee_children(csilk_db_pool_t* pool,
                                     int64_t          user_id,
                                     int64_t          tx_id,
                                     currency_t       cur,
                                     decimal_t        fx_rate_to_cny,
                                     const char*      tx_date)
{
    csilk_json_t* fee_children = tx_child_fee_rows(pool, user_id, tx_id);
    if (!fee_children) {
        return 0;
    }

    size_t fee_cnt = csilk_json_array_size(fee_children);
    for (size_t i = 0; i < fee_cnt; i++) {
        csilk_json_t* frow = csilk_json_array_get(fee_children, i);
        int64_t       f_last = (int64_t)db_get_int(frow, "linked_asset_id");
        int64_t       f_target = (f_last > 0) ? f_last : (int64_t)db_get_int(frow, "asset_id");
        money_t       f_amt = db_get_money(frow, "amount", cur);
        if (f_target > 0 && !money_is_zero(f_amt)) {
            if (balance_apply_delta_m_fx_at_dec(pool,
                                                f_target,
                                                user_id,
                                                f_amt,
                                                fx_rate_to_cny,
                                                tx_date,
                                                "transaction_fee_reversal",
                                                tx_id,
                                                "fee rollback") != 0) {
                csilk_json_free(fee_children);
                return -1;
            }
        }
    }
    csilk_json_free(fee_children);

    return (tx_delete_fee_children(pool, user_id, tx_id) < 0) ? -1 : 0;
}

/**
 * @brief 使某资产自业务日期起的快照失效（安全封装）
 *
 * asset_id <= 0 时直接返回 0（如无关联资金账户），避免无意义查询。
 * event_date 不足 10 字符时回退为当前本地日期的前 10 位。
 * 实际删除由 ledger_snapshot_invalidate_from 完成。
 *
 * @param pool       数据库连接池
 * @param user_id    用户 ID
 * @param asset_id   资产 ID（<=0 时跳过）
 * @param event_date 业务日期字符串（YYYY-MM-DD）
 * @return 0 成功；<0 数据库错误
 */
int
ledger_internal_invalidate_asset_snapshot_safe(csilk_db_pool_t* pool,
                                               int64_t          user_id,
                                               int64_t          asset_id,
                                               const char*      event_date)
{
    if (asset_id <= 0) {
        return 0;
    }
    char day_buf[32];
    if (event_date && strlen(event_date) >= 10) {
        snprintf(day_buf, sizeof(day_buf), "%.10s", event_date);
    } else {
        ledger_internal_format_now_timestamp(day_buf, sizeof(day_buf));
        day_buf[10] = '\0';
    }
    return ledger_snapshot_invalidate_from(pool, user_id, asset_id, day_buf);
}

/* =========================================================================
 * 数据库事务操作算子 (Database Transaction Operators)
 * ========================================================================= */

/**
 * @brief 将交易事实原子地应用到账本（核心写入入口）
 *
 * 调用前无需显式开启事务：本函数自行开启 db_tx_scope（保存点），
 * 全部步骤成功后提交，任一步失败统一回滚。
 *
 * 执行步骤：
 * 1. 校验参数并规范化交易类型；拒绝负手续费；
 * 2. 取业务日期（tx_date 或当前时间）与当日历史汇率（stamp 到交易行，
 *    并保证所有余额/持仓换算使用同一时点汇率，避免跨币种漂移）；
 * 3. upsert 父交易记录（新建时回填 tx->id）；
 * 4. 投资类交易（买入/卖出）调用 apply_position_fc_dated 更新持仓；
 *    若为买入且资产为 FIFO 成本法，额外创建未平仓 lot；
 * 5. 手续费 > 0 时插入子记录并扣减资金账户；
 * 6. 更新标的资产余额（投资类用 pos_delta，普通类用 tx_delta_m）；
 * 7. 更新关联资金账户余额（买入扣减、卖出入账等）；
 * 8. 使标的与关联资产自业务日期起的快照失效；
 * 9. 提交保存点。
 *
 * 失败回滚时，如果本次新建了交易（orig_tx_id <= 0），会把 tx->id 重置为 0，
 * 防止调用方误用已被回滚的 ID。
 *
 * @param pool 数据库连接池
 * @param tx   交易描述符（输入输出，id 可能被回填或重置）
 * @return 0 成功；<0 任一步失败（已整体回滚）
 */
static bool
ledger_has_newer_position_tx(csilk_db_pool_t* pool,
                             int64_t          asset_id,
                             const char*      tx_date,
                             int64_t          tx_id)
{
    if (!pool || asset_id <= 0 || !tx_date || !tx_date[0]) {
        return false;
    }
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = tx_id},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = tx_date},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = tx_date},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = tx_id},
        csilk_db_params_end(),
    };
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT 1 FROM transactions "
        "WHERE asset_id = ? "
        "AND transaction_type IN ('buy', 'sell', 'split', 'reverse_split', 'stock_dividend', "
        "'drip') "
        "AND id != ? "
        "AND (transaction_date > ? OR (transaction_date = ? AND id > ?)) "
        "LIMIT 1",
        params);
    if (!res) {
        return false;
    }
    bool found = csilk_json_array_size(res) > 0;
    csilk_json_free(res);
    return found;
}

int
ledger_apply_tx(csilk_db_pool_t* pool, ledger_tx_t* tx)
{
    if (!pool || !tx || tx->user_id <= 0 || tx->asset_id <= 0) {
        return -1;
    }
    if (tx->type == LEDGER_TX_UNKNOWN) {
        tx->type = ledger_tx_type_from_str(tx->type_str);
    }
    if (tx->type == LEDGER_TX_UNKNOWN) {
        return -1;
    }
    if ((tx->type == LEDGER_TX_BUY || tx->type == LEDGER_TX_SELL || tx->type == LEDGER_TX_DRIP) &&
        (!quantity_is_positive(tx->quantity) ||
         !decimal_is_positive(tx->price.unit_price))) {
        CSILK_LOG_W("ledger_apply_tx: buy/sell/drip requires positive quantity and price "
                    "user_id=%lld asset_id=%lld",
                    (long long)tx->user_id,
                    (long long)tx->asset_id);
        return -1;
    }
    if ((tx->type == LEDGER_TX_SPLIT || tx->type == LEDGER_TX_REVERSE_SPLIT) &&
        decimal_cmp(tx->quantity.units, decimal_one()) <= 0) {
        CSILK_LOG_W("ledger_apply_tx: split/reverse_split requires ratio > 1 "
                    "user_id=%lld asset_id=%lld",
                    (long long)tx->user_id,
                    (long long)tx->asset_id);
        return -1;
    }
    if (tx->type == LEDGER_TX_STOCK_DIVIDEND && !quantity_is_positive(tx->quantity)) {
        CSILK_LOG_W("ledger_apply_tx: stock_dividend requires positive quantity "
                    "user_id=%lld asset_id=%lld",
                    (long long)tx->user_id,
                    (long long)tx->asset_id);
        return -1;
    }
    if (money_is_negative(tx->fee)) {
        CSILK_LOG_W("ledger_apply_tx: negative fee rejected user_id=%lld asset_id=%lld",
                    (long long)tx->user_id,
                    (long long)tx->asset_id);
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_ledger_apply_tx", &scope) != 0) {
        return -1;
    }
    int64_t orig_tx_id = tx->id;
    int     fail_rc = -1;

    char uid_str[32], ast_str[32], last_str[32], cat_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)tx->user_id);
    snprintf(ast_str, sizeof(ast_str), "%lld", (long long)tx->asset_id);
    snprintf(last_str, sizeof(last_str), "%lld", (long long)tx->linked_asset_id);
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)tx->category_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)tx->ledger_id);

    /* 可移植的「当前时间」回退：SQLite 没有 PG 的 NOW()，且以参数形式传入
     * 带引号的 'datetime('now')' 会被当成普通字符串存储，故在 C 侧格式化。 */
    char now_fallback[32];
    ledger_internal_format_now_timestamp(now_fallback, sizeof(now_fallback));
    const char* effective_date = (tx->tx_date && tx->tx_date[0]) ? tx->tx_date : now_fallback;

    /* 写前鉴权：防止无写权限调用方在交易插入后触发快照失效或审计越权 */
    int64_t    asset_owner_id = tx->user_id;
    bool       asset_is_fifo = false;
    currency_t asset_cur = tx->amount.currency;
    if (ledger_resolve_asset_meta(
            pool, tx->asset_id, tx->user_id, true, &asset_owner_id, &asset_is_fifo, &asset_cur) !=
        0) {
        goto fail_rollback;
    }
    if (tx->linked_asset_id > 0 &&
        ledger_internal_resolve_asset_owner(
            pool, tx->linked_asset_id, tx->user_id, true, NULL, NULL) != 0) {
        goto fail_rollback;
    }

    /* 历史汇率：把业务时点的 CNY 汇率 stamp 到交易行，并在后续所有余额/持仓
     * 换算中复用同一汇率，确保跨币种交易不会随今日牌价漂移。 */
    decimal_t fx_dec = decimal_zero();
    if (exchange_rate_get_historical_or_latest_dec(
            pool, tx->amount.currency, effective_date, &fx_dec) != 0 ||
        !decimal_is_positive(fx_dec)) {
        CSILK_LOG_W("ledger_apply_tx: unknown or missing FX rate for currency '%s' "
                    "(user_id=%lld, asset_id=%lld)",
                    currency_code(&tx->amount.currency),
                    (long long)tx->user_id,
                    (long long)tx->asset_id);
        fail_rc = LEDGER_ERR_FX_UNAVAILABLE;
        goto fail_rollback;
    }
    char fx_buf[64];
    decimal_to_string_fixed(fx_dec, 8, fx_buf, sizeof(fx_buf));

    char amt_buf[64], price_buf[64], qty_buf[64], fee_buf[64];
    money_to_string(tx->amount, amt_buf, sizeof(amt_buf));
    price_to_string(tx->price, price_buf, sizeof(price_buf));
    quantity_to_string_fixed(tx->quantity, 8, qty_buf, sizeof(qty_buf));
    money_to_string(tx->fee, fee_buf, sizeof(fee_buf));

    const char* cur_str = currency_code(&tx->amount.currency);
    const char* tx_type_str = tx->type_str ? tx->type_str : ledger_tx_type_to_str(tx->type);

    // 1. 插入或更新父交易记录
    if (upsert_parent_tx_row(pool,
                             tx,
                             tx_type_str,
                             effective_date,
                             uid_str,
                             ast_str,
                             last_str,
                             cat_str,
                             lid_str,
                             amt_buf,
                             price_buf,
                             qty_buf,
                             fee_buf,
                             cur_str,
                             fx_buf) != 0) {
        goto fail_rollback;
    }

    // 2. 持仓变更（投资类交易与公司行动）
    bool    is_investment_tx = ledger_tx_type_is_position_event(tx->type);
    bool    used_chronological_rebuild = false;
    money_t pos_delta = money_zero(tx->amount.currency);

    if (is_investment_tx) {
        if (ledger_has_newer_position_tx(pool, tx->asset_id, effective_date, tx->id)) {
            if (ledger_internal_invalidate_asset_snapshot_safe(
                    pool, tx->user_id, tx->asset_id, effective_date) != 0 ||
                ledger_rebuild_position_ex(pool, tx->user_id, tx->asset_id, NULL, 0) != 0) {
                goto fail_rollback;
            }
            used_chronological_rebuild = true;
        } else {
            int pos_rc = apply_position_fc_dated_dec(pool,
                                                     tx->asset_id,
                                                     tx->user_id,
                                                     tx_type_str,
                                                     tx->amount,
                                                     tx->fee,
                                                     tx->price,
                                                     tx->quantity,
                                                     fx_dec,
                                                     effective_date,
                                                     tx->id,
                                                     &pos_delta);
            if (pos_rc < 0) {
                goto fail_rollback;
            }

            // FIFO 资产批次同步：买入/DRIP 按资产本币折算后建仓，送股建零成本仓，拆合股缩放未平仓批次
            if (asset_is_fifo) {
                money_t lot_amt = tx->amount;
                money_t lot_fee = tx->fee;
                price_t lot_price = tx->price;
                if (balance_convert_money_fx_checked(
                        pool, lot_amt, asset_cur, fx_dec, effective_date, &lot_amt) != 0 ||
                    balance_convert_money_fx_checked(
                        pool, lot_fee, asset_cur, fx_dec, effective_date, &lot_fee) != 0 ||
                    balance_convert_price_fx_checked(
                        pool, lot_price, asset_cur, fx_dec, effective_date, &lot_price) != 0) {
                    goto fail_rollback;
                }
                if (tx->type == LEDGER_TX_BUY || tx->type == LEDGER_TX_DRIP) {
                    int64_t lot_id = ledger_internal_create_buy_lot(pool,
                                                                    asset_owner_id,
                                                                    tx->asset_id,
                                                                    tx->id,
                                                                    effective_date,
                                                                    lot_amt,
                                                                    lot_price,
                                                                    tx->quantity,
                                                                    lot_fee);
                    if (lot_id <= 0) {
                        goto fail_rollback;
                    }
                } else if (tx->type == LEDGER_TX_STOCK_DIVIDEND) {
                    int64_t lot_id = tx_lot_create(pool,
                                                   asset_owner_id,
                                                   tx->asset_id,
                                                   tx->id,
                                                   effective_date,
                                                   tx->quantity,
                                                   price_zero(asset_cur),
                                                   money_zero(asset_cur));
                    if (lot_id <= 0) {
                        goto fail_rollback;
                    }
                } else if (tx->type == LEDGER_TX_SPLIT || tx->type == LEDGER_TX_REVERSE_SPLIT) {
                    if (tx_lots_scale_by_asset(pool,
                                               asset_owner_id,
                                               tx->asset_id,
                                               tx->quantity.units,
                                               tx->type == LEDGER_TX_REVERSE_SPLIT) != 0) {
                        goto fail_rollback;
                    }
                }
            }
        }
    }

    // 3. 非手续费交易且手续费 > 0 时，生成手续费子记录并扣减余额
    if (money_is_positive(tx->fee) && tx->type != LEDGER_TX_FEE) {
        if (insert_and_apply_fee_child(pool,
                                       tx,
                                       effective_date,
                                       uid_str,
                                       ast_str,
                                       cat_str,
                                       lid_str,
                                       fee_buf,
                                       cur_str,
                                       fx_buf,
                                       fx_dec) != 0) {
            goto fail_rollback;
        }
    }

    // 4. 标的资产余额变动
    if (is_investment_tx) {
        if (!used_chronological_rebuild && !money_is_zero(pos_delta) &&
            balance_apply_delta_m_fx_at_dec(pool,
                                            tx->asset_id,
                                            tx->user_id,
                                            pos_delta,
                                            fx_dec,
                                            effective_date,
                                            "transaction",
                                            tx->id,
                                            tx->note) != 0) {
            goto fail_rollback;
        }
    } else if (tx->type == LEDGER_TX_FEE && tx->linked_asset_id > 0) {
        // 独立手续费且已绑定资金账户：仅从关联账户扣减，此处不重复处理标的
    } else {
        money_t tdelta = tx_delta_m(tx_type_str, tx->amount, tx->price, tx->quantity);
        if (!money_is_zero(tdelta) && balance_apply_delta_m_fx_at_dec(pool,
                                                                       tx->asset_id,
                                                                       tx->user_id,
                                                                       tdelta,
                                                                       fx_dec,
                                                                       effective_date,
                                                                       "transaction",
                                                                       tx->id,
                                                                       tx->note) != 0) {
            goto fail_rollback;
        }
    }

    // 5. 关联资金账户余额变动（买入支出 / 卖出回款）
    if (tx->linked_asset_id > 0) {
        money_t ldelta = ledger_internal_compute_linked_delta(
            tx->type, tx_type_str, tx->amount, tx->price, tx->quantity);
        if (!money_is_zero(ldelta) && balance_apply_delta_m_fx_at_dec(pool,
                                                                       tx->linked_asset_id,
                                                                       tx->user_id,
                                                                       ldelta,
                                                                       fx_dec,
                                                                       effective_date,
                                                                       "transaction_linked",
                                                                       tx->id,
                                                                       tx->note) != 0) {
            goto fail_rollback;
        }
    }

    if (ledger_internal_invalidate_asset_snapshot_safe(
            pool, tx->user_id, tx->asset_id, effective_date) != 0 ||
        ledger_internal_invalidate_asset_snapshot_safe(
            pool, tx->user_id, tx->linked_asset_id, effective_date) != 0) {
        goto fail_rollback;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        goto fail_rollback;
    }
    return 0;

fail_rollback:
    if (orig_tx_id <= 0) {
        tx->id = 0;
    }
    db_tx_scope_rollback(pool, &scope);
    return fail_rc;
}

/**
 * @brief 适配 common/balance 回调签名的持仓重算包装
 *
 * 调用 ledger_rebuild_position_ex 后，仅把结果中的币种回传给 balance 层；
 * 持仓状态本身由引擎写回数据库。
 *
 * @param pool           数据库连接池
 * @param user_id        用户 ID
 * @param asset_id       资产 ID
 * @param exclude_tx_id  重算时排除的交易 ID（<=0 表示全部重放）
 * @param out_currency   输出重算后持仓的币种（可选）
 * @return 0 成功；<0 重算失败
 */
static int
balance_rebuild_position_ex_hook(csilk_db_pool_t* pool,
                                 int64_t          user_id,
                                 int64_t          asset_id,
                                 int64_t          exclude_tx_id,
                                 currency_t*      out_currency)
{
    ledger_position_state_t state;
    int rc = ledger_rebuild_position_ex(pool, user_id, asset_id, &state, exclude_tx_id);
    if (rc != 0) {
        return rc;
    }
    if (out_currency) {
        *out_currency = state.current_value.currency;
    }
    return 0;
}

/**
 * @brief 向 common/balance 注册账本核算回调钩子
 *
 * 必须在服务启动阶段、任何跨币种/卖出/回滚路径调用之前执行，否则 balance 层
 * 会使用默认逻辑而非账本精确的持仓/成本计算。注册的钩子包括：
 * - 汇率查询（实时/历史）；
 * - 加权平均与 FIFO 两种卖出盈亏计算；
 * - 排除指定交易的持仓重算。
 *
 * 使用 static const 钩子表，确保注册后不会被意外修改。
 */
void
ledger_register_balance_hooks(void)
{
    static const mf_balance_hooks_t hooks = {
        .get_fx_to_cny_safe = exchange_rate_get_to_cny_safe,
        .get_fx_to_cny_dec = exchange_rate_get_to_cny_dec,
        .get_fx_historical_or_latest = exchange_rate_get_historical_or_latest,
        .get_fx_historical_or_latest_dec = exchange_rate_get_historical_or_latest_dec,
        .calc_sell_position = ledger_calc_sell_position,
        .calc_sell_position_fifo = ledger_calc_sell_position_fifo,
        .rebuild_position_ex = balance_rebuild_position_ex_hook,
        .calc_split_position = ledger_calc_split_position,
        .calc_stock_dividend_position = ledger_calc_stock_dividend_position,
        .calc_drip_position = ledger_calc_drip_position,
    };
    balance_register_hooks(&hooks);
}
