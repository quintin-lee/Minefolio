#pragma once

#include <stdint.h>

typedef struct {
    int     code;
    char    message[192];
    int64_t id;
} recurring_usecase_result_t;
