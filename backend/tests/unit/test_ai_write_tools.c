#include "common/db.h"
#include "config/secret.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "services/ai/policy/confirmation.h"
#include "services/ai/policy/policy.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/tool_helpers.h"
#include "services/ai/workflows/cashflow_forecast.h"
#include "services/ai/workflows/financial_health.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_write_tools.db";

static csilk_db_pool_t*
setup_db(void)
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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_ai_write_tools_32");
    ai_confirmation_set_secret("test_ai_confirm_secret_32_bytes_!");
    ai_confirmation_reset_nonce_cache();

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
seed_data(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) VALUES "
                         "(1, 'alice', 'h', 'user'), (2, 'bob', 'h', 'user')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
               "(1, '主账本', 1, 'CNY', 1), (2, 'Bob账本', 2, 'CNY', 1)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
               "(1, 1, 'owner'), (2, 2, 'owner')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES "
               "(100, 1, 1, '默认账户', 'cash_wallet'), "
               "(200, 2, 2, '默认账户', 'cash_wallet')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO categories (id, user_id, name, type, asset_type, icon, ledger_id) VALUES "
               "(10, 1, '现金', 'asset', 'cash', 'ph:wallet', 1), "
               "(11, 1, '基金', 'asset', 'fund', 'ph:chart-line', 1), "
               "(12, 1, '餐饮', 'expense', 'cash', 'ph:fork-knife', 1), "
               "(13, 1, '交通', 'expense', 'cash', 'ph:car', 1)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, "
               "current_value, quantity, cost_basis, net_value, currency) VALUES "
               "(101, 1, 10, 100, 1, '现金钱包', 5000.0, 1.0, 5000.0, 5000.0, 'CNY'), "
               "(102, 1, 11, 100, 1, '沪深300ETF', 1000.0, 1000.0, 1000.0, 1.0, 'CNY'), "
               "(201, 2, 10, 200, 2, 'Bob钱包', 3000.0, 1.0, 3000.0, 3000.0, 'CNY')") == 0);
}

static csilk_json_t*
call_tool_json(ai_tool_context_t* ctx, const char* name, csilk_json_t* args)
{
    ai_policy_reset_frequency_limits();
    char* raw = ai_tool_dispatch_parsed(ctx, name, args);
    assert(raw != NULL);
    csilk_json_t* obj = csilk_json_parse(raw);
    free(raw);
    assert(obj != NULL);
    return obj;
}

static csilk_json_t*
confirm_from_propose(ai_tool_context_t* ctx, const char* action_type, const csilk_json_t* prop)
{
    const char* confirm_tool = ai_tool_find_confirm_tool_by_action(action_type);
    assert(confirm_tool != NULL);

    const char* token = csilk_json_get_string(prop, "draft_token");
    const char* dargs_str = csilk_json_get_string(prop, "draft_args_json");
    assert(token && token[0]);
    assert(dargs_str && dargs_str[0]);

    csilk_json_t* parsed = csilk_json_parse(dargs_str);
    assert(parsed != NULL);
    csilk_json_t* cargs = csilk_json_copy(parsed);
    csilk_json_free(parsed);
    assert(cargs != NULL);
    csilk_json_add_string(cargs, "draft_token", token);

    csilk_json_t* res = call_tool_json(ctx, confirm_tool, cargs);
    if (!csilk_json_get_bool(res, "success")) {
        char* dbg = csilk_json_serialize(res, NULL);
        fprintf(stderr, "confirm %s (%s) returned: %s\n", action_type, confirm_tool, dbg ? dbg : "null");
        free(dbg);
    }
    csilk_json_free(cargs);
    return res;
}

static void
test_registry_invariants(void)
{
    printf("Testing tool registry invariants...\n");
    size_t count = 0;
    (void)ai_tool_list_all(&count);
    assert(count > 30 && count <= AI_TOOL_MAX_TOOLS);

    static const char* const kActions[] = {
        "update_daily_expense",
        "delete_daily_expense",
        "update_transaction",
        "delete_transaction",
        "create_asset",
        "update_asset",
        "delete_asset",
        "set_budget",
        "delete_budget",
        "delete_savings_goal",
        "create_dca_plan",
        "update_dca_plan",
        "toggle_dca_plan",
        "delete_dca_plan",
    };
    for (size_t i = 0; i < sizeof(kActions) / sizeof(kActions[0]); i++) {
        const char* cname = ai_tool_find_confirm_tool_by_action(kActions[i]);
        assert(cname != NULL);
        const ai_tool_t* t = ai_tool_find(cname);
        assert(t != NULL);
        assert(t->internal_only == true);
        assert(t->is_mutation == true);
    }
    printf("  [OK] all 14 confirm tools registered with internal_only=true\n");
}

static void
test_expense_update_delete_loop(csilk_db_pool_t* pool, ai_tool_context_t* ctx)
{
    printf("Testing expense propose update/delete + balance rollback...\n");
    /* 1. Create an expense (amount 100 -> asset 101 becomes 4900) */
    csilk_json_t* p1_args = csilk_json_object();
    csilk_json_add_number(p1_args, "amount", 100.0);
    csilk_json_add_string(p1_args, "type", "expense");
    csilk_json_add_string(p1_args, "category_name", "餐饮");
    csilk_json_add_string(p1_args, "asset_name", "现金钱包");
    csilk_json_add_string(p1_args, "note", "午饭");
    csilk_json_t* p1 = call_tool_json(ctx, "propose_daily_expense", p1_args);
    csilk_json_free(p1_args);
    assert(csilk_json_get_bool(p1, "propose_success"));
    csilk_json_t* c1 = confirm_from_propose(ctx, "daily_expense", p1);
    csilk_json_free(p1);
    if (!csilk_json_get_bool(c1, "success")) {
        char* dbg = csilk_json_serialize(c1, NULL);
        fprintf(stderr, "c1 failed: %s\n", dbg ? dbg : "null");
        free(dbg);
    }
    assert(csilk_json_get_bool(c1, "success"));
    int64_t exp_id = db_get_int(c1, "id");
    csilk_json_free(c1);

    /* 2. Propose update amount 100 -> 250 + category 交通 */
    csilk_json_t* pu_args = csilk_json_object();
    csilk_json_add_number(pu_args, "expense_id", (double)exp_id);
    csilk_json_add_number(pu_args, "amount", 250.0);
    csilk_json_add_string(pu_args, "category_name", "交通");
    csilk_json_t* pu = call_tool_json(ctx, "propose_update_daily_expense", pu_args);
    csilk_json_free(pu_args);
    assert(csilk_json_get_bool(pu, "propose_success"));
    assert(strcmp(csilk_json_get_string(pu, "operation"), "update") == 0);
    const csilk_json_t* diff = csilk_json_get(pu, "diff");
    assert(diff && csilk_json_array_size(diff) >= 2);

    /* Security: tampering amount fails HMAC */
    csilk_json_t* tampered = csilk_json_parse(csilk_json_get_string(pu, "draft_args_json"));
    csilk_json_t* bad_amt = csilk_json_object();
    for (size_t i = 0; i < csilk_json_object_size(tampered); i++) {
        const char* k = csilk_json_object_key(tampered, i);
        if (strcmp(k, "amount") == 0) {
            csilk_json_add_number(bad_amt, k, 9999.0);
        } else {
            csilk_json_add_object(
                bad_amt, k, csilk_json_copy((csilk_json_t*)csilk_json_object_val(tampered, i)));
        }
    }
    csilk_json_free(tampered);
    csilk_json_add_string(bad_amt, "draft_token", csilk_json_get_string(pu, "draft_token"));
    csilk_json_t* bad_res = call_tool_json(ctx, "confirm_proposed_update_expense", bad_amt);
    csilk_json_free(bad_amt);
    assert(csilk_json_get_string(bad_res, "error") != NULL);
    csilk_json_free(bad_res);

    /* Confirm valid update */
    csilk_json_t* cu = confirm_from_propose(ctx, "update_daily_expense", pu);
    assert(csilk_json_get_bool(cu, "success"));
    csilk_json_free(cu);

    /* Replay check */
    csilk_json_t* cu_replay = confirm_from_propose(ctx, "update_daily_expense", pu);
    assert(csilk_json_get_string(cu_replay, "error") != NULL);
    csilk_json_free(cu_replay);
    csilk_json_free(pu);

    /* Asset 101 balance must now be 5000 - 250 = 4750 */
    csilk_json_t* a_arr = asset_get_raw(pool, 1, 101);
    assert(fabs(db_get_num(csilk_json_array_get(a_arr, 0), "current_value") - 4750.0) < 0.01);
    csilk_json_free(a_arr);

    /* 3. Propose & confirm delete -> balance rolls back to 5000 */
    csilk_json_t* pd_args = csilk_json_object();
    csilk_json_add_number(pd_args, "expense_id", (double)exp_id);
    csilk_json_t* pd = call_tool_json(ctx, "propose_delete_daily_expense", pd_args);
    csilk_json_free(pd_args);
    assert(csilk_json_get_bool(pd, "propose_success"));
    assert(strcmp(csilk_json_get_string(pd, "operation"), "delete") == 0);
    assert(csilk_json_get_string(pd, "danger_warning") != NULL);
    csilk_json_t* cd = confirm_from_propose(ctx, "delete_daily_expense", pd);
    csilk_json_free(pd);
    assert(csilk_json_get_bool(cd, "success"));
    csilk_json_free(cd);

    a_arr = asset_get_raw(pool, 1, 101);
    assert(fabs(db_get_num(csilk_json_array_get(a_arr, 0), "current_value") - 5000.0) < 0.01);
    csilk_json_free(a_arr);
    printf("  [OK] expense update/delete + security checks passed\n");
}

static void
test_tx_and_asset_and_budget_and_dca(csilk_db_pool_t* pool, ai_tool_context_t* ctx)
{
    printf("Testing transaction, asset, budget, savings goal, and DCA write loops...\n");

    /* --- Transaction create -> update -> delete --- */
    csilk_json_t* txp_args = csilk_json_object();
    csilk_json_add_string(txp_args, "transaction_type", "buy");
    csilk_json_add_number(txp_args, "amount", 500.0);
    csilk_json_add_number(txp_args, "asset_id", 102);
    csilk_json_add_number(txp_args, "linked_asset_id", 101);
    csilk_json_add_number(txp_args, "quantity", 500.0);
    csilk_json_t* txp = call_tool_json(ctx, "propose_transaction", txp_args);
    csilk_json_free(txp_args);
    csilk_json_t* txc = confirm_from_propose(ctx, "transaction", txp);
    csilk_json_free(txp);
    assert(csilk_json_get_bool(txc, "success"));
    int64_t tx_id = db_get_int(txc, "id");
    csilk_json_free(txc);

    csilk_json_t* txu_args = csilk_json_object();
    csilk_json_add_number(txu_args, "tx_id", (double)tx_id);
    csilk_json_add_number(txu_args, "amount", 600.0);
    csilk_json_add_number(txu_args, "quantity", 600.0);
    csilk_json_t* txu = call_tool_json(ctx, "propose_update_transaction", txu_args);
    csilk_json_free(txu_args);
    assert(csilk_json_get_bool(txu, "propose_success"));
    csilk_json_t* txuc = confirm_from_propose(ctx, "update_transaction", txu);
    csilk_json_free(txu);
    assert(csilk_json_get_bool(txuc, "success"));
    csilk_json_free(txuc);

    csilk_json_t* txd_args = csilk_json_object();
    csilk_json_add_number(txd_args, "tx_id", (double)tx_id);
    csilk_json_t* txd = call_tool_json(ctx, "propose_delete_transaction", txd_args);
    csilk_json_free(txd_args);
    csilk_json_t* txdc = confirm_from_propose(ctx, "delete_transaction", txd);
    csilk_json_free(txd);
    assert(csilk_json_get_bool(txdc, "success"));
    csilk_json_free(txdc);

    /* --- Asset create -> update -> delete --- */
    csilk_json_t* ac_args = csilk_json_object();
    csilk_json_add_string(ac_args, "name", "招行活期宝");
    csilk_json_add_string(ac_args, "category_name", "现金");
    csilk_json_add_number(ac_args, "current_value", 2000.0);
    csilk_json_t* acp = call_tool_json(ctx, "propose_create_asset", ac_args);
    csilk_json_free(ac_args);
    csilk_json_t* acc = confirm_from_propose(ctx, "create_asset", acp);
    csilk_json_free(acp);
    assert(csilk_json_get_bool(acc, "success"));
    int64_t new_aid = db_get_int(acc, "id");
    assert(new_aid > 0);
    csilk_json_free(acc);

    csilk_json_t* au_args = csilk_json_object();
    csilk_json_add_number(au_args, "asset_id", (double)new_aid);
    csilk_json_add_number(au_args, "current_value", 2500.0);
    csilk_json_add_string(au_args, "note", "调额");
    csilk_json_t* aup = call_tool_json(ctx, "propose_update_asset", au_args);
    csilk_json_free(au_args);
    csilk_json_t* auc = confirm_from_propose(ctx, "update_asset", aup);
    csilk_json_free(aup);
    assert(csilk_json_get_bool(auc, "success"));
    csilk_json_free(auc);

    /* Cross-user isolation check on Bob's asset 201 */
    csilk_json_t* iso_args = csilk_json_object();
    csilk_json_add_number(iso_args, "asset_id", 201.0);
    csilk_json_t* iso_p = call_tool_json(ctx, "propose_delete_asset", iso_args);
    csilk_json_free(iso_args);
    assert(csilk_json_get_string(iso_p, "error") != NULL);
    csilk_json_free(iso_p);

    csilk_json_t* ad_args = csilk_json_object();
    csilk_json_add_number(ad_args, "asset_id", (double)new_aid);
    csilk_json_t* adp = call_tool_json(ctx, "propose_delete_asset", ad_args);
    csilk_json_free(ad_args);
    csilk_json_t* adc = confirm_from_propose(ctx, "delete_asset", adp);
    csilk_json_free(adp);
    assert(csilk_json_get_bool(adc, "success"));
    csilk_json_free(adc);

    /* --- Budget set (create + update diff) -> delete --- */
    csilk_json_t* bs_args = csilk_json_object();
    csilk_json_add_number(bs_args, "monthly_limit", 1500.0);
    csilk_json_add_string(bs_args, "category_name", "餐饮");
    csilk_json_t* bsp = call_tool_json(ctx, "propose_set_budget", bs_args);
    csilk_json_free(bs_args);
    csilk_json_t* bsc = confirm_from_propose(ctx, "set_budget", bsp);
    csilk_json_free(bsp);
    assert(csilk_json_get_bool(bsc, "success"));
    int64_t bid = db_get_int(bsc, "id");
    csilk_json_free(bsc);

    csilk_json_t* bd_args = csilk_json_object();
    csilk_json_add_number(bd_args, "budget_id", (double)bid);
    csilk_json_t* bdp = call_tool_json(ctx, "propose_delete_budget", bd_args);
    csilk_json_free(bd_args);
    csilk_json_t* bdc = confirm_from_propose(ctx, "delete_budget", bdp);
    csilk_json_free(bdp);
    assert(csilk_json_get_bool(bdc, "success"));
    csilk_json_free(bdc);

    /* --- Savings goal create -> delete --- */
    csilk_json_t* sg_args = csilk_json_object();
    csilk_json_add_string(sg_args, "name", "测试目标");
    csilk_json_add_number(sg_args, "target_amount", 10000.0);
    csilk_json_t* sgp = call_tool_json(ctx, "propose_savings_goal", sg_args);
    csilk_json_free(sg_args);
    csilk_json_t* sgc = confirm_from_propose(ctx, "savings_goal", sgp);
    csilk_json_free(sgp);
    int64_t gid = db_get_int(sgc, "id");
    csilk_json_free(sgc);

    csilk_json_t* sgd_args = csilk_json_object();
    csilk_json_add_number(sgd_args, "goal_id", (double)gid);
    csilk_json_t* sgdp = call_tool_json(ctx, "propose_delete_savings_goal", sgd_args);
    csilk_json_free(sgd_args);
    csilk_json_t* sgdc = confirm_from_propose(ctx, "delete_savings_goal", sgdp);
    csilk_json_free(sgdp);
    assert(csilk_json_get_bool(sgdc, "success"));
    csilk_json_free(sgdc);

    /* --- DCA create -> update -> toggle -> delete --- */
    csilk_json_t* dca_c_args = csilk_json_object();
    csilk_json_add_string(dca_c_args, "name", "每月定投300");
    csilk_json_add_number(dca_c_args, "amount", 500.0);
    csilk_json_add_string(dca_c_args, "frequency", "monthly");
    csilk_json_add_number(dca_c_args, "day_of_period", 15.0);
    csilk_json_add_number(dca_c_args, "target_asset_id", 102.0);
    csilk_json_add_number(dca_c_args, "funding_asset_id", 101.0);
    csilk_json_t* dca_cp = call_tool_json(ctx, "propose_create_dca_plan", dca_c_args);
    csilk_json_free(dca_c_args);
    csilk_json_t* dca_cc = confirm_from_propose(ctx, "create_dca_plan", dca_cp);
    csilk_json_free(dca_cp);
    assert(csilk_json_get_bool(dca_cc, "success"));
    int64_t pid = db_get_int(dca_cc, "id");
    assert(pid > 0);
    csilk_json_free(dca_cc);

    csilk_json_t* dca_u_args = csilk_json_object();
    csilk_json_add_number(dca_u_args, "plan_id", (double)pid);
    csilk_json_add_number(dca_u_args, "amount", 800.0);
    csilk_json_t* dca_up = call_tool_json(ctx, "propose_update_dca_plan", dca_u_args);
    csilk_json_free(dca_u_args);
    csilk_json_t* dca_uc = confirm_from_propose(ctx, "update_dca_plan", dca_up);
    csilk_json_free(dca_up);
    assert(csilk_json_get_bool(dca_uc, "success"));
    csilk_json_free(dca_uc);

    csilk_json_t* dca_t_args = csilk_json_object();
    csilk_json_add_number(dca_t_args, "plan_id", (double)pid);
    csilk_json_add_string(dca_t_args, "status", "paused");
    csilk_json_t* dca_tp = call_tool_json(ctx, "propose_toggle_dca_plan", dca_t_args);
    csilk_json_free(dca_t_args);
    csilk_json_t* dca_tc = confirm_from_propose(ctx, "toggle_dca_plan", dca_tp);
    csilk_json_free(dca_tp);
    assert(csilk_json_get_bool(dca_tc, "success"));
    csilk_json_free(dca_tc);

    csilk_json_t* dca_d_args = csilk_json_object();
    csilk_json_add_number(dca_d_args, "plan_id", (double)pid);
    csilk_json_t* dca_dp = call_tool_json(ctx, "propose_delete_dca_plan", dca_d_args);
    csilk_json_free(dca_d_args);
    csilk_json_t* dca_dc = confirm_from_propose(ctx, "delete_dca_plan", dca_dp);
    csilk_json_free(dca_dp);
    assert(csilk_json_get_bool(dca_dc, "success"));
    csilk_json_free(dca_dc);

    (void)pool;
    printf("  [OK] all transaction/asset/budget/goal/DCA loops passed\n");
}

static void
test_ledger_isolation_and_rbac_guards(csilk_db_pool_t* pool)
{
    /* User 1 owns a second ledger (3) with account 300, asset 301, expense 302, budget 303 */
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
                         "(3, '副账本', 1, 'CNY', 0)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(3, 1, 'owner')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES "
                         "(300, 1, 3, '副账户', 'cash_wallet')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, "
               "current_value, quantity, cost_basis, net_value, currency) VALUES "
               "(301, 1, 10, 300, 3, '副钱包', 2000.0, 1.0, 2000.0, 2000.0, 'CNY')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO daily_expenses (id, user_id, ledger_id, category_id, asset_id, "
               "expense_type, amount, currency, expense_date, note) VALUES "
               "(302, 1, 3, 12, 301, 'expense', 50.0, 'CNY', '2026-12-01', 'cross')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO budgets (id, user_id, ledger_id, category_id, "
                         "monthly_limit) VALUES (303, 1, 3, 12, 500.0)") == 0);

    /* Active context scoped to ledger 1 must reject cross-ledger modify/delete proposals */
    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 999, NULL);
    assert(ctx != NULL);
    csilk_json_add_int(ctx->metadata, "ledger_id", 1);

    csilk_json_t* ea = csilk_json_object();
    csilk_json_add_number(ea, "expense_id", 302);
    csilk_json_add_number(ea, "amount", 99);
    csilk_json_t* er = call_tool_json(ctx, "propose_update_daily_expense", ea);
    csilk_json_free(ea);
    assert(csilk_json_get_int(er, "code") == 1004);
    csilk_json_free(er);

    csilk_json_t* ed = csilk_json_object();
    csilk_json_add_number(ed, "expense_id", 302);
    csilk_json_t* edr = call_tool_json(ctx, "propose_delete_daily_expense", ed);
    csilk_json_free(ed);
    assert(csilk_json_get_int(edr, "code") == 1004);
    csilk_json_free(edr);

    csilk_json_t* aa = csilk_json_object();
    csilk_json_add_number(aa, "asset_id", 301);
    csilk_json_add_string(aa, "name", "Hijack");
    csilk_json_t* ar = call_tool_json(ctx, "propose_update_asset", aa);
    csilk_json_free(aa);
    assert(csilk_json_get_int(ar, "code") == 1004);
    csilk_json_free(ar);

    csilk_json_t* ad = csilk_json_object();
    csilk_json_add_number(ad, "asset_id", 301);
    csilk_json_t* adr = call_tool_json(ctx, "propose_delete_asset", ad);
    csilk_json_free(ad);
    assert(csilk_json_get_int(adr, "code") == 1004);
    csilk_json_free(adr);

    csilk_json_t* bd = csilk_json_object();
    csilk_json_add_number(bd, "budget_id", 303);
    csilk_json_add_number(bd, "ledger_id", 1);
    csilk_json_t* bdr = call_tool_json(ctx, "propose_delete_budget", bd);
    csilk_json_free(bd);
    assert(csilk_json_get_int(bdr, "code") == 1004);
    csilk_json_free(bdr);

    ai_tool_context_free(ctx);
    printf("  [OK] cross-ledger update/delete isolation guards passed\n");
}

static void
test_stage3_fx_adr006_web_and_workflows(csilk_db_pool_t* pool)
{
    /* 1. FX helper & multi-currency summary/health */
    assert(fabs(ai_tool_to_cny(100.0, "CNY") - 100.0) < 1e-6);
    double usd_in_cny = ai_tool_to_cny(100.0, "USD");
    assert(usd_in_cny > 500.0);

    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 777, NULL);
    assert(ctx != NULL);
    csilk_json_add_int(ctx->metadata, "ledger_id", 1);

    assert(csilk_db_exec(pool,
                         "INSERT OR IGNORE INTO categories (id, user_id, name, type, asset_type, icon, ledger_id) VALUES "
                         "(14, 1, '贷款', 'asset', 'loan', 'ph:bank', 1)") == 0);

    csilk_json_t* sum_before_args = csilk_json_object();
    csilk_json_t* sum_before = call_tool_json(ctx, "get_summary", sum_before_args);
    csilk_json_free(sum_before_args);
    double before_assets = db_get_num(sum_before, "total_assets");
    csilk_json_free(sum_before);

    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, "
               "current_value, quantity, cost_basis, net_value, currency) VALUES "
               "(103, 1, 10, 100, 1, '美元存款', 100.0, 1.0, 100.0, 100.0, 'USD'), "
               "(104, 1, 14, 100, 1, '房贷', 3000.0, 1.0, 3000.0, 3000.0, 'CNY')") == 0);

    csilk_json_t* sum_args = csilk_json_object();
    csilk_json_t* sum_res = call_tool_json(ctx, "get_summary", sum_args);
    csilk_json_free(sum_args);
    assert(db_get_num(sum_res, "total_assets") - before_assets > 500.0);
    csilk_json_free(sum_res);

    /* 2. ADR-006 decimal string amount confirmation on transfer & DCA */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, "
               "current_value, quantity, cost_basis, net_value, currency) VALUES "
               "(105, 1, 10, 100, 1, '备用现金', 1000.0, 1.0, 1000.0, 1000.0, 'CNY')") == 0);
    csilk_json_t* tp = csilk_json_object();
    csilk_json_add_string(tp, "from_asset_name", "现金钱包");
    csilk_json_add_string(tp, "to_asset_name", "备用现金");
    csilk_json_add_string(tp, "amount", "123.45");
    csilk_json_t* tprop = call_tool_json(ctx, "propose_transfer", tp);
    csilk_json_free(tp);
    assert(csilk_json_get_bool(tprop, "propose_success"));
    csilk_json_t* tconf = confirm_from_propose(ctx, "transfer", tprop);
    csilk_json_free(tprop);
    assert(csilk_json_get_bool(tconf, "success"));
    csilk_json_free(tconf);

    csilk_json_t* dp = csilk_json_object();
    csilk_json_add_number(dp, "target_asset_id", 102);
    csilk_json_add_number(dp, "funding_asset_id", 101);
    csilk_json_add_string(dp, "name", "ADR006定投");
    csilk_json_add_string(dp, "frequency", "monthly");
    csilk_json_add_number(dp, "day_of_period", 15);
    csilk_json_add_string(dp, "amount", "250.75");
    csilk_json_t* dprop = call_tool_json(ctx, "propose_create_dca_plan", dp);
    csilk_json_free(dp);
    assert(csilk_json_get_bool(dprop, "propose_success"));
    csilk_json_t* dconf = confirm_from_propose(ctx, "create_dca_plan", dprop);
    csilk_json_free(dprop);
    assert(csilk_json_get_bool(dconf, "success"));
    csilk_json_free(dconf);

    /* 3. Web fetch/search NULL ctx + SSRF check */
    const ai_tool_t* t_fetch = ai_tool_find("fetch_webpage");
    assert(t_fetch && t_fetch->execute);
    csilk_json_t* wargs = csilk_json_object();
    csilk_json_add_string(wargs, "url", "http://127.0.0.1/secret");
    char* wres = t_fetch->execute(t_fetch, NULL, wargs);
    csilk_json_free(wargs);
    assert(wres && strstr(wres, "forbidden_url") != NULL);
    free(wres);

    /* 4. Workflow DB math: emergency_fund target_months [1..36], anomaly 365d, budget_guard configured */
    const ai_workflow_graph_t* g_ef = ai_workflow_emergency_fund_get_graph();
    csilk_json_t* p_ef = csilk_json_object();
    csilk_json_add_number(p_ef, "target_months", 24);
    char* ef24 = g_ef->nodes[0].execute(pool, 1, p_ef, "{\"ledger_id\":1}");
    csilk_json_free(p_ef);
    assert(ef24);
    csilk_json_t* ef24_j = csilk_json_parse(ef24);
    assert((int)db_get_num(ef24_j, "target_months") == 24);
    csilk_json_free(ef24_j);
    free(ef24);

    csilk_json_t* p_ef48 = csilk_json_object();
    csilk_json_add_number(p_ef48, "target_months", 48);
    char* ef48 = g_ef->nodes[0].execute(pool, 1, p_ef48, "{\"ledger_id\":1}");
    csilk_json_free(p_ef48);
    assert(ef48);
    csilk_json_t* ef48_j = csilk_json_parse(ef48);
    assert((int)db_get_num(ef48_j, "target_months") == 6 || (int)db_get_num(ef48_j, "target_months") == 36);
    csilk_json_free(ef48_j);
    free(ef48);

    const ai_workflow_graph_t* g_ad = ai_workflow_anomaly_detect_get_graph();
    csilk_json_t* p_ad = csilk_json_object();
    csilk_json_add_number(p_ad, "lookback_days", 365);
    char* ad_res = g_ad->nodes[0].execute(pool, 1, p_ad, "{\"ledger_id\":1}");
    csilk_json_free(p_ad);
    assert(ad_res);
    csilk_json_t* ad_j = csilk_json_parse(ad_res);
    assert((int)db_get_num(ad_j, "lookback_days") == 365);
    csilk_json_free(ad_j);
    free(ad_res);

    assert(csilk_db_exec(pool,
                         "INSERT INTO budgets (id, user_id, ledger_id, category_id, monthly_limit) "
                         "VALUES (401, 1, 1, 12, 100.0)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO daily_expenses (id, user_id, ledger_id, category_id, "
                         "asset_id, expense_type, amount, currency, expense_date, note) "
                         "VALUES (402, 1, 1, 12, 101, 'expense', 95.0, 'CNY', '2025-11-10', 'old')") ==
           0);
    const ai_workflow_graph_t* g_bg = ai_workflow_budget_guard_get_graph();
    csilk_json_t* p_bg = csilk_json_object();
    csilk_json_add_string(p_bg, "month", "2025-11");
    char* bg0 = g_bg->nodes[0].execute(pool, 1, p_bg, "{\"ledger_id\":1}");
    csilk_json_free(p_bg);
    assert(bg0);
    csilk_json_t* bg0_j = csilk_json_parse(bg0);
    assert(fabs(db_get_num(bg0_j, "progress") - 1.0) < 1e-6);
    csilk_json_free(bg0_j);

    size_t        wr_sz = strlen(bg0) + 64;
    char*         wf_ctx = (char*)malloc(wr_sz);
    snprintf(wf_ctx, wr_sz, "{\"bg_collect\":%s}", bg0);
    free(bg0);
    char* bg1 = g_bg->nodes[1].execute(pool, 1, NULL, wf_ctx);
    free(wf_ctx);
    assert(bg1);
    csilk_json_t* bg1_j = csilk_json_parse(bg1);
    assert(strcmp(csilk_json_get_string(bg1_j, "overall_risk"), "warning") == 0);
    assert(fabs(db_get_num(bg1_j, "total_budget") - 100.0) < 1e-6);
    csilk_json_free(bg1_j);
    free(bg1);

    ai_tool_context_free(ctx);
    printf("  [OK] Stage 3 FX, ADR-006 amount_str, web guard & workflow DB math passed\n");
}

int
main(void)
{
    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = setup_db();
    seed_data(pool);
    ai_tool_registry_init();

    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 888, NULL);
    assert(ctx != NULL);
    csilk_json_add_int(ctx->metadata, "ledger_id", 1);

    test_registry_invariants();
    test_expense_update_delete_loop(pool, ctx);
    test_tx_and_asset_and_budget_and_dca(pool, ctx);
    test_ledger_isolation_and_rbac_guards(pool);
    test_stage3_fx_adr006_web_and_workflows(pool);

    ai_tool_context_free(ctx);
    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("All test_ai_write_tools assertions passed!\n");
    return 0;
}
