#pragma once
#include "common/pool_fwd.h"

/**
 * @file usecases.h
 * @brief 标签用例接口声明 (Tag Application Use Cases)
 */

#include "csilk/csilk.h"
#include "application/tag/commands.h"
#include "application/tag/dtos.h"
#include "domain/tag/entity.h"

/**
 * @brief 查询用户所有标签列表
 */
int tag_usecase_list(csilk_db_pool_t* pool, int64_t user_id, csilk_json_t** out_list);

int tag_usecase_list_paged(csilk_db_pool_t*          pool,
                           int64_t        user_id,
                           int64_t        page,
                           int64_t        page_size,
                           csilk_json_t** out_list,
                           int64_t*       out_total);

int tag_usecase_list_paged_since(csilk_db_pool_t*          pool,
                                 int64_t        user_id,
                                 int64_t        page,
                                 int64_t        page_size,
                                 const char*    updated_since,
                                 csilk_json_t** out_list,
                                 int64_t*       out_total);

/**
 * @brief 按前缀搜索标签自动补全建议
 */
int
tag_usecase_suggestions(csilk_db_pool_t* pool, int64_t user_id, const char* prefix, csilk_json_t** out_list);

/**
 * @brief 创建新标签
 */
int tag_usecase_create(csilk_db_pool_t*                   pool,
                       const create_tag_cmd_t* cmd,
                       int64_t*                out_id,
                       tag_usecase_result_t*   out_res);

/**
 * @brief 更新标签
 */
int tag_usecase_update(csilk_db_pool_t* pool, const update_tag_cmd_t* cmd, tag_usecase_result_t* out_res);

/**
 * @brief 查询单条标签详情
 */
int tag_usecase_get(csilk_db_pool_t* pool, int64_t user_id, int64_t tag_id, mf_tag_t* out_tag);

/**
 * @brief 删除标签
 */
int tag_usecase_delete(csilk_db_pool_t* pool, const delete_tag_cmd_t* cmd, tag_usecase_result_t* out_res);

/**
 * @brief 幂等播种默认标签（懒种子钩子）
 *
 * 按 tag_seed_state 追踪每个用户，仅播种一次；已存在的同名标签保留原样，
 * 用户删除/改名默认标签后不会被重新种入。供注册、登录与标签查询入口调用。
 */
void tag_usecase_seed_defaults(csilk_db_pool_t* pool, int64_t user_id);
