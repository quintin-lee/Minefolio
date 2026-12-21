#include "core/financial/decimal.h"
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

int
main(void)
{
    printf("=== Running Unit Test: Decimal Engine ===\n");

    /* 1. Exact representation: 0.1 + 0.2 == 0.3 */
    decimal_t d01, d02, d03, sum;
    assert(decimal_from_string("0.1", &d01) == DECIMAL_OK);
    assert(decimal_from_string("0.2", &d02) == DECIMAL_OK);
    assert(decimal_from_string("0.3", &d03) == DECIMAL_OK);
    assert(decimal_add(d01, d02, &sum) == DECIMAL_OK);
    assert(decimal_cmp(sum, d03) == 0);

    char buf[64];
    decimal_to_string(sum, buf, sizeof(buf));
    assert(strcmp(buf, "0.3") == 0);

    /* 2. Subtraction and negative values */
    decimal_t diff;
    assert(decimal_sub(d01, d02, &diff) == DECIMAL_OK);
    assert(decimal_is_negative(diff));
    decimal_to_string(diff, buf, sizeof(buf));
    assert(strcmp(buf, "-0.1") == 0);

    /* 3. Multiplication */
    decimal_t price, qty, total;
    assert(decimal_from_string("19.99", &price) == DECIMAL_OK);
    assert(decimal_from_string("100", &qty) == DECIMAL_OK);
    assert(decimal_mul(price, qty, &total) == DECIMAL_OK);
    decimal_to_string_fixed(total, 2, buf, sizeof(buf));
    assert(strcmp(buf, "1999.00") == 0);

    /* 4. Division with scale and Banker's rounding */
    decimal_t d1, d3, div_res;
    assert(decimal_from_string("1.0", &d1) == DECIMAL_OK);
    assert(decimal_from_string("3.0", &d3) == DECIMAL_OK);
    assert(decimal_div(d1, d3, 4, ROUND_HALF_UP, &div_res) == DECIMAL_OK);
    decimal_to_string(div_res, buf, sizeof(buf));
    assert(strcmp(buf, "0.3333") == 0);

    /* Division by zero */
    decimal_t zero = decimal_zero();
    assert(decimal_div(d1, zero, 2, ROUND_HALF_UP, &div_res) == DECIMAL_ERR_DIV_BY_ZERO);

    /* 5. Rounding modes */
    decimal_t d_val, r_up, r_even, r_down;
    assert(decimal_from_string("2.5", &d_val) == DECIMAL_OK);
    assert(decimal_round(d_val, 0, ROUND_HALF_UP, &r_up) == DECIMAL_OK);
    assert(decimal_cmp(r_up, decimal_from_int(3)) == 0);   /* 2.5 -> 3 */

    assert(decimal_round(d_val, 0, ROUND_HALF_EVEN, &r_even) == DECIMAL_OK);
    assert(decimal_cmp(r_even, decimal_from_int(2)) == 0); /* 2.5 -> 2 (even) */

    decimal_t d_val2;
    assert(decimal_from_string("3.5", &d_val2) == DECIMAL_OK);
    assert(decimal_round(d_val2, 0, ROUND_HALF_EVEN, &r_even) == DECIMAL_OK);
    assert(decimal_cmp(r_even, decimal_from_int(4)) == 0); /* 3.5 -> 4 (even) */

    assert(decimal_from_string("2.99", &d_val) == DECIMAL_OK);
    assert(decimal_round(d_val, 0, ROUND_DOWN, &r_down) == DECIMAL_OK);
    assert(decimal_cmp(r_down, decimal_from_int(2)) == 0);

    /* 6. Extreme value handling */
    decimal_t big1, big2, big_sum;
    assert(decimal_from_string("1000000000000000.50", &big1) == DECIMAL_OK); /* 10^15 */
    assert(decimal_from_string("2000000000000000.25", &big2) == DECIMAL_OK);
    assert(decimal_add(big1, big2, &big_sum) == DECIMAL_OK);
    decimal_to_string_fixed(big_sum, 2, buf, sizeof(buf));
    assert(strcmp(buf, "3000000000000000.75") == 0);

    /* Micro precision (crypto scale 8) */
    decimal_t btc1, btc2, btc_sum;
    assert(decimal_from_string("0.00000001", &btc1) == DECIMAL_OK);
    assert(decimal_from_string("0.00000002", &btc2) == DECIMAL_OK);
    assert(decimal_add(btc1, btc2, &btc_sum) == DECIMAL_OK);
    decimal_to_string_fixed(btc_sum, 8, buf, sizeof(buf));
    assert(strcmp(buf, "0.00000003") == 0);

    /* 7. Division rounding comprehensive test */
    /* 7.1 Banker's rounding exact ties */
    decimal_t d_one, d_two, d_three, d_five, d_seven, res;
    assert(decimal_from_string("1.0", &d_one) == DECIMAL_OK);
    assert(decimal_from_string("2.0", &d_two) == DECIMAL_OK);
    assert(decimal_from_string("3.0", &d_three) == DECIMAL_OK);
    assert(decimal_from_string("5.0", &d_five) == DECIMAL_OK);
    assert(decimal_from_string("7.0", &d_seven) == DECIMAL_OK);

    assert(decimal_div(d_one, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(0)) == 0); /* 0.5 -> 0 (even) */

    assert(decimal_div(d_three, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(2)) == 0); /* 1.5 -> 2 (even) */

    assert(decimal_div(d_five, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(2)) == 0); /* 2.5 -> 2 (even) */

    assert(decimal_div(d_seven, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(4)) == 0); /* 3.5 -> 4 (even) */

    /* 7.2 Banker's rounding non-ties (> 0.5 and < 0.5) */
    decimal_t d_2001, d_800;
    assert(decimal_from_string("2001", &d_2001) == DECIMAL_OK);
    assert(decimal_from_string("800", &d_800) == DECIMAL_OK);
    /* 2001 / 800 = 2.50125 > 2.5, must round to 3, not 2 */
    assert(decimal_div(d_2001, d_800, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(3)) == 0);

    decimal_t d_10001, d_9999, d_20000;
    assert(decimal_from_string("10001", &d_10001) == DECIMAL_OK);
    assert(decimal_from_string("9999", &d_9999) == DECIMAL_OK);
    assert(decimal_from_string("20000", &d_20000) == DECIMAL_OK);
    /* 10001 / 20000 = 0.50005 > 0.5, must round to 1 */
    assert(decimal_div(d_10001, d_20000, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(1)) == 0);
    /* 9999 / 20000 = 0.49995 < 0.5, must round to 0 */
    assert(decimal_div(d_9999, d_20000, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(0)) == 0);

    /* 7.3 Negative Banker's rounding */
    decimal_t d_neg_one, d_neg_three, d_neg_five, d_neg_seven, d_neg_2001;
    assert(decimal_from_string("-1.0", &d_neg_one) == DECIMAL_OK);
    assert(decimal_from_string("-3.0", &d_neg_three) == DECIMAL_OK);
    assert(decimal_from_string("-5.0", &d_neg_five) == DECIMAL_OK);
    assert(decimal_from_string("-7.0", &d_neg_seven) == DECIMAL_OK);
    assert(decimal_from_string("-2001", &d_neg_2001) == DECIMAL_OK);

    assert(decimal_div(d_neg_one, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(0)) == 0);  /* -0.5 -> 0 */

    assert(decimal_div(d_neg_three, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(-2)) == 0); /* -1.5 -> -2 */

    assert(decimal_div(d_neg_five, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(-2)) == 0); /* -2.5 -> -2 */

    assert(decimal_div(d_neg_seven, d_two, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(-4)) == 0); /* -3.5 -> -4 */

    assert(decimal_div(d_neg_2001, d_800, 0, ROUND_HALF_EVEN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(-3)) == 0); /* -2.50125 -> -3 */

    /* 7.4 ROUND_UP with small remainder beyond 1 extra digit */
    decimal_t d_300;
    assert(decimal_from_string("300", &d_300) == DECIMAL_OK);
    /* 1 / 300 = 0.00333... rounded UP at scale 0 must be 1 */
    assert(decimal_div(d_one, d_300, 0, ROUND_UP, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(1)) == 0);

    /* -1 / 300 rounded UP (away from zero) at scale 0 must be -1 */
    assert(decimal_div(d_neg_one, d_300, 0, ROUND_UP, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(-1)) == 0);

    /* 7.5 ROUND_CEIL and ROUND_FLOOR */
    assert(decimal_div(d_one, d_300, 0, ROUND_CEIL, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(1)) == 0);
    assert(decimal_div(d_neg_one, d_300, 0, ROUND_CEIL, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(0)) == 0);

    assert(decimal_div(d_one, d_300, 0, ROUND_FLOOR, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(0)) == 0);
    assert(decimal_div(d_neg_one, d_300, 0, ROUND_FLOOR, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(-1)) == 0);

    /* 7.6 Shift < 0 (divisor scaled up) */
    decimal_t d_small_a, d_large_b;
    assert(decimal_from_string("0.0000000001", &d_small_a) == DECIMAL_OK); /* scale 10 */
    assert(decimal_from_string("100", &d_large_b) == DECIMAL_OK);          /* scale 0 */
    assert(decimal_div(d_small_a, d_large_b, 0, ROUND_UP, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(1)) == 0);
    assert(decimal_div(d_small_a, d_large_b, 0, ROUND_DOWN, &res) == DECIMAL_OK);
    assert(decimal_cmp(res, decimal_from_int(0)) == 0);

    /* 8. Decimal overflow handling */
    /* 8.1 Addition overflow */
    decimal_t max_dec, one_dec, oflow_res;
    /* 170141183460469231731687303715884105727 is 2^127 - 1 */
    assert(decimal_from_string("170141183460469231731687303715884105727", &max_dec) == DECIMAL_OK);
    assert(decimal_from_string("1", &one_dec) == DECIMAL_OK);
    assert(decimal_add(max_dec, one_dec, &oflow_res) == DECIMAL_ERR_OVERFLOW);

    /* Alignment scale overflow */
    decimal_t big_scale0, tiny_scale18;
    assert(decimal_from_string("100000000000000000000000000000", &big_scale0) ==
           DECIMAL_OK); /* 10^29, scale 0 */
    assert(decimal_from_string("0.000000000000000001", &tiny_scale18) == DECIMAL_OK); /* scale 18 */
    /* Aligning 10^29 to scale 18 requires 10^29 * 10^18 = 10^47, exceeding 128 bits */
    assert(decimal_add(big_scale0, tiny_scale18, &oflow_res) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_sub(big_scale0, tiny_scale18, &oflow_res) == DECIMAL_ERR_OVERFLOW);

    /* 8.2 Subtraction overflow */
    decimal_t min_dec;
    assert(decimal_from_string("-170141183460469231731687303715884105728", &min_dec) == DECIMAL_OK);
    assert(decimal_sub(min_dec, one_dec, &oflow_res) == DECIMAL_ERR_OVERFLOW);

    /* 8.3 Multiplication overflow */
    decimal_t mul_a, mul_b;
    assert(decimal_from_string("100000000000000000000", &mul_a) == DECIMAL_OK); /* 10^20 */
    assert(decimal_from_string("100000000000000000000", &mul_b) == DECIMAL_OK); /* 10^20 */
    /* 10^20 * 10^20 = 10^40 > 2^127 - 1 */
    assert(decimal_mul(mul_a, mul_b, &oflow_res) == DECIMAL_ERR_OVERFLOW);

    /* 8.4 Division overflow (huge quotient) */
    decimal_t div_a, div_b;
    assert(decimal_from_string("100000000000000000000000000000", &div_a) ==
           DECIMAL_OK);                                                /* 10^29, scale 0 */
    assert(decimal_from_string("0.0000000001", &div_b) == DECIMAL_OK); /* 10^-10 */
    /* Result at target scale 18: 10^29 / 10^-10 * 10^18 = 10^57, overflows 128-bit */
    assert(decimal_div(div_a, div_b, 18, ROUND_HALF_UP, &oflow_res) == DECIMAL_ERR_OVERFLOW);

    /* 8.5 String parse overflow */
    decimal_t str_oflow;
    assert(decimal_from_string("99999999999999999999999999999999999999999999999999", &str_oflow) ==
           DECIMAL_ERR_OVERFLOW);

    /* 8.6 Large intermediate operations that fit without premature overflow */
    /* 20.0 (scale 18) * 30.0 (scale 18) = 600.0 (scale 18) */
    decimal_t mul_p1, mul_p2, mul_res;
    assert(decimal_from_string("20.000000000000000000", &mul_p1) == DECIMAL_OK);
    assert(decimal_from_string("30.000000000000000000", &mul_p2) == DECIMAL_OK);
    assert(decimal_mul(mul_p1, mul_p2, &mul_res) == DECIMAL_OK);
    decimal_to_string_fixed(mul_res, 2, buf, sizeof(buf));
    assert(strcmp(buf, "600.00") == 0);

    /* Intermediate division shift that does not overflow: 10^25 / 10^20 with target_scale 10 */
    decimal_t div_large1, div_large2, div_large_res;
    assert(decimal_from_string("10000000000000000000000000", &div_large1) ==
           DECIMAL_OK);                                                              /* 10^25 */
    assert(decimal_from_string("100000000000000000000", &div_large2) == DECIMAL_OK); /* 10^20 */
    assert(decimal_div(div_large1, div_large2, 10, ROUND_HALF_UP, &div_large_res) == DECIMAL_OK);
    decimal_to_string_fixed(div_large_res, 0, buf, sizeof(buf));
    assert(strcmp(buf, "100000") == 0);

    /* 8.7 Safe decimal_cmp without overflow */
    assert(decimal_cmp(max_dec, tiny_scale18) > 0);
    assert(decimal_cmp(tiny_scale18, max_dec) < 0);
    assert(decimal_cmp(min_dec, tiny_scale18) < 0);

    /* 9. Strict parse & double truncation hardening */
    decimal_t parsed;
    assert(decimal_from_string("  1,234.56  ", &parsed) == DECIMAL_OK);
    decimal_to_string_fixed(parsed, 2, buf, sizeof(buf));
    assert(strcmp(buf, "1234.56") == 0);

    assert(decimal_from_string("12.3abc", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string("12.3%", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string("12.3.4", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string("12 34", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string(",123", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string("123,", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string("1,,234", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string("1,.2", &parsed) == DECIMAL_ERR_PARSE);
    assert(decimal_from_string("12.3,4", &parsed) == DECIMAL_ERR_PARSE);

    /* Huge double causes snprintf truncation beyond 63 chars -> DECIMAL_ERR_OVERFLOW */
    assert(decimal_from_double(1e60, 18, &parsed) == DECIMAL_ERR_OVERFLOW);

    /* 10. Multi-limb (2x64-bit) carry/borrow, INT128 boundaries, and helper coverage */
    decimal_t u64_max, u64_one, u64_pow, u64_pow_plus, u64_neg, tmp;
    assert(decimal_from_string("18446744073709551615", &u64_max) == DECIMAL_OK);
    assert(decimal_from_string("1", &u64_one) == DECIMAL_OK);
    assert(decimal_add(u64_max, u64_one, &u64_pow) == DECIMAL_OK);
    decimal_to_string(u64_pow, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551616") == 0);
    assert(decimal_mantissa_low64(u64_pow) == 0ULL);

    assert(decimal_add(u64_pow, u64_one, &u64_pow_plus) == DECIMAL_OK);
    assert(decimal_mantissa_low64(u64_pow_plus) == 1ULL);
    assert(decimal_sub(u64_pow, u64_one, &tmp) == DECIMAL_OK);
    assert(decimal_cmp(tmp, u64_max) == 0);

    u64_neg = decimal_neg(u64_pow);
    decimal_to_string(u64_neg, buf, sizeof(buf));
    assert(strcmp(buf, "-18446744073709551616") == 0);
    assert(decimal_is_negative(u64_neg));
    assert(!decimal_is_positive(u64_neg));
    assert(decimal_cmp(decimal_abs(u64_neg), u64_pow) == 0);
    assert(decimal_cmp(decimal_min(u64_neg, u64_pow), u64_neg) == 0);
    assert(decimal_cmp(decimal_max(u64_neg, u64_pow), u64_pow) == 0);
    assert(decimal_is_positive(u64_pow));
    assert(decimal_is_zero(decimal_zero()));

    /* Exact 2^64 / 2^64 == 1 and >64-bit multiplication / division */
    assert(decimal_div(u64_pow, u64_pow, 0, ROUND_HALF_UP, &tmp) == DECIMAL_OK);
    assert(decimal_cmp(tmp, decimal_one()) == 0);

    decimal_t e19, e20, e38;
    assert(decimal_from_string("10000000000000000000", &e19) == DECIMAL_OK);
    assert(decimal_from_string("100000000000000000000", &e20) == DECIMAL_OK);
    assert(decimal_mul(e19, e19, &e38) == DECIMAL_OK);
    decimal_to_string(e38, buf, sizeof(buf));
    assert(strcmp(buf, "100000000000000000000000000000000000000") == 0);
    assert(decimal_mul(e20, e19, &tmp) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_div(e38, e19, 0, ROUND_HALF_UP, &tmp) == DECIMAL_OK);
    assert(decimal_cmp(tmp, e19) == 0);
    assert(decimal_mul(e38, decimal_from_int(-1), &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-100000000000000000000000000000000000000") == 0);

    /* INT128_MAX and INT128_MIN exact round-trip and edge behavior */
    decimal_to_string(max_dec, buf, sizeof(buf));
    assert(strcmp(buf, "170141183460469231731687303715884105727") == 0);
    decimal_to_string(min_dec, buf, sizeof(buf));
    assert(strcmp(buf, "-170141183460469231731687303715884105728") == 0);
    assert(decimal_cmp(decimal_abs(min_dec), min_dec) == 0);
    assert(decimal_cmp(decimal_neg(min_dec), min_dec) == 0);
    assert(decimal_from_string("170141183460469231731687303715884105728", &tmp) ==
           DECIMAL_ERR_OVERFLOW);
    assert(decimal_from_string("-170141183460469231731687303715884105729", &tmp) ==
           DECIMAL_ERR_OVERFLOW);
    assert(decimal_add(min_dec, max_dec, &tmp) == DECIMAL_OK);
    assert(decimal_cmp(tmp, decimal_from_int(-1)) == 0);
    assert(decimal_sub(max_dec, min_dec, &tmp) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_sub(decimal_zero(), min_dec, &tmp) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_mul(min_dec, decimal_from_int(-1), &tmp) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_mul(min_dec, decimal_from_int(1), &tmp) == DECIMAL_OK);
    assert(decimal_cmp(tmp, min_dec) == 0);
    assert(decimal_to_double(max_dec) > 1e38);
    assert(decimal_to_double(min_dec) < -1e38);

    /* >64-bit rounding across all 6 modes (positive and negative) */
    decimal_t big_tie_pos, big_tie_neg, big_gt_tie;
    assert(decimal_from_string("18446744073709551616.500000000000000000", &big_tie_pos) ==
           DECIMAL_OK);
    assert(decimal_from_string("-18446744073709551617.500000000000000000", &big_tie_neg) ==
           DECIMAL_OK);
    assert(decimal_from_string("18446744073709551616.500000000000000001", &big_gt_tie) ==
           DECIMAL_OK);

    assert(decimal_round(big_tie_pos, 0, ROUND_HALF_UP, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551617") == 0);
    assert(decimal_round(big_tie_pos, 0, ROUND_HALF_EVEN, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551616") == 0);
    assert(decimal_round(big_gt_tie, 0, ROUND_HALF_EVEN, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551617") == 0);
    assert(decimal_round(big_tie_pos, 0, ROUND_DOWN, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551616") == 0);
    assert(decimal_round(big_tie_pos, 0, ROUND_UP, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551617") == 0);
    assert(decimal_round(big_tie_pos, 0, ROUND_CEIL, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551617") == 0);
    assert(decimal_round(big_tie_pos, 0, ROUND_FLOOR, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551616") == 0);

    assert(decimal_round(big_tie_neg, 0, ROUND_HALF_UP, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-18446744073709551618") == 0);
    assert(decimal_round(big_tie_neg, 0, ROUND_HALF_EVEN, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-18446744073709551618") == 0);
    assert(decimal_round(big_tie_neg, 0, ROUND_DOWN, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-18446744073709551617") == 0);
    assert(decimal_round(big_tie_neg, 0, ROUND_UP, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-18446744073709551618") == 0);
    assert(decimal_round(big_tie_neg, 0, ROUND_CEIL, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-18446744073709551617") == 0);
    assert(decimal_round(big_tie_neg, 0, ROUND_FLOOR, &tmp) == DECIMAL_OK);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-18446744073709551618") == 0);

    /* Round scale expansion overflow and rescale */
    assert(decimal_round(max_dec, 1, ROUND_HALF_UP, &tmp) == DECIMAL_ERR_OVERFLOW);
    tmp = decimal_rescale(big_tie_pos, 2);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "18446744073709551616.50") == 0);

    /* Scientific notation with >64-bit magnitude drop rounding */
    assert(decimal_from_string("1234567890123456789012345e-20", &tmp) == DECIMAL_OK);
    decimal_to_string_fixed(tmp, 18, buf, sizeof(buf));
    assert(strcmp(buf, "12345.678901234567890123") == 0);
    assert(decimal_from_string("1234567890123456789012360e-20", &tmp) == DECIMAL_OK);
    decimal_to_string_fixed(tmp, 18, buf, sizeof(buf));
    assert(strcmp(buf, "12345.678901234567890124") == 0);
    assert(decimal_from_string("1e38", &tmp) == DECIMAL_OK);
    assert(decimal_from_string("1e39", &tmp) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_from_string("1e-50", &tmp) == DECIMAL_OK);
    assert(decimal_is_zero(tmp));

    /* decimal_from_parts positive/negative/extreme and decimal_from_double edge cases */
    tmp = decimal_from_parts(19, 99, 2);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "19.99") == 0);
    tmp = decimal_from_parts(-19, 99, 2);
    decimal_to_string(tmp, buf, sizeof(buf));
    assert(strcmp(buf, "-19.99") == 0);
    tmp = decimal_from_parts(INT64_MIN, 123456789012345678LL, 18);
    decimal_to_string_fixed(tmp, 18, buf, sizeof(buf));
    assert(strcmp(buf, "-9223372036854775808.123456789012345678") == 0);
    tmp = decimal_from_parts(INT64_MAX, 123456789012345678LL, 18);
    decimal_to_string_fixed(tmp, 18, buf, sizeof(buf));
    assert(strcmp(buf, "9223372036854775807.123456789012345678") == 0);

    assert(decimal_from_double(-42.25, 2, &tmp) == DECIMAL_OK);
    decimal_to_string_fixed(tmp, 2, buf, sizeof(buf));
    assert(strcmp(buf, "-42.25") == 0);
    assert(decimal_from_double(NAN, 2, &tmp) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_from_double(INFINITY, 2, &tmp) == DECIMAL_ERR_INVALID_ARG);

    /* Large 256-bit division triggering hi-limb shifting */
    decimal_t div_num, div_den;
    assert(decimal_from_string("123456789012345678901234567890123456", &div_num) == DECIMAL_OK);
    assert(decimal_from_string("98765432109876543210", &div_den) == DECIMAL_OK);
    assert(decimal_div(div_num, div_den, 2, ROUND_HALF_UP, &tmp) == DECIMAL_OK);
    decimal_to_string_fixed(tmp, 2, buf, sizeof(buf));
    assert(strcmp(buf, "1249999988609375.00") == 0);

    printf("✓ All decimal arithmetic & rounding tests passed successfully!\n");
    return 0;
}
