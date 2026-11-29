/**
 * @file ai_memory_repo_impl.h
 * @brief AI 长期个人财务记忆仓储接口
 */
#pragma once

#include "csilk/csilk.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 列出用户记忆条目（按 pinned DESC, updated_at DESC, id DESC 排序）
 * @param ledger_id >0 时同时返回全局 (0) 与该账本记忆；<=0 时返回全部
 */
csilk_json_t* mf_ai_memory_repo_list(void*       pool,
                                     int64_t     user_id,
                                     int64_t     ledger_id,
                                     bool        include_disabled,
                                     const char* kind_filter);

/**
 * @brief 按 ID 查询单条记忆（校验 user_id 归属）
 */
csilk_json_t* mf_ai_memory_repo_get(void* pool, int64_t user_id, int64_t id);

/**
 * @brief 创建或按 (user_id, ledger_id, memory_key) 幂等覆盖更新记忆
 */
int mf_ai_memory_repo_upsert(void*       pool,
                             int64_t     user_id,
                             int64_t     ledger_id,
                             const char* kind,
                             const char* memory_key,
                             const char* title,
                             const char* content,
                             const char* source,
                             int         pinned,
                             int         enabled,
                             int64_t*    out_id);

/**
 * @brief 按 ID 部分或全量更新已有记忆（NULL 参数保持原值，pinned/enabled < 0 保持原值）
 */
int mf_ai_memory_repo_update(void*       pool,
                             int64_t     user_id,
                             int64_t     id,
                             const char* kind,
                             const char* title,
                             const char* content,
                             int         pinned,
                             int         enabled);

/**
 * @brief 按 ID 删除记忆
 */
int mf_ai_memory_repo_delete(void* pool, int64_t user_id, int64_t id);

/**
 * @brief 按 (user_id, ledger_id, memory_key) 删除记忆
 */
int mf_ai_memory_repo_delete_by_key(void*       pool,
                                    int64_t     user_id,
                                    int64_t     ledger_id,
                                    const char* memory_key,
                                    int64_t*    out_deleted_id);

/**
 * @brief 统计用户记忆总条数
 */
int64_t mf_ai_memory_repo_count(void* pool, int64_t user_id);

#ifdef __cplusplus
}
#endif
