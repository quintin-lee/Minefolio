#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "csilk/csilk.h"
#include "csilk/app/app.h"
#include "common/db.h"
#include "common/jwt.h"
#include "common/ledger_utils.h"
#include "common/response.h"
#include "config/secret.h"
#include "domain/auth/repository.h"
#include "interfaces/http/controllers/ai_news_controller.h"
#include "infrastructure/repositories/ai_trace_repo_impl.h"
#include "application/ai/config_provider.h"
#include "common/ai_trace.h"
#include "middlewares/jwt_middleware.h"
#include "services/ai/ai_news_service.h"
#include "services/ai/ai_news_service_internal.h"

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_news_privacy.db";

#include "test_ai_news_privacy_internal.h"

int main(void) {
    printf("Running test_ai_news_privacy...\n");

    /* 1. 测试正常多资产的脱敏与比例计算 */
    csilk_json_t* assets = csilk_json_array();
    
    csilk_json_t* a1 = csilk_json_object();
    csilk_json_add_string(a1, "asset_name", "贵州茅台");
    csilk_json_add_string(a1, "asset_type", "stock");
    csilk_json_add_string(a1, "current_value", "60000.00");
    csilk_json_add_string(a1, "cost_basis", "50000.00");
    csilk_json_add_string(a1, "quantity", "30");
    csilk_json_array_append(assets, a1);

    csilk_json_t* a2 = csilk_json_object();
    csilk_json_add_string(a2, "asset_name", "纳指ETF");
    csilk_json_add_string(a2, "asset_type", "fund");
    csilk_json_add_string(a2, "current_value", "40000.00");
    csilk_json_add_string(a2, "cost_basis", "38000.00");
    csilk_json_add_string(a2, "quantity", "20000");
    csilk_json_array_append(assets, a2);

    csilk_json_t* masked = NULL;
    double total_val = 0.0;
    int rc = ai_news_mask_portfolio(assets, &masked, &total_val);
    assert(rc == 0);
    assert(masked != NULL);
    assert(csilk_json_array_size(masked) == 2);
    assert(total_val == 100000.0);

    /* 验证第一项 */
    csilk_json_t* m1 = csilk_json_array_get(masked, 0);
    const char* n1 = csilk_json_get_string(m1, "name");
    const char* c1 = csilk_json_get_string(m1, "category");
    const char* w1 = csilk_json_get_string(m1, "weight");
    assert(strcmp(n1, "贵州茅台") == 0);
    assert(strcmp(c1, "stock") == 0);
    assert(strcmp(w1, "60.0%") == 0);
    /* 关键安全断言：绝对不能泄露金额与数量 */
    assert(csilk_json_get(m1, "current_value") == NULL);
    assert(csilk_json_get(m1, "cost_basis") == NULL);
    assert(csilk_json_get(m1, "quantity") == NULL);

    /* 验证第二项 */
    csilk_json_t* m2 = csilk_json_array_get(masked, 1);
    const char* n2 = csilk_json_get_string(m2, "name");
    const char* c2 = csilk_json_get_string(m2, "category");
    const char* w2 = csilk_json_get_string(m2, "weight");
    assert(strcmp(n2, "纳指ETF") == 0);
    assert(strcmp(c2, "fund") == 0);
    assert(strcmp(w2, "40.0%") == 0);
    assert(csilk_json_get(m2, "current_value") == NULL);

    csilk_json_free(assets);
    csilk_json_free(masked);

    /* 2. 测试单资产场景 (占比 100.0%) */
    csilk_json_t* single_arr = csilk_json_array();
    csilk_json_t* sa = csilk_json_object();
    csilk_json_add_string(sa, "asset_name", "比特币");
    csilk_json_add_string(sa, "asset_type", "crypto");
    csilk_json_add_string(sa, "current_value", "12345.67");
    csilk_json_array_append(single_arr, sa);

    masked = NULL;
    rc = ai_news_mask_portfolio(single_arr, &masked, &total_val);
    assert(rc == 0);
    assert(masked != NULL);
    assert(csilk_json_array_size(masked) == 1);
    csilk_json_t* sm = csilk_json_array_get(masked, 0);
    assert(strcmp(csilk_json_get_string(sm, "weight"), "100.0%") == 0);
    csilk_json_free(single_arr);
    csilk_json_free(masked);

    /* 3. 测试空持仓场景 */
    csilk_json_t* empty_arr = csilk_json_array();
    masked = NULL;
    rc = ai_news_mask_portfolio(empty_arr, &masked, &total_val);
    assert(rc == 0);
    assert(masked != NULL);
    assert(csilk_json_array_size(masked) == 0);
    assert(total_val == 0.0);
    csilk_json_free(empty_arr);
    csilk_json_free(masked);

    /* 4. 测试零市值场景 (防止除以零) */
    csilk_json_t* zero_arr = csilk_json_array();
    csilk_json_t* za = csilk_json_object();
    csilk_json_add_string(za, "asset_name", "已清仓股票");
    csilk_json_add_string(za, "asset_type", "stock");
    csilk_json_add_string(za, "current_value", "0.00");
    csilk_json_array_append(zero_arr, za);

    masked = NULL;
    rc = ai_news_mask_portfolio(zero_arr, &masked, &total_val);
    assert(rc == 0);
    assert(masked != NULL);
    assert(csilk_json_array_size(masked) == 1);
    csilk_json_t* zm = csilk_json_array_get(masked, 0);
    assert(strcmp(csilk_json_get_string(zm, "weight"), "0.0%") == 0);
    csilk_json_free(zero_arr);
    csilk_json_free(masked);

    /* 5. 回归：ai_news_get_by_date_ledger + csilk_json_copy + api_ai_news_get_date 无 double-free */
    csilk_db_pool_t* pool = setup_test_db();
    int64_t          uid = 0;
    assert(mf_auth_repo_create(pool, "news_tester", "hash_pw_123456", &uid) == 0 && uid > 0);
    char uid_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)uid);
    int64_t lid = ledger_get_default(pool, uid);
    assert(lid > 0);
    char lid_s[32];
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)lid);

    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ai_news_reports (user_id, ledger_id, report_date, title, summary, "
               "status) VALUES (?, ?, '2026-11-27', '每日财经简报', '市场平稳', 'done')",
               (const char*[]){uid_s, lid_s, NULL}) == 0);

    /* 5a. Service + deep-copy ownership transfer check */
    csilk_json_t* result = ai_news_get_by_date_ledger(pool, uid, lid, "2026-11-27");
    assert(result != NULL && csilk_json_array_size(result) == 1);
    csilk_json_t* copy = csilk_json_copy(csilk_json_array_get(result, 0));
    csilk_json_free(result);
    assert(copy != NULL);
    assert(strcmp(csilk_json_get_string(copy, "title"), "每日财经简报") == 0);
    respond_ok(NULL, copy);

    /* 5b. Direct controller path: GET /api/ai/news/:date & DELETE /api/ai/news/:id */
    csilk_json_t* rpt_rows = csilk_db_query_param_json(
        pool,
        "SELECT id FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date='2026-11-27'",
        (const char*[]){uid_s, lid_s, NULL});
    assert(rpt_rows && csilk_json_array_size(rpt_rows) == 1);
    int64_t rpt_id = db_get_int(csilk_json_array_get(rpt_rows, 0), "id");
    csilk_json_free(rpt_rows);
    assert(rpt_id > 0);

    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledgers (owner_id, name, currency, is_default) "
               "VALUES (?, '第二账本', 'CNY', 0)",
               (const char*[]){uid_s, NULL}) == 0);
    csilk_json_t* lid2_rows = csilk_db_query_param_json(
        pool,
        "SELECT id FROM ledgers WHERE owner_id=? AND is_default=0 ORDER BY id DESC LIMIT 1",
        (const char*[]){uid_s, NULL});
    assert(lid2_rows && csilk_json_array_size(lid2_rows) == 1);
    int64_t lid2 = db_get_int(csilk_json_array_get(lid2_rows, 0), "id");
    csilk_json_free(lid2_rows);
    char lid2_s[32];
    snprintf(lid2_s, sizeof(lid2_s), "%lld", (long long)lid2);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
               (const char*[]){lid2_s, uid_s, NULL}) == 0);

    int64_t uid_other = 0;
    assert(mf_auth_repo_create(pool, "news_other", "hash_pw_123456", &uid_other) == 0 &&
           uid_other > 0);
    char uid_other_s[32];
    snprintf(uid_other_s, sizeof(uid_other_s), "%lld", (long long)uid_other);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'viewer')",
               (const char*[]){lid_s, uid_other_s, NULL}) == 0);

    signal(SIGPIPE, SIG_IGN);
    csilk_json_t* urows = csilk_db_query_param_json(
        pool, "SELECT token_version FROM users WHERE id=?", (const char*[]){uid_s, NULL});
    assert(urows && csilk_json_array_size(urows) == 1);
    int tv = (int)db_get_int(csilk_json_array_get(urows, 0), "token_version");
    csilk_json_free(urows);

    csilk_json_t* orows = csilk_db_query_param_json(
        pool, "SELECT token_version FROM users WHERE id=?", (const char*[]){uid_other_s, NULL});
    assert(orows && csilk_json_array_size(orows) == 1);
    int otv = (int)db_get_int(csilk_json_array_get(orows, 0), "token_version");
    csilk_json_free(orows);

    char* jwt = jwt_generate_token(NULL, uid, tv);
    char* jwt_other = jwt_generate_token(NULL, uid_other, otv);
    assert(jwt != NULL && jwt_other != NULL);

    news_http_srv_t h;
    start_news_http_srv(&h);

    char req[1024];
    snprintf(req,
             sizeof(req),
             "GET /api/ai/news/2026-11-27 HTTP/1.1\r\n"
             "Host: localhost\r\n"
             "Authorization: Bearer %s\r\n"
             "Connection: close\r\n\r\n",
             jwt);
    char    resp[4096] = {0};
    ssize_t rlen = http_exchange(h.port, req, resp, sizeof(resp));
    assert(rlen > 0);
    assert(strstr(resp, "HTTP/1.1 200") != NULL);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "每日财经简报") != NULL);

    /* 非法 id -> 1002 */
    snprintf(req,
             sizeof(req),
             "DELETE /api/ai/news/abc HTTP/1.1\r\n"
             "Host: localhost\r\n"
             "Authorization: Bearer %s\r\n"
             "Connection: close\r\n\r\n",
             jwt);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":1002") != NULL);

    /* 不存在 id -> 1003 */
    snprintf(req,
             sizeof(req),
             "DELETE /api/ai/news/999999 HTTP/1.1\r\n"
             "Host: localhost\r\n"
             "Authorization: Bearer %s\r\n"
             "Connection: close\r\n\r\n",
             jwt);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":1003") != NULL);

    /* 只读成员(viewer)在 lid 下尝试删除 -> 1004 */
    snprintf(req,
             sizeof(req),
             "DELETE /api/ai/news/%lld HTTP/1.1\r\n"
             "Host: localhost\r\n"
             "Authorization: Bearer %s\r\n"
             "X-Ledger-Id: %lld\r\n"
             "Connection: close\r\n\r\n",
             (long long)rpt_id,
             jwt_other,
             (long long)lid);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":1004") != NULL);

    /* 跨账本删除(同一用户的另一个账本 lid2) -> 1003，原记录仍在 */
    snprintf(req,
             sizeof(req),
             "DELETE /api/ai/news/%lld HTTP/1.1\r\n"
             "Host: localhost\r\n"
             "Authorization: Bearer %s\r\n"
             "X-Ledger-Id: %lld\r\n"
             "Connection: close\r\n\r\n",
             (long long)rpt_id,
             jwt,
             (long long)lid2);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":1003") != NULL);

    /* 拥有者在正确账本删除 -> code:0 & deleted:true */
    snprintf(req,
             sizeof(req),
             "DELETE /api/ai/news/%lld HTTP/1.1\r\n"
             "Host: localhost\r\n"
             "Authorization: Bearer %s\r\n"
             "X-Ledger-Id: %lld\r\n"
             "Connection: close\r\n\r\n",
             (long long)rpt_id,
             jwt,
             (long long)lid);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "HTTP/1.1 200") != NULL);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "\"deleted\":true") != NULL);

    /* 删除后再 GET -> 1003 */
    snprintf(req,
             sizeof(req),
             "GET /api/ai/news/2026-11-27 HTTP/1.1\r\n"
             "Host: localhost\r\n"
             "Authorization: Bearer %s\r\n"
             "X-Ledger-Id: %lld\r\n"
             "Connection: close\r\n\r\n",
             jwt,
             (long long)lid);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":1003") != NULL);

    stop_news_http_srv(&h);
    free(jwt);
    free(jwt_other);

    /* 6. 回归：当 user_id=1 不存在时（如仅存在 id=42 的用户或空库），ai_traces 与每日摘要均不撞 FK */
    assert(csilk_db_exec(pool, "DELETE FROM ai_news_reports;") == 0);
    assert(csilk_db_exec(pool, "DELETE FROM ledger_members;") == 0);
    assert(csilk_db_exec(pool, "DELETE FROM ledgers;") == 0);
    assert(csilk_db_exec(pool, "DELETE FROM users;") == 0);
    assert(csilk_db_exec(pool, "PRAGMA foreign_keys = ON;") == 0);

    assert(csilk_db_exec(
               pool,
               "INSERT INTO users (id, username, password, role) "
               "VALUES (42, 'user42', 'hash_pw_123456', 'admin');") == 0);

    /* 6a. user_id=1 不存在 -> mf_ai_trace_save 安全跳过，返回 0 */
    {
        ai_trace_t t_missing;
        ai_trace_init(&t_missing, 1, 0);
        assert(mf_ai_trace_save(pool, &t_missing) == 0);
        assert(t_missing.id == 0);
        ai_trace_free(&t_missing);
    }

    /* 6b. user_id=42 存在且 session_id=0 -> 写为 NULL 不撞 session FK，且重复保存幂等 */
    {
        ai_trace_t t_ok;
        ai_trace_init(&t_ok, 42, 0);
        ai_trace_set_provider(&t_ok, "openai", "gpt-4o-mini");
        int64_t tid = mf_ai_trace_save(pool, &t_ok);
        assert(tid > 0 && t_ok.id == tid);

        char tid_s[32];
        snprintf(tid_s, sizeof(tid_s), "%lld", (long long)tid);
        csilk_json_t* chk = csilk_db_query_param_json(
            pool,
            "SELECT CASE WHEN session_id IS NULL THEN 1 ELSE 0 END AS is_null, provider, model "
            "FROM ai_traces WHERE id=?",
            (const char*[]){tid_s, NULL});
        assert(chk && csilk_json_array_size(chk) == 1);
        const csilk_json_t* crow = csilk_json_array_get(chk, 0);
        assert(db_get_int(crow, "is_null") == 1);
        assert(strcmp(csilk_json_get_string(crow, "provider"), "openai") == 0);
        assert(strcmp(csilk_json_get_string(crow, "model"), "gpt-4o-mini") == 0);
        csilk_json_free(chk);

        /* 幂等二次保存 */
        assert(mf_ai_trace_save(pool, &t_ok) == tid);
        csilk_json_t* cnt_rows =
            csilk_db_query_json(pool, "SELECT COUNT(*) AS cnt FROM ai_traces");
        assert(cnt_rows && csilk_json_array_size(cnt_rows) == 1);
        assert(db_get_int(csilk_json_array_get(cnt_rows, 0), "cnt") == 1);
        csilk_json_free(cnt_rows);
        ai_trace_free(&t_ok);
    }

    /* 6c. 仅存在 user_id=42 时生成全局大盘摘要不撞 user_id=1 FK */
    {
        csilk_json_t* d = ai_news_get_or_create_digest(pool, "2026-12-01", 1);
        assert(d != NULL);
        assert(strcmp(csilk_json_get_string(d, "digest_date"), "2026-12-01") == 0);
        csilk_json_free(d);

        csilk_json_t* u1_traces =
            csilk_db_query_json(pool, "SELECT COUNT(*) AS cnt FROM ai_traces WHERE user_id=1");
        assert(u1_traces && csilk_json_array_size(u1_traces) == 1);
        assert(db_get_int(csilk_json_array_get(u1_traces, 0), "cnt") == 0);
        csilk_json_free(u1_traces);
    }

    /* 6d. 空库（users 表为空）时生成全局大盘摘要安全降级，不报错 */
    {
        assert(csilk_db_exec(pool, "DELETE FROM ai_traces;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM users;") == 0);
        csilk_json_t* d = ai_news_get_or_create_digest(pool, "2026-12-02", 1);
        assert(d != NULL);
        assert(strcmp(csilk_json_get_string(d, "digest_date"), "2026-12-02") == 0);
        csilk_json_free(d);
    }

    /* 7. 每日自动生成：ai_news_scheduler_tick_ex 生成 Stage 1 摘要 + 所有有效投资账本 Stage 2 报告并幂等跳过 */
    {
        assert(csilk_db_exec(pool, "DELETE FROM ai_news_reports;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM market_news_digests;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM assets;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM categories;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM ledger_members;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM ledgers;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM ai_traces;") == 0);
        assert(csilk_db_exec(pool, "DELETE FROM users;") == 0);

        int64_t uid_a = 0, uid_b = 0, uid_c = 0;
        assert(mf_auth_repo_create(pool, "tick_alice", "hash_pw_123456", &uid_a) == 0 && uid_a > 0);
        assert(mf_auth_repo_create(pool, "tick_bob", "hash_pw_123456", &uid_b) == 0 && uid_b > 0);
        assert(mf_auth_repo_create(pool, "tick_charlie", "hash_pw_123456", &uid_c) == 0 && uid_c > 0);

        int64_t lid_a1 = ledger_get_default(pool, uid_a);
        int64_t lid_b1 = ledger_get_default(pool, uid_b);
        int64_t lid_c1 = ledger_get_default(pool, uid_c);
        assert(lid_a1 > 0 && lid_b1 > 0 && lid_c1 > 0);

        char ua_s[32], ub_s[32], uc_s[32], la1_s[32], lb1_s[32], lc1_s[32];
        snprintf(ua_s, sizeof(ua_s), "%lld", (long long)uid_a);
        snprintf(ub_s, sizeof(ub_s), "%lld", (long long)uid_b);
        snprintf(uc_s, sizeof(uc_s), "%lld", (long long)uid_c);
        snprintf(la1_s, sizeof(la1_s), "%lld", (long long)lid_a1);
        snprintf(lb1_s, sizeof(lb1_s), "%lld", (long long)lid_b1);
        snprintf(lc1_s, sizeof(lc1_s), "%lld", (long long)lid_c1);

        /* 禁用用户 C */
        assert(csilk_db_exec_param(
                   pool, "UPDATE users SET disabled=1 WHERE id=?", (const char*[]){uc_s, NULL}) == 0);

        /* Alice 的第二个账本 */
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO ledgers (owner_id, name, currency, is_default) "
                   "VALUES (?, 'Alice 基金账本', 'CNY', 0)",
                   (const char*[]){ua_s, NULL}) == 0);
        csilk_json_t* la2_rows = csilk_db_query_param_json(
            pool,
            "SELECT id FROM ledgers WHERE owner_id=? AND is_default=0 ORDER BY id DESC LIMIT 1",
            (const char*[]){ua_s, NULL});
        assert(la2_rows && csilk_json_array_size(la2_rows) == 1);
        int64_t lid_a2 = db_get_int(csilk_json_array_get(la2_rows, 0), "id");
        csilk_json_free(la2_rows);
        char la2_s[32];
        snprintf(la2_s, sizeof(la2_s), "%lld", (long long)lid_a2);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
                   (const char*[]){la2_s, ua_s, NULL}) == 0);

        /* 插入测试分类与资产：Alice(A1 股票, A2 基金), Bob(纯现金), Charlie(禁用+股票) */
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) "
                   "VALUES (?, ?, '测试股票', 'asset', 'stock')",
                   (const char*[]){ua_s, la1_s, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) "
                   "VALUES (?, ?, '测试基金', 'asset', 'fund')",
                   (const char*[]){ua_s, la2_s, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) "
                   "VALUES (?, ?, '测试现金', 'asset', 'cash')",
                   (const char*[]){ub_s, lb1_s, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) "
                   "VALUES (?, ?, '禁用用户股票', 'asset', 'stock')",
                   (const char*[]){uc_s, lc1_s, NULL}) == 0);

        csilk_json_t* c_a1 = csilk_db_query_param_json(
            pool, "SELECT id FROM categories WHERE user_id=? AND name='测试股票'", (const char*[]){ua_s, NULL});
        csilk_json_t* c_a2 = csilk_db_query_param_json(
            pool, "SELECT id FROM categories WHERE user_id=? AND name='测试基金'", (const char*[]){ua_s, NULL});
        csilk_json_t* c_b1 = csilk_db_query_param_json(
            pool, "SELECT id FROM categories WHERE user_id=? AND name='测试现金'", (const char*[]){ub_s, NULL});
        csilk_json_t* c_c1 = csilk_db_query_param_json(
            pool, "SELECT id FROM categories WHERE user_id=? AND name='禁用用户股票'", (const char*[]){uc_s, NULL});
        char ca1_s[32], ca2_s[32], cb1_s[32], cc1_s[32];
        snprintf(ca1_s, sizeof(ca1_s), "%lld", (long long)db_get_int(csilk_json_array_get(c_a1, 0), "id"));
        snprintf(ca2_s, sizeof(ca2_s), "%lld", (long long)db_get_int(csilk_json_array_get(c_a2, 0), "id"));
        snprintf(cb1_s, sizeof(cb1_s), "%lld", (long long)db_get_int(csilk_json_array_get(c_b1, 0), "id"));
        snprintf(cc1_s, sizeof(cc1_s), "%lld", (long long)db_get_int(csilk_json_array_get(c_c1, 0), "id"));
        csilk_json_free(c_a1);
        csilk_json_free(c_a2);
        csilk_json_free(c_b1);
        csilk_json_free(c_c1);

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO assets (user_id, ledger_id, category_id, name, current_value) "
                   "VALUES (?, ?, ?, '贵州茅台', 100000)",
                   (const char*[]){ua_s, la1_s, ca1_s, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO assets (user_id, ledger_id, category_id, name, current_value) "
                   "VALUES (?, ?, ?, '纳指ETF', 50000)",
                   (const char*[]){ua_s, la2_s, ca2_s, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO assets (user_id, ledger_id, category_id, name, current_value) "
                   "VALUES (?, ?, ?, '活期存款', 20000)",
                   (const char*[]){ub_s, lb1_s, cb1_s, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO assets (user_id, ledger_id, category_id, name, current_value) "
                   "VALUES (?, ?, ?, '中石油', 30000)",
                   (const char*[]){uc_s, lc1_s, cc1_s, NULL}) == 0);

        /* 启动本地 mock OpenAI server */
        int lfd = socket(AF_INET, SOCK_STREAM, 0);
        assert(lfd >= 0);
        int opt = 1;
        (void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        struct sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        assert(bind(lfd, (struct sockaddr*)&addr, sizeof(addr)) == 0);
        assert(listen(lfd, 8) == 0);
        socklen_t alen = sizeof(addr);
        assert(getsockname(lfd, (struct sockaddr*)&addr, &alen) == 0);
        unsigned short mport = ntohs(addr.sin_port);

        mock_news_openai_srv_t msrv = {.listen_fd = lfd};
        atomic_init(&msrv.stop, 0);
        atomic_init(&msrv.req_count, 0);
        atomic_init(&msrv.mode, 0);
        pthread_t mtid;
        assert(pthread_create(&mtid, NULL, mock_news_openai_thread, &msrv) == 0);

        char cfg_path[256];
        snprintf(cfg_path, sizeof(cfg_path), "/tmp/mf_test_news_ai_%d.json", (int)getpid());
        FILE* cf = fopen(cfg_path, "w");
        assert(cf != NULL);
        fprintf(cf,
                "{\"providers\":[{\"id\":\"openai\",\"name\":\"Mock OpenAI\","
                "\"api_key\":\"sk-test\",\"base_url\":\"http://127.0.0.1:%hu/v1\","
                "\"models\":[\"test-model\"]}],\"default_provider\":\"openai\","
                "\"default_model\":\"test-model\",\"context_size\":20,"
                "\"system_prompt\":\"test system prompt\"}",
                mport);
        fclose(cf);

        config_secret_set_test_override("AI_CONFIG", cfg_path);
        config_secret_set_test_override("MINEFOLIO_AI_ALLOW_LOCAL", "1");
        ai_config_provider_init(NULL);
        ai_news_reset_stop();

        /* 第一次每日 tick：Stage 1 (1次) + Stage 2 Alice A1 & A2 (2次) = 3 次 LLM 调用 */
        ai_news_tick_stats_t stats1 = {0};
        ai_news_scheduler_tick_ex(pool, &stats1);
        assert(stats1.generated == 2);
        assert(stats1.skipped == 0);
        assert(stats1.failed == 0);
        assert(atomic_load(&msrv.req_count) == 3);

        csilk_json_t* d_cnt =
            csilk_db_query_json(pool, "SELECT COUNT(*) AS cnt FROM market_news_digests");
        assert(d_cnt && db_get_int(csilk_json_array_get(d_cnt, 0), "cnt") == 1);
        csilk_json_free(d_cnt);

        /* 检查 Alice 两个账本均生成 done 报告且脱敏快照隔离 */
        int64_t rpt_a1_id = 0;
        {
            csilk_json_t* r1 = csilk_db_query_param_json(
                pool,
                "SELECT id, status, holdings_snapshot, analysis FROM ai_news_reports "
                "WHERE user_id=? AND ledger_id=?",
                (const char*[]){ua_s, la1_s, NULL});
            assert(r1 && csilk_json_array_size(r1) == 1);
            csilk_json_t* row1 = csilk_json_array_get(r1, 0);
            rpt_a1_id = db_get_int(row1, "id");
            assert(strcmp(csilk_json_get_string(row1, "status"), "done") == 0);
            assert(strstr(csilk_json_get_string(row1, "holdings_snapshot"), "贵州茅台") != NULL);
            assert(strstr(csilk_json_get_string(row1, "holdings_snapshot"), "100.0%") != NULL);
            assert(strstr(csilk_json_get_string(row1, "analysis"), "建议稳健配置核心资产") != NULL);
            csilk_json_free(r1);
        }
        {
            csilk_json_t* r2 = csilk_db_query_param_json(
                pool,
                "SELECT id, status, holdings_snapshot FROM ai_news_reports "
                "WHERE user_id=? AND ledger_id=?",
                (const char*[]){ua_s, la2_s, NULL});
            assert(r2 && csilk_json_array_size(r2) == 1);
            csilk_json_t* row2 = csilk_json_array_get(r2, 0);
            assert(strcmp(csilk_json_get_string(row2, "status"), "done") == 0);
            assert(strstr(csilk_json_get_string(row2, "holdings_snapshot"), "纳指ETF") != NULL);
            csilk_json_free(r2);
        }

        /* Bob (纯现金) 与 Charlie (禁用用户) 不应生成报告 */
        {
            csilk_json_t* rb = csilk_db_query_param_json(
                pool, "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=?", (const char*[]){ub_s, NULL});
            assert(rb && db_get_int(csilk_json_array_get(rb, 0), "cnt") == 0);
            csilk_json_free(rb);

            csilk_json_t* rc_chk = csilk_db_query_param_json(
                pool, "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=?", (const char*[]){uc_s, NULL});
            assert(rc_chk && db_get_int(csilk_json_array_get(rc_chk, 0), "cnt") == 0);
            csilk_json_free(rc_chk);
        }

        /* 第二次每日 tick：全部命中缓存与去重，0 次新 LLM 调用 */
        ai_news_tick_stats_t stats2 = {0};
        ai_news_scheduler_tick_ex(pool, &stats2);
        assert(stats2.generated == 0);
        assert(stats2.skipped == 2);
        assert(stats2.failed == 0);
        assert(atomic_load(&msrv.req_count) == 3);

        /* 删除 A1 报告后，A2 报告与全局 digest 完好无损 */
        assert(ai_news_delete_ledger(pool, uid_a, lid_a1, rpt_a1_id) == 0);
        assert(ai_news_delete_ledger(pool, uid_a, lid_a1, rpt_a1_id) == 1);

        csilk_json_t* rem_a2 = csilk_db_query_param_json(
            pool,
            "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=? AND ledger_id=?",
            (const char*[]){ua_s, la2_s, NULL});
        assert(rem_a2 && db_get_int(csilk_json_array_get(rem_a2, 0), "cnt") == 1);
        csilk_json_free(rem_a2);

        csilk_json_t* rem_dig =
            csilk_db_query_json(pool, "SELECT COUNT(*) AS cnt FROM market_news_digests");
        assert(rem_dig && db_get_int(csilk_json_array_get(rem_dig, 0), "cnt") == 1);
        csilk_json_free(rem_dig);

        /* 验证每日自动生成同步向 Alice 发射了 2 条 market_pulse 站内消息 */
        csilk_json_t* notif_cnt = csilk_db_query_param_json(
            pool,
            "SELECT COUNT(*) AS cnt FROM notifications WHERE user_id=? AND category='market_pulse'",
            (const char*[]){ua_s, NULL});
        assert(notif_cnt && db_get_int(csilk_json_array_get(notif_cnt, 0), "cnt") == 2);
        csilk_json_free(notif_cnt);

        /* 8. 回归：超时不进行 3× 放大重试、空正文不写 error_msg='OK'、重启遗留 pending 可恢复 */
        {
            char today_s[32];
            get_local_date_str(today_s, sizeof(today_s));
            assert(csilk_db_exec_param(
                       pool,
                       "INSERT INTO ai_news_reports (user_id, ledger_id, report_date, title, status) "
                       "VALUES (?, ?, ?, '正在生成…', 'pending')",
                       (const char*[]){ua_s, la1_s, today_s, NULL}) == 0);
            csilk_json_t* rrow = csilk_db_query_param_json(
                pool,
                "SELECT id FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=?",
                (const char*[]){ua_s, la1_s, today_s, NULL});
            assert(rrow && csilk_json_array_size(rrow) == 1);
            int64_t rpt_test_id = db_get_int(csilk_json_array_get(rrow, 0), "id");
            csilk_json_free(rrow);
            char rpt_test_s[32];
            snprintf(rpt_test_s, sizeof(rpt_test_s), "%lld", (long long)rpt_test_id);

            /* 8a. 超时场景：仅 1 次 LLM 请求（无外层 3× 重试），status='error' 且包含超时提示 */
            setenv("MINEFOLIO_AI_NEWS_TIMEOUT_MS", "1000", 1);
            atomic_store(&msrv.mode, 1);
            int reqs_before = atomic_load(&msrv.req_count);
            assert(ai_news_execute_analysis(pool, uid_a, lid_a1, rpt_test_id, NULL) == -1);
            assert(atomic_load(&msrv.req_count) == reqs_before + 1);
            unsetenv("MINEFOLIO_AI_NEWS_TIMEOUT_MS");

            csilk_json_t* chk_to = csilk_db_query_param_json(
                pool, "SELECT status, error_msg FROM ai_news_reports WHERE id=?", (const char*[]){rpt_test_s, NULL});
            assert(chk_to && csilk_json_array_size(chk_to) == 1);
            const csilk_json_t* to_row = csilk_json_array_get(chk_to, 0);
            assert(strcmp(csilk_json_get_string(to_row, "status"), "error") == 0);
            assert(strcmp(csilk_json_get_string(to_row, "error_msg"), "OK") != 0);
            assert(strstr(csilk_json_get_string(to_row, "error_msg"), "超时") != NULL);
            csilk_json_free(chk_to);

            /* 8b. 空正文场景：status='error'，error_msg 不为 'OK' 且提示内容为空 */
            atomic_store(&msrv.mode, 2);
            assert(csilk_db_exec_param(
                       pool,
                       "UPDATE ai_news_reports SET status='pending', error_msg='' WHERE id=?",
                       (const char*[]){rpt_test_s, NULL}) == 0);
            assert(ai_news_execute_analysis(pool, uid_a, lid_a1, rpt_test_id, NULL) == -1);
            csilk_json_t* chk_em = csilk_db_query_param_json(
                pool, "SELECT status, error_msg FROM ai_news_reports WHERE id=?", (const char*[]){rpt_test_s, NULL});
            assert(chk_em && csilk_json_array_size(chk_em) == 1);
            const csilk_json_t* em_row = csilk_json_array_get(chk_em, 0);
            assert(strcmp(csilk_json_get_string(em_row, "status"), "error") == 0);
            assert(strcmp(csilk_json_get_string(em_row, "error_msg"), "OK") != 0);
            assert(strstr(csilk_json_get_string(em_row, "error_msg"), "为空") != NULL);
            csilk_json_free(chk_em);

            /* 8c. 启动遗留 pending 恢复 */
            assert(csilk_db_exec_param(
                       pool,
                       "UPDATE ai_news_reports SET status='pending', error_msg='' WHERE id=?",
                       (const char*[]){rpt_test_s, NULL}) == 0);
            assert(ai_news_recover_stale_pending(pool) >= 1);
            csilk_json_t* chk_rec = csilk_db_query_param_json(
                pool, "SELECT status, error_msg FROM ai_news_reports WHERE id=?", (const char*[]){rpt_test_s, NULL});
            assert(chk_rec && csilk_json_array_size(chk_rec) == 1);
            const csilk_json_t* rec_row = csilk_json_array_get(chk_rec, 0);
            assert(strcmp(csilk_json_get_string(rec_row, "status"), "error") == 0);
            assert(strlen(csilk_json_get_string(rec_row, "error_msg")) > 0);
            csilk_json_free(chk_rec);
        }

        atomic_store(&msrv.stop, 1);
        pthread_join(mtid, NULL);
        ai_config_provider_shutdown();
        config_secret_set_test_override("MINEFOLIO_AI_ALLOW_LOCAL", NULL);
        config_secret_set_test_override("AI_CONFIG", NULL);
        unlink(cfg_path);
    }

    /* 5c. 并发去重与上限校验 */
    assert(ai_news_worker_try_acquire(101, 1) == 0);
    assert(ai_news_worker_try_acquire(101, 1) == 1); /* duplicate in-flight */
    assert(ai_news_worker_try_acquire(101, 2) == 0);
    assert(ai_news_worker_try_acquire(102, 1) == 0);
    assert(ai_news_worker_try_acquire(103, 1) == 0);
    assert(ai_news_worker_try_acquire(104, 1) == -2); /* concurrency cap = 4 */
    ai_news_worker_release(101, 1);
    ai_news_worker_release(101, 2);
    ai_news_worker_release(102, 1);
    ai_news_worker_release(103, 1);
    assert(ai_news_worker_try_acquire(104, 1) == 0);
    ai_news_worker_release(104, 1);

    unlink(TEST_DB_PATH);
    {
        char shm[256], wal[256];
        snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
        snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
        unlink(shm);
        unlink(wal);
    }

    printf("PASS: test_ai_news_privacy completed successfully\n");
    return 0;
}
