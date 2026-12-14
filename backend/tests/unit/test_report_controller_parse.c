#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/transaction/usecases.h"
#include "common/db.h"
#include "common/jwt.h"
#include "common/ledger_utils.h"
#include "config/secret.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "interfaces/http/controllers/report_controller.h"
#include "test_db_setup.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_report_ctrl_parse.db";
static int64_t     g_test_user_id = 0;

typedef struct {
    csilk_app_t*    app;
    csilk_server_t* srv;
    int             port;
    pthread_t       thread;
    atomic_int      exited;
} report_test_server_t;

static int
pick_loopback_port(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    assert(s >= 0);
    int opt = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family      = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_ANY);
    sin.sin_port        = 0;
    assert(bind(s, (struct sockaddr*)&sin, sizeof(sin)) == 0);
    socklen_t len = sizeof(sin);
    assert(getsockname(s, (struct sockaddr*)&sin, &len) == 0);
    int port = ntohs(sin.sin_port);
    close(s);
    assert(port > 0);
    return port;
}

static int
connect_loopback(int port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        return -1;
    }
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family      = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port        = htons((uint16_t)port);
    if (connect(s, (struct sockaddr*)&sin, sizeof(sin)) != 0) {
        close(s);
        return -1;
    }
    return s;
}

static int
send_all_bytes(int fd, const char* buf, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static ssize_t
read_until_eof(int fd, char* buf, size_t cap)
{
    size_t total = 0;
    while (total < cap - 1) {
        ssize_t n = recv(fd, buf + total, cap - 1 - total, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    buf[total] = '\0';
    return (ssize_t)total;
}

static void*
server_thread(void* arg)
{
    report_test_server_t* s = (report_test_server_t*)arg;
    (void)csilk_app_run(s->app, s->port);
    atomic_store_explicit(&s->exited, 1, memory_order_release);
    return NULL;
}

static void
inject_test_jwt_middleware(csilk_ctx_t* c)
{
    if (g_test_user_id > 0) {
        csilk_json_t* payload = csilk_json_object();
        csilk_json_add_int(payload, "sub", g_test_user_id);
        csilk_ctx_set_ex(c, "jwt_payload", payload, (void (*)(void*))csilk_json_free);
    }
    csilk_next(c);
}

static csilk_json_t*
http_get_json(int port, const char* path_and_query)
{
    char req[1024];
    int  req_len = snprintf(req,
                            sizeof(req),
                            "GET %s HTTP/1.1\r\n"
                            "Host: localhost\r\n"
                            "Connection: close\r\n"
                            "\r\n",
                            path_and_query);
    assert(req_len > 0 && (size_t)req_len < sizeof(req));

    int fd = connect_loopback(port);
    assert(fd >= 0);
    assert(send_all_bytes(fd, req, (size_t)req_len) == 0);

    char    resp_buf[65536];
    ssize_t n = read_until_eof(fd, resp_buf, sizeof(resp_buf));
    close(fd);
    assert(n > 0);

    const char* hdr_end = strstr(resp_buf, "\r\n\r\n");
    assert(hdr_end != NULL);
    csilk_json_t* parsed = csilk_json_parse(hdr_end + 4);
    assert(parsed != NULL);
    assert(db_get_int(parsed, "code") == 0);
    return parsed;
}

static int
date_span_days(const char* start_ymd, const char* end_ymd)
{
    struct tm tm_s = {0};
    struct tm tm_e = {0};
    int       ys = 0, ms = 0, ds = 0;
    int       ye = 0, me = 0, de = 0;
    assert(sscanf(start_ymd, "%d-%d-%d", &ys, &ms, &ds) == 3);
    assert(sscanf(end_ymd, "%d-%d-%d", &ye, &me, &de) == 3);
    tm_s.tm_year  = ys - 1900;
    tm_s.tm_mon   = ms - 1;
    tm_s.tm_mday  = ds;
    tm_s.tm_hour  = 12;
    tm_e.tm_year  = ye - 1900;
    tm_e.tm_mon   = me - 1;
    tm_e.tm_mday  = de;
    tm_e.tm_hour  = 12;
    time_t ts     = mktime(&tm_s);
    time_t te     = mktime(&tm_e);
    double diff   = difftime(te, ts);
    return (int)llround(diff / 86400.0) + 1;
}

static void
seed_asset_px(csilk_db_pool_t* pool, int64_t asset_id, const char* date_str, double px)
{
    char aid_s[32], px_s[32];
    snprintf(aid_s, sizeof(aid_s), "%lld", (long long)asset_id);
    snprintf(px_s, sizeof(px_s), "%.4f", px);
    int rc = csilk_db_exec_param(
        pool,
        "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, "
        "is_estimated, price_source) VALUES (?, ?, ?, 0, 'CNY', 0, 'unit_test')",
        (const char*[]){aid_s, date_str, px_s, NULL});
    assert(rc >= 0);
}

static void
ymd_days_ago(int days_ago, char out[16])
{
    time_t    now = time(NULL);
    struct tm tm_d;
    localtime_r(&now, &tm_d);
    tm_d.tm_mday -= days_ago;
    mktime(&tm_d);
    strftime(out, 16, "%Y-%m-%d", &tm_d);
}

int
main(void)
{
    signal(SIGPIPE, SIG_IGN);
    printf("=== Running Unit Test: Report Controller Query Parsing ===\n");

    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = mf_test_db_setup(TEST_DB_PATH);

    int64_t uid = 0;
    assert(mf_auth_repo_create(pool, "rep_parse_user", "hash_pw_123456", &uid) == 0 && uid > 0);
    g_test_user_id = uid;

    int64_t lid = ledger_get_default(pool, uid);
    assert(lid > 0);
    account_usecase_seed_default(pool, uid, lid);
    int64_t acc_id = account_find_default(pool, uid, lid);
    assert(acc_id > 0);

    category_usecase_result_t cres     = {0};
    int64_t                   cash_cat = 0, stock_cat = 0;
    create_category_cmd_t     c1 = {.user_id    = uid,
                                    .ledger_id  = lid,
                                    .name       = "Cash",
                                    .type       = "asset",
                                    .asset_type = "cash",
                                    .currency   = "CNY"};
    assert(category_usecase_create(pool, &c1, &cash_cat, &cres) == 0);
    create_category_cmd_t c2 = {.user_id    = uid,
                                .ledger_id  = lid,
                                .name       = "Stock",
                                .type       = "asset",
                                .asset_type = "stock",
                                .currency   = "CNY"};
    assert(category_usecase_create(pool, &c2, &stock_cat, &cres) == 0);

    asset_usecase_result_t ares   = {0};
    create_asset_cmd_t     a_cash = {.user_id           = uid,
                                     .ledger_id         = lid,
                                     .account_id        = acc_id,
                                     .category_id       = cash_cat,
                                     .name              = "Wallet",
                                     .current_value_str = "50000.00",
                                     .currency          = "CNY"};
    assert(asset_usecase_create(pool, &a_cash, &ares) == 0);
    int64_t cash_id = ares.id;

    create_asset_cmd_t a_stk = {.user_id           = uid,
                                .ledger_id         = lid,
                                .account_id        = acc_id,
                                .category_id       = stock_cat,
                                .name              = "TestStock",
                                .current_value_str = "0",
                                .currency          = "CNY",
                                .cost_method       = "weighted_average"};
    assert(asset_usecase_create(pool, &a_stk, &ares) == 0);
    int64_t stock_id = ares.id;

    char d_start[16], d_mid[16], d_end[16], tx_date[32];
    ymd_days_ago(20, d_start);
    ymd_days_ago(10, d_mid);
    ymd_days_ago(1, d_end);
    snprintf(tx_date, sizeof(tx_date), "%s 10:00:00", d_start);

    tx_usecase_result_t tres = {0};
    create_tx_cmd_t     buy  = {.user_id         = uid,
                                .ledger_id       = lid,
                                .asset_id        = stock_id,
                                .linked_asset_id = cash_id,
                                .type            = "buy",
                                .amount_str      = "10000.00",
                                .price_str       = "100.00",
                                .quantity_str    = "100",
                                .fee_str         = "0",
                                .currency        = "CNY",
                                .date            = tx_date};
    assert(tx_usecase_create(pool, &buy, &tres) == 0);
    seed_asset_px(pool, stock_id, d_start, 100.0);
    seed_asset_px(pool, stock_id, d_mid, 108.0);
    seed_asset_px(pool, stock_id, d_end, 115.0);

    report_test_server_t s;
    bool                 started = false;
    for (int attempt = 0; attempt < 5 && !started; attempt++) {
        memset(&s, 0, sizeof(s));
        atomic_init(&s.exited, 0);
        s.port = pick_loopback_port();
        s.app  = csilk_app_new(NULL);
        assert(s.app != NULL);

        csilk_config_t* cfg = csilk_app_config(s.app);
        assert(cfg != NULL);
        csilk_server_config_t scfg = cfg->server;
        scfg.worker_threads        = 1;
        scfg.idle_timeout_ms       = 5000;
        csilk_app_set_server_config(s.app, scfg);
        free(cfg);

        csilk_app_use(s.app, inject_test_jwt_middleware);
        register_report_routes(s.app);
        s.srv = csilk_app_server(s.app);
        assert(s.srv != NULL);
        assert(pthread_create(&s.thread, NULL, server_thread, &s) == 0);

        for (int i = 0; i < 100; i++) {
            if (atomic_load_explicit(&s.exited, memory_order_acquire) != 0) {
                break;
            }
            int fd = connect_loopback(s.port);
            if (fd >= 0) {
                close(fd);
                if (atomic_load_explicit(&s.exited, memory_order_acquire) == 0) {
                    started = true;
                    break;
                }
            }
            struct timespec ts = {0, 10000000L};
            nanosleep(&ts, NULL);
        }
        if (!started) {
            csilk_server_stop(s.srv);
            pthread_join(s.thread, NULL);
            csilk_app_free(s.app);
        }
    }
    assert(started);

    /* 1. Rebalance: drift_threshold_pct [0, 100] (def 5.0), additional_cash [0, 1e12] (def 0.0) */
    {
        csilk_json_t* r = http_get_json(
            s.port, "/api/reports/portfolio/rebalance?drift_threshold_pct=12.5&additional_cash=5000");
        csilk_json_t* sum = csilk_json_get_object(csilk_json_get_object(r, "data"), "summary");
        assert(fabs(db_get_num(sum, "drift_threshold_pct") - 12.5) < 1e-6);
        assert(fabs(db_get_num(sum, "additional_cash") - 5000.0) < 1e-6);
        csilk_json_free(r);
    }
    {
        csilk_json_t* r = http_get_json(
            s.port,
            "/api/reports/portfolio/rebalance?drift_threshold_pct=0&additional_cash=100000000");
        csilk_json_t* sum = csilk_json_get_object(csilk_json_get_object(r, "data"), "summary");
        assert(fabs(db_get_num(sum, "drift_threshold_pct") - 0.0) < 1e-6);
        assert(fabs(db_get_num(sum, "additional_cash") - 100000000.0) < 1e-6);
        csilk_json_free(r);
    }
    {
        csilk_json_t* r = http_get_json(
            s.port, "/api/reports/portfolio/rebalance?drift_threshold_pct=7.5%20&additional_cash=250%20");
        csilk_json_t* sum = csilk_json_get_object(csilk_json_get_object(r, "data"), "summary");
        assert(fabs(db_get_num(sum, "drift_threshold_pct") - 7.5) < 1e-6);
        assert(fabs(db_get_num(sum, "additional_cash") - 250.0) < 1e-6);
        csilk_json_free(r);
    }

    const char* bad_rebalance_urls[] = {
        "/api/reports/portfolio/rebalance",
        "/api/reports/portfolio/rebalance?drift_threshold_pct=abc&additional_cash=xyz",
        "/api/reports/portfolio/rebalance?drift_threshold_pct=12abc&additional_cash=100px",
        "/api/reports/portfolio/rebalance?drift_threshold_pct=NaN&additional_cash=Inf",
        "/api/reports/portfolio/rebalance?drift_threshold_pct=-inf&additional_cash=-nan",
        "/api/reports/portfolio/rebalance?drift_threshold_pct=-1&additional_cash=-100",
        "/api/reports/portfolio/rebalance?drift_threshold_pct=100.1&additional_cash=1e15",
        "/api/reports/portfolio/rebalance?drift_threshold_pct=1e500&additional_cash=1e-500",
    };
    for (size_t i = 0; i < sizeof(bad_rebalance_urls) / sizeof(bad_rebalance_urls[0]); i++) {
        csilk_json_t* r   = http_get_json(s.port, bad_rebalance_urls[i]);
        csilk_json_t* sum = csilk_json_get_object(csilk_json_get_object(r, "data"), "summary");
        assert(fabs(db_get_num(sum, "drift_threshold_pct") - 5.0) < 1e-6);
        assert(fabs(db_get_num(sum, "additional_cash") - 0.0) < 1e-6);
        csilk_json_free(r);
    }

    /* 2. Daily PnL: days [1, 365] (def 30) */
    {
        csilk_json_t* r = http_get_json(s.port, "/api/reports/holdings/daily-pnl?days=1");
        csilk_json_t* d = csilk_json_get_object(r, "data");
        assert(date_span_days(csilk_json_get_string(d, "start_date"),
                              csilk_json_get_string(d, "end_date")) == 1);
        csilk_json_free(r);
    }
    {
        csilk_json_t* r = http_get_json(s.port, "/api/reports/holdings/daily-pnl?days=7");
        csilk_json_t* d = csilk_json_get_object(r, "data");
        assert(date_span_days(csilk_json_get_string(d, "start_date"),
                              csilk_json_get_string(d, "end_date")) == 7);
        csilk_json_free(r);
    }
    {
        csilk_json_t* r = http_get_json(s.port, "/api/reports/holdings/daily-pnl?days=365");
        csilk_json_t* d = csilk_json_get_object(r, "data");
        assert(date_span_days(csilk_json_get_string(d, "start_date"),
                              csilk_json_get_string(d, "end_date")) == 365);
        csilk_json_free(r);
    }

    const char* bad_days_urls[] = {
        "/api/reports/holdings/daily-pnl",
        "/api/reports/holdings/daily-pnl?days=",
        "/api/reports/holdings/daily-pnl?days=0",
        "/api/reports/holdings/daily-pnl?days=-5",
        "/api/reports/holdings/daily-pnl?days=366",
        "/api/reports/holdings/daily-pnl?days=abc",
        "/api/reports/holdings/daily-pnl?days=10abc",
        "/api/reports/holdings/daily-pnl?days=NaN",
        "/api/reports/holdings/daily-pnl?days=99999999999999999999999",
    };
    for (size_t i = 0; i < sizeof(bad_days_urls) / sizeof(bad_days_urls[0]); i++) {
        csilk_json_t* r = http_get_json(s.port, bad_days_urls[i]);
        csilk_json_t* d = csilk_json_get_object(r, "data");
        assert(date_span_days(csilk_json_get_string(d, "start_date"),
                              csilk_json_get_string(d, "end_date")) == 30);
        csilk_json_free(r);
    }

    /* 3. Analytics: risk_free_rate [0.0, 1.0] (def 0.02) */
    double default_sharpe = 0.0;
    {
        csilk_json_t* r = http_get_json(
            s.port, "/api/reports/portfolio/analytics?period=30d&benchmark=none");
        csilk_json_t* m = csilk_json_get_object(csilk_json_get_object(r, "data"), "metrics");
        default_sharpe  = db_get_num(m, "sharpe_ratio");
        assert(isfinite(default_sharpe));
        csilk_json_free(r);
    }
    {
        csilk_json_t* r = http_get_json(
            s.port, "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=0.5");
        csilk_json_t* m      = csilk_json_get_object(csilk_json_get_object(r, "data"), "metrics");
        double        sharpe = db_get_num(m, "sharpe_ratio");
        assert(isfinite(sharpe));
        assert(sharpe < default_sharpe - 0.1);
        csilk_json_free(r);
    }

    const char* bad_rf_urls[] = {
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=abc",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=0.05abc",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=NaN",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=Inf",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=-inf",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=-0.05",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=1.01",
        "/api/reports/portfolio/analytics?period=30d&benchmark=none&risk_free_rate=1e500",
    };
    for (size_t i = 0; i < sizeof(bad_rf_urls) / sizeof(bad_rf_urls[0]); i++) {
        csilk_json_t* r = http_get_json(s.port, bad_rf_urls[i]);
        csilk_json_t* m = csilk_json_get_object(csilk_json_get_object(r, "data"), "metrics");
        assert(fabs(db_get_num(m, "sharpe_ratio") - default_sharpe) < 1e-6);
        csilk_json_free(r);
    }

    csilk_server_stop(s.srv);
    pthread_join(s.thread, NULL);
    csilk_app_free(s.app);
    unlink(TEST_DB_PATH);
    printf("All report controller query parsing tests passed.\n");
    return 0;
}
