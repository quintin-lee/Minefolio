/**
 * @file bench_decimal.c
 * @brief 128 位定点数核心运算微基准
 *
 * 只测量 core/financial/decimal.c 的纯计算路径，不含 JSON/DB/网络开销。
 * 运行：MINEFOLIO_BENCH_ITERS=200000 ./bench_decimal
 */

#include "bench_util.h"
#include "core/financial/decimal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static volatile uint64_t g_sink;
static decimal_t         g_a;
static decimal_t         g_b;
static decimal_t         g_price;
static decimal_t         g_qty;
static char              g_buf[64];

static void
init_fixtures(void)
{
    if (decimal_from_string("1999.99", &g_a) != DECIMAL_OK ||
        decimal_from_string("0.37", &g_b) != DECIMAL_OK ||
        decimal_from_string("19.99", &g_price) != DECIMAL_OK ||
        decimal_from_string("100.0000", &g_qty) != DECIMAL_OK) {
        fprintf(stderr, "fixture parse failed\n");
        exit(1);
    }
}

static double
op_add(void* ctx)
{
    (void)ctx;
    decimal_t out;
    g_sink += (uint64_t)decimal_add(g_a, g_b, &out);
    return (double)decimal_mantissa_low64(out);
}

static double
op_sub(void* ctx)
{
    (void)ctx;
    decimal_t out;
    g_sink += (uint64_t)decimal_sub(g_a, g_b, &out);
    return (double)decimal_mantissa_low64(out);
}

static double
op_mul(void* ctx)
{
    (void)ctx;
    decimal_t out;
    g_sink += (uint64_t)decimal_mul(g_price, g_qty, &out);
    return (double)decimal_mantissa_low64(out);
}

static double
op_div(void* ctx)
{
    (void)ctx;
    decimal_t out;
    g_sink += (uint64_t)decimal_div(g_a, g_price, 4, ROUND_HALF_UP, &out);
    return (double)decimal_mantissa_low64(out);
}

static double
op_round(void* ctx)
{
    (void)ctx;
    decimal_t out;
    g_sink += (uint64_t)decimal_round(g_a, 0, ROUND_HALF_EVEN, &out);
    return (double)decimal_mantissa_low64(out);
}

static double
op_from_string(void* ctx)
{
    (void)ctx;
    decimal_t out;
    g_sink += (uint64_t)decimal_from_string("1234.5678", &out);
    return (double)decimal_mantissa_low64(out);
}

static double
op_to_string(void* ctx)
{
    (void)ctx;
    int n = decimal_to_string(g_a, g_buf, sizeof(g_buf));
    g_sink += (uint64_t)n;
    return (double)n;
}

int
main(void)
{
    init_fixtures();
    uint64_t iterations = bench_iterations_from_env(200000);
    printf("# Minefolio decimal micro-benchmark\n");
    printf("iterations_per_round=%llu rounds=3\n", (unsigned long long)iterations);
    bench_print_header("core/financial/decimal.c");
    bench_median_ns_op("decimal_add", op_add, NULL, iterations);
    bench_median_ns_op("decimal_sub", op_sub, NULL, iterations);
    bench_median_ns_op("decimal_mul", op_mul, NULL, iterations);
    bench_median_ns_op("decimal_div", op_div, NULL, iterations);
    bench_median_ns_op("decimal_round(HALF_EVEN)", op_round, NULL, iterations);
    bench_median_ns_op("decimal_from_string", op_from_string, NULL, iterations);
    bench_median_ns_op("decimal_to_string", op_to_string, NULL, iterations);
    return 0;
}
