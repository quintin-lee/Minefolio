#define _POSIX_C_SOURCE 200809L
#include "application/budget/usecases.h"
#include "application/account/usecases.h"
#include "application/ledger/usecases.h"
#include "application/ai/probe_usecase.h"
#include "application/ai/config_provider.h"
#include "application/import_export/receipt_usecases.h"
#include "domain/auth/repository.h"
#include "domain/category/repository.h"
#include "domain/ai/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <arpa/inet.h>
#include <assert.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_budget_probe.db";

static void
cleanup_db_files(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);
}

static csilk_db_pool_t*
setup_test_db(void)
{
    cleanup_db_files();
    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_budget_probe_32b!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

typedef struct {
    const char* status_line;
    const char* body;
} mock_http_reply_t;

typedef struct {
    int                      listen_fd;
    const mock_http_reply_t* replies;
    size_t                   count;
    _Atomic size_t           active_idx;
    _Atomic int              stop;
} mock_http_server_t;

static void*
mock_http_server_thread(void* raw)
{
    mock_http_server_t* srv = (mock_http_server_t*)raw;
    while (!atomic_load(&srv->stop)) {
        struct pollfd pfd = {.fd = srv->listen_fd, .events = POLLIN};
        int           pr = poll(&pfd, 1, 50);
        if (pr <= 0 || !(pfd.revents & POLLIN)) {
            continue;
        }
        int cfd = accept(srv->listen_fd, NULL, NULL);
        if (cfd < 0) {
            continue;
        }
        char buf[4096];
        (void)read(cfd, buf, sizeof(buf) - 1);

        size_t idx = atomic_load(&srv->active_idx);
        if (idx >= srv->count) {
            idx = srv->count - 1;
        }
        const char* body = srv->replies[idx].body;
        size_t      blen = strlen(body);
        char        hdr[512];
        int         hlen = snprintf(hdr,
                            sizeof(hdr),
                            "%s\r\nContent-Type: application/json\r\n"
                            "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                            srv->replies[idx].status_line,
                            blen);
        if (hlen > 0) {
            (void)write(cfd, hdr, (size_t)hlen);
            (void)write(cfd, body, blen);
        }
        close(cfd);
    }
    return NULL;
}

static int
start_mock_http_server(mock_http_server_t* srv, pthread_t* tid, int* out_port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -1;
    }
    socklen_t len = sizeof(addr);
    if (getsockname(fd, (struct sockaddr*)&addr, &len) != 0) {
        close(fd);
        return -1;
    }
    *out_port = (int)ntohs(addr.sin_port);
    srv->listen_fd = fd;
    if (pthread_create(tid, NULL, mock_http_server_thread, srv) != 0) {
        close(fd);
        return -1;
    }
    return 0;
}

static void
test_budget_and_permissions(csilk_db_pool_t* pool,
                            int64_t          uid_owner,
                            int64_t          uid_viewer,
                            int64_t          uid_outsider,
                            int64_t          ledger_id,
                            int64_t          acc_id,
                            int64_t          cat_id)
{
    budget_usecase_result_t bres = {0};
    csilk_json_t*           saved = NULL;

    /* 1. Budget validation failures */
    assert(budget_usecase_upsert(NULL, NULL, &saved, &bres) != 0 && bres.code == 1002 && !saved);

    budget_upsert_cmd_t bad_cat = {
        .user_id = uid_owner,
        .ledger_id = ledger_id,
        .category_id = -1,
        .monthly_limit_str = "1000",
        .alert_threshold_pct_str = "80",
    };
    assert(budget_usecase_upsert(pool, &bad_cat, &saved, &bres) != 0 && bres.code == 1002);

    budget_upsert_cmd_t zero_lim = {
        .user_id = uid_owner,
        .ledger_id = ledger_id,
        .category_id = 0,
        .monthly_limit_str = "0",
        .alert_threshold_pct_str = "80",
    };
    assert(budget_usecase_upsert(pool, &zero_lim, &saved, &bres) != 0 && bres.code == 1002);

    budget_upsert_cmd_t missing_cat = {
        .user_id = uid_owner,
        .ledger_id = ledger_id,
        .category_id = 999999,
        .monthly_limit_str = "1500.50",
        .alert_threshold_pct_str = "80",
    };
    assert(budget_usecase_upsert(pool, &missing_cat, &saved, &bres) != 0 && bres.code == 1003);

    /* 2. Budget upsert + list + delete */
    budget_upsert_cmd_t global_cmd = {
        .user_id = uid_owner,
        .ledger_id = ledger_id,
        .category_id = 0,
        .monthly_limit_str = "5000.00",
        .alert_threshold_pct_str = "80",
        .note = "monthly\x01global",
    };
    assert(budget_usecase_upsert(pool, &global_cmd, &saved, &bres) == 0 && bres.code == 0 && saved);
    int64_t b1_id = db_get_int(saved, "id");
    assert(b1_id > 0);
    csilk_json_free(saved);

    budget_upsert_cmd_t cat_cmd = {
        .user_id = uid_owner,
        .ledger_id = ledger_id,
        .category_id = cat_id,
        .monthly_limit_str = "1200.25",
        .alert_threshold_pct_str = "90",
        .note = "dining",
    };
    assert(budget_usecase_upsert(pool, &cat_cmd, &saved, &bres) == 0 && saved);
    int64_t b2_id = db_get_int(saved, "id");
    assert(b2_id > 0);
    csilk_json_free(saved);

    csilk_json_t* blist = budget_usecase_list(pool, uid_owner, ledger_id);
    assert(blist && csilk_json_array_size(blist) == 2);
    csilk_json_free(blist);

    budget_delete_cmd_t bad_del = {.user_id = uid_owner, .budget_id = 0};
    assert(budget_usecase_delete(pool, &bad_del, &bres) != 0 && bres.code == 1002);

    budget_delete_cmd_t miss_del = {.user_id = uid_owner, .budget_id = 888888};
    assert(budget_usecase_delete(pool, &miss_del, &bres) != 0 && bres.code == 1003);

    budget_delete_cmd_t viewer_del = {.user_id = uid_viewer, .budget_id = b2_id};
    assert(budget_usecase_delete(pool, &viewer_del, &bres) != 0 && bres.code == 1003);

    budget_delete_cmd_t ok_del = {.user_id = uid_owner, .budget_id = b2_id};
    assert(budget_usecase_delete(pool, &ok_del, &bres) == 0 && bres.code == 0);

    blist = budget_usecase_list(pool, uid_owner, ledger_id);
    assert(blist && csilk_json_array_size(blist) == 1);
    csilk_json_free(blist);

    /* 3. Account permission RBAC usecases */
    account_usecase_result_t ares = {0};
    csilk_json_t*            plist = NULL;

    assert(account_permission_usecase_list_by_account(
               pool, uid_viewer, ledger_id, acc_id, &plist, &ares) != 0 &&
           ares.code == 1004);
    assert(account_permission_usecase_list_by_account(
               pool, uid_owner, ledger_id, 999999, &plist, &ares) != 0 &&
           ares.code == 1003);
    assert(account_permission_usecase_list_by_user(
               pool, uid_owner, ledger_id, uid_outsider, &plist, &ares) != 0 &&
           ares.code == 1002);

    assert(account_permission_usecase_set(
               pool, uid_owner, ledger_id, acc_id, uid_viewer, "operator", 1, 1, &ares) == 0 &&
           ares.code == 0);

    assert(account_permission_usecase_list_by_account(
               pool, uid_owner, ledger_id, acc_id, &plist, &ares) == 0 &&
           plist && csilk_json_array_size(plist) == 1);
    csilk_json_free(plist);

    assert(account_permission_usecase_list_by_user(
               pool, uid_owner, ledger_id, uid_viewer, &plist, &ares) == 0 &&
           plist && csilk_json_array_size(plist) == 1);
    csilk_json_free(plist);

    /* inherit clears explicit override */
    assert(account_permission_usecase_set(
               pool, uid_owner, ledger_id, acc_id, uid_viewer, "inherit", 0, 0, &ares) == 0);
    assert(account_permission_usecase_list_by_account(
               pool, uid_owner, ledger_id, acc_id, &plist, &ares) == 0 &&
           plist && csilk_json_array_size(plist) == 0);
    csilk_json_free(plist);

    /* batch_set */
    assert(account_permission_usecase_batch_set(pool, uid_owner, ledger_id, acc_id, NULL, &ares) !=
               0 &&
           ares.code == 1002);

    csilk_json_t* batch = csilk_json_array();
    csilk_json_t* r1 = csilk_json_object();
    csilk_json_add_number(r1, "user_id", (double)uid_viewer);
    csilk_json_add_string(r1, "permission_level", "viewer");
    csilk_json_add_number(r1, "mask_balance", 1);
    csilk_json_add_number(r1, "mask_account_no", 1);
    csilk_json_array_append(batch, r1);
    csilk_json_t* r_bad = csilk_json_object();
    csilk_json_add_number(r_bad, "user_id", (double)uid_outsider);
    csilk_json_add_string(r_bad, "permission_level", "manager");
    csilk_json_array_append(batch, r_bad);
    assert(account_permission_usecase_batch_set(
               pool, uid_owner, ledger_id, acc_id, batch, &ares) == 0 &&
           ares.code == 0);
    csilk_json_free(batch);

    /* batch_set_for_user -> set inherit to clear */
    csilk_json_t* ubatch = csilk_json_array();
    csilk_json_t* ur1 = csilk_json_object();
    csilk_json_add_number(ur1, "account_id", (double)acc_id);
    csilk_json_add_string(ur1, "permission_level", "inherit");
    csilk_json_array_append(ubatch, ur1);
    assert(account_permission_usecase_batch_set_for_user(
               pool, uid_owner, ledger_id, uid_viewer, ubatch, &ares) == 0);
    csilk_json_free(ubatch);

    assert(account_permission_usecase_delete(
               pool, uid_viewer, ledger_id, acc_id, uid_viewer, &ares) != 0 &&
           ares.code == 1004);
    assert(account_permission_usecase_delete(
               pool, uid_owner, ledger_id, acc_id, uid_viewer, &ares) == 0);
}

static void
test_ai_probe_usecases(csilk_db_pool_t* pool)
{
    ai_config_provider_init(pool);

    ai_usecase_result_t aires = {0};
    csilk_json_t*       resp = NULL;
    assert(ai_usecase_test_connection(NULL, &resp, &aires) != 0 && aires.code == 1002);
    assert(ai_usecase_fetch_models(NULL, &resp, &aires) != 0 && aires.code == 1002);

    /* SSRF protection blocks metadata endpoint for openai */
    csilk_json_t* ssrf_body = csilk_json_object();
    csilk_json_add_string(ssrf_body, "id", "openai");
    csilk_json_add_string(ssrf_body, "base_url", "http://169.254.169.254/v1");
    assert(ai_usecase_test_connection(ssrf_body, &resp, &aires) != 0 && aires.code == 1002);
    assert(ai_usecase_fetch_models(ssrf_body, &resp, &aires) != 0 && aires.code == 1002);
    csilk_json_free(ssrf_body);

    static const mock_http_reply_t kReplies[] = {
        {"HTTP/1.1 200 OK",                    "{\"message\":{\"content\":\"pong\"}}"},
        {"HTTP/1.1 401 Unauthorized",          "{\"error\":\"401 Unauthorized\"}"    },
        {"HTTP/1.1 429 Too Many Requests",     "{\"error\":\"429 rate limit\"}"      },
        {"HTTP/1.1 500 Internal Server Error", "{\"error\":\"500 upstream\"}"        },
        {"HTTP/1.1 200 OK",
         "{\"data\":[{\"id\":\"llama3\"}],\"models\":[{\"name\":\"qwen2.5\"}]}"      },
    };
    mock_http_server_t srv = {
        .listen_fd = -1,
        .replies = kReplies,
        .count = sizeof(kReplies) / sizeof(kReplies[0]),
        .active_idx = 0,
        .stop = 0,
    };
    pthread_t tid;
    int       port = 0;
    assert(start_mock_http_server(&srv, &tid, &port) == 0 && port > 0);

    char base_url[128];
    snprintf(base_url, sizeof(base_url), "http://127.0.0.1:%d", port);

    csilk_json_t* body = csilk_json_object();
    csilk_json_add_string(body, "id", "ollama");
    csilk_json_add_string(body, "base_url", base_url);
    csilk_json_add_string(body, "model", "llama3");
    csilk_json_add_string(body, "api_key", "local-test-key");

    /* 1. 200 OK */
    atomic_store(&srv.active_idx, 0);
    assert(ai_usecase_test_connection(body, &resp, &aires) == 0 && resp != NULL);
    assert(db_get_bool(resp, "success") == 1);
    csilk_json_free(resp);

    /* 2. 401 / 429 / 500 error formatting paths */
    for (int i = 0; i < 3; i++) {
        atomic_store(&srv.active_idx, (size_t)(i + 1));
        resp = NULL;
        assert(ai_usecase_test_connection(body, &resp, &aires) == 0 && resp != NULL);
        assert(db_get_bool(resp, "success") == 0);
        const char* msg = csilk_json_get_string(resp, "message");
        assert(msg != NULL && msg[0] != '\0');
        csilk_json_free(resp);
    }

    /* 3. fetch_models */
    atomic_store(&srv.active_idx, 4);
    resp = NULL;
    assert(ai_usecase_fetch_models(body, &resp, &aires) == 0 && resp != NULL);
    const csilk_json_t* models = csilk_json_get(resp, "models");
    assert(models && csilk_json_is_array(models) && csilk_json_array_size(models) == 2);
    csilk_json_free(resp);

    csilk_json_free(body);
    atomic_store(&srv.stop, 1);
    pthread_join(tid, NULL);
    close(srv.listen_fd);
    ai_config_provider_shutdown();
}

static void
test_receipt_and_ai_repo_queries(
    csilk_db_pool_t* pool, int64_t uid, int64_t ledger_id, int64_t acc_id, int64_t cat_id)
{
    bool dedup = false;
    assert(receipt_usecase_scan_submit(NULL, uid, "https://example.com/a.png", NULL, NULL, &dedup) <
           0);
    assert(receipt_usecase_scan_submit(pool, 0, "https://example.com/a.png", NULL, NULL, &dedup) <
           0);
    assert(receipt_usecase_scan_submit_ledger(pool, uid, ledger_id, "", NULL, NULL, &dedup) < 0);

    /* Seed exchange rate row and test direct + inverse lookup */
    assert(csilk_db_exec_param(
               pool,
               "DELETE FROM exchange_rates",
               (const char*[]){NULL}) >= 0);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO exchange_rates (base_currency, target_currency, rate, manual) "
               "VALUES ('USD', 'CNY', 7.25, 1)",
               (const char*[]){NULL}) >= 0);
    double r = 0.0;
    assert(mf_ai_repo_exchange_rate_lookup(pool, "USD", "CNY", &r) && fabs(r - 7.25) < 1e-6);
    assert(mf_ai_repo_exchange_rate_lookup(pool, "CNY", "USD", &r) &&
           fabs(r - (1.0 / 7.25)) < 1e-6);
    assert(!mf_ai_repo_exchange_rate_lookup(pool, "JPY", "GBP", &r));

    /* Seed ai_news_reports and query by date & recent days */
    char uid_s[32], lid_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)uid);
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    assert(csilk_db_exec_param(pool,
                               "INSERT INTO ai_news_reports "
                               "(user_id, ledger_id, report_date, title, analysis, status) "
                               "VALUES (?, ?, '2026-12-01', 'Pulse', 'Bullish', 'done')",
                               (const char*[]){uid_s, lid_s, NULL}) >= 0);

    csilk_json_t* news_by_date =
        mf_ai_repo_news_reports_query(pool, uid, ledger_id, "2026-12-01", 1);
    assert(news_by_date && csilk_json_array_size(news_by_date) == 1);
    csilk_json_free(news_by_date);

    csilk_json_t* news_recent = mf_ai_repo_news_reports_query(pool, uid, ledger_id, NULL, 5);
    assert(news_recent && csilk_json_array_size(news_recent) == 1);
    csilk_json_free(news_recent);

    /* Seed asset + daily_expenses and query monthly cashflow trend (ledger=0 and ledger>0) */
    int64_t asset_id = asset_insert_str(
        pool, uid, cat_id, acc_id, "Cash", "", "1000.00", "CNY", "", "0", "0", "1", "", "", "fifo");
    assert(asset_id > 0);
    char aid_s[32], cid_s[32];
    snprintf(aid_s, sizeof(aid_s), "%lld", (long long)asset_id);
    snprintf(cid_s, sizeof(cid_s), "%lld", (long long)cat_id);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO daily_expenses "
               "(user_id, ledger_id, category_id, asset_id, expense_type, amount, currency, "
               "expense_date) VALUES (?, ?, ?, ?, 'expense', 88.5, 'CNY', '2026-12-01')",
               (const char*[]){uid_s, lid_s, cid_s, aid_s, NULL}) >= 0);

    csilk_json_t* trend_personal = mf_ai_repo_monthly_cashflow_trend(pool, uid, 0, 6);
    assert(trend_personal && csilk_json_array_size(trend_personal) == 1);
    csilk_json_free(trend_personal);

    csilk_json_t* trend_ledger = mf_ai_repo_monthly_cashflow_trend(pool, uid, ledger_id, 6);
    assert(trend_ledger && csilk_json_array_size(trend_ledger) == 1);
    csilk_json_free(trend_ledger);
}

int
main(void)
{
    printf("=== Starting Budget, Permission, AI Probe & Receipt Usecase Tests ===\n");
    csilk_db_pool_t* pool = setup_test_db();

    int64_t uid_owner = 0, uid_viewer = 0, uid_outsider = 0;
    assert(mf_auth_repo_create(pool, "bp_owner", "hash_owner_123456", &uid_owner) == 0);
    assert(mf_auth_repo_create(pool, "bp_viewer", "hash_viewer_123456", &uid_viewer) == 0);
    assert(mf_auth_repo_create(pool, "bp_outsider", "hash_outsider_1234", &uid_outsider) == 0);

    ledger_usecase_result_t lres = {0};
    create_ledger_cmd_t     lcmd = {
            .user_id = uid_owner,
            .name = "BP Shared Ledger",
            .currency = "CNY",
    };
    int64_t lid = ledger_usecase_create(pool, &lcmd, &lres);
    assert(lid > 0);

    add_member_cmd_t mcmd = {
        .ledger_id = lid,
        .user_id = uid_owner,
        .username = "bp_viewer",
        .role = "viewer",
    };
    assert(ledger_usecase_add_member(pool, &mcmd, &lres) == 0);

    int64_t acc_id =
        account_insert(pool, uid_owner, lid, "BP Bank", "bank_card", "6222", "CNY", "", "", 0);
    assert(acc_id > 0);

    int64_t cat_id =
        mf_category_repo_find_or_create(pool, uid_owner, lid, "BP Dining", 0, "expense", "", "", 1);
    assert(cat_id > 0);

    test_budget_and_permissions(pool, uid_owner, uid_viewer, uid_outsider, lid, acc_id, cat_id);
    printf("  [OK] budget & account permission usecases verified\n");

    test_ai_probe_usecases(pool);
    printf("  [OK] AI probe connection & model fetch usecases verified\n");

    test_receipt_and_ai_repo_queries(pool, uid_owner, lid, acc_id, cat_id);
    printf("  [OK] receipt validation & AI repo queries verified\n");

    cleanup_db_files();
    printf("=== All Budget, Permission, AI Probe & Receipt Tests Passed ===\n");
    return 0;
}
