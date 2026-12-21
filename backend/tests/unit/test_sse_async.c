#include "common/pool_fwd.h"
#include "common/sse_async.h"
#include "interfaces/http/server_bootstrap.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void
dummy_sse_fn(csilk_ctx_t* c, void* arg)
{
    (void)c;
    (void)arg;
}

static void
test_uninitialized_and_lifecycle_cycles(void)
{
    int dummy_ctx_sentinel = 1;
    csilk_ctx_t* fake_ctx = (csilk_ctx_t*)&dummy_ctx_sentinel;

    assert(!mf_sse_async_is_available());
    assert(!mf_sse_async_is_bound(NULL));
    assert(!mf_sse_async_is_bound(fake_ctx));
    assert(mf_sse_async_submit(NULL, dummy_sse_fn, NULL, NULL) == -1);
    assert(mf_sse_async_submit(fake_ctx, NULL, NULL, NULL) == -1);
    /* Pool not initialized -> sync fallback (returns 1 without dereferencing ctx) */
    assert(mf_sse_async_submit(fake_ctx, dummy_sse_fn, NULL, NULL) == 1);

    for (int cycle = 0; cycle < 2; cycle++) {
        assert(mf_sse_async_pool_init(3) == 0);
        assert(mf_sse_async_is_available());
        assert(!mf_sse_async_is_stopping());

        /* Re-init while running must remain idempotent */
        assert(mf_sse_async_pool_init(3) == 0);

        mf_sse_async_request_stop();
        assert(mf_sse_async_is_stopping());
        assert(!mf_sse_async_is_available());
        assert(mf_sse_async_submit(fake_ctx, dummy_sse_fn, NULL, NULL) == -1);

        mf_sse_async_pool_shutdown();
        assert(!mf_sse_async_is_available());
    }
    printf("[PASS] test_uninitialized_and_lifecycle_cycles\n");
}

static void
test_server_bootstrap_rollbacks(void)
{
    char                err[256] = {0};
    minefolio_server_t* srv = NULL;

    /* Invalid options / port */
    minefolio_server_options_t bad_opts = {.port = 0};
    assert(minefolio_server_create(&bad_opts, &srv, err, sizeof(err)) == -1);
    assert(srv == NULL);
    assert(err[0] != '\0');

    /* Forbidden / missing JWT secret */
    setenv("MINEFOLIO_JWT_SECRET", "", 1);
    minefolio_server_options_t no_secret_opts = {.port = 18089, .workers = 1};
    memset(err, 0, sizeof(err));
    assert(minefolio_server_create(&no_secret_opts, &srv, err, sizeof(err)) == -1);
    assert(srv == NULL);
    assert(strstr(err, "JWT_SECRET") != NULL);

    /* Deep rollback: fail after DB, AI, SSE pool, task manager, csilk app initialized */
    char db_path[128];
    snprintf(db_path, sizeof(db_path), "/tmp/test_sse_async_rb_%d.db", (int)getpid());
    unlink(db_path);
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test-sse-async-secret-key-at-least-32-chars!!", 1);

    minefolio_server_options_t bad_spa_opts = {
        .port = 18090,
        .workers = 1,
        .enable_spa_fallback = true,
        .static_dir = "/tmp/minefolio_definitely_missing_spa_dist_dir",
    };
    memset(err, 0, sizeof(err));
    assert(minefolio_server_create(&bad_spa_opts, &srv, err, sizeof(err)) == -1);
    assert(srv == NULL);
    assert(strstr(err, "dist directory not found") != NULL);
    assert(!mf_sse_async_is_available());

    unlink(db_path);
    printf("[PASS] test_server_bootstrap_rollbacks\n");
}

static int g_hook_market_start_rc = 0;
static int g_hook_engine_start_rc = 0;
static int g_hook_market_start_calls = 0;
static int g_hook_market_stop_calls = 0;
static int g_hook_engine_start_calls = 0;
static int g_hook_engine_stop_calls = 0;

static int
stub_market_start(csilk_db_pool_t* pool)
{
    (void)pool;
    g_hook_market_start_calls++;
    return g_hook_market_start_rc;
}

static void
stub_market_stop(void)
{
    g_hook_market_stop_calls++;
}

static int
stub_engine_start(csilk_db_pool_t* pool)
{
    (void)pool;
    g_hook_engine_start_calls++;
    return g_hook_engine_start_rc;
}

static void
stub_engine_stop(void)
{
    g_hook_engine_stop_calls++;
}

static void
reset_sched_hook_counters(int m_rc, int e_rc)
{
    g_hook_market_start_rc = m_rc;
    g_hook_engine_start_rc = e_rc;
    g_hook_market_start_calls = 0;
    g_hook_market_stop_calls = 0;
    g_hook_engine_start_calls = 0;
    g_hook_engine_stop_calls = 0;
}

static void
test_server_bootstrap_scheduler_start_failure_rollbacks(void)
{
    char                err[256] = {0};
    minefolio_server_t* srv = NULL;
    char                db_path[128];
    snprintf(db_path, sizeof(db_path), "/tmp/test_bootstrap_sched_%d.db", (int)getpid());
    unlink(db_path);

    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test-bootstrap-scheduler-secret-key-32-chars!!", 1);

    minefolio_server_scheduler_hooks_t hooks = {
        .market_start = stub_market_start,
        .market_stop = stub_market_stop,
        .engine_start = stub_engine_start,
        .engine_stop = stub_engine_stop,
    };
    minefolio_server_set_scheduler_hooks(&hooks);

    minefolio_server_options_t opts = {
        .port = 18091,
        .workers = 1,
        .enable_spa_fallback = false,
        .static_dir = "/tmp",
    };

    /* Case A: market_scheduler_start fails -> nothing marked started, engine_start skipped */
    reset_sched_hook_counters(-1, 0);
    memset(err, 0, sizeof(err));
    assert(minefolio_server_create(&opts, &srv, err, sizeof(err)) == -1);
    assert(srv == NULL);
    assert(strstr(err, "market scheduler") != NULL);
    assert(g_hook_market_start_calls == 1);
    assert(g_hook_market_stop_calls == 0);
    assert(g_hook_engine_start_calls == 0);
    assert(g_hook_engine_stop_calls == 0);
    assert(!mf_sse_async_is_available());

    /* Case B: market_scheduler_start succeeds, scheduler_engine_start fails -> market rolled back */
    reset_sched_hook_counters(0, -1);
    memset(err, 0, sizeof(err));
    assert(minefolio_server_create(&opts, &srv, err, sizeof(err)) == -1);
    assert(srv == NULL);
    assert(strstr(err, "scheduler engine") != NULL);
    assert(g_hook_market_start_calls == 1);
    assert(g_hook_market_stop_calls == 1);
    assert(g_hook_engine_start_calls == 1);
    assert(g_hook_engine_stop_calls == 0);
    assert(!mf_sse_async_is_available());

    /* Case C: both succeed -> destroy stops both schedulers cleanly */
    reset_sched_hook_counters(0, 0);
    memset(err, 0, sizeof(err));
    assert(minefolio_server_create(&opts, &srv, err, sizeof(err)) == 0);
    assert(srv != NULL);
    assert(g_hook_market_start_calls == 1);
    assert(g_hook_engine_start_calls == 1);
    minefolio_server_destroy(srv);
    assert(g_hook_market_stop_calls == 1);
    assert(g_hook_engine_stop_calls == 1);
    assert(!mf_sse_async_is_available());

    minefolio_server_set_scheduler_hooks(NULL);
    unlink(db_path);
    printf("[PASS] test_server_bootstrap_scheduler_start_failure_rollbacks\n");
}

static void
test_end_noop_when_unbound_and_stopping(void)
{
    int          dummy_ctx_sentinel = 1;
    csilk_ctx_t* fake_ctx = (csilk_ctx_t*)&dummy_ctx_sentinel;

    /* Unbound end calls must be safe no-ops in both stopped and running pool states */
    mf_sse_async_end(NULL);
    mf_sse_async_end(fake_ctx);

    assert(mf_sse_async_pool_init(2) == 0);
    mf_sse_async_request_stop();
    mf_sse_async_end(fake_ctx);
    mf_sse_async_pool_shutdown();
    assert(!mf_sse_async_is_available());
    printf("[PASS] test_end_noop_when_unbound_and_stopping\n");
}

static void
test_server_read_timeout_resolution(void)
{
    assert(minefolio_server_resolve_read_timeout_ms(NULL) == 0);
    assert(minefolio_server_resolve_read_timeout_ms("") == 0);
    assert(minefolio_server_resolve_read_timeout_ms("0") == 0);
    assert(minefolio_server_resolve_read_timeout_ms("45000") == 45000);
    assert(minefolio_server_resolve_read_timeout_ms("3600000") == 3600000);
    assert(minefolio_server_resolve_read_timeout_ms("-1") == 0);
    assert(minefolio_server_resolve_read_timeout_ms("3600001") == 0);
    assert(minefolio_server_resolve_read_timeout_ms("abc") == 0);
    assert(minefolio_server_resolve_read_timeout_ms("123ms") == 0);
    assert(minefolio_server_read_timeout_ms(NULL) == 0);
    printf("[PASS] test_server_read_timeout_resolution\n");
}

static void
test_server_port_parsing(void)
{
    int port = 1234;
    assert(minefolio_server_parse_port(NULL, 8080, &port) == 0 && port == 8080);
    port = 1234;
    assert(minefolio_server_parse_port("", 8080, &port) == 0 && port == 8080);
    assert(minefolio_server_parse_port("1", 8080, &port) == 0 && port == 1);
    assert(minefolio_server_parse_port("8080", 8080, &port) == 0 && port == 8080);
    assert(minefolio_server_parse_port("65535", 8080, &port) == 0 && port == 65535);

    port = 4321;
    assert(minefolio_server_parse_port("0", 8080, &port) == -1 && port == 4321);
    assert(minefolio_server_parse_port("-1", 8080, &port) == -1 && port == 4321);
    assert(minefolio_server_parse_port("65536", 8080, &port) == -1 && port == 4321);
    assert(minefolio_server_parse_port("99999999999999999999", 8080, &port) == -1 && port == 4321);
    assert(minefolio_server_parse_port("abc", 8080, &port) == -1 && port == 4321);
    assert(minefolio_server_parse_port("8080abc", 8080, &port) == -1 && port == 4321);
    assert(minefolio_server_parse_port(" 8080", 8080, &port) == -1 && port == 4321);
    assert(minefolio_server_parse_port("+8080", 8080, &port) == -1 && port == 4321);

    assert(minefolio_server_parse_port("8080", 8080, NULL) == -1);
    assert(minefolio_server_parse_port("8080", 0, &port) == -1);
    assert(minefolio_server_parse_port("8080", 70000, &port) == -1);
    printf("[PASS] test_server_port_parsing\n");
}

int
main(void)
{
    test_uninitialized_and_lifecycle_cycles();
    test_server_bootstrap_rollbacks();
    test_server_bootstrap_scheduler_start_failure_rollbacks();
    test_end_noop_when_unbound_and_stopping();
    test_server_read_timeout_resolution();
    test_server_port_parsing();
    printf("All sse_async & server_bootstrap tests passed!\n");
    return 0;
}
