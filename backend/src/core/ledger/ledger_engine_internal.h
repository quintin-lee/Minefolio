#pragma once
#include "common/db_params.h"

static void
derive_tx_directions(const ledger_tx_t* tx,
                     const char*        tx_type_str,
                     const char**       out_dir,
                     const char**       out_ldir,
                     const char**       out_src_type)
{
    const tx_type_t* ttype = tx_type_lookup(tx_type_str);
    *out_dir = (ttype && ttype->stat_dir) ? ttype->stat_dir : "in";
    *out_ldir = (tx->linked_asset_id > 0 && ttype && ttype->linked_dir) ? ttype->linked_dir : "";
    *out_src_type = (tx->type == LEDGER_TX_DEPOSIT || tx->type == LEDGER_TX_TRANSFER_IN ||
                     tx->type == LEDGER_TX_INTEREST || tx->type == LEDGER_TX_DIVIDEND ||
                     tx->type == LEDGER_TX_SPLIT || tx->type == LEDGER_TX_STOCK_DIVIDEND ||
                     tx->type == LEDGER_TX_DRIP)
                        ? "income"
                        : "expense";
}

/**
 * @brief 计算应施加到关联资金账户的余额变动（forward delta）
 *
 * 买入时资金账户被扣减（-amount），卖出时入账（+amount）；
 * 公司行动（拆股/合股/送股/DRIP）不直接扣减外部资金账户；
 * 其他类型沿用 tx_delta_m / tx_effective_ldelta_m 的通用规则。
 *
 * @param tx_type  交易类型枚举
 * @param type_str 交易类型字符串
 * @param amount   交易金额
 * @param price    成交单价
 * @param qty      成交份额
 * @return 关联资金账户的余额增量
 */
money_t
ledger_internal_compute_linked_delta(
    ledger_tx_type_t tx_type, const char* type_str, money_t amount, price_t price, quantity_t qty)
{
    if (ledger_tx_type_is_corporate_action(tx_type) ||
        (type_str && ledger_tx_type_is_corporate_action(ledger_tx_type_from_str(type_str)))) {
        return money_zero(amount.currency);
    }
    if (tx_type == LEDGER_TX_BUY || (type_str && strcmp(type_str, "buy") == 0)) {
        return money_neg(amount);
    }
    if (tx_type == LEDGER_TX_SELL || (type_str && strcmp(type_str, "sell") == 0)) {
        return amount;
    }
    money_t tdelta = tx_delta_m(type_str, amount, price, qty);
    return tx_effective_ldelta_m(type_str, amount, tdelta);
}

/**
 * @brief 在活跃事务中插入或更新父交易记录，并在新建时回写 tx->id
 *
 * - tx->id <= 0：执行 INSERT ... RETURNING id；ledger_id 缺省时依次回退到
 *   资产的 ledger_id 与用户默认账本；
 * - tx->id > 0：执行 UPDATE ... WHERE id=? AND user_id=?。
 * 空字符串参数会被 NULLIF 转为 NULL，避免把 "" 写进数值列。
 * 调用方需保证外汇牌价（fx_buf）已按业务日期获取。
 *
 * @param pool            数据库连接池
 * @param tx              交易描述符（新建时会被回填 id）
 * @param tx_type_str     规范化交易类型
 * @param effective_date  业务日期
 * @param uid_str/ast_str/... 各字段的字符串化参数
 * @return 0 成功；<0 数据库错误
 */
static int
upsert_parent_tx_row(csilk_db_pool_t* pool,
                     ledger_tx_t*     tx,
                     const char*      tx_type_str,
                     const char*      effective_date,
                     const char*      uid_str,
                     const char*      ast_str,
                     const char*      last_str,
                     const char*      cat_str,
                     const char*      lid_str,
                     const char*      amt_buf,
                     const char*      price_buf,
                     const char*      qty_buf,
                     const char*      fee_buf,
                     const char*      cur_str,
                     const char*      fx_buf)
{
    const char* dir = NULL;
    const char* ldir = NULL;
    const char* src_type = NULL;
    derive_tx_directions(tx, tx_type_str, &dir, &ldir, &src_type);
    const char* opening_str = (tx->is_opening && strcmp(tx_type_str, "buy") == 0) ? "1" : "0";

    if (tx->id <= 0) {
        const char* parent_tx_str = "";
        char        ptx_buf[32];
        if (tx->parent_tx_id > 0) {
            snprintf(ptx_buf, sizeof(ptx_buf), "%lld", (long long)tx->parent_tx_id);
            parent_tx_str = ptx_buf;
        }

        const char* ins_params[] = {uid_str,
                                    ast_str,
                                    last_str,
                                    cat_str,
                                    src_type,
                                    tx_type_str,
                                    dir,
                                    ldir,
                                    amt_buf,
                                    price_buf,
                                    qty_buf,
                                    fee_buf,
                                    cur_str,
                                    fx_buf,
                                    effective_date,
                                    tx->note ? tx->note : "",
                                    parent_tx_str,
                                    opening_str,
                                    lid_str,
                                    ast_str,
                                    uid_str,
                                    tx->idempotency_key ? tx->idempotency_key : "",
                                    NULL};

        csilk_json_t* ins_res = csilk_db_query_param_json(
            pool,
            "INSERT INTO transactions (user_id, asset_id, linked_asset_id, category_id, "
            "source_type, transaction_type, direction, linked_direction, "
            "amount, price_per_unit, quantity, fee, currency, fx_rate_to_cny, "
            "transaction_date, note, parent_tx_id, is_opening, ledger_id, idempotency_key) "
            "VALUES (?, ?, NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), NULLIF(CAST(NULLIF(?, '') AS "
            "BIGINT), 0), ?, ?, "
            "?, NULLIF(?, ''), ?, ?, ?, ?, ?, ?, "
            "?, ?, NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), ?, "
            "COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), (SELECT ledger_id FROM assets "
            "WHERE id = ?), "
            "(SELECT id FROM ledgers WHERE owner_id = ? AND is_default = 1)), "
            "NULLIF(?, '')) "
            "RETURNING id",
            ins_params);

        if (!ins_res || csilk_json_array_size(ins_res) == 0) {
            if (ins_res) {
                csilk_json_free(ins_res);
            }
            return -1;
        }
        tx->id = db_get_int(csilk_json_array_get(ins_res, 0), "id");
        csilk_json_free(ins_res);
        return 0;
    }

    const csilk_db_param_t upd_params[] = {db_param_text(ast_str),
                                           db_param_text(tx_type_str),
                                           db_param_text(dir),
                                           db_param_text(ldir),
                                           db_param_text(amt_buf),
                                           db_param_text(price_buf),
                                           db_param_text(qty_buf),
                                           db_param_text(fee_buf),
                                           db_param_text(cur_str),
                                           db_param_text(fx_buf),
                                           db_param_text(effective_date),
                                           db_param_text(tx->note ? tx->note : ""),
                                           db_param_text(cat_str),
                                           db_param_text(src_type),
                                           db_param_text(last_str),
                                           db_param_text(opening_str),
                                           db_param_i64(tx->id),
                                           db_param_text(uid_str),
                                           db_param_text(uid_str),
                                           db_param_text(uid_str),
                                           csilk_db_params_end()};

    csilk_json_t* upd_res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE transactions SET "
        "asset_id=?, transaction_type=?, direction=?, linked_direction=NULLIF(?, ''), "
        "amount=?, price_per_unit=?, quantity=?, fee=?, currency=?, fx_rate_to_cny=?, "
        "transaction_date=?, note=?, category_id=NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
        "source_type=?, "
        "linked_asset_id=NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
        "is_opening=? "
        "WHERE id=? AND ("
        "(user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)))) "
        "OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _l.owner_id=?) "
        "OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _lm.user_id=? AND _lm.role IN ('owner', 'editor'))"
        ") RETURNING id",
        upd_params);

    if (!upd_res || csilk_json_array_size(upd_res) == 0) {
        if (upd_res) {
            csilk_json_free(upd_res);
        }
        return -1;
    }
    csilk_json_free(upd_res);
    return 0;
}

/**
 * @brief 插入手续费子交易记录，并从资金/标的资产扣减对应余额
 *
 * 子记录以 parent_tx_id 关联父交易，direction 固定为 "out"、type 为 "fee"；
 * 扣减目标优先取关联资金账户 linked_asset_id，否则取标的资产 asset_id。
 * 这样删除父交易时可通过 tx_child_fee_rows 找到并回滚所有手续费。
 *
 * @param pool            数据库连接池
 * @param tx              父交易（须已分配 id）
 * @param effective_date  业务日期
 * @param uid_str/ast_str/... 字符串化参数
 * @param fx_rate_to_cny  业务日期对应的历史汇率
 * @return 0 成功；<0 插入或余额变动失败
 */
static int
insert_and_apply_fee_child(csilk_db_pool_t*   pool,
                           const ledger_tx_t* tx,
                           const char*        effective_date,
                           const char*        uid_str,
                           const char*        ast_str,
                           const char*        cat_str,
                           const char*        lid_str,
                           const char*        fee_buf,
                           const char*        cur_str,
                           const char*        fx_buf,
                           decimal_t          fx_rate_to_cny)
{
    int64_t fee_target_asset = (tx->linked_asset_id > 0) ? tx->linked_asset_id : tx->asset_id;

    const char*            fee_note = (tx->note && tx->note[0]) ? tx->note : "fee";
    const csilk_db_param_t fee_params[] = {db_param_text(uid_str),
                                           db_param_text(ast_str),
                                           db_param_i64(fee_target_asset),
                                           db_param_text(cat_str),
                                           db_param_text("expense"),
                                           db_param_text("fee"),
                                           db_param_text("out"),
                                           db_param_text(fee_buf),
                                           db_param_text("0.00000000"),
                                           db_param_text("0.00000000"),
                                           db_param_text("0.00000000"),
                                           db_param_text(cur_str),
                                           db_param_text(fx_buf),
                                           db_param_text(effective_date),
                                           db_param_text(fee_note),
                                           db_param_i64(tx->id),
                                           db_param_text(lid_str),
                                           csilk_db_params_end()};
    csilk_json_t*          fee_res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO transactions (user_id, asset_id, linked_asset_id, category_id, "
                 "source_type, transaction_type, direction, linked_direction, "
                 "amount, price_per_unit, quantity, fee, currency, fx_rate_to_cny, "
                 "transaction_date, note, parent_tx_id, ledger_id) "
                 "VALUES (?, ?, NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), NULLIF(CAST(NULLIF(?, '') AS "
                 "BIGINT), 0), ?, ?, "
                 "?, NULL, ?, ?, ?, ?, ?, ?, ?, "
                 "?, ?, "
                 "NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0))",
        fee_params);
    if (!fee_res) {
        CSILK_LOG_E("insert_and_apply_fee_child: failed to insert child fee row for tx_id=%lld",
                    (long long)tx->id);
        return -1;
    }
    csilk_json_free(fee_res);

    money_t neg_fee = money_neg(tx->fee);
    return balance_apply_delta_m_fx_at_dec(pool,
                                           fee_target_asset,
                                           tx->user_id,
                                           neg_fee,
                                           fx_rate_to_cny,
                                           effective_date,
                                           "transaction_fee",
                                           tx->id,
                                           fee_note);
}

/**
 * @brief 回滚给定父交易下所有手续费子记录的余额变动，并删除子记录
 *
 * 遍历 tx_child_fee_rows 返回的子行，对每行按原金额施加反向余额变动
 * （reason="transaction_fee_reversal"），最后调用 tx_delete_fee_children 清理。
 * 与 AGENTS.md 中「交易删除必须先回滚手续费子行」的约束一致。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param tx_id         父交易 ID
 * @param cur           手续费币种（用于解析子行金额）
 * @param fx_rate_to_cny 业务日期汇率
 * @param tx_date       业务日期
 * @return 0 成功；<0 余额回滚或删除失败
 */
