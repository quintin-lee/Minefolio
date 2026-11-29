#pragma once

#include "application/insight/commands.h"
#include "csilk/csilk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*insight_push_enqueue_fn)(
    void* pool, int64_t user_id, const char* title, const char* content, void* udata);

int insight_usecase_evaluate(void*                     pool,
                             int64_t                   user_id,
                             int64_t                   ledger_id,
                             csilk_json_t**            out_resp,
                             insight_usecase_result_t* out_res);

int insight_usecase_dismiss(void*                        pool,
                            const insight_dismiss_cmd_t* cmd,
                            csilk_json_t**               out_resp,
                            insight_usecase_result_t*    out_res);

int insight_usecase_restore_dismissals(void*                     pool,
                                       int64_t                   user_id,
                                       int64_t                   ledger_id,
                                       const char*               fingerprint,
                                       int64_t*                  out_restored,
                                       insight_usecase_result_t* out_res);

int insight_usecase_get_push_pref(void*                     pool,
                                  int64_t                   user_id,
                                  int64_t                   ledger_id,
                                  csilk_json_t**            out_resp,
                                  insight_usecase_result_t* out_res);

int insight_usecase_set_push_pref(void*                     pool,
                                  int64_t                   user_id,
                                  int64_t                   ledger_id,
                                  bool                      enabled,
                                  mf_insight_severity_t     min_severity,
                                  insight_usecase_result_t* out_res);

int insight_usecase_run_daily_digest(void*                   pool,
                                     insight_push_enqueue_fn enqueue_fn,
                                     void*                   udata);

int insight_usecase_notify_realtime(void*                   pool,
                                    int64_t                 user_id,
                                    int64_t                 ledger_id,
                                    insight_push_enqueue_fn enqueue_fn,
                                    void*                   udata);

#ifdef __cplusplus
}
#endif
