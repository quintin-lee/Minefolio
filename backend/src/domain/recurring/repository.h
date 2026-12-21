#pragma once
#include "common/pool_fwd.h"

#include "domain/recurring/entity.h"
#include <stddef.h>
#include <stdint.h>

/**
 * @file repository.h
 * @brief 周期账单与期次领域仓储契约（纯 C，严禁依赖 csilk/JSON/SQL）
 */

int mf_recurring_repo_create(csilk_db_pool_t* pool, const mf_recurring_bill_t* bill, int64_t* out_id);

int mf_recurring_repo_get(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id, mf_recurring_bill_t* out_bill);

int mf_recurring_repo_find_by_idempotency(
    csilk_db_pool_t* pool, int64_t user_id, const char* idempotency_key, int64_t* out_id);

int mf_recurring_repo_update(csilk_db_pool_t* pool, const mf_recurring_bill_t* bill);

int mf_recurring_repo_update_progress(csilk_db_pool_t* pool, const mf_recurring_bill_t* bill);

int mf_recurring_repo_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id);

int mf_recurring_repo_list_due(csilk_db_pool_t*                 pool,
                               const char*           cutoff_ymd,
                               mf_recurring_bill_t** out_list,
                               size_t*               out_count);

int mf_recurring_repo_list_active_ledger(csilk_db_pool_t*                 pool,
                                         int64_t               user_id,
                                         int64_t               ledger_id,
                                         mf_recurring_bill_t** out_list,
                                         size_t*               out_count);

void mf_recurring_repo_free_bills(mf_recurring_bill_t* list);

int mf_recurring_occ_insert_if_absent(csilk_db_pool_t*                            pool,
                                      const mf_recurring_occurrence_t* occ,
                                      int64_t*                         out_id,
                                      bool*                            out_inserted);

int mf_recurring_occ_get(csilk_db_pool_t*                      pool,
                         int64_t                    user_id,
                         int64_t                    ledger_id,
                         int64_t                    occ_id,
                         mf_recurring_occurrence_t* out_occ);

int mf_recurring_occ_mark_posted(csilk_db_pool_t*       pool,
                                 int64_t     occ_id,
                                 const char* status,
                                 money_t     actual_amount,
                                 int64_t     expense_id,
                                 int64_t     transfer_id,
                                 const char* executed_at);

int mf_recurring_occ_mark_skipped(csilk_db_pool_t* pool, int64_t occ_id, const char* executed_at);

int mf_recurring_occ_record_error(csilk_db_pool_t* pool, int64_t occ_id, const char* last_error);
