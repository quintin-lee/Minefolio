/**
 * @file bench_ledger_math.c
 * @brief 账本纯数学算子微基准（无数据库副作用）
 *
 * 测量 ledger_calc_buy_position / sell_position / unrealized_pnl
 * 在典型定点数输入下的 ns/op。运行：
 *   MINEFOLIO_BENCH_ITERS=200000 ./bench_ledger_math
 */

#include "bench_util.h"
#include "core/financial/currency.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "core/ledger/ledger_engine.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static volatile uint64_t g_sink;
static quantity_t        g_prev_qty;
static money_t           g_prev_cost;
static quantity_t        g_delta_qty;
static price_t           g_price;
static money_t           g_fee;

static void
init_fixtures(void)
{
    if (quantity_from_string("1000.00000000", &g_prev_qty) != DECIMAL_OK ||
        money_from_string("19999.00", CURRENCY_CNY, &g_prev_cost) != DECIMAL_OK ||
        quantity_from_string("10.00000000", &g_delta_qty) != DECIMAL_OK ||
        price_from_string("19.99", CURRENCY_CNY, &g_price) != DECIMAL_OK ||
        money_from_string("1.50", CURRENCY_CNY, &g_fee) != DECIMAL_OK) {
        fprintf(stderr, "fixture parse failed\n");
        exit(1);
    }
}

static double
op_buy(void* ctx)
{
    (void)ctx;
    quantity_t out_qty;
    money_t    out_cost;
    g_sink += (uint64_t)ledger_calc_buy_position(
        g_prev_qty, g_prev_cost, g_delta_qty, g_price, g_fee, &out_qty, &out_cost);
    return (double)decimal_mantissa_low64(out_cost.amount);
}

static double
op_sell(void* ctx)
{
    (void)ctx;
    quantity_t out_qty;
    money_t    out_cost;
    money_t    out_reduction;
    money_t    out_pnl;
    g_sink += (uint64_t)ledger_calc_sell_position(g_prev_qty,
                                                  g_prev_cost,
                                                  g_delta_qty,
                                                  g_price,
                                                  g_fee,
                                                  &out_qty,
                                                  &out_cost,
                                                  &out_reduction,
                                                  &out_pnl);
    return (double)decimal_mantissa_low64(out_pnl.amount);
}

static double
op_unrealized_pnl(void* ctx)
{
    (void)ctx;
    money_t out_pnl;
    g_sink += (uint64_t)ledger_calc_unrealized_pnl(g_prev_qty, g_price, g_prev_cost, &out_pnl);
    return (double)decimal_mantissa_low64(out_pnl.amount);
}

int
main(void)
{
    init_fixtures();
    uint64_t iterations = bench_iterations_from_env(200000);
    printf("# Minefolio ledger math micro-benchmark\n");
    printf("iterations_per_round=%llu rounds=3\n", (unsigned long long)iterations);
    bench_print_header("core/ledger/ledger_math.c");
    bench_median_ns_op("ledger_calc_buy_position", op_buy, NULL, iterations);
    bench_median_ns_op("ledger_calc_sell_position", op_sell, NULL, iterations);
    bench_median_ns_op("ledger_calc_unrealized_pnl", op_unrealized_pnl, NULL, iterations);
    return 0;
}
