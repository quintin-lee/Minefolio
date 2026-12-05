#include "core/financial/percentage.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*
 * Covers the percentage conversions that the wider suite only reaches through
 * their `_fixed` variants: percentage_from_double / percentage_to_string /
 * percentage_cmp. `percentage_to_string` formats at the value's own scale, so
 * the expected strings below carry the trailing zeros that scale implies.
 */

static void
test_from_double(void)
{
    percentage_t p;
    char         buf[64];

    /* scale decides the rounding granularity of the incoming double */
    assert(percentage_from_double(12.345, 2, &p) == DECIMAL_OK);
    percentage_to_string(p, buf, sizeof(buf));
    assert(strcmp(buf, "12.35") == 0);

    assert(percentage_from_double(12.345, 4, &p) == DECIMAL_OK);
    percentage_to_string(p, buf, sizeof(buf));
    assert(strcmp(buf, "12.3450") == 0);

    /* zero and negative values keep their sign */
    assert(percentage_from_double(0.0, 2, &p) == DECIMAL_OK);
    percentage_to_string(p, buf, sizeof(buf));
    assert(strcmp(buf, "0.00") == 0);

    assert(percentage_from_double(-5.5, 2, &p) == DECIMAL_OK);
    percentage_to_string(p, buf, sizeof(buf));
    assert(strcmp(buf, "-5.50") == 0);

    /* NULL out is rejected rather than dereferenced */
    assert(percentage_from_double(1.0, 2, NULL) == DECIMAL_ERR_INVALID_ARG);
}

static void
test_to_string(void)
{
    percentage_t p;
    char         buf[64];

    assert(percentage_from_string("7.5", &p) == DECIMAL_OK);

    /* returns the number of characters written, excluding the terminator */
    int n = percentage_to_string(p, buf, sizeof(buf));
    assert(n == 3);
    assert(strcmp(buf, "7.5") == 0);

    /* NULL buffer / zero size yields 0 instead of writing */
    assert(percentage_to_string(p, NULL, 0) == 0);
    assert(percentage_to_string(p, buf, 0) == 0);

    /*
     * A short buffer truncates via snprintf semantics: the return value is the
     * length the full string would have needed, and the buffer stays
     * NUL-terminated. Callers must size the buffer from the return value.
     */
    char tiny[3];
    int  need = percentage_to_string(p, tiny, sizeof(tiny));
    assert(need == 3);
    assert(strcmp(tiny, "7.") == 0);
}

static void
test_cmp(void)
{
    percentage_t a, b, a2;

    assert(percentage_from_double(10.0, 2, &a) == DECIMAL_OK);
    assert(percentage_from_double(20.0, 2, &b) == DECIMAL_OK);
    assert(percentage_from_double(10.0, 2, &a2) == DECIMAL_OK);

    assert(percentage_cmp(a, b) < 0);
    assert(percentage_cmp(b, a) > 0);
    assert(percentage_cmp(a, a2) == 0);

    /* comparison is on the value, not on the scale it happens to carry */
    percentage_t scaled;
    assert(percentage_from_double(10.0, 6, &scaled) == DECIMAL_OK);
    assert(percentage_cmp(a, scaled) == 0);

    /* negative ordering */
    percentage_t neg;
    assert(percentage_from_double(-1.0, 2, &neg) == DECIMAL_OK);
    assert(percentage_cmp(neg, a) < 0);
    assert(percentage_cmp(a, neg) > 0);
}

int
main(void)
{
    printf("=== Running Unit Test: Percentage Conversions ===\n");

    test_from_double();
    test_to_string();
    test_cmp();

    printf("✓ All percentage conversion tests passed successfully!\n");
    return 0;
}
