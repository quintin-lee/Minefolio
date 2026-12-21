#pragma once

/**
 * @file user_purge_internal.h
 * @brief 仅供 user_purge.c 与 user_purge_transfer.c 内部使用的跨模块声明
 */

#include "common/user_purge.h"
#include "common/db_params.h"
#include "csilk/csilk.h"

typedef struct {
    const char* table;
    const char* count_sql;
    const char* delete_sql;
    int         param_count;
} mf_purge_table_spec_t;

const mf_purge_table_spec_t* mf_user_purge_table_specs(size_t* out_count);

int mf_user_purge_query_i64(csilk_db_pool_t*        pool,
                            const char*             sql,
                            const csilk_db_param_t* params,
                            int64_t*                out_val);

int mf_user_purge_exec_checked(csilk_db_pool_t*        pool,
                               const char*             label,
                               const char*             sql,
                               const csilk_db_param_t* params,
                               char*                   err_buf,
                               size_t                  err_sz);

int mf_user_purge_transfer_categories(csilk_db_pool_t* pool,
                                      int64_t          ledger_id,
                                      int64_t          from_uid,
                                      int64_t          to_uid,
                                      bool             only_cross_refs,
                                      char*            err_buf,
                                      size_t           err_sz);

int mf_user_purge_transfer_ledger_data(csilk_db_pool_t* pool,
                                       int64_t          ledger_id,
                                       int64_t          from_uid,
                                       const char*      from_username,
                                       int64_t          to_uid,
                                       bool             only_cross_referenced_root_entities,
                                       char*            err_buf,
                                       size_t           err_sz);
