#pragma once

#include "domain/budget/entity.h"
#include <stdbool.h>

void mf_budget_rule_calc_period(mf_budget_period_t period,
                                const char*        custom_start,
                                const char*        custom_end,
                                const char*        ref_date,
                                char*              out_start,
                                char*              out_end);

int mf_budget_rule_is_overspent(const mf_budget_progress_t* progress);

int mf_budget_rule_should_alert(const mf_budget_progress_t* progress);

double mf_budget_rule_forecast_pct(const mf_budget_progress_t* progress);

int mf_budget_rule_calc_remaining_days(const char* period_end, const char* as_of_date);
