#include "bench_util.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BENCH_ROUNDS 3

uint64_t
bench_iterations_from_env(uint64_t default_iters)
{
    const char* raw = getenv("MINEFOLIO_BENCH_ITERS");
    if (!raw || !raw[0]) {
        return default_iters;
    }
    char*     end = NULL;
    long long parsed = strtoll(raw, &end, 10);
    if (parsed <= 0 || !end || *end != '\0') {
        return default_iters;
    }
    return (uint64_t)parsed;
}

static double
elapsed_ns(const struct timespec* begin, const struct timespec* end)
{
    return (double)(end->tv_sec - begin->tv_sec) * 1e9 +
           (double)(end->tv_nsec - begin->tv_nsec);
}

double
bench_median_ns_op(const char* name, bench_op_fn op, void* ctx, uint64_t iterations)
{
    uint64_t warmup = iterations / 10;
    if (warmup > 1000) {
        warmup = 1000;
    }
    for (uint64_t i = 0; i < warmup; i++) {
        (void)op(ctx);
    }

    double samples[BENCH_ROUNDS];
    for (int round = 0; round < BENCH_ROUNDS; round++) {
        struct timespec begin;
        struct timespec end;
        clock_gettime(CLOCK_MONOTONIC, &begin);
        for (uint64_t i = 0; i < iterations; i++) {
            (void)op(ctx);
        }
        clock_gettime(CLOCK_MONOTONIC, &end);
        samples[round] = elapsed_ns(&begin, &end) / (double)iterations;
    }

    /* 3 轮取中位数，避免简单冒泡排序引入额外依赖。 */
    if (samples[0] > samples[1]) {
        double tmp = samples[0];
        samples[0] = samples[1];
        samples[1] = tmp;
    }
    if (samples[1] > samples[2]) {
        double tmp = samples[1];
        samples[1] = samples[2];
        samples[2] = tmp;
    }
    if (samples[0] > samples[1]) {
        double tmp = samples[0];
        samples[0] = samples[1];
        samples[1] = tmp;
    }
    printf("| %-22s | %10.2f |\n", name, samples[1]);
    return samples[1];
}

void
bench_print_header(const char* title)
{
    printf("\n## %s\n\n", title);
    printf("| benchmark | ns/op |\n");
    printf("| :--- | ---: |\n");
}
