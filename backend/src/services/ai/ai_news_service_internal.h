#pragma once
#include "csilk/csilk.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 后台 worker 参数（堆分配，供可复用 joinable 槽位线程使用） */
typedef struct {
    csilk_db_pool_t* pool;
    int64_t          user_id;
    int64_t          ledger_id;
    int64_t          report_id;
} news_worker_arg_t;

void        get_local_date_str(char* out, size_t sz);
int64_t     resolve_user_ledger_id(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);
int64_t     resolve_digest_user_id(csilk_db_pool_t* pool, int64_t preferred_user_id);
csilk_json_t* ai_news_get_or_create_digest_for_user(csilk_db_pool_t* pool,
                                                   int64_t          user_id,
                                                   const char*      report_date,
                                                   int              force_refresh);
void        ai_news_build_summary(const char* markdown, char* out, size_t cap);
int         ai_news_worker_try_acquire(int64_t user_id, int64_t ledger_id);
void        ai_news_worker_release(int64_t user_id, int64_t ledger_id);
bool        ai_news_worker_submit(news_worker_arg_t* arg);
int         ai_news_execute_analysis(csilk_db_pool_t* pool,
                                     int64_t          user_id,
                                     int64_t          ledger_id,
                                     int64_t          report_id,
                                     const char*      report_date);
void*          ai_news_execute_analysis_wrapper(void* p);
volatile bool* ai_news_cancel_token(void);
int64_t        ai_news_stage_timeout_ms(int64_t default_ms);

#ifdef __cplusplus
}
#endif
