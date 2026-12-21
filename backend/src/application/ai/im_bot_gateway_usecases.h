#pragma once
#include "common/pool_fwd.h"

/**
 * @file im_bot_gateway_usecases.h
 * @brief 网关服务令牌 (X-Gateway-Token) 驱动的通用 IM 绑定与对话/确认编排用例
 */

#include "csilk/csilk.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** 校验一次性 300s im_bind JWT 并绑定 (platform, im_user_id) -> mf_user_id。 */
int im_bot_gateway_bind(csilk_db_pool_t*          pool,
                        csilk_ctx_t*   c,
                        const char*    platform,
                        const char*    im_user_id,
                        const char*    bind_token,
                        csilk_json_t** out_data,
                        int*           out_code,
                        char*          err,
                        size_t         err_cap);

/** 网关提交 IM 查账/记账提案任务（不依赖每用户长效 JWT）。 */
int im_bot_gateway_chat(csilk_db_pool_t*          pool,
                        const char*    platform,
                        const char*    im_user_id,
                        const char*    message,
                        csilk_json_t** out_sync,
                        int64_t*       out_task_id,
                        bool*          out_dedup,
                        int64_t*       out_session_id,
                        int*           out_code,
                        char*          err,
                        size_t         err_cap);

/** 网关提交 IM 查账/识图记账任务（支持 image_data_uri）。 */
int im_bot_gateway_chat_ext(csilk_db_pool_t*          pool,
                            const char*    platform,
                            const char*    im_user_id,
                            const char*    message,
                            const char*    image_data_uri,
                            csilk_json_t** out_sync,
                            int64_t*       out_task_id,
                            bool*          out_dedup,
                            int64_t*       out_session_id,
                            int*           out_code,
                            char*          err,
                            size_t         err_cap);

/** 网关确认待处理草案（校验 binding scope == 'query+confirm'）。 */
int im_bot_gateway_confirm(csilk_db_pool_t*       pool,
                           const char* platform,
                           const char* im_user_id,
                           const char* confirm_code,
                           char**      out_reply,
                           int*        out_code,
                           char*       err,
                           size_t      err_cap);

/** 网关取消待处理草案。 */
int im_bot_gateway_cancel(csilk_db_pool_t*       pool,
                          const char* platform,
                          const char* im_user_id,
                          const char* confirm_code,
                          int*        out_code,
                          char*       err,
                          size_t      err_cap);

/** 网关查询当前绑定用户的待确认草案列表。 */
int im_bot_gateway_pending(csilk_db_pool_t*          pool,
                           const char*    platform,
                           const char*    im_user_id,
                           csilk_json_t** out_list,
                           int*           out_code,
                           char*          err,
                           size_t         err_cap);

/** 网关查询异步 im_chat 任务进度/结果（校验 platform + im_user_id 归属）。 */
csilk_json_t* im_bot_gateway_task(
    csilk_db_pool_t* pool, const char* platform, const char* im_user_id, int64_t task_id, int* out_code);
