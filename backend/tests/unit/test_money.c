#include "core/financial/money.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int
main(void)
{
    printf("=== Running Unit Test: Money Model ===\n");

    /* 1. Same-currency addition & subtraction */
    money_t m1, m2, m_sum, m_diff;
    assert(money_from_string("100.50", CURRENCY_CNY, &m1) == DECIMAL_OK);
    assert(money_from_string("50.25", CURRENCY_CNY, &m2) == DECIMAL_OK);

    assert(money_add(m1, m2, &m_sum) == DECIMAL_OK);
    char buf[64];
    money_to_string(m_sum, buf, sizeof(buf));
    assert(strcmp(buf, "150.75") == 0);

    assert(money_sub(m1, m2, &m_diff) == DECIMAL_OK);
    money_to_string(m_diff, buf, sizeof(buf));
    assert(strcmp(buf, "50.25") == 0);

    /* 2. Currency mismatch safety check */
    money_t m_usd;
    assert(money_from_string("50.00", CURRENCY_USD, &m_usd) == DECIMAL_OK);
    assert(money_add(m1, m_usd, &m_sum) == DECIMAL_ERR_INVALID_ARG);
    assert(money_sub(m1, m_usd, &m_diff) == DECIMAL_ERR_INVALID_ARG);

    /* 3. JPY Zero precision test */
    money_t m_jpy;
    assert(money_from_string("1250", CURRENCY_JPY, &m_jpy) == DECIMAL_OK);
    money_to_string(m_jpy, buf, sizeof(buf));
    assert(strcmp(buf, "1250") == 0);

    /* 4. Comparison and unary operations */
    assert(money_cmp(m1, m2) > 0);
    assert(money_cmp(m2, m1) < 0);
    assert(money_cmp(m1, m1) == 0);

    money_t neg_m1 = money_neg(m1);
    assert(money_is_negative(neg_m1));
    assert(money_is_positive(m1));

    money_t abs_m1 = money_abs(neg_m1);
    assert(money_cmp(abs_m1, m1) == 0);

    /* 5. money_from_int: integral amounts, currency precision applied on format */
    money_t from_int;
    assert(money_from_int(12345, CURRENCY_CNY, &from_int) == DECIMAL_OK);
    money_to_string(from_int, buf, sizeof(buf));
    assert(strcmp(buf, "12345.00") == 0);

    /* zero-precision currency keeps no decimal part */
    assert(money_from_int(500, CURRENCY_JPY, &from_int) == DECIMAL_OK);
    money_to_string(from_int, buf, sizeof(buf));
    assert(strcmp(buf, "500") == 0);

    /* negative values and currency preservation */
    assert(money_from_int(-500, CURRENCY_CNY, &from_int) == DECIMAL_OK);
    money_to_string(from_int, buf, sizeof(buf));
    assert(strcmp(buf, "-500.00") == 0);
    assert(currency_equals(from_int.currency, CURRENCY_CNY));

    /* NULL out is rejected rather than dereferenced */
    assert(money_from_int(1, CURRENCY_CNY, NULL) == DECIMAL_ERR_INVALID_ARG);

    /* 6. money_round: rounds to the currency's own precision, per mode */
    money_t half_up, half_even, down, up, ceil, floor;
    assert(money_from_string("10.005", CURRENCY_CNY, &m1) == DECIMAL_OK);

    assert(money_round(m1, ROUND_HALF_UP, &half_up) == DECIMAL_OK);
    money_to_string(half_up, buf, sizeof(buf));
    assert(strcmp(buf, "10.01") == 0);

    assert(money_round(m1, ROUND_HALF_EVEN, &half_even) == DECIMAL_OK);
    money_to_string(half_even, buf, sizeof(buf));
    assert(strcmp(buf, "10.00") == 0);

    assert(money_round(m1, ROUND_DOWN, &down) == DECIMAL_OK);
    money_to_string(down, buf, sizeof(buf));
    assert(strcmp(buf, "10.00") == 0);

    assert(money_round(m1, ROUND_UP, &up) == DECIMAL_OK);
    money_to_string(up, buf, sizeof(buf));
    assert(strcmp(buf, "10.01") == 0);

    assert(money_round(m1, ROUND_CEIL, &ceil) == DECIMAL_OK);
    money_to_string(ceil, buf, sizeof(buf));
    assert(strcmp(buf, "10.01") == 0);

    assert(money_round(m1, ROUND_FLOOR, &floor) == DECIMAL_OK);
    money_to_string(floor, buf, sizeof(buf));
    assert(strcmp(buf, "10.00") == 0);

    /* CEIL/FLOOR diverge from UP/DOWN on negatives */
    assert(money_from_string("-10.005", CURRENCY_CNY, &m1) == DECIMAL_OK);
    assert(money_round(m1, ROUND_CEIL, &ceil) == DECIMAL_OK);
    money_to_string(ceil, buf, sizeof(buf));
    assert(strcmp(buf, "-10.00") == 0);

    assert(money_round(m1, ROUND_FLOOR, &floor) == DECIMAL_OK);
    money_to_string(floor, buf, sizeof(buf));
    assert(strcmp(buf, "-10.01") == 0);

    /* target scale comes from the currency: JPY has precision 0 */
    assert(money_from_string("10.5", CURRENCY_JPY, &m_jpy) == DECIMAL_OK);
    assert(money_round(m_jpy, ROUND_HALF_UP, &half_up) == DECIMAL_OK);
    money_to_string(half_up, buf, sizeof(buf));
    assert(strcmp(buf, "11") == 0);

    assert(money_round(m_jpy, ROUND_HALF_EVEN, &half_even) == DECIMAL_OK);
    money_to_string(half_even, buf, sizeof(buf));
    assert(strcmp(buf, "10") == 0);

    /* rounding preserves the currency and rejects a NULL out */
    assert(currency_equals(half_even.currency, CURRENCY_JPY));
    assert(money_round(m_jpy, ROUND_HALF_UP, NULL) == DECIMAL_ERR_INVALID_ARG);

    printf("✓ All money domain tests passed successfully!\n");
    return 0;
}
