#pragma once

/**
 * @file user_purge.h
 * @brief 共享用户全量数据预览、共享账本过户及原子级联清理模块
 *
 * 设计约束：零应用层/框架配置依赖（仅依赖 csilk/drivers/db.h 与标准 C），
 * 供 minefolio_core (Web 管理端) 与独立 CLI 工具 (delete-user) 共同静态编译使用，
 * 保证全表清理顺序、共享账本冲突阻断及事务语义在两处完全一致。
 */

#include "csilk/drivers/db.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 单张用户关联表的受影响行数统计 */
typedef struct {
    const char* table;
    int64_t     row_count;
} mf_user_purge_table_stat_t;

/** 共享账本与跨用户外键冲突详情 */
typedef struct {
    int64_t ledger_id;
    char    name[128];
    bool    is_owner;       /**< true: 目标用户是 owner；false: 目标用户作为成员加入他人账本 */
    int64_t owner_id;
    int64_t other_members;  /**< 非目标用户的账本成员数 */
    int64_t other_assets;   /**< 他人在本账本下的资产或引用目标实体的资产数 */
    int64_t other_accounts; /**< 他人在本账本下的账户数 */
    int64_t other_txs;      /**< 他人在本账本下的交易/收支或跨用户引用数 */
} mf_user_purge_ledger_conflict_t;

/** 用户删除前只读诊断/预览报告 */
typedef struct {
    int64_t                          user_id;
    char                             username[64];
    char                             role[32];
    bool                             disabled;
    bool                             is_last_active_admin;
    int64_t                          active_admin_count;
    int64_t                          total_related_rows;
    mf_user_purge_table_stat_t*      tables;
    size_t                           table_count;
    mf_user_purge_ledger_conflict_t* shared_ledgers;
    size_t                           shared_ledger_count;
} mf_user_purge_report_t;

/** 执行用户清理的可选安全开关 */
typedef struct {
    bool    force_last_admin;        /**< 允许删除唯一活跃管理员（默认拦截） */
    bool    force_shared_ledgers;    /**< 允许删除仅含空成员且无他人数据的 owned 共享账本 */
    bool    reassign_member_refs;    /**< 将他人账本中被他方引用的分类/账户/资产移交账本 owner */
    int64_t transfer_ledgers_to_uid; /**< >0 时将目标名下共享账本连同账本内业务数据过户给该用户 */
    bool    skip_admin_guard;        /**< 调用方（如 Web usecase）已做管理员检查时跳过重复拦截 */
} mf_user_purge_options_t;

/**
 * @brief 根据 username（大小写不敏感）或 user_id 解析用户信息
 *
 * @return 0 找到，1 未找到，-1 参数或数据库查询错误
 */
int mf_user_purge_find_user(csilk_db_pool_t* pool,
                            const char*      username_or_null,
                            int64_t          user_id,
                            int64_t*         out_id,
                            char*            out_username,
                            size_t           uname_sz,
                            char*            out_role,
                            size_t           role_sz,
                            bool*            out_disabled);

/**
 * @brief 只读扫描待删用户的所有关联表行数及共享账本/跨用户引用冲突
 *
 * @return 0 成功（须调用 mf_user_purge_report_free 释放内部动态数组），-3 用户不存在，-1 数据库错误
 */
int mf_user_purge_inspect(csilk_db_pool_t*        pool,
                          int64_t                 target_uid,
                          mf_user_purge_report_t* out_report,
                          char*                   err_buf,
                          size_t                  err_sz);

/** @brief 释放 mf_user_purge_inspect 分配的 report 内部内存 */
void mf_user_purge_report_free(mf_user_purge_report_t* report);

/**
 * @brief 在单一数据库事务内执行完整安全校验、可选账本过户与全表逆序清理
 *
 * @return 0 成功；-2 安全策略/共享账本冲突阻断；-3 目标或接收用户不存在；-1 数据库错误（已回滚）
 */
int mf_user_purge_execute(csilk_db_pool_t*               pool,
                          int64_t                        target_uid,
                          const mf_user_purge_options_t* opts,
                          mf_user_purge_report_t*        out_before_opt,
                          char*                          err_buf,
                          size_t                         err_sz);

#ifdef __cplusplus
}
#endif
