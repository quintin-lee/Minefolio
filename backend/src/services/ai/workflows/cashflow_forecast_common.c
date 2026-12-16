#include "services/ai/workflows/cashflow_forecast_common.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

void
cf_get_current_month_str(char* out, size_t sz)
{
    time_t    now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    snprintf(out, sz, "%04d-%02d", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1);
}

void
cf_normalize_month_str(const char* input, char* out, size_t sz)
{
    if (!out || sz == 0) {
        return;
    }
    if (input && strlen(input) == 7 && input[4] == '-' &&
        input[0] >= '1' && input[0] <= '2' &&
        input[1] >= '0' && input[1] <= '9' &&
        input[2] >= '0' && input[2] <= '9' &&
        input[3] >= '0' && input[3] <= '9' &&
        input[5] >= '0' && input[5] <= '9' &&
        input[6] >= '0' && input[6] <= '9') {
        int y = (input[0] - '0') * 1000 + (input[1] - '0') * 100 +
                (input[2] - '0') * 10 + (input[3] - '0');
        int m = (input[5] - '0') * 10 + (input[6] - '0');
        if (y >= 1900 && y <= 2100 && m >= 1 && m <= 12) {
            snprintf(out, sz, "%04d-%02d", y, m);
            return;
        }
    }
    cf_get_current_month_str(out, sz);
}

double
cf_get_user_avg_monthly_burn_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    return mf_ai_repo_avg_monthly_burn_ledger(pool, user_id, ledger_id);
}

double
cf_get_user_avg_monthly_burn(csilk_db_pool_t* pool, int64_t user_id)
{
    return mf_ai_repo_avg_monthly_burn(pool, user_id);
}

double
cf_get_asset_val(const csilk_json_t* a)
{
    if (!a) {
        return 0.0;
    }
    double v = db_get_num(a, "current_value");
    if (v == 0.0) {
        v = db_get_num(a, "balance");
    }
    return v;
}

int
cf_days_in_month(int y, int m)
{
    if (m < 1 || m > 12) {
        return 30;
    }
    static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int              d = dm[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) {
        d = 29;
    }
    return d;
}
