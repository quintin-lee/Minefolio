#pragma once

#include "csilk/csilk.h"
#include "domain/account/entity.h"
#include <stdint.h>
#include <stdbool.h>

/**
 * @file account_permission_repo_impl.h
 * @brief 账户级与字段级 RBAC 仓储 SQL 实现声明 (Infrastructure)
 */

/**
 * @brief 账户级读可见性 SQL 谓词（过滤 permission_level = 'none' 的非所有者账户）
 *        需要绑定 2 个参数：[user_id, user_id]
 */
#define MF_RBAC_ASSET_VISIBLE_SQL(alias)                                                           \
    "(" alias ".account_id IS NULL OR " alias ".account_id <= 0 OR "                               \
    "EXISTS (SELECT 1 FROM accounts _ac JOIN ledgers _l ON _l.id = _ac.ledger_id WHERE _ac.id "    \
    "= " alias ".account_id AND _l.owner_id = ?) OR "                                              \
    "NOT EXISTS (SELECT 1 FROM account_permissions _ap WHERE _ap.account_id = " alias              \
    ".account_id AND _ap.user_id = ? AND _ap.permission_level = 'none'))"

/**
 * @brief 聚合报表未脱敏余额 SQL 谓词（排除 'none' 与 mask_balance != 0 的非所有者账户）
 *        需要绑定 2 个参数：[user_id, user_id]
 */
#define MF_RBAC_ASSET_UNMASKED_SQL(alias)                                                          \
    "(" alias ".account_id IS NULL OR " alias ".account_id <= 0 OR "                               \
    "EXISTS (SELECT 1 FROM accounts _ac JOIN ledgers _l ON _l.id = _ac.ledger_id WHERE _ac.id "    \
    "= " alias ".account_id AND _l.owner_id = ?) OR "                                              \
    "NOT EXISTS (SELECT 1 FROM account_permissions _ap WHERE _ap.account_id = " alias              \
    ".account_id AND _ap.user_id = ? AND (_ap.permission_level = 'none' OR _ap.mask_balance != "   \
    "0)))"

/**
 * @brief 参与投资持仓盈亏计算的资产谓词（基金/股票/债券/加密货币 + 黄金）。
 *
 * 标准投资类型 (stock/fund/bond/crypto) 无条件纳入；黄金等贵金属标的不存在独立 asset_type，
 * 通过行情源 (commodity_cn/gold_cn) 或上金所代码前缀 (AU99 / AUTD / 118. / SGE.) 识别，
 * 并显式排除现金/负债类分类，避免把资金账户误判为可计算盈亏的投资标的。
 *
 * 需要 asset 别名 (asset_alias) 与 category 别名 (cat_alias)，无需额外绑定参数。
 */
#define MF_PNL_HOLDING_ASSET_SQL(asset_alias, cat_alias)                                           \
    "(" cat_alias ".asset_type IN ('stock','fund','bond','crypto') "                               \
    "OR (" cat_alias ".asset_type NOT IN ('cash','loan','credit_card','other_liability') "         \
    "AND (LOWER(COALESCE(" asset_alias ".quote_source,'')) IN ('commodity_cn','gold_cn') "         \
    "OR UPPER(COALESCE(" asset_alias ".symbol,'')) LIKE 'AU99%' "                                  \
    "OR UPPER(COALESCE(" asset_alias ".symbol,'')) LIKE 'AUTD%' "                                  \
    "OR UPPER(COALESCE(" asset_alias ".symbol,'')) LIKE '118.%' "                                  \
    "OR UPPER(COALESCE(" asset_alias ".symbol,'')) LIKE 'SGE.%')))"

/**
 * @brief 共享账本成员资产归属可见性谓词（需要绑定 4 个参数：[ledger_id, user_id, user_id, user_id]）
 */
#define MF_LEDGER_SHARED_ACCESS_SQL(alias)                                                         \
    "(" alias ".ledger_id = ? AND ((" alias                                                        \
    ".user_id = ? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = " alias                 \
    ".ledger_id)) OR EXISTS (SELECT 1 FROM ledgers _l "                                            \
    "WHERE _l.id = " alias ".ledger_id AND _l.owner_id = ?) OR EXISTS (SELECT 1 FROM "             \
    "ledger_members _lm WHERE _lm.ledger_id = " alias ".ledger_id AND _lm.user_id = ?)))"

/**
 * @brief 共享账本成员余额变动日志归属谓词（需要绑定 4 个参数：[ledger_id, user_id, user_id, user_id]）
 */
#define MF_LEDGER_SHARED_BALANCE_LOG_SQL(log_alias, asset_alias)                                   \
    "(" asset_alias ".ledger_id = ? AND ((" log_alias                                              \
    ".user_id = ? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = " asset_alias           \
    ".ledger_id)) OR EXISTS (SELECT 1 FROM "                                                      \
    "ledgers _l WHERE _l.id = " asset_alias ".ledger_id AND _l.owner_id = ?) OR EXISTS (SELECT 1 " \
    "FROM ledger_members _lm WHERE _lm.ledger_id = " asset_alias                                   \
    ".ledger_id AND _lm.user_id = ?)))"

/**
 * @brief 兼容历史 NULL/0 ledger_id 行的共享账本读谓词（回退至关联资产 ledger_id）
 *        需要绑定 4 个参数：[ledger_id, user_id, user_id, user_id]
 */
#define MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL(alias, asset_alias)                                   \
    "(COALESCE(NULLIF(" alias ".ledger_id, 0), " asset_alias ".ledger_id) = ? AND ((" alias        \
    ".user_id = ? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = COALESCE(NULLIF(" alias \
    ".ledger_id, 0), " asset_alias ".ledger_id))) OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = " \
    "COALESCE(NULLIF(" alias ".ledger_id, 0), " asset_alias ".ledger_id) AND _l.owner_id = ?) "    \
    "OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id = "                           \
    "COALESCE(NULLIF(" alias ".ledger_id, 0), " asset_alias ".ledger_id) AND _lm.user_id = ?)))"

/**
 * @brief 兼容历史 NULL/0 ledger_id 行的共享账本写谓词（仅未绑定有效账本的创建者或活跃账本 owner/editor 可改删）
 *        需要绑定 3 个参数：[user_id, user_id, user_id]
 */
#define MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(tbl, asset_subquery_col)                               \
    "((" tbl ".user_id = ? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = "              \
    "COALESCE(NULLIF(" tbl ".ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = " tbl         \
    "." asset_subquery_col ")))) OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = "              \
    "COALESCE(NULLIF(" tbl ".ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = " tbl         \
    "." asset_subquery_col ")) AND _l.owner_id = ?) "                                              \
    "OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id = "                           \
    "COALESCE(NULLIF(" tbl ".ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = " tbl         \
    "." asset_subquery_col ")) AND _lm.user_id = ? AND _lm.role IN ('owner', 'editor')))"

/**
 * @brief 带 ledger_id 的实体共享写谓词（需要绑定 3 个参数：[user_id, user_id, user_id]）
 */
#define MF_LEDGER_ENTITY_WRITE_SQL(tbl)                                                            \
    "((" tbl ".user_id = ? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = " tbl          \
    ".ledger_id)) OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = " tbl                          \
    ".ledger_id AND _l.owner_id = ?) OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE "           \
    "_lm.ledger_id = " tbl ".ledger_id AND _lm.user_id = ? AND _lm.role IN ('owner', 'editor')))"

/**
 * @brief 资产归属账户是否对当前用户开启了金额脱敏（非所有者且 mask_balance != 0）
 *        需要绑定 2 个参数：[user_id, user_id]
 */
#define MF_RBAC_MASK_BALANCE_COL(alias)                                                            \
    "(CASE WHEN " alias ".account_id IS NOT NULL AND " alias ".account_id > 0 "                    \
    "AND NOT EXISTS (SELECT 1 FROM accounts _ac JOIN ledgers _l ON _l.id = _ac.ledger_id WHERE "   \
    "_ac.id = " alias ".account_id AND _l.owner_id = ?) "                                          \
    "AND EXISTS (SELECT 1 FROM account_permissions _ap WHERE _ap.account_id = " alias              \
    ".account_id AND _ap.user_id = ? AND _ap.mask_balance != 0) THEN 1 ELSE 0 END)"

/**
 * @brief 资产归属账户是否对当前用户开启了卡号脱敏（非所有者且 mask_account_no != 0）
 *        需要绑定 2 个参数：[user_id, user_id]
 */
#define MF_RBAC_MASK_ACCOUNT_NO_COL(alias)                                                         \
    "(CASE WHEN " alias ".account_id IS NOT NULL AND " alias ".account_id > 0 "                    \
    "AND NOT EXISTS (SELECT 1 FROM accounts _ac JOIN ledgers _l ON _l.id = _ac.ledger_id WHERE "   \
    "_ac.id = " alias ".account_id AND _l.owner_id = ?) "                                          \
    "AND EXISTS (SELECT 1 FROM account_permissions _ap WHERE _ap.account_id = " alias              \
    ".account_id AND _ap.user_id = ? AND _ap.mask_account_no != 0) THEN 1 ELSE 0 END)"

/**
 * @brief 查询用户对指定账户的有效字段脱敏标志（账本所有者恒不脱敏）
 * @return 0 成功，-1 参数或查询错误
 */
int account_perm_get_effective_masks(csilk_db_pool_t* pool,
                                     int64_t          ledger_id,
                                     int64_t          account_id,
                                     int64_t          user_id,
                                     int*             out_mask_balance,
                                     int*             out_mask_account_no);

/**
 * @brief 查询指定用户在指定账户上的显式权限配置
 * @return 单行 JSON 数组（0行表示未配置/继承），包含 permission_level, mask_balance, mask_account_no
 */
csilk_json_t*
account_perm_get(csilk_db_pool_t* pool, int64_t ledger_id, int64_t account_id, int64_t user_id);

/**
 * @brief 查询某账户的所有成员权限覆盖列表（供 Owner/Manager 查看）
 * @return JSON 数组，含 user_id, username, permission_level, mask_balance, mask_account_no, created_at, updated_at
 */
csilk_json_t*
account_perm_list_by_account(csilk_db_pool_t* pool, int64_t ledger_id, int64_t account_id);

/**
 * @brief 查询某成员在账本下所有账户的权限覆盖列表
 * @return JSON 数组，含 account_id, account_name, permission_level, mask_balance, mask_account_no, updated_at
 */
csilk_json_t* account_perm_list_by_user(csilk_db_pool_t* pool, int64_t ledger_id, int64_t user_id);

/**
 * @brief 设置/更新某成员在某账户上的权限与脱敏选项
 * @return 0 成功，-1 失败
 */
int account_perm_upsert(csilk_db_pool_t* pool,
                        int64_t          ledger_id,
                        int64_t          account_id,
                        int64_t          user_id,
                        const char*      permission_level,
                        int              mask_balance,
                        int              mask_account_no);

/**
 * @brief 删除某成员在某账户上的显式权限（重置为继承账本角色）
 * @return 0 成功，-1 失败
 */
int
account_perm_delete(csilk_db_pool_t* pool, int64_t ledger_id, int64_t account_id, int64_t user_id);
