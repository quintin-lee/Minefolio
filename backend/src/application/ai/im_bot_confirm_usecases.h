#pragma once
#include "common/pool_fwd.h"

/**
 * @file im_bot_confirm_usecases.h
 * @brief IM 全平台统一提案确认、取消、待确认列表与能力档用例
 */

#include "csilk/csilk.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** 校验 IM 平台标识是否在白名单（当前支持 qq / wechat）。 */
bool im_bot_platform_is_valid(const char* platform);

/** 校验能力档字符串是否合法（readonly / query+confirm）。 */
bool im_bot_scope_is_valid(const char* scope);

/** 更新当前用户的某条 IM 绑定能力档（readonly / query+confirm）。 */
int im_bot_usecase_set_binding_scope(csilk_db_pool_t*       pool,
                                     int64_t     user_id,
                                     const char* platform,
                                     const char* im_user_id,
                                     const char* scope,
                                     int*        out_code,
                                     char*       err,
                                     size_t      err_cap);

/**
 * @brief 统一确认待执行记账草案（支持 IM 短码直确认与 App 覆盖微调确认）
 *
 * @param pool                      数据库连接池 (void* 解耦约定)
 * @param user_id                   所属 Minefolio 用户 ID
 * @param platform_opt              IM 渠道过滤（App 确认可传 NULL）
 * @param im_user_id_opt            IM 发送者过滤（App 确认可传 NULL）
 * @param session_id_opt            会话过滤（>0 时强校验）
 * @param confirm_code              8 位大写字母数字短码
 * @param overrides_opt             可选参数覆写 JSON（仅 App 通道允许，IM 通道传 NULL）
 * @param require_binding_confirm   是否要求 im_bot_bindings.scope == 'query+confirm'
 * @param out_reply                 输出中文确认回执（调用方 free）
 * @param out_record_id             可选输出落账记录 ID
 * @param out_code                  输出业务错误码（0/1002/1003/1004）
 */
int im_bot_usecase_confirm_action(csilk_db_pool_t*               pool,
                                  int64_t             user_id,
                                  const char*         platform_opt,
                                  const char*         im_user_id_opt,
                                  int64_t             session_id_opt,
                                  const char*         confirm_code,
                                  const csilk_json_t* overrides_opt,
                                  bool                require_binding_confirm,
                                  char**              out_reply,
                                  int64_t*            out_record_id,
                                  int*                out_code,
                                  char*               err,
                                  size_t              err_cap);

/** 取消待确认草案并作废原始 HMAC 确认令牌。 */
int im_bot_usecase_cancel_action(csilk_db_pool_t*       pool,
                                 int64_t     user_id,
                                 const char* platform_opt,
                                 const char* im_user_id_opt,
                                 const char* confirm_code,
                                 int*        out_code,
                                 char*       err,
                                 size_t      err_cap);

/** 列出用户待确认（或指定状态）草案数组（已归一化字段，不含 draft_token）。 */
csilk_json_t* im_bot_usecase_list_pending_actions(csilk_db_pool_t*       pool,
                                                  int64_t     user_id,
                                                  const char* platform_opt,
                                                  const char* im_user_id_opt,
                                                  const char* status_opt);

/** 从工具原始结果构造待确认草案 summary_json（ADR-006 字符串精度）。 */
char* im_bot_build_action_summary_json(const char* action_type, const csilk_json_t* tool_res);
