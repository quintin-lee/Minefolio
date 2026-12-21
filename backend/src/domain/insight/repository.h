#pragma once
#include "common/pool_fwd.h"

#include "domain/insight/entity.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t category_id;
    char    category_name[64];
    double  current_amount;
    double  hist_avg_amount;
    int     hist_months;
} mf_insight_cat_budget_row_t;

typedef struct {
    int64_t expense_id;
    int64_t category_id;
    char    category_name[64];
    double  amount;
    char    expense_date[24];
    char    note[128];
    double  cat_avg_90d;
    int     cat_samples_90d;
} mf_insight_expense_row_t;

typedef struct {
    int64_t asset_id;
    char    name[128];
    char    currency[8];
    double  current_value_cny;
    double  cost_basis_cny;
} mf_insight_holding_row_t;

typedef struct {
    char   name[128];
    char   frequency[24];
    char   start_date[16];
    char   end_date[16];
    double expected_amount;
    char   flow_type[24];
} mf_insight_cashflow_row_t;

typedef struct {
    int64_t total_count;
    int64_t untagged_count;
    int64_t uncategorized_count;
} mf_insight_hygiene_stats_t;

int mf_insight_repo_purge_expired_dismissals(csilk_db_pool_t*       pool,
                                             int64_t     user_id,
                                             int64_t     ledger_id,
                                             const char* today_str);
int mf_insight_repo_is_dismissed(csilk_db_pool_t*       pool,
                                 int64_t     user_id,
                                 int64_t     ledger_id,
                                 const char* fingerprint,
                                 const char* today_str,
                                 bool*       out_dismissed);
int mf_insight_repo_upsert_dismissal(csilk_db_pool_t*       pool,
                                     int64_t     user_id,
                                     int64_t     ledger_id,
                                     const char* fingerprint,
                                     const char* snooze_until);
int mf_insight_repo_delete_dismissals(csilk_db_pool_t*       pool,
                                      int64_t     user_id,
                                      int64_t     ledger_id,
                                      const char* fingerprint,
                                      int64_t*    out_deleted);

int mf_insight_repo_get_push_pref(csilk_db_pool_t*                   pool,
                                  int64_t                 user_id,
                                  int64_t                 ledger_id,
                                  mf_insight_push_pref_t* out_pref);
int mf_insight_repo_upsert_push_pref(csilk_db_pool_t*                 pool,
                                     int64_t               user_id,
                                     int64_t               ledger_id,
                                     bool                  enabled,
                                     mf_insight_severity_t min_severity);
int mf_insight_repo_list_enabled_push_prefs(csilk_db_pool_t*                    pool,
                                            mf_insight_push_pref_t** out_list,
                                            size_t*                  out_count);
int mf_insight_repo_mark_pushed(csilk_db_pool_t*       pool,
                                int64_t     user_id,
                                int64_t     ledger_id,
                                const char* push_date,
                                const char* fp_hash);

int mf_insight_repo_budget_stats(csilk_db_pool_t*                         pool,
                                 int64_t                       user_id,
                                 int64_t                       ledger_id,
                                 const char*                   cur_month_prefix,
                                 const char*                   hist_start_date,
                                 const char*                   cur_month_start,
                                 double*                       out_cur_total,
                                 double*                       out_hist_avg_total,
                                 int*                          out_hist_months,
                                 mf_insight_cat_budget_row_t** out_cats,
                                 size_t*                       out_cat_count);

int mf_insight_repo_recent_expenses(csilk_db_pool_t*                      pool,
                                    int64_t                    user_id,
                                    int64_t                    ledger_id,
                                    const char*                date_7d_ago,
                                    const char*                date_90d_ago,
                                    mf_insight_expense_row_t** out_rows,
                                    size_t*                    out_count);

int mf_insight_repo_investment_holdings(csilk_db_pool_t*                      pool,
                                        int64_t                    user_id,
                                        int64_t                    ledger_id,
                                        mf_insight_holding_row_t** out_rows,
                                        size_t*                    out_count);

int mf_insight_repo_upcoming_schedules(csilk_db_pool_t*                       pool,
                                       int64_t                     user_id,
                                       int64_t                     ledger_id,
                                       mf_insight_cashflow_row_t** out_schedules,
                                       size_t*                     out_schedule_count,
                                       int64_t*                    out_pending_dca_count,
                                       double*                     out_pending_dca_amount);

int mf_insight_repo_monthly_hygiene(csilk_db_pool_t*                       pool,
                                    int64_t                     user_id,
                                    int64_t                     ledger_id,
                                    const char*                 month_prefix,
                                    mf_insight_hygiene_stats_t* out_stats);

#ifdef __cplusplus
}
#endif
