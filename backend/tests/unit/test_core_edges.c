/**
 * @file test_core_edges.c
 * @brief core/financial 与 core/ledger 的边界/错误路径回归测试
 *
 * 目标：补齐 decimal 解析/舍入/溢出分支与 ledger 纯数学算子的
 * 参数校验分支，提升核心模块的行/分支覆盖率。
 */

#include "core/financial/currency.h"
#include "core/financial/decimal.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "core/ledger/ledger_engine.h"
#include "core/ledger/ledger_types.h"
#include "common/response.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_I128_STR "170141183460469231731687303715884105727"
#define MIN_I128_STR "-170141183460469231731687303715884105728"

static quantity_t from_qty(const char* s);

static decimal_t
from_str(const char* s)
{
    decimal_t d;
    assert(decimal_from_string(s, &d) == DECIMAL_OK);
    return d;
}

static int
rounded_int(decimal_t d, round_mode_t mode)
{
    decimal_t out;
    assert(decimal_round(d, 0, mode, &out) == DECIMAL_OK);
    return (int)decimal_to_double(out);
}

static void
test_decimal_parse_edges(void)
{
    decimal_t d;
    char      buf[128];

    assert(decimal_from_string(NULL, &d) == DECIMAL_OK && decimal_is_zero(d));
    assert(decimal_from_string("", &d) == DECIMAL_OK && decimal_is_zero(d));
    assert(decimal_from_string("   ", &d) == DECIMAL_OK && decimal_is_zero(d));
    assert(decimal_from_string("123", NULL) == DECIMAL_ERR_INVALID_ARG);

    const char* invalid[] = {"abc", "1.2.3", "1,,2", ".", "1a", "1.2a", "-"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(decimal_from_string(invalid[i], &d) == DECIMAL_ERR_PARSE);
    }

    assert(decimal_from_string("1,234.56", &d) == DECIMAL_OK);
    decimal_to_string(d, buf, sizeof(buf));
    assert(strcmp(buf, "1234.56") == 0);

    /* 超过 18 位小数时按 DECIMAL_MAX_SCALE 截断。 */
    assert(decimal_from_string("0.1234567890123456789", &d) == DECIMAL_OK);
    assert(d.scale == DECIMAL_MAX_SCALE);

    /* 128 位边界：正数上界 +1/×2 溢出；负数下界 -1 溢出。 */
    decimal_t max = from_str(MAX_I128_STR);
    assert(decimal_add(max, decimal_one(), &d) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_mul(max, decimal_from_int(2), &d) == DECIMAL_ERR_OVERFLOW);

    decimal_t min = from_str(MIN_I128_STR);
    assert(decimal_sub(min, decimal_one(), &d) == DECIMAL_ERR_OVERFLOW);

    /* 带尾随空白允许；中间空白禁止。 */
    assert(decimal_from_string("  12.5  ", &d) == DECIMAL_OK);
    decimal_to_string(d, buf, sizeof(buf));
    assert(strcmp(buf, "12.5") == 0);
    assert(decimal_from_string("1 2", &d) == DECIMAL_ERR_PARSE);
}

static void
test_decimal_from_double_edges(void)
{
    decimal_t d;
    assert(decimal_from_double(NAN, 2, &d) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_from_double(INFINITY, 2, &d) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_from_double(-INFINITY, 2, &d) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_from_double(1.25, 2, NULL) == DECIMAL_ERR_INVALID_ARG);

    assert(decimal_from_double(3.5, -1, &d) == DECIMAL_OK && d.scale == 0);
    assert(decimal_from_double(3.5, 99, &d) == DECIMAL_OK && d.scale == DECIMAL_MAX_SCALE);
}

static void
test_decimal_format_edges(void)
{
    decimal_t d = from_str("2.5");
    char      buf[64];

    assert(decimal_to_string(d, NULL, 0) == 0);
    assert(decimal_to_string_fixed(d, 2, NULL, 0) == 0);

    assert(decimal_to_string_fixed(d, -5, buf, sizeof(buf)) >= 0);
    assert(strcmp(buf, "3") == 0); /* HALF_UP: 2.5 -> 3 */
    assert(decimal_to_string_fixed(d, 99, buf, sizeof(buf)) >= 0);
    decimal_to_string(d, buf, sizeof(buf));
    assert(strcmp(buf, "2.5") == 0);
}

static void
test_decimal_rounding_modes(void)
{
    decimal_t pos = from_str("2.5");
    decimal_t neg = from_str("-2.5");

    assert(rounded_int(pos, ROUND_HALF_UP) == 3);
    assert(rounded_int(pos, ROUND_HALF_EVEN) == 2);
    assert(rounded_int(pos, ROUND_DOWN) == 2);
    assert(rounded_int(pos, ROUND_UP) == 3);
    assert(rounded_int(pos, ROUND_CEIL) == 3);
    assert(rounded_int(pos, ROUND_FLOOR) == 2);

    assert(rounded_int(neg, ROUND_HALF_UP) == -3);
    assert(rounded_int(neg, ROUND_HALF_EVEN) == -2);
    assert(rounded_int(neg, ROUND_DOWN) == -2);
    assert(rounded_int(neg, ROUND_UP) == -3);
    assert(rounded_int(neg, ROUND_CEIL) == -2);
    assert(rounded_int(neg, ROUND_FLOOR) == -3);

    /* 3.5 的银行家舍入应进位到偶数 4。 */
    assert(rounded_int(from_str("3.5"), ROUND_HALF_EVEN) == 4);

    decimal_t out;
    assert(decimal_round(pos, -1, ROUND_HALF_UP, &out) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_round(pos, 19, ROUND_HALF_UP, &out) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_round(pos, 0, (round_mode_t)99, &out) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_round(pos, 0, ROUND_HALF_UP, NULL) == DECIMAL_ERR_INVALID_ARG);
}

static void
test_decimal_div_and_unary_edges(void)
{
    decimal_t one = decimal_one();
    decimal_t zero = decimal_zero();
    decimal_t out;

    assert(decimal_div(one, zero, 2, ROUND_HALF_UP, &out) == DECIMAL_ERR_DIV_BY_ZERO);
    assert(decimal_div(one, one, -1, ROUND_HALF_UP, &out) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_div(one, one, 19, ROUND_HALF_UP, &out) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_div(one, one, 2, (round_mode_t)99, &out) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_div(one, one, 2, ROUND_HALF_UP, NULL) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_div(zero, one, 3, ROUND_HALF_UP, &out) == DECIMAL_OK && out.scale == 3);

    decimal_t a = from_str("1.50");
    decimal_t b = from_str("1.5");
    assert(decimal_cmp(a, b) == 0);
    decimal_t scaled = decimal_rescale(a, 4);
    assert(scaled.scale == 4 && decimal_cmp(scaled, b) == 0);

    decimal_t neg_two = from_str("-2");
    decimal_t pos_three = from_str("3");
    assert(decimal_cmp(decimal_min(neg_two, pos_three), neg_two) == 0);
    assert(decimal_cmp(decimal_max(neg_two, pos_three), pos_three) == 0);
    assert(decimal_is_negative(neg_two) && decimal_is_positive(pos_three));
    assert(decimal_is_zero(decimal_abs(neg_two)) == false);
    assert(decimal_cmp(decimal_abs(neg_two), decimal_neg(neg_two)) == 0);

    assert(decimal_add(one, one, NULL) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_sub(one, one, NULL) == DECIMAL_ERR_INVALID_ARG);
    assert(decimal_mul(one, one, NULL) == DECIMAL_ERR_INVALID_ARG);
}

static void
test_ledger_type_mapping(void)
{
    const char* names[] = {"buy",          "sell",      "deposit",  "withdraw", "transfer_in",
                           "transfer_out", "dividend",  "interest", "fee",      "tax",
                           "adjustment",   "loss"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        ledger_tx_type_t t = ledger_tx_type_from_str(names[i]);
        assert(t != LEDGER_TX_UNKNOWN);
        assert(strcmp(ledger_tx_type_to_str(t), names[i]) == 0);
    }
    assert(ledger_tx_type_from_str(NULL) == LEDGER_TX_UNKNOWN);
    assert(ledger_tx_type_from_str("") == LEDGER_TX_UNKNOWN);
    assert(ledger_tx_type_from_str("nonsense") == LEDGER_TX_UNKNOWN);
    /* 大小写不敏感 + 历史别名 */
    assert(ledger_tx_type_from_str("BUY") == LEDGER_TX_BUY);
    assert(ledger_tx_type_from_str("income") == LEDGER_TX_DEPOSIT);
    assert(ledger_tx_type_from_str("withdrawal") == LEDGER_TX_WITHDRAW);
    assert(ledger_tx_type_from_str("expense") == LEDGER_TX_WITHDRAW);
    assert(strcmp(ledger_tx_type_to_str(LEDGER_TX_UNKNOWN), "unknown") == 0);
    assert(strcmp(ledger_tx_type_to_str((ledger_tx_type_t)123), "unknown") == 0);
}

static void
test_ledger_math_edges(void)
{
    quantity_t prev_qty;
    quantity_t delta_qty;
    money_t    prev_cost;
    money_t    fee;
    money_t    big_fee;
    price_t    price;
    quantity_t out_qty;
    money_t    out_cost;
    money_t    out_reduction;
    money_t    out_pnl;

    assert(quantity_from_string("100.00000000", &prev_qty) == DECIMAL_OK);
    assert(quantity_from_string("10.00000000", &delta_qty) == DECIMAL_OK);
    assert(quantity_from_string("-1.00000000", &out_qty) == DECIMAL_OK);
    assert(money_from_string("1000.00", CURRENCY_CNY, &prev_cost) == DECIMAL_OK);
    assert(money_from_string("1.50", CURRENCY_CNY, &fee) == DECIMAL_OK);
    assert(money_from_string("999999.00", CURRENCY_CNY, &big_fee) == DECIMAL_OK);
    assert(price_from_string("10.00", CURRENCY_CNY, &price) == DECIMAL_OK);

    /* 参数校验分支 */
    assert(ledger_calc_buy_position(prev_qty, prev_cost, delta_qty, price, fee, NULL,
                                    &out_cost) == -1);
    assert(ledger_calc_buy_position(prev_qty, prev_cost, out_qty, price, fee, &out_qty,
                                    &out_cost) == -1); /* 负买入份额 */

    assert(ledger_calc_sell_position(prev_qty, prev_cost, delta_qty, price, fee, NULL, &out_cost,
                                     &out_reduction, &out_pnl) == -1);
    assert(ledger_calc_sell_position(prev_qty, prev_cost, out_qty, price, fee, &out_qty, &out_cost,
                                     &out_reduction, &out_pnl) == -1); /* 负卖出份额 */
    assert(ledger_calc_sell_position(delta_qty, prev_cost, prev_qty, price, fee, &out_qty, &out_cost,
                                     &out_reduction, &out_pnl) == -1); /* 持仓不足 */

    /* 全部卖出：成本全额扣减，剩余份额/成本清零（手续费大于成交额时盈亏为负，合法）。 */
    assert(ledger_calc_sell_position(prev_qty, prev_cost, prev_qty, price, big_fee, &out_qty,
                                     &out_cost, &out_reduction, &out_pnl) == 0);
    assert(quantity_is_zero(out_qty) && money_is_zero(out_cost));
    assert(money_cmp(out_reduction, prev_cost) == 0);
    assert(money_is_negative(out_pnl));

    /* 部分卖出：比例扣减成本。 */
    assert(ledger_calc_sell_position(prev_qty, prev_cost, delta_qty, price, fee, &out_qty, &out_cost,
                                     &out_reduction, &out_pnl) == 0);
    assert(quantity_cmp(out_qty, from_qty("90.00000000")) == 0);

    /* 零持仓/零价格的浮动盈亏边界。 */
    assert(ledger_calc_unrealized_pnl(quantity_zero(), price, prev_cost, &out_pnl) == 0);
    assert(money_is_negative(out_pnl));
    assert(ledger_calc_unrealized_pnl(prev_qty, price, prev_cost, &out_pnl) == 0);
}

static void
test_error_key_mapping(void)
{
    assert(strcmp(mf_default_error_key_for_code(1001), "unauthorized") == 0);
    assert(strcmp(mf_default_error_key_for_code(401), "unauthorized") == 0);
    assert(strcmp(mf_default_error_key_for_code(1002), "bad_request") == 0);
    assert(strcmp(mf_default_error_key_for_code(400), "bad_request") == 0);
    assert(strcmp(mf_default_error_key_for_code(1003), "not_found") == 0);
    assert(strcmp(mf_default_error_key_for_code(404), "not_found") == 0);
    assert(strcmp(mf_default_error_key_for_code(1004), "conflict") == 0);
    assert(strcmp(mf_default_error_key_for_code(409), "conflict") == 0);
    assert(strcmp(mf_default_error_key_for_code(1010), "crypto_key_expired") == 0);
    assert(strcmp(mf_default_error_key_for_code(1011), "crypto_replay_detected") == 0);
    assert(strcmp(mf_default_error_key_for_code(1012), "crypto_encryption_required") == 0);
    assert(strcmp(mf_default_error_key_for_code(1013), "crypto_decrypt_failed") == 0);
    assert(strcmp(mf_default_error_key_for_code(2001), "forbidden") == 0);
    assert(strcmp(mf_default_error_key_for_code(403), "forbidden") == 0);
    assert(strcmp(mf_default_error_key_for_code(429), "rate_limited") == 0);
    assert(strcmp(mf_default_error_key_for_code(500), "internal_error") == 0);
    assert(strcmp(mf_default_error_key_for_code(9999), "internal_error") == 0);
}

static quantity_t
from_qty(const char* s)
{
    quantity_t q;
    assert(quantity_from_string(s, &q) == DECIMAL_OK);
    return q;
}

int
main(void)
{
    printf("=== Running Unit Test: Core Edge Cases ===\n");
    test_decimal_parse_edges();
    test_decimal_from_double_edges();
    test_decimal_format_edges();
    test_decimal_rounding_modes();
    test_decimal_div_and_unary_edges();
    test_ledger_type_mapping();
    test_ledger_math_edges();
    test_error_key_mapping();
    printf("All core edge case tests passed.\n");
    return 0;
}
