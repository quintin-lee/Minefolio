#include "core/financial/quantity.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int
main(void)
{
    printf("=== Running Unit Test: Quantity Model ===\n");

    quantity_t q1, q2, q_sum, q_diff;
    assert(quantity_from_string("100.25", &q1) == DECIMAL_OK);
    assert(quantity_from_string("50.75", &q2) == DECIMAL_OK);

    assert(quantity_add(q1, q2, &q_sum) == DECIMAL_OK);
    char buf[64];
    quantity_to_string_fixed(q_sum, 2, buf, sizeof(buf));
    assert(strcmp(buf, "151.00") == 0);

    assert(quantity_sub(q1, q2, &q_diff) == DECIMAL_OK);
    quantity_to_string_fixed(q_diff, 2, buf, sizeof(buf));
    assert(strcmp(buf, "49.50") == 0);

    /* Crypto fractional quantity */
    quantity_t btc_q1, btc_q2, btc_sum;
    assert(quantity_from_string("0.05000000", &btc_q1) == DECIMAL_OK);
    assert(quantity_from_string("0.02500000", &btc_q2) == DECIMAL_OK);
    assert(quantity_add(btc_q1, btc_q2, &btc_sum) == DECIMAL_OK);
    quantity_to_string_fixed(btc_sum, 8, buf, sizeof(buf));
    assert(strcmp(buf, "0.07500000") == 0);

    /* quantity_to_string formats at the value's own scale (no padding) */
    quantity_t raw;
    assert(quantity_from_string("-100.25", &raw) == DECIMAL_OK);
    int n = quantity_to_string(raw, buf, sizeof(buf));
    assert(n == 7);
    assert(strcmp(buf, "-100.25") == 0);

    /* returns 0 for a NULL buffer / zero size instead of writing */
    assert(quantity_to_string(raw, NULL, 0) == 0);
    assert(quantity_to_string(raw, buf, 0) == 0);

    /* quantity_abs drops the sign and leaves the magnitude intact */
    quantity_t abs_q = quantity_abs(raw);
    quantity_to_string(abs_q, buf, sizeof(buf));
    assert(strcmp(buf, "100.25") == 0);

    /* abs of a non-negative quantity is unchanged */
    quantity_t pos;
    assert(quantity_from_string("42.5", &pos) == DECIMAL_OK);
    quantity_t abs_pos = quantity_abs(pos);
    quantity_to_string(abs_pos, buf, sizeof(buf));
    assert(strcmp(buf, "42.5") == 0);

    /* abs of zero stays zero rather than becoming negative zero */
    quantity_t zero_q;
    assert(quantity_from_string("0", &zero_q) == DECIMAL_OK);
    quantity_t abs_zero = quantity_abs(zero_q);
    quantity_to_string(abs_zero, buf, sizeof(buf));
    assert(strcmp(buf, "0") == 0);

    printf("✓ All quantity domain tests passed successfully!\n");
    return 0;
}
