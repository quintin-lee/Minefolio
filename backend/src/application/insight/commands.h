#pragma once

#include "domain/insight/entity.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t user_id;
    int64_t ledger_id;
    char    fingerprint[97];
    int     days; /* 0 = permanent, 1..90 = snooze days */
} insight_dismiss_cmd_t;

typedef struct {
    int  code;
    char message[256];
} insight_usecase_result_t;
