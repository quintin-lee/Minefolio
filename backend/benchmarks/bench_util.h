#pragma once

#include <stdint.h>
#include <stdio.h>

/**
 * @file bench_util.h
 * @brief 微基准公共工具：单调时钟计时、环境变量迭代次数、多轮中位数
 *
 * 所有基准均使用 clock_gettime(CLOCK_MONOTONIC)，每轮前做 warmup，
 * 执行 3 轮并取中位数 ns/op，降低调度抖动影响。
 */

typedef double (*bench_op_fn)(void* ctx);

/** 从 MINEFOLIO_BENCH_ITERS 读取迭代次数；非法或 0 时回退 default_iters。 */
uint64_t bench_iterations_from_env(uint64_t default_iters);

/** 运行 op 若干轮，返回中位数 ns/op。 */
double bench_median_ns_op(const char* name, bench_op_fn op, void* ctx, uint64_t iterations);

/** 打印基准分组标题。 */
void bench_print_header(const char* title);
