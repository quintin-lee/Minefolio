#pragma once
#include "common/pool_fwd.h"

#include "application/recurring/usecases.h"
#include "domain/recurring/repository.h"
#include "domain/recurring/rules.h"
#include "infrastructure/repositories/recurring_bill_repo_impl.h"

void mf_recurring_set_res(recurring_usecase_result_t* res, int code, const char* msg, int64_t id);

int mf_recurring_validate_asset_perm(csilk_db_pool_t*                       pool,
                                     int64_t                     user_id,
                                     int64_t                     req_ledger_id,
                                     int64_t                     asset_id,
                                     bool                        require_liability,
                                     recurring_usecase_result_t* out_res,
                                     int64_t*                    out_asset_ledger_id);

csilk_json_t* mf_recurring_format_bill_row(const csilk_json_t* row);

csilk_json_t* mf_recurring_format_occ_row(const csilk_json_t* row);

void mf_recurring_add_days_ymd(const char* base_ymd, int delta_days, char* out_ymd, size_t out_cap);

money_t mf_recurring_lookup_card_debt(csilk_db_pool_t* pool, const mf_recurring_bill_t* bill);

int mf_recurring_collect_shortfalls(csilk_db_pool_t*          pool,
                                    int64_t        user_id,
                                    int64_t        ledger_id,
                                    const char*    today_ymd,
                                    int            horizon_days,
                                    csilk_json_t** out_warnings);
