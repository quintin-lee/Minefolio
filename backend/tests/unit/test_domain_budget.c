/**
 * @file test_domain_budget.c
 * @brief 预算领域规则单元测试 (domain/budget/rules.c)
 */

#include "domain/budget/entity.h"
#include "domain/budget/rules.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void
test_calc_period_monthly(void)
{
    char start[24] = {0}, end[24] = {0};

    /* 常规月份 */
    mf_budget_rule_calc_period(MF_BUDGET_MONTHLY, "", "", "2024-03-15", start, end);
    assert(strcmp(start, "2024-03-01") == 0);
    assert(strcmp(end, "2024-04-01") == 0);

    /* 12月跨年 */
    mf_budget_rule_calc_period(MF_BUDGET_MONTHLY, "", "", "2024-12-01", start, end);
    assert(strcmp(start, "2024-12-01") == 0);
    assert(strcmp(end, "2025-01-01") == 0);

    /* 无效 ref_date 回退默认值 2024-01 */
    mf_budget_rule_calc_period(MF_BUDGET_MONTHLY, "", "", "bad", start, end);
    assert(strcmp(start, "2024-01-01") == 0);
    assert(strcmp(end, "2024-02-01") == 0);

    printf("PASS: test_calc_period_monthly\n");
}

static void
test_calc_period_yearly(void)
{
    char start[24] = {0}, end[24] = {0};
    mf_budget_rule_calc_period(MF_BUDGET_YEARLY, "", "", "2023-07-04", start, end);
    assert(strcmp(start, "2023-01-01") == 0);
    assert(strcmp(end, "2023-12-31") == 0);

    /* 无效 ref_date 回退 2024 */
    mf_budget_rule_calc_period(MF_BUDGET_YEARLY, "", "", "xx", start, end);
    assert(strcmp(start, "2024-01-01") == 0);
    assert(strcmp(end, "2024-12-31") == 0);

    printf("PASS: test_calc_period_yearly\n");
}

static void
test_calc_period_custom(void)
{
    char start[24] = {0}, end[24] = {0};

    /* 自定义起止 */
    mf_budget_rule_calc_period(MF_BUDGET_CUSTOM, "2024-05-01", "2024-07-31", "2024-01-01", start, end);
    assert(strcmp(start, "2024-05-01") == 0);
    assert(strcmp(end, "2024-07-31") == 0);

    /* 缺省 end 使用 2999-12-31 */
    mf_budget_rule_calc_period(MF_BUDGET_CUSTOM, "2024-05-01", "", "2024-01-01", start, end);
    assert(strcmp(start, "2024-05-01") == 0);
    assert(strcmp(end, "2999-12-31") == 0);

    /* 缺省 start 回退到月度周期 */
    mf_budget_rule_calc_period(MF_BUDGET_CUSTOM, "", "", "2024-08-10", start, end);
    assert(strcmp(start, "2024-08-01") == 0);
    assert(strcmp(end, "2024-09-01") == 0);

    /* NULL 输出参数安全返回 */
    mf_budget_rule_calc_period(MF_BUDGET_MONTHLY, "", "", "2024-01-01", NULL, NULL);

    printf("PASS: test_calc_period_custom\n");
}

static void
test_is_overspent_and_alert(void)
{
    mf_budget_progress_t p = {0};
    p.spent_pct = 120.0;
    p.alert_threshold_pct = 80.0;
    p.period_start[0] = '\0';

    assert(mf_budget_rule_is_overspent(&p) == 1);
    p.spent_pct = 99.9;
    assert(mf_budget_rule_is_overspent(&p) == 0);
    assert(mf_budget_rule_is_overspent(NULL) == 0);

    p.spent_pct = 85.0;
    p.alert_fired = 0;
    assert(mf_budget_rule_should_alert(&p) == 1);

    p.alert_fired = 1;
    assert(mf_budget_rule_should_alert(&p) == 0);
    p.alert_fired = 0;
    p.spent_pct = 79.9;
    assert(mf_budget_rule_should_alert(&p) == 0);
    assert(mf_budget_rule_should_alert(NULL) == 0);

    printf("PASS: test_is_overspent_and_alert\n");
}

static void
test_forecast_pct(void)
{
    mf_budget_progress_t p = {0};
    p.spent_pct = 50.0;
    p.period_start[0] = '\0';

    /* 无效区间 (total_days <= 0) 直接返回 spent_pct */
    p.period_start[0] = '\0';
    p.period_end[0] = '\0';
    assert(mf_budget_rule_forecast_pct(&p) == 50.0);
    assert(mf_budget_rule_forecast_pct(NULL) == 0.0);

    /* 正常区间: 30 天周期 (2024-06-01 ~ 2024-07-01), 剩余 10 天 => 已消耗 20 天,
       花费 50% => 50% * 30 / 20 = 75% */
    snprintf(p.period_start, sizeof(p.period_start), "2024-06-01");
    snprintf(p.period_end, sizeof(p.period_end), "2024-07-01");
    p.remaining_days = 10;
    double fc = mf_budget_rule_forecast_pct(&p);
    assert(fabs(fc - 75.0) < 0.001);

    /* remaining_days >= total_days => elapsed <= 0 => 0.0 */
    p.remaining_days = 30;
    assert(mf_budget_rule_forecast_pct(&p) == 0.0);

    printf("PASS: test_forecast_pct\n");
}

static void
test_calc_remaining_days(void)
{
    assert(mf_budget_rule_calc_remaining_days("2024-07-01", "2024-06-21") == 10);
    assert(mf_budget_rule_calc_remaining_days("2024-07-01", "2024-08-01") == -31);
    /* 无效输入 => 0 */
    assert(mf_budget_rule_calc_remaining_days("bad", "2024-06-01") == 0);
    assert(mf_budget_rule_calc_remaining_days(NULL, NULL) == 0);

    printf("PASS: test_calc_remaining_days\n");
}

int
main(void)
{
    test_calc_period_monthly();
    test_calc_period_yearly();
    test_calc_period_custom();
    test_is_overspent_and_alert();
    test_forecast_pct();
    test_calc_remaining_days();
    printf("All domain budget tests passed\n");
    return 0;
}
