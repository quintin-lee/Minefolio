#include "core/financial/amortization.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static money_t
m_cny(const char* s)
{
    money_t m;
    assert(money_from_string(s, currency_from_str("CNY"), &m) == DECIMAL_OK);
    return m;
}

static decimal_t
d_str(const char* s)
{
    decimal_t d;
    assert(decimal_from_string(s, &d) == DECIMAL_OK);
    return d;
}

static void
test_due_date_advancement(void)
{
    char out[16];
    /* 月末 31 号在 2 月非闰年与闰年的钳位 */
    assert(mf_amort_next_due_date("2026-01-31", "monthly", 31, 1, out, sizeof(out)) == 0);
    assert(strcmp(out, "2026-02-28") == 0);
    assert(mf_amort_next_due_date("2024-01-31", "monthly", 31, 1, out, sizeof(out)) == 0);
    assert(strcmp(out, "2024-02-29") == 0);
    assert(mf_amort_next_due_date("2026-01-31", "monthly", 31, 2, out, sizeof(out)) == 0);
    assert(strcmp(out, "2026-03-31") == 0);

    /* 周、双周、季、半年、年 */
    assert(mf_amort_next_due_date("2026-12-28", "weekly", 0, 1, out, sizeof(out)) == 0);
    assert(strcmp(out, "2027-01-04") == 0);
    assert(mf_amort_next_due_date("2026-12-20", "biweekly", 0, 2, out, sizeof(out)) == 0);
    assert(strcmp(out, "2027-01-17") == 0);
    assert(mf_amort_next_due_date("2026-11-30", "quarterly", 30, 1, out, sizeof(out)) == 0);
    assert(strcmp(out, "2027-02-28") == 0);
    assert(mf_amort_next_due_date("2026-06-15", "semi_annual", 15, 2, out, sizeof(out)) == 0);
    assert(strcmp(out, "2027-06-15") == 0);
    assert(mf_amort_next_due_date("2024-02-29", "annual", 29, 1, out, sizeof(out)) == 0);
    assert(strcmp(out, "2025-02-28") == 0);

    /* 非法输入 */
    assert(mf_amort_next_due_date("2026-02-30", "monthly", 30, 1, out, sizeof(out)) == -1);
    assert(mf_amort_next_due_date("2026-01-01", "daily", 1, 1, out, sizeof(out)) == -1);
    printf("  [PASS] test_due_date_advancement\n");
}

static void
test_equal_installment_360_periods(void)
{
    mf_amort_params_t params = {
        .principal = m_cny("1200000.00"),
        .annual_rate_pct = d_str("3.45"),
        .total_periods = 360,
        .method = MF_AMORT_EQUAL_INSTALLMENT,
        .start_date = "2026-12-20",
        .frequency = "monthly",
        .day_of_period = 20,
    };
    mf_amort_period_t  periods[360];
    size_t             cnt = 0;
    mf_amort_summary_t summary;
    assert(mf_amort_generate_schedule(&params, periods, 360, &cnt, &summary) == 0);
    assert(cnt == 360);
    /* 严格尾期调平：360 期本金之和必须绝对等于 1200000.00，剩余本金归零 */
    assert(money_cmp(summary.principal_total, m_cny("1200000.00")) == 0);
    assert(money_is_zero(periods[359].remaining_principal));
    assert(money_is_positive(summary.interest_total));
    assert(strcmp(periods[0].due_date, "2026-12-20") == 0);
    assert(strcmp(periods[359].due_date, "2056-11-20") == 0);
    /* 首期月供约 5355.02 左右 (120万 3.45% 30年) */
    assert(money_cmp(periods[0].interest, m_cny("3450.00")) == 0);
    printf("  [PASS] test_equal_installment_360_periods\n");
}

static void
test_equal_principal_and_zero_rate(void)
{
    mf_amort_params_t ep = {
        .principal = m_cny("10000.00"),
        .annual_rate_pct = d_str("6.00"),
        .total_periods = 3,
        .method = MF_AMORT_EQUAL_PRINCIPAL,
        .start_date = "2026-01-10",
        .frequency = "monthly",
        .day_of_period = 10,
    };
    mf_amort_period_t  rows[3];
    size_t             cnt = 0;
    mf_amort_summary_t sum;
    assert(mf_amort_generate_schedule(&ep, rows, 3, &cnt, &sum) == 0);
    assert(cnt == 3);
    assert(money_cmp(rows[0].principal, m_cny("3333.33")) == 0);
    assert(money_cmp(rows[1].principal, m_cny("3333.33")) == 0);
    assert(money_cmp(rows[2].principal, m_cny("3333.34")) == 0);
    assert(money_cmp(sum.principal_total, m_cny("10000.00")) == 0);
    assert(money_is_zero(rows[2].remaining_principal));

    /* 0% 利率等额本息 */
    ep.method = MF_AMORT_EQUAL_INSTALLMENT;
    ep.annual_rate_pct = d_str("0");
    assert(mf_amort_generate_schedule(&ep, rows, 3, &cnt, &sum) == 0);
    assert(money_is_zero(sum.interest_total));
    assert(money_cmp(sum.principal_total, m_cny("10000.00")) == 0);
    assert(money_cmp(rows[2].principal, m_cny("3333.34")) == 0);
    printf("  [PASS] test_equal_principal_and_zero_rate\n");
}

static void
test_interest_only_and_fixed_fee_installment(void)
{
    mf_amort_params_t io = {
        .principal = m_cny("100000.00"),
        .annual_rate_pct = d_str("4.80"),
        .total_periods = 4,
        .method = MF_AMORT_INTEREST_ONLY,
        .start_date = "2026-01-01",
        .frequency = "monthly",
        .day_of_period = 1,
    };
    mf_amort_period_t  rows[12];
    size_t             cnt = 0;
    mf_amort_summary_t sum;
    assert(mf_amort_generate_schedule(&io, rows, 12, &cnt, &sum) == 0);
    assert(money_is_zero(rows[0].principal));
    assert(money_cmp(rows[0].interest, m_cny("400.00")) == 0);
    assert(money_cmp(rows[3].principal, m_cny("100000.00")) == 0);
    assert(money_cmp(sum.interest_total, m_cny("1600.00")) == 0);

    /* 信用卡账单分期：12期，每期费率 0.60% */
    mf_amort_params_t ff = {
        .principal = m_cny("12000.00"),
        .annual_rate_pct = d_str("0.60"),
        .total_periods = 12,
        .method = MF_AMORT_FIXED_FEE_INSTALLMENT,
        .start_date = "2026-03-05",
        .frequency = "monthly",
        .day_of_period = 5,
    };
    assert(mf_amort_generate_schedule(&ff, rows, 12, &cnt, &sum) == 0);
    assert(cnt == 12);
    assert(money_cmp(rows[0].principal, m_cny("1000.00")) == 0);
    assert(money_cmp(rows[0].fee, m_cny("72.00")) == 0);
    assert(money_cmp(rows[0].total, m_cny("1072.00")) == 0);
    assert(money_cmp(sum.fee_total, m_cny("864.00")) == 0);
    assert(money_cmp(sum.principal_total, m_cny("12000.00")) == 0);
    printf("  [PASS] test_interest_only_and_fixed_fee_installment\n");
}

static void
test_calc_period_override_and_boundaries(void)
{
    /* 存量贷款显式传入剩余本金 + 剩余期数（LPR 重定价后从当前剩余重算） */
    mf_amort_params_t p = {
        .principal = m_cny("1200000.00"),
        .annual_rate_pct = d_str("3.20"),
        .total_periods = 360,
        .method = MF_AMORT_EQUAL_INSTALLMENT,
        .start_date = "2025-01-20",
        .frequency = "monthly",
        .day_of_period = 20,
    };
    mf_amort_period_t cur;
    assert(mf_amort_calc_period(&p, 25, m_cny("1100000.00"), 336, &cur) == 0);
    assert(cur.period_no == 25);
    assert(strcmp(cur.due_date, "2027-01-20") == 0);
    /* 110万 * 3.20% / 12 = 2933.33 */
    assert(money_cmp(cur.interest, m_cny("2933.33")) == 0);
    assert(money_is_positive(cur.principal));

    /* 边界：N=600 与 N=1 及非法入参 */
    mf_amort_params_t p600 = p;
    p600.total_periods = 600;
    mf_amort_summary_t sum600;
    assert(mf_amort_generate_schedule(&p600, NULL, 0, NULL, &sum600) == 0);
    assert(money_cmp(sum600.principal_total, m_cny("1200000.00")) == 0);

    mf_amort_params_t p1 = p;
    p1.total_periods = 1;
    mf_amort_period_t one;
    size_t            cnt = 0;
    assert(mf_amort_generate_schedule(&p1, &one, 1, &cnt, NULL) == 0);
    assert(cnt == 1);
    assert(money_cmp(one.principal, m_cny("1200000.00")) == 0);

    mf_amort_params_t bad = p;
    bad.total_periods = 601;
    assert(mf_amort_generate_schedule(&bad, NULL, 0, NULL, NULL) == -1);
    bad.total_periods = 12;
    bad.annual_rate_pct = d_str("-1.0");
    assert(mf_amort_generate_schedule(&bad, NULL, 0, NULL, NULL) == -1);

    mf_amort_method_t m_enum;
    assert(mf_amort_method_from_str("equal_installment", &m_enum) &&
           m_enum == MF_AMORT_EQUAL_INSTALLMENT);
    assert(strcmp(mf_amort_method_to_str(MF_AMORT_FIXED_FEE_INSTALLMENT),
                  "fixed_fee_installment") == 0);
    printf("  [PASS] test_calc_period_override_and_boundaries\n");
}

int
main(void)
{
    printf("Running test_amortization...\n");
    test_due_date_advancement();
    test_equal_installment_360_periods();
    test_equal_principal_and_zero_rate();
    test_interest_only_and_fixed_fee_installment();
    test_calc_period_override_and_boundaries();
    printf("All test_amortization tests passed!\n");
    return 0;
}
