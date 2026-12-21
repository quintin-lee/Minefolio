#pragma once

/**
 * @file sync_repo_impl.h
 * @brief 离线增量同步与乐观锁并发检查仓储实现声明
 */

#include "common/db.h"
#include "common/sql_builder.h"
#include "csilk/csilk.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief 将 ISO-8601 / SQL 时间戳 / ETag 字符串规范化为 UTC 'YYYY-MM-DD HH:MM:SS'
 * @return 0 成功，-1 输入无效
 */
int mf_sync_normalize_ts(const char* raw, char* out, size_t cap);

/**
 * @brief 获取当前 UTC 时间字符串 'YYYY-MM-DD HH:MM:SS'
 */
void mf_sync_utc_now(char* out, size_t cap);

/**
 * @brief 获取当前 UTC 时间偏移 delta_sec 秒后的字符串 'YYYY-MM-DD HH:MM:SS'
 */
void mf_sync_utc_offset(int64_t delta_sec, char* out, size_t cap);

/**
 * @brief 读取同步墓碑保留天数（MINEFOLIO_SYNC_TOMBSTONE_RETENTION_DAYS，默认 90，范围 1..3650）
 */
int mf_sync_tombstone_retention_days(void);

/**
 * @brief 将 updated_since 查询过滤条件追加到 sql_builder（带双方言时间戳转换）
 * @param[in,out] qb      SQL 构建器
 * @param[in]     expr    时间戳列 SQL 表达式，如 "COALESCE(ac.updated_at, ac.created_at)"
 * @param[in]     since   原始 updated_since 查询参数（无效或空时忽略）
 */
void mf_sync_append_updated_since_builder(mf_sql_builder_t* qb,
                                          const char*       expr,
                                          const char*       since);

/**
 * @brief 将 updated_since 查询过滤条件追加到 sql_clause（带双方言时间戳转换）
 */
void mf_sync_append_updated_since_clause(mf_sql_clause_t* clause,
                                         const char*      expr,
                                         const char*      since);

/**
 * @brief 校验记录的 expected_updated_at 是否与服务端一致（乐观锁）
 * @return 0 通过（未提供前置条件、记录不存在或时间戳匹配）；1 冲突（填充 out_remote_payload 与 out_server_ts）；-1 内部错误
 */
int mf_sync_check_expected_updated_at(csilk_db_pool_t*           pool,
                                      mf_idem_table_t table,
                                      int64_t         record_id,
                                      int64_t         user_id,
                                      int64_t         ledger_id,
                                      const char*     expected_ts,
                                      csilk_json_t**  out_remote_payload,
                                      char*           out_server_ts,
                                      size_t          server_ts_cap);

/**
 * @brief 记录一条删除墓碑到 sync_tombstones
 */
int mf_sync_record_tombstone(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* table_name, int64_t record_id);

/**
 * @brief 按账本与时间游标查询删除墓碑列表（多查 1 条判断是否存在截断 out_has_more）
 */
int mf_sync_list_tombstones(csilk_db_pool_t*          pool,
                            int64_t        user_id,
                            int64_t        ledger_id,
                            const char*    since_ts,
                            int64_t        limit,
                            csilk_json_t** out_list,
                            bool*          out_has_more);

/**
 * @brief 按 TTL 保留天数清理过期 sync_tombstones（retention_days<=0 时取环境配置）
 */
int mf_sync_prune_tombstones(csilk_db_pool_t* pool, int retention_days);
