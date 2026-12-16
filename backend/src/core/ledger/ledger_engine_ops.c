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
 * @file ledger_engine_ops.c
 * @brief 账本写操作集：交易回滚、日常收支、账户间调拨
 *
 * 与 ledger_engine.c 的分工：本文件处理非交易类账本事件（收支、转账）以及
 * 交易逆向回滚（ledger_reverse_tx）。所有多步更新都在独立保存点内完成，
 * 且都会使相关资产自业务日期起的快照失效，保证下次读取能重建出正确状态。
 */

/**
 * @brief 在保存点内应用/回滚单笔日常收支的余额变动，并使快照失效
 *
 * delta 的正负由调用方决定：apply 时收入为正、支出为负；reverse 时相反。
 * source_type 用于审计区分 "daily_expense" 与其 "daily_expense_reversal"。
 *
 * @param pool        数据库连接池
 * @param user_id     用户 ID
 * @param asset_id    资产 ID
 * @param delta       余额增量（带符号）
 * @param source_type 审计来源标识
 * @param expense_id  收支记录 ID
 * @param note        备注
 * @param event_date  业务日期（可 NULL，回退当天）
 * @param scope_name  保存点名称
 * @return 0 成功；<0 参数非法、余额变动/快照失效失败（已回滚）
 */
static int
apply_expense_delta(csilk_db_pool_t* pool,
                    int64_t          user_id,
                    int64_t          asset_id,
                    money_t          delta,
                    const char*      source_type,
                    int64_t          expense_id,
                    const char*      note,
                    const char*      event_date,
                    const char*      scope_name)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, scope_name, &scope) != 0) {
        return -1;
    }
    if (balance_apply_delta_m_fx_at_dec(pool,
                                        asset_id,
                                        user_id,
                                        delta,
                                        decimal_zero(),
                                        event_date,
                                        source_type,
                                        expense_id,
                                        note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, asset_id, event_date) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    return 0;
}

/**
 * @brief 在保存点内原子应用成对转账余额变动，并使双方快照失效
 *
 * from_delta 与 to_delta 由调用方按方向传入（如 apply 时为 -amount / +amount，
 * reverse 时相反）。两侧余额变动与双方快照失效作为一个整体提交；
 * 任一步失败即回滚，杜绝「单边账」。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 转出资产 ID
 * @param to_asset_id   转入资产 ID
 * @param from_delta    转出方余额增量
 * @param to_delta      转入方余额增量
 * @param from_source   转出方审计来源
 * @param to_source     转入方审计来源
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @param event_date    业务日期（可 NULL）
 * @param scope_name    保存点名称
 * @return 0 成功；<0 任一步失败（已回滚）
 */
static int
apply_transfer_deltas(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      int64_t          from_asset_id,
                      int64_t          to_asset_id,
                      money_t          from_delta,
                      money_t          to_delta,
                      const char*      from_source,
                      const char*      to_source,
                      int64_t          transfer_id,
                      const char*      note,
                      const char*      event_date,
                      const char*      scope_name)
{
    if (!pool || user_id <= 0 || from_asset_id <= 0 || to_asset_id <= 0) {
        return -1;
    }
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, scope_name, &scope) != 0) {
        return -1;
    }
    if (balance_apply_delta_m_fx_at_dec(pool,
                                        from_asset_id,
                                        user_id,
                                        from_delta,
                                        decimal_zero(),
                                        event_date,
                                        from_source,
                                        transfer_id,
                                        note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (balance_apply_delta_m_fx_at_dec(pool,
                                        to_asset_id,
                                        user_id,
                                        to_delta,
                                        decimal_zero(),
                                        event_date,
                                        to_source,
                                        transfer_id,
                                        note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, from_asset_id, event_date) !=
            0 ||
        ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, to_asset_id, event_date) !=
            0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    return 0;
}

/**
 * @brief 按指定业务日期记录日常收支并更新资产余额
 *
 * 收入时余额增加 amount，支出时减少 amount；同时使该日起的快照失效。
 *
 * @param pool        数据库连接池
 * @param user_id     用户 ID
 * @param asset_id    资产 ID
 * @param amount      收支金额（非负）
 * @param is_income   1=收入，0=支出
 * @param expense_id  收支记录 ID
 * @param note        备注
 * @param expense_date 业务日期（YYYY-MM-DD）
 * @return 0 成功；<0 失败
 */
int
ledger_apply_expense_dated(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           int64_t          asset_id,
                           money_t          amount,
                           int              is_income,
                           int64_t          expense_id,
                           const char*      note,
                           const char*      expense_date)
{
    money_t delta = is_income ? amount : money_neg(amount);
    return apply_expense_delta(pool,
                               user_id,
                               asset_id,
                               delta,
                               "daily_expense",
                               expense_id,
                               note,
                               expense_date,
                               "mf_ledger_apply_exp");
}

/**
 * @brief 记录日常收支（业务日期取当天）
 *
 * 是 ledger_apply_expense_dated 的便利封装，expense_date 传 NULL。
 *
 * @param pool       数据库连接池
 * @param user_id    用户 ID
 * @param asset_id   资产 ID
 * @param amount     收支金额
 * @param is_income  1=收入，0=支出
 * @param expense_id 收支记录 ID
 * @param note       备注
 * @return 0 成功；<0 失败
 */
int
ledger_apply_expense(csilk_db_pool_t* pool,
                     int64_t          user_id,
                     int64_t          asset_id,
                     money_t          amount,
                     int              is_income,
                     int64_t          expense_id,
                     const char*      note)
{
    return ledger_apply_expense_dated(
        pool, user_id, asset_id, amount, is_income, expense_id, note, NULL);
}

/**
 * @brief 按指定业务日期回滚日常收支并更新资产余额
 *
 * 与 apply 方向相反：原收入则扣减、原支出则加回；同样使快照失效。
 *
 * @param pool         数据库连接池
 * @param user_id      用户 ID
 * @param asset_id     资产 ID
 * @param amount       原收支金额
 * @param is_income    原记录是否收入
 * @param expense_id   收支记录 ID
 * @param note         备注
 * @param expense_date 业务日期
 * @return 0 成功；<0 失败
 */
int
ledger_reverse_expense_dated(csilk_db_pool_t* pool,
                             int64_t          user_id,
                             int64_t          asset_id,
                             money_t          amount,
                             int              is_income,
                             int64_t          expense_id,
                             const char*      note,
                             const char*      expense_date)
{
    money_t delta = is_income ? money_neg(amount) : amount;
    return apply_expense_delta(pool,
                               user_id,
                               asset_id,
                               delta,
                               "daily_expense_reversal",
                               expense_id,
                               note,
                               expense_date,
                               "mf_ledger_reverse_exp");
}

/**
 * @brief 回滚日常收支（业务日期取当天）
 *
 * 是 ledger_reverse_expense_dated 的便利封装，expense_date 传 NULL。
 *
 * @param pool       数据库连接池
 * @param user_id    用户 ID
 * @param asset_id   资产 ID
 * @param amount     原收支金额
 * @param is_income  原记录是否收入
 * @param expense_id 收支记录 ID
 * @param note       备注
 * @return 0 成功；<0 失败
 */
int
ledger_reverse_expense(csilk_db_pool_t* pool,
                       int64_t          user_id,
                       int64_t          asset_id,
                       money_t          amount,
                       int              is_income,
                       int64_t          expense_id,
                       const char*      note)
{
    return ledger_reverse_expense_dated(
        pool, user_id, asset_id, amount, is_income, expense_id, note, NULL);
}

/**
 * @brief 按指定业务日期记录资产间调拨，原子更新双方余额
 *
 * 转出资产 -amount，转入资产 +amount；双方快照均从该日起失效。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 转出资产 ID
 * @param to_asset_id   转入资产 ID
 * @param amount        调拨金额
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @param transfer_date 业务日期
 * @return 0 成功；<0 失败（已回滚）
 */
int
ledger_apply_transfer_dated(csilk_db_pool_t* pool,
                            int64_t          user_id,
                            int64_t          from_asset_id,
                            int64_t          to_asset_id,
                            money_t          amount,
                            int64_t          transfer_id,
                            const char*      note,
                            const char*      transfer_date)
{
    return apply_transfer_deltas(pool,
                                 user_id,
                                 from_asset_id,
                                 to_asset_id,
                                 money_neg(amount),
                                 amount,
                                 "transfer_out",
                                 "transfer_in",
                                 transfer_id,
                                 note,
                                 transfer_date,
                                 "mf_ledger_apply_transfer");
}

/**
 * @brief 记录资产间调拨（业务日期取当天）
 *
 * 是 ledger_apply_transfer_dated 的便利封装，transfer_date 传 NULL。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 转出资产 ID
 * @param to_asset_id   转入资产 ID
 * @param amount        调拨金额
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @return 0 成功；<0 失败
 */
int
ledger_apply_transfer(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      int64_t          from_asset_id,
                      int64_t          to_asset_id,
                      money_t          amount,
                      int64_t          transfer_id,
                      const char*      note)
{
    return ledger_apply_transfer_dated(
        pool, user_id, from_asset_id, to_asset_id, amount, transfer_id, note, NULL);
}

/**
 * @brief 回滚资产间调拨，原子恢复双方余额
 *
 * 方向与原调拨相反：转出方 +amount，转入方 -amount。
 * 注意本函数没有业务日期参数，快照失效使用当天日期。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 原转出资产 ID
 * @param to_asset_id   原转入资产 ID
 * @param amount        原调拨金额
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @return 0 成功；<0 失败（已回滚）
 */
int
ledger_reverse_transfer_dated(csilk_db_pool_t* pool,
                              int64_t          user_id,
                              int64_t          from_asset_id,
                              int64_t          to_asset_id,
                              money_t          amount,
                              int64_t          transfer_id,
                              const char*      note,
                              const char*      transfer_date)
{
    return apply_transfer_deltas(pool,
                                 user_id,
                                 from_asset_id,
                                 to_asset_id,
                                 amount,
                                 money_neg(amount),
                                 "transfer_out_reversal",
                                 "transfer_in_reversal",
                                 transfer_id,
                                 note,
                                 transfer_date,
                                 "mf_ledger_reverse_transfer");
}

int
ledger_reverse_transfer(csilk_db_pool_t* pool,
                        int64_t          user_id,
                        int64_t          from_asset_id,
                        int64_t          to_asset_id,
                        money_t          amount,
                        int64_t          transfer_id,
                        const char*      note)
{
    return ledger_reverse_transfer_dated(
        pool, user_id, from_asset_id, to_asset_id, amount, transfer_id, note, NULL);
}
