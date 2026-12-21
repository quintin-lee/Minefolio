/**
 * @file usecases.h
 * @brief 月度预算应用层用例接口
 */
#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t     user_id;
    int64_t     ledger_id;
    int64_t     category_id;
    char        monthly_limit_str[64];
    char        alert_threshold_pct_str[64];
    const char* note;
} budget_upsert_cmd_t;

typedef struct {
    int64_t user_id;
    int64_t budget_id;
} budget_delete_cmd_t;

typedef struct {
    int  code;
    char message[256];
} budget_usecase_result_t;

csilk_json_t* budget_usecase_list(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

int budget_usecase_upsert(csilk_db_pool_t*                       pool,
                          const budget_upsert_cmd_t*  cmd,
                          csilk_json_t**              out_saved,
                          budget_usecase_result_t*    out_res);

int budget_usecase_delete(csilk_db_pool_t*                      pool,
                          const budget_delete_cmd_t* cmd,
                          budget_usecase_result_t*   out_res);

/* ── Budget Progress & Alert Check ── */

typedef struct {
    int     alert_needed;
    char    alert_title[256];
    char    alert_content[1024];
    char    alert_severity[16];
    int64_t budget_id;
    int64_t category_id;
    double  spent_pct;
} budget_check_result_t;

budget_check_result_t budget_usecase_check_after_expense(csilk_db_pool_t*       pool,
                                                         int64_t     user_id,
                                                         int64_t     ledger_id,
                                                         int64_t     category_id,
                                                         const char* expense_date);

int budget_usecase_refresh_snapshot(csilk_db_pool_t*       pool,
                                    int64_t     user_id,
                                    int64_t     budget_id,
                                    const char* today);

#ifdef __cplusplus
}
#endif
