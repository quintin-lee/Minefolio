#include "common/db.h"
#include "csilk/csilk.h"
#include "csilk/drivers/db/migration.h"
#include "infrastructure/database/instance_guard.h"
#include "interfaces/http/server_bootstrap.h"

#include <arpa/inet.h>
#include <assert.h>
#include <ctype.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void
cleanup_sqlite_files(const char* db_path)
{
    unlink(db_path);
    char side[256];
    snprintf(side, sizeof(side), "%s-wal", db_path);
    unlink(side);
    snprintf(side, sizeof(side), "%s-shm", db_path);
    unlink(side);
}

static csilk_db_pool_t*
open_migrated_db(const char* db_path)
{
    cleanup_sqlite_files(db_path);
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", db_path);
    assert(pool != NULL);
    (void)csilk_db_set_pragma(pool, CSILK_DB_PRAGMA_JOURNAL_MODE, "WAL");
    (void)csilk_db_set_pragma(pool, CSILK_DB_PRAGMA_BUSY_TIMEOUT, "5000");

    const char* mig_root = "sql/migrations";
    if (access("sql/migrations/sqlite", F_OK) != 0) {
        mig_root = "backend/sql/migrations";
    }
    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, mig_root, &engine) == 0 && engine != NULL);
    int applied = 0;
    assert(csilk_migration_apply(engine, &applied) == 0);
    csilk_migration_engine_free(engine);
    return pool;
}

static void
test_generate_id_and_invalid_args(void)
{
    char small[16] = {0};
    assert(mf_instance_guard_generate_id(NULL, 32) == -1);
    assert(mf_instance_guard_generate_id(small, sizeof(small)) == -1);

    char id1[MF_INSTANCE_ID_MAX] = {0};
    char id2[MF_INSTANCE_ID_MAX] = {0};
    assert(mf_instance_guard_generate_id(id1, sizeof(id1)) == 0);
    assert(mf_instance_guard_generate_id(id2, sizeof(id2)) == 0);
    assert(strlen(id1) == 24);
    assert(strlen(id2) == 24);
    assert(strcmp(id1, id2) != 0);
    for (size_t i = 0; i < 24; i++) {
        assert(isxdigit((unsigned char)id1[i]));
        assert(!isupper((unsigned char)id1[i]));
    }

    mf_instance_guard_t* g = NULL;
    assert(mf_instance_guard_start(NULL, NULL, &g) == -1);
    assert(mf_instance_guard_start((csilk_db_pool_t*)(uintptr_t)1, NULL, NULL) == -1);
    assert(mf_instance_guard_heartbeat(NULL, 100) == -1);

    mf_instance_status_t st;
    mf_instance_guard_get_status(NULL, &st);
    assert(!st.active);
    mf_instance_guard_get_status(NULL, NULL);
    mf_instance_guard_get_active_status(NULL);
    mf_instance_guard_stop(NULL);

    printf("[PASS] test_generate_id_and_invalid_args\n");
}

static void
test_single_and_multi_replica_lifecycle(void)
{
    char db_path[128];
    snprintf(db_path, sizeof(db_path), "/tmp/test_instance_guard_life_%d.db", (int)getpid());
    csilk_db_pool_t* pool = open_migrated_db(db_path);

    /* Single instance start -> stop -> clean restart */
    mf_instance_guard_options_t oa = {
        .instance_id = "inst-a",
        .hostname = "node-a",
        .pid = 1001,
        .lease_ttl_sec = 90,
        .heartbeat_interval_sec = 30,
        .start_heartbeat_thread = false,
    };
    mf_instance_guard_t* ga = NULL;
    assert(mf_instance_guard_start(pool, &oa, &ga) == 0 && ga != NULL);

    mf_instance_status_t st;
    mf_instance_guard_get_status(ga, &st);
    assert(st.active);
    assert(strcmp(st.instance_id, "inst-a") == 0);
    assert(st.active_instances == 1);
    assert(st.peer_count == 0);
    assert(!st.multi_replica_detected);
    assert(!st.probe_degraded);

    mf_instance_guard_stop(ga);
    ga = NULL;

    /* Clean restart sees zero stale leases */
    assert(mf_instance_guard_start(pool, &oa, &ga) == 0 && ga != NULL);
    mf_instance_guard_get_status(ga, &st);
    assert(!st.multi_replica_detected);
    assert(st.active_instances == 1);

    /* Instance B starts while A is active -> B detects multi-replica */
    mf_instance_guard_options_t ob = {
        .instance_id = "inst-b",
        .hostname = "node-b",
        .pid = 1002,
        .lease_ttl_sec = 90,
        .heartbeat_interval_sec = 30,
        .start_heartbeat_thread = false,
    };
    mf_instance_guard_t* gb = NULL;
    assert(mf_instance_guard_start(pool, &ob, &gb) == 0 && gb != NULL);
    mf_instance_guard_get_status(gb, &st);
    assert(st.multi_replica_detected);
    assert(st.peer_count == 1);
    assert(st.active_instances == 2);

    /* A heartbeats and detects B */
    assert(mf_instance_guard_heartbeat(ga, 0) == 0);
    mf_instance_guard_get_status(ga, &st);
    assert(st.multi_replica_detected);
    assert(st.peer_count == 1);
    assert(st.active_instances == 2);

    /* Add 4 more peers (>4 total peers for A) to exercise summary truncation & escalation */
    mf_instance_guard_t* extra[4] = {NULL};
    const char*          extra_ids[4] = {"inst-c", "inst-d", "inst-e", "inst-f"};
    for (int i = 0; i < 4; i++) {
        mf_instance_guard_options_t ox = {
            .instance_id = extra_ids[i],
            .hostname = "node-extra",
            .pid = 2000 + i,
            .lease_ttl_sec = 90,
            .start_heartbeat_thread = false,
        };
        assert(mf_instance_guard_start(pool, &ox, &extra[i]) == 0 && extra[i] != NULL);
    }

    assert(mf_instance_guard_heartbeat(ga, 0) == 0);
    mf_instance_guard_get_status(ga, &st);
    assert(st.peer_count == 5);
    assert(st.active_instances == 6);
    assert(st.multi_replica_detected);

    /* Stop all peers -> A restores single-instance state */
    for (int i = 0; i < 4; i++) {
        mf_instance_guard_stop(extra[i]);
    }
    mf_instance_guard_stop(gb);

    assert(mf_instance_guard_heartbeat(ga, 0) == 0);
    mf_instance_guard_get_status(ga, &st);
    assert(st.peer_count == 0);
    assert(st.active_instances == 1);
    assert(!st.multi_replica_detected);

    mf_instance_guard_stop(ga);
    csilk_db_pool_free(pool);
    cleanup_sqlite_files(db_path);
    printf("[PASS] test_single_and_multi_replica_lifecycle\n");
}

static void
test_lease_expiry_and_renewal(void)
{
    char db_path[128];
    snprintf(db_path, sizeof(db_path), "/tmp/test_instance_guard_ttl_%d.db", (int)getpid());
    csilk_db_pool_t* pool = open_migrated_db(db_path);

    mf_instance_guard_options_t oa = {
        .instance_id = "ttl-a",
        .hostname = "host-a",
        .pid = 3001,
        .lease_ttl_sec = 60,
        .start_heartbeat_thread = false,
    };
    mf_instance_guard_t* ga = NULL;
    assert(mf_instance_guard_start(pool, &oa, &ga) == 0 && ga != NULL);

    /* Insert a peer expiring at t=1050 */
    const csilk_db_param_t ins_params[] = {
        db_param_text("ttl-peer"),
        db_param_text("host-peer"),
        db_param_i64(3002),
        db_param_i64(990),
        db_param_i64(990),
        db_param_i64(1050),
        csilk_db_params_end(),
    };
    assert(csilk_db_exec_param_typed(
               pool,
               "INSERT INTO runtime_instances "
               "(instance_id, hostname, pid, started_at, heartbeat_at, expires_at) "
               "VALUES (?, ?, ?, ?, ?, ?)",
               ins_params) == 0);

    /* At t=1040 peer is still active */
    assert(mf_instance_guard_heartbeat(ga, 1040) == 0);
    mf_instance_status_t st;
    mf_instance_guard_get_status(ga, &st);
    assert(st.multi_replica_detected);
    assert(st.active_instances == 2);

    /* At t=1050 peer lease is expired and pruned */
    assert(mf_instance_guard_heartbeat(ga, 1050) == 0);
    mf_instance_guard_get_status(ga, &st);
    assert(!st.multi_replica_detected);
    assert(st.active_instances == 1);

    mf_instance_guard_stop(ga);
    csilk_db_pool_free(pool);
    cleanup_sqlite_files(db_path);
    printf("[PASS] test_lease_expiry_and_renewal\n");
}

static void
test_degraded_probe_and_thread_wakeup(void)
{
    /* DB without runtime_instances table -> graceful degrade */
    char db_path[128];
    snprintf(db_path, sizeof(db_path), "/tmp/test_instance_guard_deg_%d.db", (int)getpid());
    cleanup_sqlite_files(db_path);
    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", db_path);
    assert(pool != NULL);

    mf_instance_guard_options_t opts = {
        .instance_id = "deg-1",
        .lease_ttl_sec = 30,
        .heartbeat_interval_sec = 60,
        .start_heartbeat_thread = true,
    };
    mf_instance_guard_t* g = NULL;
    assert(mf_instance_guard_start(pool, &opts, &g) == 0 && g != NULL);

    mf_instance_status_t st;
    mf_instance_guard_get_status(g, &st);
    assert(st.active);
    assert(st.probe_degraded);
    assert(st.active_instances == 1);

    assert(mf_instance_guard_heartbeat(g, 0) == -1);
    mf_instance_guard_get_status(g, &st);
    assert(st.probe_degraded);

    /* Active status publishing & clearing */
    mf_instance_guard_set_active(g);
    mf_instance_guard_get_active_status(&st);
    assert(st.active && strcmp(st.instance_id, "deg-1") == 0);
    mf_instance_guard_clear_active(g);
    mf_instance_guard_get_active_status(&st);
    assert(!st.active);

    /* Wake up 60s heartbeat thread immediately */
    mf_instance_guard_stop(g);
    csilk_db_pool_free(pool);
    cleanup_sqlite_files(db_path);
    printf("[PASS] test_degraded_probe_and_thread_wakeup\n");
}

static int
stub_market_start(csilk_db_pool_t* pool)
{
    (void)pool;
    return 0;
}

static void
stub_market_stop(void)
{
}

static int
stub_engine_start(csilk_db_pool_t* pool)
{
    (void)pool;
    return 0;
}

static void
stub_engine_stop(void)
{
}

static int
find_free_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    int opt = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = 0;
    assert(bind(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    assert(getsockname(fd, (struct sockaddr*)&addr, &len) == 0);
    int port = ntohs(addr.sin_port);
    close(fd);
    return port;
}

static void*
server_thread_fn(void* arg)
{
    minefolio_server_t* srv = (minefolio_server_t*)arg;
    (void)minefolio_server_run(srv);
    return NULL;
}

static int
http_get_healthz(int port, char* resp, size_t resp_cap)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    const char* req = "GET /healthz HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    if (send(fd, req, strlen(req), 0) != (ssize_t)strlen(req)) {
        close(fd);
        return -1;
    }

    size_t  total = 0;
    ssize_t n = 0;
    while (total < resp_cap - 1 && (n = recv(fd, resp + total, resp_cap - 1 - total, 0)) > 0) {
        total += (size_t)n;
    }
    resp[total] = '\0';
    close(fd);
    return total > 0 ? 0 : -1;
}

static void
fetch_healthz_with_retry(int port, char* resp, size_t resp_cap)
{
    for (int i = 0; i < 40; i++) {
        if (http_get_healthz(port, resp, resp_cap) == 0 && strstr(resp, "200 OK") != NULL) {
            return;
        }
        usleep(50000);
    }
    assert(0 && "timed out waiting for GET /healthz");
}

static void
test_server_healthz_and_strict_mode(void)
{
    char db_path[128];
    snprintf(db_path, sizeof(db_path), "/tmp/test_instance_guard_srv_%d.db", (int)getpid());
    cleanup_sqlite_files(db_path);

    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test-instance-guard-secret-key-at-least-32-chars!!", 1);
    unsetenv("MINEFOLIO_SINGLE_INSTANCE_STRICT");

    minefolio_server_scheduler_hooks_t hooks = {
        .market_start = stub_market_start,
        .market_stop = stub_market_stop,
        .engine_start = stub_engine_start,
        .engine_stop = stub_engine_stop,
    };
    minefolio_server_set_scheduler_hooks(&hooks);

    /* Phase 1: Single-instance server exposes instance identity on /healthz */
    int                        port = find_free_port();
    minefolio_server_options_t opts = {
        .port = port,
        .workers = 1,
        .static_dir = "/tmp",
        .loopback_only = true,
        .enable_spa_fallback = false,
    };
    minefolio_server_t* srv = NULL;
    char                err[256] = {0};
    assert(minefolio_server_create(&opts, &srv, err, sizeof(err)) == 0 && srv != NULL);

    pthread_t th;
    assert(pthread_create(&th, NULL, server_thread_fn, srv) == 0);

    char resp[2048];
    fetch_healthz_with_retry(port, resp, sizeof(resp));
    assert(strstr(resp, "X-Minefolio-Instance-Id:") != NULL);
    assert(strstr(resp, "\"status\":\"up\"") != NULL);
    assert(strstr(resp, "\"instance_id\":\"") != NULL);
    assert(strstr(resp, "\"active_instances\":1") != NULL);
    assert(strstr(resp, "\"multi_replica_detected\":false") != NULL);
    assert(strstr(resp, "\"hostname\"") == NULL);
    assert(strstr(resp, "\"pid\"") == NULL);

    minefolio_server_stop(srv);
    pthread_join(th, NULL);
    minefolio_server_destroy(srv);
    srv = NULL;

    /* Phase 2: Pre-existing peer triggers multi-replica warning on /healthz */
    csilk_db_pool_t* peer_pool = csilk_db_pool_new("sqlite", db_path);
    assert(peer_pool != NULL);
    (void)csilk_db_set_pragma(peer_pool, CSILK_DB_PRAGMA_BUSY_TIMEOUT, "5000");

    mf_instance_guard_options_t peer_opts = {
        .instance_id = "existing-peer",
        .hostname = "peer-host",
        .pid = 9999,
        .lease_ttl_sec = 90,
        .start_heartbeat_thread = false,
    };
    mf_instance_guard_t* peer = NULL;
    assert(mf_instance_guard_start(peer_pool, &peer_opts, &peer) == 0 && peer != NULL);

    port = find_free_port();
    opts.port = port;
    assert(minefolio_server_create(&opts, &srv, err, sizeof(err)) == 0 && srv != NULL);
    assert(pthread_create(&th, NULL, server_thread_fn, srv) == 0);

    fetch_healthz_with_retry(port, resp, sizeof(resp));
    assert(strstr(resp, "\"status\":\"up\"") != NULL);
    assert(strstr(resp, "\"active_instances\":2") != NULL);
    assert(strstr(resp, "\"multi_replica_detected\":true") != NULL);
    assert(strstr(resp, MF_INSTANCE_MULTI_REPLICA_WARNING) != NULL);

    minefolio_server_stop(srv);
    pthread_join(th, NULL);
    minefolio_server_destroy(srv);
    srv = NULL;

    /* Phase 3: Strict mode rejects startup when another instance lease is active */
    setenv("MINEFOLIO_SINGLE_INSTANCE_STRICT", "1", 1);
    memset(err, 0, sizeof(err));
    opts.port = find_free_port();
    assert(minefolio_server_create(&opts, &srv, err, sizeof(err)) == -1);
    assert(srv == NULL);
    assert(strstr(err, "MINEFOLIO_SINGLE_INSTANCE_STRICT") != NULL);

    /* Confirm rejected server cleaned up its own lease row */
    csilk_json_t* rows =
        csilk_db_query_param_json_typed(peer_pool,
                                        "SELECT instance_id FROM runtime_instances",
                                        (const csilk_db_param_t[]){csilk_db_params_end()});
    assert(rows != NULL);
    assert(csilk_json_array_size(rows) == 1);
    csilk_json_free(rows);

    unsetenv("MINEFOLIO_SINGLE_INSTANCE_STRICT");
    mf_instance_guard_stop(peer);
    csilk_db_pool_free(peer_pool);
    minefolio_server_set_scheduler_hooks(NULL);
    cleanup_sqlite_files(db_path);
    printf("[PASS] test_server_healthz_and_strict_mode\n");
}

int
main(void)
{
    csilk_db_init();
    test_generate_id_and_invalid_args();
    test_single_and_multi_replica_lifecycle();
    test_lease_expiry_and_renewal();
    test_degraded_probe_and_thread_wakeup();
    test_server_healthz_and_strict_mode();
    printf("All instance_guard tests passed!\n");
    return 0;
}
