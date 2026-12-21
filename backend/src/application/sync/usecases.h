#pragma once

/**
 * @file usecases.h
 * @brief 离线增量同步与乐观锁应用层用例声明
 */

#include "common/db.h"
#include "csilk/csilk.h"
#include <stdint.h>

/**
 * @brief 将 ISO-8601 / SQL 时间戳 / ETag 规范化为 UTC 'YYYY-MM-DD HH:MM:SS'
 */
int sync_usecase_normalize_ts(const char* raw, char* out, size_t cap);

/**
 * @brief 校验乐观锁请求头 If-Match；冲突时构建 {remote_payload, server_updated_at} 载荷并返回 1
 */
int sync_usecase_check_optimistic_lock(csilk_db_pool_t*           pool,
                                       mf_idem_table_t table,
                                       int64_t         record_id,
                                       int64_t         user_id,
                                       int64_t         ledger_id,
                                       const char*     if_match,
                                       csilk_json_t**  out_conflict_data);

/**
 * @brief 记录删除墓碑，供移动端增量同步拉取并删除本地缓存
 */
void sync_usecase_record_tombstone(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* table_name, int64_t record_id);

/**
 * @brief 查询增量删除墓碑，返回 {server_time, tombstones, truncated, retention_cutoff}
 */
int sync_usecase_list_tombstones(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_ts, csilk_json_t** out_resp);

/**
 * @brief 按 TTL 周期性清理过期删除墓碑（节流为每小时最多执行一次）
 */
int sync_usecase_prune_tombstones(csilk_db_pool_t* pool);
