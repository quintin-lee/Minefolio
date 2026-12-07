#include "domain/recurring/rules.h"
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
test_validate_and_credit_card_clamp(void)
{
    char err[128];
    mf_recurring_bill_t cc = {
        .user_id = 1,
        .ledger_id = 1,
        .name = "CMB Credit Card",
        .bill_type = "credit_card_bill",
        .funding_asset_id = 10,
        .liability_asset_id = 11,
        .currency = currency_from_str("CNY"),
        .amount = m_cny("0"),
        .frequency = "monthly",
        .day_of_period = 18,
        .statement_day = 28,
        .start_date = "2026-12-18",
        .lead_days = 3,
        .auto_post = true, /* 应该被强行钳位为 false */
    };
    assert(mf_recurring_rule_validate_and_normalize(&cc, err, sizeof(err)) == 0);
    assert(cc.auto_post == false);
    assert(strcmp(cc.amortization_method, "none") == 0);
    assert(strcmp(cc.status, "active") == 0);

    assert(mf_recurring_rule_init_progress(&cc, money_zero(cc.currency)) == 0);
    assert(strcmp(cc.next_due_date, "2026-12-18") == 0);

    mf_amort_period_t p;
    assert(mf_recurring_rule_calc_next_period(&cc, m_cny("4321.50"), &p) == 0);
    assert(money_cmp(p.principal, m_cny("4321.50")) == 0);
    assert(money_is_zero(p.interest));
    assert(money_cmp(p.total, m_cny("4321.50")) == 0);

    /* 非法类型与缺失负债资产 */
    mf_recurring_bill_t bad = cc;
    snprintf(bad.bill_type, sizeof(bad.bill_type), "loan");
    bad.liability_asset_id = 0;
    assert(mf_recurring_rule_validate_and_normalize(&bad, err, sizeof(err)) == -1);
    printf("  [PASS] test_validate_and_credit_card_clamp\n");
}

static void
test_stock_loan_override_and_advance(void)
{
    char err[128];
    mf_recurring_bill_t loan = {
        .user_id = 1,
        .ledger_id = 1,
        .name = "Mortgage",
        .bill_type = "loan",
        .funding_asset_id = 10,
        .liability_asset_id = 12,
        .currency = currency_from_str("CNY"),
        .amount = m_cny("1200000.00"),
        .amortization_method = "equal_installment",
        .annual_rate_pct = d_str("3.45"),
        .total_periods = 360,
        .completed_periods = 12,
        .frequency = "monthly",
        .day_of_period = 20,
        .start_date = "2025-01-20",
        .lead_days = 3,
    };
    assert(mf_recurring_rule_validate_and_normalize(&loan, err, sizeof(err)) == 0);
    /* 显式剩余本金优先于 completed_periods 推算 */
    assert(mf_recurring_rule_init_progress(&loan, m_cny("1100000.00")) == 0);
    assert(money_cmp(loan.remaining_principal, m_cny("1100000.00")) == 0);
    assert(strcmp(loan.next_due_date, "2026-01-20") == 0);

    mf_amort_period_t cur;
    assert(mf_recurring_rule_calc_next_period(&loan, money_zero(loan.currency), &cur) == 0);
    assert(cur.period_no == 13);
    assert(money_is_positive(cur.principal));
    assert(money_is_positive(cur.interest));

    assert(mf_recurring_rule_advance_after_post(&loan, cur.principal, false) == 0);
    assert(loan.completed_periods == 13);
    assert(strcmp(loan.next_due_date, "2026-02-20") == 0);
    assert(money_cmp(loan.remaining_principal, m_cny("1100000.00")) < 0);
    printf("  [PASS] test_stock_loan_override_and_advance\n");
}

int
main(void)
{
    printf("Running test_domain_recurring...\n");
    test_validate_and_credit_card_clamp();
    test_stock_loan_override_and_advance();
    printf("All test_domain_recurring tests passed!\n");
    return 0;
}
