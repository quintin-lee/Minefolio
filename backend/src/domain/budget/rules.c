#include "domain/budget/rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
calc_monthly_period(const char* ref_date, char* out_start, char* out_end)
{
    int year = 2024, month = 1;
    if (ref_date && strlen(ref_date) >= 10) {
        year = atoi(ref_date);
        month = atoi(ref_date + 5);
    }
    if (year < 1900) year = 1900;
    if (month < 1) month = 1;
    if (month > 12) month = 12;

    snprintf(out_start, 16, "%04d-%02d-01", year, month);

    int next_month = month + 1;
    int next_year = year;
    if (next_month > 12) {
        next_month = 1;
        next_year++;
    }
    snprintf(out_end, 16, "%04d-%02d-01", next_year, next_month);
}

static void
calc_yearly_period(const char* ref_date, char* out_start, char* out_end)
{
    int year = 2024;
    if (ref_date && strlen(ref_date) >= 4) {
        year = atoi(ref_date);
    }
    if (year < 1900) year = 1900;

    snprintf(out_start, 16, "%04d-01-01", year);
    snprintf(out_end, 16, "%04d-12-31", year);
}

static int
days_between(const char* date_a, const char* date_b)
{
    if (!date_a || strlen(date_a) < 10 || !date_b || strlen(date_b) < 10) {
        return 0;
    }
    struct tm ta = {0}, tb = {0};
    ta.tm_year = atoi(date_a) - 1900;
    ta.tm_mon = atoi(date_a + 5) - 1;
    ta.tm_mday = atoi(date_a + 8);
    tb.tm_year = atoi(date_b) - 1900;
    tb.tm_mon = atoi(date_b + 5) - 1;
    tb.tm_mday = atoi(date_b + 8);
    time_t sec_a = mktime(&ta);
    time_t sec_b = mktime(&tb);
    if (sec_a == (time_t)-1 || sec_b == (time_t)-1) {
        return 0;
    }
    return (int)((sec_b - sec_a) / 86400);
}

void
mf_budget_rule_calc_period(mf_budget_period_t period,
                           const char*        custom_start,
                           const char*        custom_end,
                           const char*        ref_date,
                           char*              out_start,
                           char*              out_end)
{
    if (!out_start || !out_end) {
        return;
    }

    switch (period) {
    case MF_BUDGET_YEARLY:
        calc_yearly_period(ref_date, out_start, out_end);
        break;
    case MF_BUDGET_CUSTOM:
        if (custom_start && custom_start[0]) {
            snprintf(out_start, 24, "%s", custom_start);
        } else {
            calc_monthly_period(ref_date, out_start, out_end);
            return;
        }
        if (custom_end && custom_end[0]) {
            snprintf(out_end, 24, "%s", custom_end);
        } else {
            snprintf(out_end, 24, "2999-12-31");
        }
        break;
    case MF_BUDGET_MONTHLY:
    default:
        calc_monthly_period(ref_date, out_start, out_end);
        break;
    }
}

int
mf_budget_rule_is_overspent(const mf_budget_progress_t* progress)
{
    if (!progress) {
        return 0;
    }
    return progress->spent_pct > 100.0;
}

int
mf_budget_rule_should_alert(const mf_budget_progress_t* progress)
{
    if (!progress || progress->alert_fired) {
        return 0;
    }
    return progress->spent_pct >= progress->alert_threshold_pct;
}

double
mf_budget_rule_forecast_pct(const mf_budget_progress_t* progress)
{
    if (!progress) {
        return 0.0;
    }
    int total_days = days_between(progress->period_start, progress->period_end);
    if (total_days <= 0) {
        return progress->spent_pct;
    }
    int elapsed = days_between(progress->period_start, progress->period_end) -
                  progress->remaining_days;
    if (elapsed <= 0) {
        return 0.0;
    }
    return progress->spent_pct * (double)total_days / (double)elapsed;
}

int
mf_budget_rule_calc_remaining_days(const char* period_end, const char* as_of_date)
{
    return days_between(as_of_date, period_end);
}
