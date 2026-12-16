#include "common/ai_trace.h"
#include "common/db.h"
#include "config/secret.h"
#include "domain/ai/repository.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/ai_news_service.h"
#include "services/ai/policy/permission.h"
#include "services/ai/policy/risk.h"
#include "services/ai/workflow/engine.h"
#include "services/ai/workflows/cashflow_forecast.h"
#include "services/ai/workflows/cashflow_forecast_common.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_workflow_repo.db";

static csilk_db_pool_t*
setup_test_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_ai_wf_repo_32bytes!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
teardown_test_db(csilk_db_pool_t* pool)
{
    if (pool) {
        csilk_db_pool_free(pool);
    }
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);
}

static void
exec_sql(csilk_db_pool_t* pool, const char* sql)
{
    int rc = csilk_db_exec_param(pool, sql, (const char*[]){NULL});
    assert(rc == 0);
}

static void
test_invalid_args(csilk_db_pool_t* pool)
{
    assert(mf_ai_repo_avg_monthly_burn(NULL, 1) == 0.0);
    assert(mf_ai_repo_avg_monthly_burn(pool, 0) == 0.0);
    assert(mf_ai_repo_avg_monthly_income(NULL, 1, true) == 0.0);
    assert(mf_ai_repo_avg_monthly_income(pool, -1, false) == 0.0);
    assert(mf_ai_repo_expenses_since(NULL, 1, "2026-01-01", 10) == NULL);
    assert(mf_ai_repo_expenses_since(pool, 1, "", 10) == NULL);
    assert(mf_ai_repo_expense_category_stats_since(NULL, 1, "2026-01-01") == NULL);
    assert(mf_ai_repo_transactions_since(pool, 0, "2026-01-01", 10) == NULL);
    assert(mf_ai_repo_active_cashflow_schedules(NULL, 1) == NULL);
    assert(mf_ai_repo_recurring_expenses_since(pool, 1, NULL, 10) == NULL);
    assert(mf_ai_repo_monthly_income_expenses_total(pool, 1, "") == 0.0);

    double  tot = 99.0;
    int64_t cnt = 99;
    assert(mf_ai_repo_monthly_tx_inflows(pool, 0, "2026-11%", &tot, &cnt) == -1);
    assert(tot == 0.0 && cnt == 0);
}

static void
test_workflow_queries_and_rbac(csilk_db_pool_t* pool)
{
    /* Seed two users: user 1 (owner of shared ledger) and user 2 (member with RBAC restrictions) */
    exec_sql(pool,
             "INSERT INTO users (id, username, password, role) VALUES "
             "(1, 'owner_u', 'x', 'user'), (2, 'member_u', 'x', 'user');");
    exec_sql(pool,
             "INSERT INTO ledgers (id, owner_id, name, currency, is_default) VALUES "
             "(10, 1, 'SharedLedger', 'CNY', 1);");
    exec_sql(pool,
             "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
             "(10, 1, 'owner'), (10, 2, 'editor');");

    /* Three accounts in shared ledger: 100=visible, 101=masked, 102=hidden */
    exec_sql(pool,
             "INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES "
             "(100, 1, 10, 'VisibleAcc', 'bank_card'), "
             "(101, 1, 10, 'MaskedAcc', 'bank_card'), "
             "(102, 1, 10, 'HiddenAcc', 'cash_wallet');");

    exec_sql(pool,
             "INSERT INTO account_permissions "
             "(ledger_id, account_id, user_id, permission_level, mask_balance) VALUES "
             "(10, 101, 2, 'viewer', 1), "
             "(10, 102, 2, 'none', 0);");

    exec_sql(pool,
             "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) VALUES "
             "(200, 2, 10, 'CashCat', 'asset', 'cash'), "
             "(201, 2, 10, 'Food', 'expense', NULL), "
             "(202, 2, 10, 'Subs', 'expense', NULL), "
             "(203, 2, 10, 'Salary', 'income', NULL);");

    exec_sql(pool,
             "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, "
             "current_value) VALUES "
             "(300, 2, 200, 100, 10, 'VisWallet', 5000.0), "
             "(301, 2, 200, 101, 10, 'MaskWallet', 9999.0), "
             "(302, 2, 200, 102, 10, 'HideWallet', 8888.0);");

    /* Daily expenses for user 2 across months + visible/masked/hidden accounts */
    exec_sql(pool,
             "INSERT INTO daily_expenses "
             "(id, user_id, ledger_id, category_id, asset_id, expense_type, amount, expense_date, "
             "note) VALUES "
             "(400, 2, 10, 201, 300, 'expense', 100.0, '2026-10-05', 'Lunch'), "
             "(401, 2, 10, 202, 300, 'expense', 30.0,  '2026-10-15', 'Music'), "
             "(402, 2, 10, 202, 300, 'expense', 30.0,  '2026-11-15', 'Music'), "
             "(403, 2, 10, 201, 300, 'expense', 170.0, '2026-11-20', 'Dinner'), "
             "(404, 2, 10, 201, 301, 'expense', 900.0, '2026-11-21', 'MaskedExp'), "
             "(405, 2, 10, 201, 302, 'expense', 800.0, '2026-11-22', 'HiddenExp'), "
             "(406, 2, 10, 203, 300, 'income', 1000.0, '2026-10-01', 'OctPay'), "
             "(407, 2, 10, 203, 300, 'income', 2000.0, '2026-11-01', 'NovPay'), "
             "(408, 2, 10, 203, 300, 'income', 0.0,    '2026-11-02', 'ZeroAdj'), "
             "(409, 2, 10, 203, 301, 'income', 5000.0, '2026-11-05', 'MaskedPay');");

    /* 1. Avg monthly burn: Oct=(100+30)=130, Nov=(30+170)=200 -> avg=165 */
    double burn = mf_ai_repo_avg_monthly_burn(pool, 2);
    assert(fabs(burn - 165.0) < 0.01);

    /* 2. Avg monthly income: Oct=1000, Nov=2000 -> 1500 (masked 5000 excluded; zero row only
     * changes nothing within Nov) */
    double inc_pos = mf_ai_repo_avg_monthly_income(pool, 2, true);
    double inc_all = mf_ai_repo_avg_monthly_income(pool, 2, false);
    assert(fabs(inc_pos - 1500.0) < 0.01);
    assert(fabs(inc_all - 1500.0) < 0.01);

    /* Also test positive_only distinction on a dedicated month with amount=0 */
    exec_sql(pool,
             "INSERT INTO daily_expenses "
             "(id, user_id, ledger_id, category_id, asset_id, expense_type, amount, expense_date, "
             "note) VALUES "
             "(410, 2, 10, 203, 300, 'income', 0.0, '2026-09-01', 'ZeroSept');");
    /* positive_only=true ignores Sept -> still avg(1000,2000)=1500;
       positive_only=false includes Sept(0) -> avg(0,1000,2000)=1000 */
    assert(fabs(mf_ai_repo_avg_monthly_income(pool, 2, true) - 1500.0) < 0.01);
    assert(fabs(mf_ai_repo_avg_monthly_income(pool, 2, false) - 1000.0) < 0.01);

    /* 3. Expenses since 2026-10-01 -> only 4 unmasked expenses (403, 402, 401, 400) */
    csilk_json_t* exps = mf_ai_repo_expenses_since(pool, 2, "2026-10-01", 500);
    assert(exps != NULL && csilk_json_array_size(exps) == 4);
    assert(db_get_int(csilk_json_array_get(exps, 0), "id") == 403);
    csilk_json_free(exps);

    /* Limit clamp check */
    csilk_json_t* exps_lim = mf_ai_repo_expenses_since(pool, 2, "2026-10-01", 2);
    assert(exps_lim != NULL && csilk_json_array_size(exps_lim) == 2);
    csilk_json_free(exps_lim);

    /* 4. Category stats since 2026-10-01 -> Food (cnt=2, avg=135), Subs (cnt=2, avg=30) */
    csilk_json_t* stats = mf_ai_repo_expense_category_stats_since(pool, 2, "2026-10-01");
    assert(stats != NULL && csilk_json_array_size(stats) == 2);
    for (size_t i = 0; i < csilk_json_array_size(stats); i++) {
        const csilk_json_t* r = csilk_json_array_get(stats, i);
        int64_t             cid = db_get_int(r, "category_id");
        if (cid == 201) {
            assert(db_get_int(r, "cnt") == 2);
            assert(fabs(db_get_num(r, "avg_amt") - 135.0) < 0.01);
        } else {
            assert(cid == 202 && db_get_int(r, "cnt") == 2);
            assert(fabs(db_get_num(r, "avg_amt") - 30.0) < 0.01);
        }
    }
    csilk_json_free(stats);

    /* 5. Hist avg by category excluding 2026-11% (Budget Guard) */
    csilk_json_t* hist = mf_ai_repo_daily_expense_hist_avg_by_category(pool, 2, "2026-11%");
    assert(hist != NULL && csilk_json_array_size(hist) == 2);
    csilk_json_free(hist);

    /* 6. Recurring expenses since 2026-10-01 -> Subs 30.0 x 2 */
    csilk_json_t* rec = mf_ai_repo_recurring_expenses_since(pool, 2, "2026-10-01", 10);
    assert(rec != NULL && csilk_json_array_size(rec) == 1);
    const csilk_json_t* r0 = csilk_json_array_get(rec, 0);
    assert(db_get_int(r0, "cnt") == 2);
    assert(fabs(db_get_num(r0, "amount") - 30.0) < 0.01);
    assert(strcmp(csilk_json_get_string(r0, "notes"), "Music | Music") == 0);
    csilk_json_free(rec);

    /* 7. Transactions + Payday inflows + RBAC */
    exec_sql(pool,
             "INSERT INTO transactions "
             "(id, user_id, asset_id, ledger_id, source_type, transaction_type, direction, amount, "
             "transaction_date, note) VALUES "
             "(500, 2, 300, 10, 'income',  'deposit',     'in',  300.0, '2026-11-10', 'Dep'), "
             "(501, 2, 300, 10, 'income',  'transfer_in', 'in',  200.0, '2026-11-11', 'TIn'), "
             "(502, 2, 300, 10, 'expense', 'buy',         'out', 400.0, '2026-11-12', 'Buy'), "
             "(503, 2, 301, 10, 'income',  'deposit',     'in',  777.0, '2026-11-13', 'MaskDep');");

    csilk_json_t* txs = mf_ai_repo_transactions_since(pool, 2, "2026-11-01", 500);
    assert(txs != NULL && csilk_json_array_size(txs) == 3); /* 503 masked excluded */
    csilk_json_free(txs);

    assert(fabs(mf_ai_repo_monthly_income_expenses_total(pool, 2, "2026-11%") - 2000.0) < 0.01);

    double  tx_in = 0.0;
    int64_t tx_cnt = 0;
    assert(mf_ai_repo_monthly_tx_inflows(pool, 2, "2026-11%", &tx_in, &tx_cnt) == 0);
    assert(tx_cnt == 2 && fabs(tx_in - 500.0) < 0.01);

    /* 8. Active cashflow schedules + dual-asset RBAC */
    exec_sql(pool,
             "INSERT INTO cashflow_schedules "
             "(id, user_id, source_asset_id, target_asset_id, ledger_id, name, flow_type, "
             "frequency, start_date, expected_amount, status) VALUES "
             "(600, 2, 300, 300, 10, 'VisDiv',  'dividend', 'monthly', '2026-11-05', 150.0, "
             "'active'), "
             "(601, 2, 301, 300, 10, 'MaskSrc', 'dividend', 'monthly', '2026-11-06', 250.0, "
             "'active'), "
             "(602, 2, 300, 302, 10, 'HideTgt', 'interest', 'monthly', '2026-11-07', 350.0, "
             "'active'), "
             "(603, 2, 300, 300, 10, 'DoneSch', 'rent',     'monthly', '2026-11-08', 450.0, "
             "'completed');");

    csilk_json_t* sch = mf_ai_repo_active_cashflow_schedules(pool, 2);
    assert(sch != NULL && csilk_json_array_size(sch) == 1);
    assert(db_get_int(csilk_json_array_get(sch, 0), "id") == 600);
    csilk_json_free(sch);

    /* 9. Savings goals list (used by wf_goal_tracker) */
    exec_sql(pool,
             "INSERT INTO savings_goals (id, user_id, name, target_amount, current_amount, "
             "deadline, note) VALUES "
             "(700, 2, 'EmergencyFund', 10000.0, 4000.0, '2027-01-01', '6m burn'), "
             "(701, 2, 'OpenGoal',      5000.0,  1000.0, '',           'no deadline');");
    csilk_json_t* goals = mf_ai_repo_savings_goals_list(pool, 2);
    assert(goals != NULL && csilk_json_array_size(goals) == 2);
    assert(db_get_int(csilk_json_array_get(goals, 0), "id") == 700);
    csilk_json_free(goals);
}

int
main(void)
{
    printf("=== Starting AI Workflow Repository Unit Tests ===\n");
    csilk_db_pool_t* pool = setup_test_db();

    test_invalid_args(pool);
    printf("PASS: test_invalid_args\n");

    test_workflow_queries_and_rbac(pool);
    printf("PASS: test_workflow_queries_and_rbac\n");

    /* SQLite ledger_id=0 查询/删除验证 */
    exec_sql(pool,
             "INSERT INTO ai_news_reports "
             "(id, user_id, ledger_id, report_date, title, status) VALUES "
             "(901, 1, 10, '2026-12-01', 'Ledger10Report', 'done');");
    int64_t       ntotal = 0;
    int           has_more = 0;
    csilk_json_t* plist = ai_news_list_ledger_paged(pool, 1, 0, 10, 0, &ntotal, &has_more);
    assert(ntotal == 1 && plist && csilk_json_array_size(plist) == 1);
    csilk_json_free(plist);

    csilk_json_t* drow = ai_news_get_by_date_ledger(pool, 1, 0, "2026-12-01");
    assert(drow && csilk_json_array_size(drow) == 1);
    csilk_json_free(drow);

    csilk_json_t* qrow = mf_ai_repo_news_reports_query(pool, 1, 0, "2026-12-01", 1);
    assert(qrow && csilk_json_array_size(qrow) == 1);
    csilk_json_free(qrow);

    assert(ai_news_delete_ledger(pool, 1, 0, 901) == 0);
    plist = ai_news_list_ledger_paged(pool, 1, 0, 10, 0, &ntotal, &has_more);
    assert(ntotal == 0 && plist && csilk_json_array_size(plist) == 0);
    csilk_json_free(plist);
    printf("PASS: test_sqlite_ledger_zero_filter\n");

    /* wf_subscription_audit step_sa_analyze 无 Heap UAF 与零金额保护 */
    const ai_workflow_graph_t* sa = ai_workflow_subscription_audit_get_graph();
    assert(sa && sa->node_count >= 2 && sa->nodes[1].execute != NULL);
    const char* sa_ctx =
        "{\"sa_collect\":{\"since_date\":\"2026-06-01\","
        "\"grouped\":[{\"category_id\":1,\"category_name\":\"Subs\",\"amount\":0,"
        "\"cnt\":3,\"first_date\":\"2026-07-01\",\"last_date\":\"2026-09-01\",\"notes\":\"Zero\"}],"
        "\"recent\":[{\"category_id\":1,\"amount\":0,\"expense_date\":\"2026-07-01\"},"
        "{\"category_id\":1,\"amount\":0,\"expense_date\":\"2026-08-01\"},"
        "{\"category_id\":1,\"amount\":10,\"expense_date\":\"2026-09-01\"}]}}";
    char* sa_out = sa->nodes[1].execute(pool, 1, NULL, sa_ctx);
    assert(sa_out != NULL && strstr(sa_out, "2026-06-01") != NULL);
    free(sa_out);
    printf("PASS: test_subscription_audit_no_uaf\n");

    /* Ollama 运行 qwen2.5 计费归零 + input_messages=NULL 容错 */
    ai_trace_t tr;
    ai_trace_init(&tr, 1, 1);
    ai_trace_set_provider(&tr, "ollama", "qwen2.5:7b");
    free(tr.input_messages);
    tr.input_messages = NULL;
    ai_trace_calculate_tokens_and_cost(&tr, 0, 100);
    assert(fabs(tr.cost_usd) < 1e-9);
    ai_trace_free(&tr);
    printf("PASS: test_trace_ollama_zero_pricing\n");

    /* 月份校验与越界保护 + 未知币种高风险 + delete/draft 权限 + memory 局部更新与游标分页 */
    char norm_m[16];
    cf_normalize_month_str("%", norm_m, sizeof(norm_m));
    assert(strlen(norm_m) == 7 && norm_m[4] == '-' && strchr(norm_m, '%') == NULL);
    cf_normalize_month_str("2026-08", norm_m, sizeof(norm_m));
    assert(strcmp(norm_m, "2026-08") == 0);
    assert(cf_days_in_month(2026, 0) == 30 && cf_days_in_month(2026, 13) == 30);

    csilk_json_t* btc_args = csilk_json_parse("{\"monthly_limit\":1.5,\"currency\":\"UNKNOWN_COIN\"}");
    double        max_a = 0.0, tot_a = 0.0;
    ai_risk_extract_amounts(btc_args, &max_a, &tot_a);
    assert(max_a >= 1e17);
    csilk_json_free(btc_args);
    assert(ai_permission_get_level("delete_budget") == AI_PERM_SENSITIVE);
    assert(ai_permission_get_level("draft_expense") == AI_PERM_WRITE);
    assert(ai_permission_get_level("delete_user_memory") == AI_PERM_WRITE);

    int64_t mid = 0;
    assert(mf_ai_memory_repo_upsert_ex(
               pool, 1, 0, "fact", "k_partial", "InitTitle", "InitBody", "user", 0, 1, "active", 0, NULL, 0, &mid) == 0);
    assert(mf_ai_memory_repo_update_ex(pool, 1, mid, -1, NULL, "NewTitle", NULL, 1, -1, -1, NULL, NULL, false) == 0);
    csilk_json_t* got = mf_ai_memory_repo_get(pool, 1, mid);
    assert(got != NULL);
    assert(strcmp(csilk_json_get_string(got, "title"), "NewTitle") == 0);
    assert(strcmp(csilk_json_get_string(got, "content"), "InitBody") == 0);
    assert(db_get_int(got, "pinned") == 1);
    csilk_json_free(got);

    csilk_json_t* u_after0 = mf_ai_memory_repo_list_consolidation_users_after(pool, 0, 10);
    assert(u_after0 && csilk_json_array_size(u_after0) == 1);
    csilk_json_free(u_after0);
    csilk_json_t* u_after1 = mf_ai_memory_repo_list_consolidation_users_after(pool, 1, 10);
    assert(u_after1 && csilk_json_array_size(u_after1) == 0);
    csilk_json_free(u_after1);
    printf("PASS: test_workflow_policy_and_memory_repo_hardening\n");

    teardown_test_db(pool);
    printf("=== All AI Workflow Repository Tests Passed! ===\n");
    return 0;
}
