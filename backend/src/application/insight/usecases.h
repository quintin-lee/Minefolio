#pragma once
#include "common/pool_fwd.h"

#include "application/insight/commands.h"
#include "csilk/csilk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*insight_push_enqueue_fn)(
    csilk_db_pool_t* pool, int64_t user_id, const char* title, const char* content, void* udata);

int insight_usecase_evaluate(csilk_db_pool_t*                     pool,
                             int64_t                   user_id,
                             int64_t                   ledger_id,
                             csilk_json_t**            out_resp,
                             insight_usecase_result_t* out_res);

int insight_usecase_dismiss(csilk_db_pool_t*                        pool,
                            const insight_dismiss_cmd_t* cmd,
                            csilk_json_t**               out_resp,
                            insight_usecase_result_t*    out_res);

int insight_usecase_restore_dismissals(csilk_db_pool_t*                     pool,
                                       int64_t                   user_id,
                                       int64_t                   ledger_id,
                                       const char*               fingerprint,
                                       int64_t*                  out_restored,
                                       insight_usecase_result_t* out_res);

int insight_usecase_get_push_pref(csilk_db_pool_t*                     pool,
                                  int64_t                   user_id,
                                  int64_t                   ledger_id,
                                  csilk_json_t**            out_resp,
                                  insight_usecase_result_t* out_res);

int insight_usecase_set_push_pref(csilk_db_pool_t*                     pool,
                                  int64_t                   user_id,
                                  int64_t                   ledger_id,
                                  bool                      enabled,
                                  mf_insight_severity_t     min_severity,
                                  insight_usecase_result_t* out_res);

int insight_usecase_run_daily_digest(csilk_db_pool_t*                   pool,
                                     insight_push_enqueue_fn enqueue_fn,
                                     void*                   udata);

int insight_usecase_notify_realtime(csilk_db_pool_t*                   pool,
                                    int64_t                 user_id,
                                    int64_t                 ledger_id,
                                    insight_push_enqueue_fn enqueue_fn,
                                    void*                   udata);

#ifdef __cplusplus
}
#endif
