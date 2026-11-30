/**
 * @file test_token_version_cache.c
 * @brief token_version 进程内缓存的行为与并发回归测试
 */

#include "common/token_version_cache.h"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#define BASE_NOW 1000000

static void
test_hit_miss_and_version(void)
{
    tv_cache_reset();
    assert(!tv_cache_try_get(42, 1, BASE_NOW));

    tv_cache_put(42, 1, true, BASE_NOW);
    assert(tv_cache_try_get(42, 1, BASE_NOW));
    assert(!tv_cache_try_get(42, 2, BASE_NOW));
    assert(!tv_cache_try_get(43, 1, BASE_NOW));

    /* found=false（用户被禁用/不存在）永不命中。 */
    tv_cache_put(44, 1, false, BASE_NOW);
    assert(!tv_cache_try_get(44, 1, BASE_NOW));
}

static void
test_expiry_and_invalidate(void)
{
    tv_cache_reset();
    tv_cache_put(7, 3, true, BASE_NOW);

    /* TTL 由 5s 缩短为 2s；2000ms 之后即过期。 */
    assert(tv_cache_try_get(7, 3, BASE_NOW + 1999));
    assert(!tv_cache_try_get(7, 3, BASE_NOW + 2001));

    tv_cache_put(7, 3, true, BASE_NOW);
    tv_cache_invalidate(7);
    assert(!tv_cache_try_get(7, 3, BASE_NOW));
    tv_cache_invalidate(0); /* 非法 user_id 应为 no-op */
}

static void
test_ring_eviction(void)
{
    tv_cache_reset();
    /* 容量 128：前两个用户写满后被单调时间哈希覆盖，应回源（未命中）。 */
    for (int64_t uid = 1; uid <= 130; uid++) {
        tv_cache_put(uid, 1, true, BASE_NOW + uid);
    }
    int hits = 0;
    for (int64_t uid = 1; uid <= 130; uid++) {
        if (tv_cache_try_get(uid, 1, BASE_NOW + 200)) {
            hits++;
        }
    }
    assert(hits <= 128);
    /* 最近写入的用户必须仍在缓存中。 */
    assert(tv_cache_try_get(130, 1, BASE_NOW + 200));
}

static void* reader_thread(void* arg)
{
    (void)arg;
    for (int i = 0; i < 20000; i++) {
        (void)tv_cache_try_get(99, i % 3, BASE_NOW + i);
        tv_cache_put(99, 1, true, BASE_NOW + i);
    }
    return NULL;
}

static void* invalidator_thread(void* arg)
{
    (void)arg;
    for (int i = 0; i < 200; i++) {
        tv_cache_invalidate(99);
    }
    return NULL;
}

static void
test_concurrent_invalidate(void)
{
    tv_cache_reset();
    pthread_t readers[4];
    pthread_t invalidator;
    for (size_t i = 0; i < 4; i++) {
        assert(pthread_create(&readers[i], NULL, reader_thread, NULL) == 0);
    }
    assert(pthread_create(&invalidator, NULL, invalidator_thread, NULL) == 0);
    for (size_t i = 0; i < 4; i++) {
        pthread_join(readers[i], NULL);
    }
    pthread_join(invalidator, NULL);

    /* 并发结束后写入一条，验证缓存仍可正常使用。 */
    tv_cache_put(99, 5, true, BASE_NOW);
    assert(tv_cache_try_get(99, 5, BASE_NOW));
}

int
main(void)
{
    printf("=== Running Unit Test: Token Version Cache ===\n");
    test_hit_miss_and_version();
    test_expiry_and_invalidate();
    test_ring_eviction();
    test_concurrent_invalidate();
    printf("All token version cache tests passed.\n");
    return 0;
}
