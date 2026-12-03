#include <assert.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <csilk/csilk.h>
#include <csilk/drivers/db.h>
#include "common/user_purge.h"

static void
exec_sql_file_raw(sqlite3* db, const char* rel1, const char* rel2)
{
    FILE* f = fopen(rel1, "rb");
    if (!f && rel2) {
        f = fopen(rel2, "rb");
    }
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    assert(sz > 0);
    fseek(f, 0, SEEK_SET);
    char* buf = (char*)malloc((size_t)sz + 1);
    assert(buf != NULL);
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = '\0';

    char* errmsg = NULL;
    int   rc = sqlite3_exec(db, buf, NULL, NULL, &errmsg);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "sqlite3_exec failed (%s): %s\n", rel1, errmsg ? errmsg : "unknown");
        sqlite3_free(errmsg);
    }
    assert(rc == SQLITE_OK);
    free(buf);
}

static csilk_db_pool_t*
setup_fresh_db(const char* db_path)
{
    unlink(db_path);
    sqlite3* raw = NULL;
    assert(sqlite3_open(db_path, &raw) == SQLITE_OK);
    exec_sql_file_raw(raw, "sql/migration.sql", "backend/sql/migration.sql");
    exec_sql_file_raw(raw,
                      "sql/migrations/sqlite/V036__deduplicate_categories_and_unique_index.sql",
                      "backend/sql/migrations/sqlite/V036__deduplicate_categories_and_unique_index.sql");
    sqlite3_close(raw);

    csilk_db_init();
    csilk_db_pool_t* pool = csilk_db_pool_new_ex("sqlite", db_path, 1);
    assert(pool != NULL);
    assert(csilk_db_exec_param(pool, "PRAGMA foreign_keys = ON", (const char*[]){NULL}) == 0);
    return pool;
}

static int64_t
query_int64(csilk_db_pool_t* pool, const char* sql, const char* p1)
{
    const char*   params[] = {p1, NULL};
    csilk_json_t* rows = csilk_db_query_param_json(pool, sql, p1 ? params : (const char*[]){NULL});
    assert(rows != NULL && csilk_json_array_size(rows) > 0);
    const csilk_json_t* row = csilk_json_array_get(rows, 0);
    int64_t             v = csilk_json_as_int64(csilk_json_get(row, "v"), 0);
    csilk_json_free(rows);
    return v;
}

static int64_t
query_int64_2(csilk_db_pool_t* pool, const char* sql, const char* p1, const char* p2)
{
    const char*   params[] = {p1, p2, NULL};
    csilk_json_t* rows = csilk_db_query_param_json(pool, sql, params);
    assert(rows != NULL && csilk_json_array_size(rows) > 0);
    const csilk_json_t* row = csilk_json_array_get(rows, 0);
    int64_t             v = csilk_json_as_int64(csilk_json_get(row, "v"), 0);
    csilk_json_free(rows);
    return v;
}

static int64_t
insert_get_id(csilk_db_pool_t* pool, const char* sql, const char** params)
{
    csilk_json_t* res = csilk_db_query_param_json(pool, sql, params);
    if (!res || csilk_json_array_size(res) == 0) {
        fprintf(stderr, "insert_get_id failed SQL: %s\n", sql);
    }
    assert(res != NULL && csilk_json_array_size(res) > 0);
    int64_t id = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(res, 0), "id"), 0);
    csilk_json_free(res);
    assert(id > 0);
    return id;
}

static void
exec_ok(csilk_db_pool_t* pool, const char* sql, const char** params)
{
    int rc = csilk_db_exec_param(pool, sql, params);
    if (rc != 0) {
        fprintf(stderr, "exec_ok failed SQL: %s\n", sql);
    }
    assert(rc == 0);
}

static void
seed_user_all_42_tables(csilk_db_pool_t* pool,
                        int64_t          uid,
                        int64_t*         out_ledger_id,
                        int64_t*         out_cat_id,
                        int64_t*         out_acc_id,
                        int64_t*         out_asset_id)
{
    char u[32];
    snprintf(u, sizeof(u), "%lld", (long long)uid);

    int64_t lid = insert_get_id(pool,
                                "INSERT INTO ledgers (owner_id, name, currency, is_default) "
                                "VALUES (?, 'Default_' || ?, 'CNY', 1) RETURNING id",
                                (const char*[]){u, u, NULL});
    char    ls[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)lid);

    exec_ok(pool,
            "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
            (const char*[]){ls, u, NULL});

    int64_t cat_id =
        insert_get_id(pool,
                      "INSERT INTO categories (user_id, name, type, asset_type, ledger_id) "
                      "VALUES (?, 'Cat_' || ?, 'asset', 'cash', ?) RETURNING id",
                      (const char*[]){u, u, ls, NULL});
    char cs[32];
    snprintf(cs, sizeof(cs), "%lld", (long long)cat_id);

    int64_t exp_cat =
        insert_get_id(pool,
                      "INSERT INTO categories (user_id, name, type, ledger_id) "
                      "VALUES (?, 'ExpCat_' || ?, 'expense', ?) RETURNING id",
                      (const char*[]){u, u, ls, NULL});
    char ecs[32];
    snprintf(ecs, sizeof(ecs), "%lld", (long long)exp_cat);

    int64_t acc_id = insert_get_id(
        pool,
        "INSERT INTO accounts (user_id, ledger_id, name, institution) "
        "VALUES (?, ?, 'Acc_' || ?, 'bank_card') RETURNING id",
        (const char*[]){u, ls, u, NULL});
    char acs[32];
    snprintf(acs, sizeof(acs), "%lld", (long long)acc_id);

    exec_ok(pool,
            "INSERT INTO account_permissions (ledger_id, account_id, user_id, permission_level) "
            "VALUES (?, ?, ?, 'manager')",
            (const char*[]){ls, acs, u, NULL});

    int64_t aid1 = insert_get_id(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, account_id, ledger_id) "
        "VALUES (?, ?, 'Asset1_' || ?, 1000, ?, ?) RETURNING id",
        (const char*[]){u, cs, u, acs, ls, NULL});
    int64_t aid2 = insert_get_id(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, account_id, ledger_id) "
        "VALUES (?, ?, 'Asset2_' || ?, 500, ?, ?) RETURNING id",
        (const char*[]){u, cs, u, acs, ls, NULL});
    char a1s[32], a2s[32];
    snprintf(a1s, sizeof(a1s), "%lld", (long long)aid1);
    snprintf(a2s, sizeof(a2s), "%lld", (long long)aid2);

    exec_ok(pool,
            "INSERT INTO asset_price_history (asset_id, price_date, price) VALUES (?, '2026-11-01', 1.2)",
            (const char*[]){a1s, NULL});
    exec_ok(pool,
            "INSERT INTO holding_daily_pnl (user_id, ledger_id, asset_id, pnl_date, quantity, "
            "prev_net_value, net_value, prev_market_value, market_value, daily_pnl, daily_pnl_pct) "
            "VALUES (?, ?, ?, '2026-11-01', 10, 1.0, 1.2, 10, 12, 2, 20)",
            (const char*[]){u, ls, a1s, NULL});

    int64_t tx1 = insert_get_id(
        pool,
        "INSERT INTO transactions (user_id, asset_id, category_id, source_type, transaction_type, "
        "direction, amount, transaction_date, ledger_id) "
        "VALUES (?, ?, ?, 'income', 'buy', 'in', 100, '2026-11-01', ?) RETURNING id",
        (const char*[]){u, a1s, cs, ls, NULL});
    int64_t tx2 = insert_get_id(
        pool,
        "INSERT INTO transactions (user_id, asset_id, category_id, source_type, transaction_type, "
        "direction, amount, transaction_date, ledger_id) "
        "VALUES (?, ?, ?, 'expense', 'transfer_out', 'out', 50, '2026-11-02', ?) RETURNING id",
        (const char*[]){u, a2s, cs, ls, NULL});
    char t1s[32], t2s[32];
    snprintf(t1s, sizeof(t1s), "%lld", (long long)tx1);
    snprintf(t2s, sizeof(t2s), "%lld", (long long)tx2);

    exec_ok(pool,
            "INSERT INTO transfers (user_id, from_asset_id, to_asset_id, amount, transfer_date, "
            "ledger_id, from_tx_id, to_tx_id) VALUES (?, ?, ?, 50, '2026-11-02', ?, ?, ?)",
            (const char*[]){u, a1s, a2s, ls, t2s, t1s, NULL});
    exec_ok(pool,
            "INSERT INTO asset_balance_logs (asset_id, user_id, delta, balance_after, source_type, "
            "source_id) VALUES (?, ?, 100, 1100, 'tx', ?)",
            (const char*[]){a1s, u, t1s, NULL});
    exec_ok(pool,
            "INSERT INTO transaction_lots (user_id, asset_id, buy_tx_id, buy_date, original_quantity, "
            "remaining_quantity, cost_per_unit, fee_allocated) VALUES (?, ?, ?, '2026-11-01', '10', "
            "'10', '10', '0')",
            (const char*[]){u, a1s, t1s, NULL});
    exec_ok(pool,
            "INSERT INTO ledger_snapshots (user_id, asset_id, snapshot_date, quantity, cost_basis, "
            "net_value, current_value, realized_pnl, balance, tx_checkpoint_date, tx_checkpoint_id) "
            "VALUES (?, ?, '2026-11-02', '10', '100', '100', '100', '0', '100', '2026-11-02', ?)",
            (const char*[]){u, a1s, t1s, NULL});

    int64_t tag_id = insert_get_id(
        pool, "INSERT INTO tags (user_id, name) VALUES (?, 'Tag_' || ?) RETURNING id", (const char*[]){u, u, NULL});
    int64_t exp_id = insert_get_id(
        pool,
        "INSERT INTO daily_expenses (user_id, category_id, asset_id, expense_type, amount, "
        "expense_date, ledger_id) VALUES (?, ?, ?, 'expense', 25, '2026-11-03', ?) RETURNING id",
        (const char*[]){u, ecs, a1s, ls, NULL});
    char tags[32], exps[32];
    snprintf(tags, sizeof(tags), "%lld", (long long)tag_id);
    snprintf(exps, sizeof(exps), "%lld", (long long)exp_id);
    exec_ok(pool, "INSERT INTO expense_tags (expense_id, tag_id) VALUES (?, ?)", (const char*[]){exps, tags, NULL});

    exec_ok(pool,
            "INSERT INTO budgets (user_id, ledger_id, category_id, monthly_limit) VALUES (?, ?, ?, 500)",
            (const char*[]){u, ls, ecs, NULL});
    exec_ok(pool,
            "INSERT INTO import_rules (user_id, keyword, category_id) VALUES (?, 'coffee_' || ?, ?)",
            (const char*[]){u, u, ecs, NULL});
    exec_ok(pool, "INSERT INTO category_seed_state (user_id, ledger_id) VALUES (?, ?)", (const char*[]){u, ls, NULL});
    exec_ok(pool, "INSERT INTO tag_seed_state (user_id, seed_version) VALUES (?, 2)", (const char*[]){u, NULL});

    int64_t plan_id = insert_get_id(
        pool,
        "INSERT INTO dca_plans (user_id, target_asset_id, funding_asset_id, ledger_id, name, amount) "
        "VALUES (?, ?, ?, ?, 'DCA_' || ?, 200) RETURNING id",
        (const char*[]){u, a1s, a2s, ls, u, NULL});
    char ps[32];
    snprintf(ps, sizeof(ps), "%lld", (long long)plan_id);
    exec_ok(pool,
            "INSERT INTO dca_executions (plan_id, user_id, period_date, planned_amount, transaction_id) "
            "VALUES (?, ?, '2026-11-01', 200, ?)",
            (const char*[]){ps, u, t1s, NULL});
    exec_ok(pool,
            "INSERT INTO cashflow_schedules (user_id, source_asset_id, target_asset_id, ledger_id, "
            "name, start_date, expected_amount) VALUES (?, ?, ?, ?, 'CF_' || ?, '2026-11-01', 50)",
            (const char*[]){u, a1s, a2s, ls, u, NULL});

    exec_ok(pool,
            "INSERT INTO savings_goals (user_id, name, target_amount) VALUES (?, 'Goal_' || ?, 10000)",
            (const char*[]){u, u, NULL});
    int64_t mcp_id = insert_get_id(
        pool,
        "INSERT INTO mcp_server (user_id, name, transport, url) VALUES (?, 'Mcp_' || ?, 'http', "
        "'http://127.0.0.1') RETURNING id",
        (const char*[]){u, u, NULL});
    char ms[32];
    snprintf(ms, sizeof(ms), "%lld", (long long)mcp_id);
    exec_ok(pool,
            "INSERT INTO mcp_server_tool (server_id, user_id, tool_name, qualified_name, input_schema, "
            "fetched_at) VALUES (?, ?, 't1', 'q_' || ?, '{}', '2026-11-01')",
            (const char*[]){ms, u, u, NULL});

    int64_t sess_id = insert_get_id(
        pool, "INSERT INTO ai_sessions (user_id, title) VALUES (?, 'S_' || ?) RETURNING id", (const char*[]){u, u, NULL});
    char ss[32];
    snprintf(ss, sizeof(ss), "%lld", (long long)sess_id);
    exec_ok(pool, "INSERT INTO ai_messages (session_id, role, content) VALUES (?, 'user', 'hi')", (const char*[]){ss, NULL});
    exec_ok(pool, "INSERT INTO ai_traces (user_id, session_id) VALUES (?, ?)", (const char*[]){u, ss, NULL});
    exec_ok(pool, "INSERT INTO ai_session_summaries (session_id, user_id, summary_text) VALUES (?, ?, 'sum')", (const char*[]){ss, u, NULL});
    exec_ok(pool,
            "INSERT INTO ai_consumed_nonces (nonce, expiration, user_id) VALUES ('n_' || ?, 9999999999, ?)",
            (const char*[]){u, u, NULL});
    exec_ok(pool,
            "INSERT INTO ai_skills (user_id, name, description, instructions_l2) VALUES (?, 'sk_' || ?, 'd', 'i')",
            (const char*[]){u, u, NULL});
    exec_ok(pool,
            "INSERT INTO ai_news_reports (user_id, ledger_id, report_date) VALUES (?, ?, '2026-11-01')",
            (const char*[]){u, ls, NULL});
    exec_ok(pool,
            "INSERT INTO ai_insight_dismissals (user_id, ledger_id, fingerprint, snooze_until) "
            "VALUES (?, ?, 'fp_' || ?, '2026-12-01')",
            (const char*[]){u, ls, u, NULL});
    exec_ok(pool,
            "INSERT INTO ai_insight_push_prefs (user_id, ledger_id, enabled) VALUES (?, ?, 1)",
            (const char*[]){u, ls, NULL});
    exec_ok(pool,
            "INSERT INTO ai_user_memories (user_id, ledger_id, kind, memory_key, content) "
            "VALUES (?, ?, 'fact', 'k_' || ?, 'val')",
            (const char*[]){u, ls, u, NULL});

    int64_t job_id = insert_get_id(
        pool,
        "INSERT INTO scheduled_jobs (user_id, name, job_type, trigger_type, trigger_config, "
        "payload_config) VALUES (?, 'job_' || ?, 'ai_prompt', 'cron', '{}', '{}') RETURNING id",
        (const char*[]){u, u, NULL});
    char js[32];
    snprintf(js, sizeof(js), "%lld", (long long)job_id);
    int64_t jrl_id = insert_get_id(
        pool,
        "INSERT INTO job_run_logs (job_id, user_id, status, trigger_reason) "
        "VALUES (?, ?, 'success', 'manual') RETURNING id",
        (const char*[]){js, u, NULL});
    char jrs[32];
    snprintf(jrs, sizeof(jrs), "%lld", (long long)jrl_id);
    exec_ok(pool,
            "INSERT INTO user_notification_channels (user_id, channel_type) VALUES (?, 'webhook')",
            (const char*[]){u, NULL});
    exec_ok(pool,
            "INSERT INTO async_tasks (user_id, ledger_id, task_type, status) VALUES (?, ?, 'backup', 'completed')",
            (const char*[]){u, ls, NULL});
    exec_ok(pool,
            "INSERT INTO notifications (user_id, ledger_id, category, severity, title, content) "
            "VALUES (?, ?, 'system', 'info', 'notif_' || ?, 'body')",
            (const char*[]){u, ls, u, NULL});

    exec_ok(pool,
            "INSERT INTO im_bot_bindings (platform, im_user_id, mf_user_id) VALUES ('wechat', 'im_' || ?, ?)",
            (const char*[]){u, u, NULL});
    int64_t inst_id = insert_get_id(
        pool,
        "INSERT INTO im_bot_instances (mf_user_id, platform, adapter, im_user_id) "
        "VALUES (?, 'wechat', 'ilink', 'w_' || ?) RETURNING id",
        (const char*[]){u, u, NULL});
    char ins[32];
    snprintf(ins, sizeof(ins), "%lld", (long long)inst_id);
    exec_ok(pool,
            "INSERT INTO im_push_outbox (instance_id, mf_user_id, job_run_log_id, title, content, "
            "expires_at_ts) VALUES (?, ?, ?, 't', 'c', 9999999999)",
            (const char*[]){ins, u, jrs, NULL});
    exec_ok(pool,
            "INSERT INTO im_pending_actions (code, user_id, session_id, draft_token, args_json, "
            "expires_at) VALUES ('c_' || ?, ?, ?, 'tok', '{}', 9999999999)",
            (const char*[]){u, u, ss, NULL});

    if (out_ledger_id) *out_ledger_id = lid;
    if (out_cat_id) *out_cat_id = cat_id;
    if (out_acc_id) *out_acc_id = acc_id;
    if (out_asset_id) *out_asset_id = aid1;
}

static void
test_purge_inspect_and_execute_full_42_tables(void)
{
    const char*      db_path = "/tmp/test_user_purge_full.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t admin_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('root_admin', 'x', 'admin') RETURNING id", (const char*[]){NULL});
    int64_t alice_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('alice', 'x', 'user') RETURNING id", (const char*[]){NULL});
    int64_t bob_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('bob', 'x', 'user') RETURNING id", (const char*[]){NULL});
    (void)admin_id;

    exec_ok(pool, "INSERT INTO ai_settings (id, config_json) VALUES (1, '{\"keep\":true}')", (const char*[]){NULL});
    seed_user_all_42_tables(pool, alice_id, NULL, NULL, NULL, NULL);
    seed_user_all_42_tables(pool, bob_id, NULL, NULL, NULL, NULL);

    mf_user_purge_report_t report = {0};
    char                   err[512] = {0};
    assert(mf_user_purge_inspect(pool, alice_id, &report, err, sizeof(err)) == 0);
    assert(report.user_id == alice_id);
    assert(strcmp(report.username, "alice") == 0);
    assert(report.is_last_active_admin == false);
    assert(report.table_count >= 42);
    assert(report.total_related_rows >= 42);
    assert(report.shared_ledger_count == 0);
    mf_user_purge_report_free(&report);

    /* inspect must be strictly read-only */
    char al_s[32];
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_id);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", al_s) == 1);

    mf_user_purge_options_t opts = {0};
    assert(mf_user_purge_execute(pool, alice_id, &opts, &report, err, sizeof(err)) == 0);
    assert(report.total_related_rows >= 42);
    mf_user_purge_report_free(&report);

    const char* verify_zero_sqls[] = {
        "SELECT COUNT(*) AS v FROM users WHERE id = ?",
        "SELECT COUNT(*) AS v FROM dca_executions WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM dca_plans WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM cashflow_schedules WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM asset_balance_logs WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM transaction_lots WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ledger_snapshots WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM transfers WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM transactions WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM daily_expenses WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM tags WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM budgets WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM assets WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM account_permissions WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM accounts WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM import_rules WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM categories WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM category_seed_state WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM tag_seed_state WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM savings_goals WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM mcp_server_tool WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM mcp_server WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_session_summaries WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_traces WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_sessions WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_consumed_nonces WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_skills WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_news_reports WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_insight_dismissals WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_insight_push_prefs WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ai_user_memories WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM im_push_outbox WHERE mf_user_id = ?",
        "SELECT COUNT(*) AS v FROM im_pending_actions WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM im_bot_instances WHERE mf_user_id = ?",
        "SELECT COUNT(*) AS v FROM im_bot_bindings WHERE mf_user_id = ?",
        "SELECT COUNT(*) AS v FROM job_run_logs WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM scheduled_jobs WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM user_notification_channels WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM async_tasks WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM notifications WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ledger_members WHERE user_id = ?",
        "SELECT COUNT(*) AS v FROM ledgers WHERE owner_id = ?",
        NULL};
    for (int i = 0; verify_zero_sqls[i]; i++) {
        assert(query_int64(pool, verify_zero_sqls[i], al_s) == 0);
    }
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM ai_settings WHERE id = 1", NULL) == 1);
    char bob_s[32];
    snprintf(bob_s, sizeof(bob_s), "%lld", (long long)bob_id);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", bob_s) == 1);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM savings_goals WHERE user_id = ?", bob_s) == 1);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM im_push_outbox WHERE mf_user_id = ?", bob_s) == 1);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_purge_inspect_and_execute_full_42_tables\n");
}

static void
test_purge_last_active_admin_guard_with_disabled_admin(void)
{
    const char*      db_path = "/tmp/test_user_purge_admin.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t active_admin = insert_get_id(
        pool, "INSERT INTO users (username, password, role, disabled) VALUES ('adm1', 'x', 'admin', 0) RETURNING id", (const char*[]){NULL});
    insert_get_id(
        pool, "INSERT INTO users (username, password, role, disabled) VALUES ('adm_off', 'x', 'admin', 1) RETURNING id", (const char*[]){NULL});

    mf_user_purge_options_t opts = {0};
    char                    err[512] = {0};
    assert(mf_user_purge_execute(pool, active_admin, &opts, NULL, err, sizeof(err)) == -2);

    char a_s[32];
    snprintf(a_s, sizeof(a_s), "%lld", (long long)active_admin);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", a_s) == 1);

    opts.force_last_admin = true;
    assert(mf_user_purge_execute(pool, active_admin, &opts, NULL, err, sizeof(err)) == 0);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", a_s) == 0);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_purge_last_active_admin_guard_with_disabled_admin\n");
}

static void
test_purge_shared_ledger_transfer_option1_collision_safe(void)
{
    const char*      db_path = "/tmp/test_user_purge_transfer.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t alice_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('alice', 'x', 'user') RETURNING id", (const char*[]){NULL});
    int64_t bob_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('bob', 'x', 'user') RETURNING id", (const char*[]){NULL});
    char al_s[32], bob_s[32];
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_id);
    snprintf(bob_s, sizeof(bob_s), "%lld", (long long)bob_id);

    /* Private default ledger for alice + private default ledger for bob */
    int64_t l_priv = insert_get_id(
        pool, "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'AlicePriv', 1) RETURNING id", (const char*[]){al_s, NULL});
    int64_t l_bob_priv = insert_get_id(
        pool, "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'BobPriv', 1) RETURNING id", (const char*[]){bob_s, NULL});
    (void)l_bob_priv;
    char l_priv_s[32];
    snprintf(l_priv_s, sizeof(l_priv_s), "%lld", (long long)l_priv);
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')", (const char*[]){l_priv_s, al_s, NULL});

    /* Shared ledger owned by alice (initially is_default=1 to verify cleared on transfer!) */
    int64_t l_shared = insert_get_id(
        pool, "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'FamilyShared', 1) RETURNING id", (const char*[]){al_s, NULL});
    char ls[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)l_shared);
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')", (const char*[]){ls, al_s, NULL});
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'editor')", (const char*[]){ls, bob_s, NULL});

    /* Same-name accounts for alice and bob in shared ledger */
    int64_t acc_al = insert_get_id(
        pool, "INSERT INTO accounts (user_id, ledger_id, name) VALUES (?, ?, '招行卡') RETURNING id", (const char*[]){al_s, ls, NULL});
    int64_t acc_bob = insert_get_id(
        pool, "INSERT INTO accounts (user_id, ledger_id, name) VALUES (?, ?, '招行卡') RETURNING id", (const char*[]){bob_s, ls, NULL});
    char acc_al_s[32], acc_bob_s[32];
    snprintf(acc_al_s, sizeof(acc_al_s), "%lld", (long long)acc_al);
    snprintf(acc_bob_s, sizeof(acc_bob_s), "%lld", (long long)acc_bob);

    /* Alice owns expense category '餐饮' (shared ledger V036 enforces unique name/type per ledger),
     * while both Alice and Bob hold budgets on that same category (budgets UNIQUE is per user!).
     * Also Bob owns root '通用' and has child ('咖啡', 'transaction') while Alice has ('咖啡', 'expense')
     * under Bob's root, exercising UNIQUE(user_id, name, parent_id) disambiguation on transfer! */
    int64_t cat_al_root = insert_get_id(
        pool, "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, '餐饮', 'expense', ?) RETURNING id", (const char*[]){al_s, ls, NULL});
    char car_s[32];
    snprintf(car_s, sizeof(car_s), "%lld", (long long)cat_al_root);
    int64_t cat_bob_parent = insert_get_id(
        pool, "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, '通用', 'expense', ?) RETURNING id", (const char*[]){bob_s, ls, NULL});
    char cbps[32];
    snprintf(cbps, sizeof(cbps), "%lld", (long long)cat_bob_parent);
    insert_get_id(
        pool, "INSERT INTO categories (user_id, name, parent_id, type, ledger_id) VALUES (?, '咖啡', ?, 'transaction', ?) RETURNING id", (const char*[]){bob_s, cbps, ls, NULL});
    insert_get_id(
        pool, "INSERT INTO categories (user_id, name, parent_id, type, ledger_id) VALUES (?, '咖啡', ?, 'expense', ?) RETURNING id", (const char*[]){al_s, cbps, ls, NULL});
    int64_t cat_al_asset = insert_get_id(
        pool, "INSERT INTO categories (user_id, name, type, asset_type, ledger_id) VALUES (?, '活期', 'asset', 'cash', ?) RETURNING id", (const char*[]){al_s, ls, NULL});
    char caa_s[32];
    snprintf(caa_s, sizeof(caa_s), "%lld", (long long)cat_al_asset);

    /* Assets: bob owns an asset pointing to alice's account & category */
    int64_t asset_al = insert_get_id(
        pool, "INSERT INTO assets (user_id, category_id, name, account_id, ledger_id) VALUES (?, ?, 'AliceCash', ?, ?) RETURNING id",
        (const char*[]){al_s, caa_s, acc_al_s, ls, NULL});
    int64_t asset_bob = insert_get_id(
        pool, "INSERT INTO assets (user_id, category_id, name, account_id, ledger_id) VALUES (?, ?, 'BobAssetInAliceAcc', ?, ?) RETURNING id",
        (const char*[]){bob_s, caa_s, acc_al_s, ls, NULL});
    char aas[32], abs[32];
    snprintf(aas, sizeof(aas), "%lld", (long long)asset_al);
    snprintf(abs, sizeof(abs), "%lld", (long long)asset_bob);

    /* Tag + daily_expense + budget collision for both alice and bob on '餐饮' */
    int64_t exp_al = insert_get_id(
        pool, "INSERT INTO daily_expenses (user_id, category_id, asset_id, expense_type, amount, expense_date, ledger_id) VALUES (?, ?, ?, 'expense', 66, '2026-11-05', ?) RETURNING id",
        (const char*[]){al_s, car_s, aas, ls, NULL});
    insert_get_id(
        pool, "INSERT INTO daily_expenses (user_id, category_id, asset_id, expense_type, amount, expense_date, ledger_id) VALUES (?, ?, ?, 'expense', 22, '2026-11-06', ?) RETURNING id",
        (const char*[]){bob_s, car_s, abs, ls, NULL});
    char eas[32];
    snprintf(eas, sizeof(eas), "%lld", (long long)exp_al);
    int64_t tag_al = insert_get_id(
        pool, "INSERT INTO tags (user_id, name) VALUES (?, 'SharedTag') RETURNING id", (const char*[]){al_s, NULL});
    char tas[32];
    snprintf(tas, sizeof(tas), "%lld", (long long)tag_al);
    exec_ok(pool, "INSERT INTO expense_tags (expense_id, tag_id) VALUES (?, ?)", (const char*[]){eas, tas, NULL});
    exec_ok(pool, "INSERT INTO budgets (user_id, ledger_id, category_id, monthly_limit) VALUES (?, ?, ?, 300)", (const char*[]){al_s, ls, car_s, NULL});
    exec_ok(pool, "INSERT INTO budgets (user_id, ledger_id, category_id, monthly_limit) VALUES (?, ?, ?, 800)", (const char*[]){bob_s, ls, car_s, NULL});

    /* Default delete without transfer must reject with -2 naming FamilyShared */
    mf_user_purge_options_t opts = {0};
    char                    err[512] = {0};
    assert(mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err)) == -2);
    assert(strstr(err, "FamilyShared") != NULL);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", al_s) == 1);

    /* Option 1 transfer to bob */
    opts.transfer_ledgers_to_uid = bob_id;
    memset(err, 0, sizeof(err));
    int rc = mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err));
    if (rc != 0) {
        fprintf(stderr, "transfer failed: %s\n", err);
    }
    assert(rc == 0);

    /* Verify outcomes */
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", al_s) == 0);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM ledgers WHERE id = ?", l_priv_s) == 0);
    assert(query_int64(pool, "SELECT owner_id AS v FROM ledgers WHERE id = ?", ls) == bob_id);
    assert(query_int64(pool, "SELECT is_default AS v FROM ledgers WHERE id = ?", ls) == 0);
    assert(query_int64_2(pool, "SELECT COUNT(*) AS v FROM ledger_members WHERE ledger_id = ? AND user_id = ? AND role = 'owner'", ls, bob_s) == 1);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM ledger_members WHERE ledger_id = ?", ls) == 1);
    assert(query_int64(pool, "SELECT user_id AS v FROM ledger_members WHERE ledger_id = ?", ls) == bob_id);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM accounts WHERE ledger_id = ?", ls) == 2);
    assert(query_int64_2(pool, "SELECT COUNT(*) AS v FROM accounts WHERE ledger_id = ? AND user_id = ?", ls, bob_s) == 2);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM assets WHERE ledger_id = ?", ls) == 2);
    assert(query_int64(pool, "SELECT user_id AS v FROM assets WHERE id = ?", aas) == bob_id);
    assert(query_int64(pool, "SELECT user_id AS v FROM daily_expenses WHERE id = ?", eas) == bob_id);
    assert(query_int64(pool, "SELECT category_id AS v FROM daily_expenses WHERE id = ?", eas) == cat_al_root);
    assert(query_int64(pool, "SELECT user_id AS v FROM categories WHERE id = ?", car_s) == bob_id);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM expense_tags WHERE expense_id = ?", eas) == 1);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM budgets WHERE ledger_id = ?", ls) == 1);
    assert(query_int64(pool, "SELECT CAST(monthly_limit AS INTEGER) AS v FROM budgets WHERE ledger_id = ?", ls) == 800);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM ledgers WHERE owner_id = ? AND is_default = 1", bob_s) == 1);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_purge_shared_ledger_transfer_option1_collision_safe\n");
}

static void
test_purge_non_owner_member_cross_user_refs(void)
{
    const char*      db_path = "/tmp/test_user_purge_member_ref.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t carol_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('carol', 'x', 'user') RETURNING id", (const char*[]){NULL});
    int64_t alice_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('alice', 'x', 'user') RETURNING id", (const char*[]){NULL});
    char cs[32], al_s[32];
    snprintf(cs, sizeof(cs), "%lld", (long long)carol_id);
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_id);

    int64_t l_carol = insert_get_id(
        pool, "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'CarolLedger', 1) RETURNING id", (const char*[]){cs, NULL});
    char lcs[32];
    snprintf(lcs, sizeof(lcs), "%lld", (long long)l_carol);
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')", (const char*[]){lcs, cs, NULL});
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'editor')", (const char*[]){lcs, al_s, NULL});

    int64_t acc_al = insert_get_id(
        pool, "INSERT INTO accounts (user_id, ledger_id, name) VALUES (?, ?, 'AliceSharedAcc') RETURNING id", (const char*[]){al_s, lcs, NULL});
    int64_t cat_al = insert_get_id(
        pool, "INSERT INTO categories (user_id, name, type, asset_type, ledger_id) VALUES (?, 'AliceAssetCat', 'asset', 'stock', ?) RETURNING id", (const char*[]){al_s, lcs, NULL});
    char acs[32], cts[32];
    snprintf(acs, sizeof(acs), "%lld", (long long)acc_al);
    snprintf(cts, sizeof(cts), "%lld", (long long)cat_al);

    int64_t carol_asset = insert_get_id(
        pool, "INSERT INTO assets (user_id, category_id, name, account_id, ledger_id) VALUES (?, ?, 'CarolStock', ?, ?) RETURNING id",
        (const char*[]){cs, cts, acs, lcs, NULL});
    char cass[32];
    snprintf(cass, sizeof(cass), "%lld", (long long)carol_asset);

    /* Default execute must block with -2 citing CarolLedger */
    mf_user_purge_options_t opts = {0};
    char                    err[512] = {0};
    assert(mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err)) == -2);
    assert(strstr(err, "CarolLedger") != NULL);

    /* With reassign_member_refs=true, referenced entities move to carol cleanly */
    opts.reassign_member_refs = true;
    memset(err, 0, sizeof(err));
    int rc = mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err));
    assert(rc == 0);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", al_s) == 0);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM assets WHERE id = ?", cass) == 1);
    assert(query_int64(pool, "SELECT user_id AS v FROM accounts WHERE id = ?", acs) == carol_id);
    assert(query_int64(pool, "SELECT user_id AS v FROM categories WHERE id = ?", cts) == carol_id);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_purge_non_owner_member_cross_user_refs\n");
}

static void
test_purge_empty_shared_ledger_guard(void)
{
    const char*      db_path = "/tmp/test_user_purge_empty_shared.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t alice_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('alice', 'x', 'user') RETURNING id", (const char*[]){NULL});
    int64_t bob_id = insert_get_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('bob', 'x', 'user') RETURNING id", (const char*[]){NULL});
    char al_s[32], bob_s[32];
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_id);
    snprintf(bob_s, sizeof(bob_s), "%lld", (long long)bob_id);

    int64_t lid = insert_get_id(
        pool, "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'EmptyShared', 1) RETURNING id", (const char*[]){al_s, NULL});
    char ls[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)lid);
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')", (const char*[]){ls, al_s, NULL});
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'viewer')", (const char*[]){ls, bob_s, NULL});

    mf_user_purge_options_t opts = {0};
    char                    err[512] = {0};
    assert(mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err)) == -2);

    opts.force_shared_ledgers = true;
    assert(mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err)) == 0);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM ledgers WHERE id = ?", ls) == 0);
    assert(query_int64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", bob_s) == 1);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_purge_empty_shared_ledger_guard\n");
}

int
main(void)
{
    test_purge_inspect_and_execute_full_42_tables();
    test_purge_last_active_admin_guard_with_disabled_admin();
    test_purge_shared_ledger_transfer_option1_collision_safe();
    test_purge_non_owner_member_cross_user_refs();
    test_purge_empty_shared_ledger_guard();
    printf("ALL test_user_purge checks passed!\n");
    return 0;
}
