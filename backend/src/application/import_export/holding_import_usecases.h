#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 提交持仓截图扫描任务命令
 */
typedef struct {
    int64_t            user_id;
    int64_t            ledger_id;
    int64_t            account_id;
    const char*        platform_hint;
    const char*        model_override;
    const char*        provider_override;
    const char* const* images;
    size_t             image_count;
} holding_import_scan_cmd_t;

/**
 * @brief 提交持仓对账单原子落库结果 DTO
 */
typedef struct {
    int     code;
    char    message[256];
    int     created;
    int     reconciled;
    int     updated_cash;
    int     skipped;
    int64_t asset_ids[128];
    size_t  asset_id_count;
} holding_import_commit_result_t;

/**
 * @brief 校验权限与图片参数后提交异步持仓截图扫描任务
 *
 * @param pool             数据库连接池
 * @param cmd              扫描命令
 * @param out_code         输出业务错误码（1002 参数错误 / 1004 权限不足 / 500 内部错误）
 * @param out_err          输出错误信息
 * @param err_cap          错误缓冲区大小
 * @param out_deduplicated 是否命中任务去重
 * @return >0 任务 ID；<=0 失败
 */
int64_t holding_import_usecase_scan_submit(csilk_db_pool_t*                           pool,
                                           const holding_import_scan_cmd_t* cmd,
                                           int*                            out_code,
                                           char*                           out_err,
                                           size_t                          err_cap,
                                           bool*                           out_deduplicated);

/**
 * @brief 在单个数据库事务内原子提交已核对的持仓对账单
 *
 * @param pool      数据库连接池
 * @param user_id   当前操作用户 ID
 * @param ledger_id 账本 ID（<=0 时使用默认账本）
 * @param body      提交请求 JSON 体
 * @param out_res   输出结果 DTO
 * @return 0 成功；-1 失败（事务已完整回滚）
 */
int holding_import_usecase_commit(csilk_db_pool_t*                           pool,
                                  int64_t                         user_id,
                                  int64_t                         ledger_id,
                                  const csilk_json_t*             body,
                                  holding_import_commit_result_t* out_res);

#ifdef __cplusplus
}
#endif
