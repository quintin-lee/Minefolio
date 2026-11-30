#pragma once

#include "core/scheduler/scheduler_engine.h"
#include "core/scheduler/cron_parser.h"
#include "core/scheduler/scheduler_events.h"
#include "core/scheduler/scheduler_worker_pool.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/scheduler_repo_impl.h"
#include "services/notification/wechat_push_service.h"
#include "application/market/usecases.h"
#include "services/market/market_scheduler.h"
#include "services/market/quote_engine.h"
#include "services/market/exchange_rate_service.h"
#include "services/ai/ai_news_service.h"
#include "services/ai/tools/mcp/mcp_stdio_pool.h"
#include "application/ai/config_provider.h"
#include "services/ai/runtime/loop.h"
#include "services/ai/runtime/context.h"
#include "services/ai/tools/registry.h"
#include "services/ai/memory/memory.h"
#include "services/ai/trace/trace.h"
#include "infrastructure/repositories/ai_trace_repo_impl.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/database/db_backup.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define SCHEDULER_MAX_CONCURRENT_AI_JOBS 1

typedef struct {
    void*   pool;
    int64_t job_id;
    int64_t user_id;
    char    reason[64];
} job_exec_context_t;

void                          mf_sched_get_now_str(char* buf, size_t len);
const scheduler_push_hooks_t* mf_sched_get_push_hooks(void);
atomic_int*                   mf_sched_ai_jobs_running_ptr(void);
void                          mf_sched_run_job_task(void* arg);
