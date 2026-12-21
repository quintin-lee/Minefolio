#pragma once

#include "application/insight/usecases.h"
#include "application/ai/im_push_usecases.h"
#include "domain/insight/repository.h"
#include "domain/insight/rules.h"
#include "domain/ledger/repository.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "infrastructure/repositories/insight_repo_impl.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void          mf_insight_set_res(insight_usecase_result_t* res, int code, const char* msg);
void          mf_insight_format_date_offset(time_t base, int delta_days, char* out, size_t cap);
int           mf_insight_days_between_dates(const char* older_ymd, const char* newer_ymd);
csilk_json_t* mf_insight_item_to_json(const mf_insight_item_t* it);
size_t        mf_insight_collect_candidates(csilk_db_pool_t*              pool,
                                            int64_t            user_id,
                                            int64_t            ledger_id,
                                            const char*        today_ymd,
                                            mf_insight_item_t* items,
                                            size_t             max_items);
size_t        mf_insight_detect_recurring_shortfalls(csilk_db_pool_t*              pool,
                                                     int64_t            user_id,
                                                     int64_t            ledger_id,
                                                     const char*        today_ymd,
                                                     mf_insight_item_t* out_items,
                                                     size_t             cap);
