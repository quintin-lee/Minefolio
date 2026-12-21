#pragma once
#include "common/pool_fwd.h"

/**
 * @file im_bot_usecases.h
 * @brief IM 机器人只读查账与绑定用例接口
 */

#include "csilk/csilk.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

char* im_bot_usecase_generate_bind_token(csilk_db_pool_t* pool, csilk_ctx_t* c, int64_t user_id);

csilk_json_t* im_bot_usecase_list_bindings(csilk_db_pool_t* pool, int64_t user_id);

csilk_json_t* im_bot_usecase_list_bindings_paged(
    csilk_db_pool_t* pool, int64_t user_id, int64_t page, int64_t page_size, int64_t* out_total);

int
im_bot_usecase_unbind(csilk_db_pool_t* pool, const char* platform, const char* im_user_id, int64_t user_id);

int im_bot_usecase_bind(csilk_db_pool_t*          pool,
                        csilk_ctx_t*   c,
                        int64_t        user_id,
                        const char*    platform,
                        const char*    im_user_id,
                        csilk_json_t** out_data,
                        int*           out_code,
                        char*          err_buf,
                        size_t         err_cap);

int im_bot_usecase_bind_auth(csilk_db_pool_t*          pool,
                             csilk_ctx_t*   c,
                             const char*    platform,
                             const char*    im_user_id,
                             const char*    username,
                             const char*    password,
                             csilk_json_t** out_data,
                             int*           out_code,
                             char*          err_buf,
                             size_t         err_cap);

csilk_json_t* im_bot_usecase_get_chat_task(csilk_db_pool_t* pool, int64_t user_id, int64_t task_id);

int im_bot_usecase_chat_submit(csilk_db_pool_t*          pool,
                               int64_t        user_id,
                               const char*    platform,
                               const char*    im_user_id,
                               const char*    message,
                               const char*    scope_override,
                               csilk_json_t** out_sync_data,
                               int64_t*       out_task_id,
                               bool*          out_deduplicated,
                               int64_t*       out_session_id,
                               int*           out_code,
                               char*          err_buf,
                               size_t         err_cap);

int im_bot_usecase_chat_submit_ext(csilk_db_pool_t*          pool,
                                   int64_t        user_id,
                                   const char*    platform,
                                   const char*    im_user_id,
                                   const char*    message,
                                   const char*    image_data_uri,
                                   const char*    scope_override,
                                   csilk_json_t** out_sync_data,
                                   int64_t*       out_task_id,
                                   bool*          out_deduplicated,
                                   int64_t*       out_session_id,
                                   int*           out_code,
                                   char*          err_buf,
                                   size_t         err_cap);
