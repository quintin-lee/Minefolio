#include "services/ai/tools/registry.h"
#include "test_db_setup.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/validation.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/web_search_tool.h"
#include "services/ai/policy/confirmation.h"
#include "domain/ai/rules.h"
#include "application/skill/usecases.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "common/db.h"
#include "common/config.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    size_t expected_all;
    size_t expected_full;
    size_t expected_ro;
} registry_race_expect_t;

#include "test_ai_tools_internal1.h"

static char*
make_confirm_json(const char* draft_args_json,
                  const char* token,
                  const char* tamper_key,
                  const char* tamper_val)
{
    csilk_json_t* parsed = csilk_json_parse(draft_args_json);
    assert(parsed != NULL);
    csilk_json_t* mut = csilk_json_copy(parsed);
    csilk_json_free(parsed);
    assert(mut != NULL);
    csilk_json_t* next = NULL;
    csilk_json_t* target = mut;
    if (tamper_key && tamper_val) {
        next = csilk_json_object();
        size_t n = csilk_json_object_size(mut);
        for (size_t i = 0; i < n; i++) {
            const char*         k = csilk_json_object_key(mut, i);
            const csilk_json_t* v = csilk_json_object_val(mut, i);
            if (strcmp(k, tamper_key) == 0) {
                continue;
            }
            if (csilk_json_is_string(v)) {
                csilk_json_add_string(next, k, csilk_json_string_value(v));
            } else if (csilk_json_is_number(v)) {
                csilk_json_add_number(next, k, csilk_json_number_value(v));
            } else if (csilk_json_is_bool(v)) {
                csilk_json_add_bool(next, k, csilk_json_bool_value(v));
            }
        }
        csilk_json_add_string(next, tamper_key, tamper_val);
        target = next;
    }
    csilk_json_add_string(target, "draft_token", token);
    /* next 借用了 mut 的 key 指针，必须先序列化再释放 next 与 mut */
    char* out = csilk_json_serialize(target, NULL);
    if (next) {
        csilk_json_free(next);
    }
    csilk_json_free(mut);
    return out;
}

int
main(void)
{
    printf("=== Running Integration Unit Test: AI Tool System ===\n");
    test_ai_ssrf_url_validation();
    const char* db_file = "/tmp/test_ai_tools.db";
    init_test_db(db_file);
    csilk_db_pool_t* pool = db_get_pool();

    int64_t user_id = 1;
    int rc1 = csilk_db_exec(pool, "INSERT INTO users (id, username, password) VALUES (1, 'tester', 'hash123')");
    int rc2 = csilk_db_exec(pool, "INSERT INTO categories (id, user_id, name, type, asset_type) VALUES (1, 1, '储蓄账户', 'asset', 'cash')");
    int rc3 = csilk_db_exec(pool, "INSERT INTO categories (id, user_id, name, type, asset_type) VALUES (2, 1, '现金钱包', 'asset', 'cash')");
    int rc4 = csilk_db_exec(pool, "INSERT INTO categories (id, user_id, name, type, asset_type) VALUES (10, 1, '餐饮美食', 'expense', 'cash')");
    int rc5 = csilk_db_exec(pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency) VALUES (101, 1, 1, '招商储蓄卡', 5000.0, 'CNY')");
    int rc6 = csilk_db_exec(pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency) VALUES (102, 1, 2, '微信零钱', 500.0, 'CNY')");
    assert(rc1 == 0 && rc2 == 0 && rc3 == 0 && rc4 == 0 && rc5 == 0 && rc6 == 0);

    ai_tool_registry_init();

    /* 0. Verify confirm_* tools are NOT exposed to LLM (SEC-02) */
    printf("[Test 0] Verifying confirm tools are internal-only (not in LLM definitions)...\n");
    {
        static const char* const k_confirm_tools[] = {
            "confirm_proposed_transfer",
            "confirm_proposed_expense",
            "confirm_proposed_category",
            "confirm_proposed_tag",
            "confirm_proposed_savings_goal",
            "confirm_proposed_transaction",
            "confirm_l3_skill",
        };
        static const char* const k_propose_tools[] = {
            "propose_daily_expense",
            "propose_transfer",
            "propose_batch_actions",
            "propose_create_category",
            "propose_create_tag",
            "propose_savings_goal",
            "propose_transaction",
        };
        size_t csilk_count = 0;
        const csilk_ai_tool_t* defs = ai_tool_get_csilk_definitions(&csilk_count);
        assert(defs != NULL && csilk_count > 0);
        for (size_t i = 0; i < csilk_count; i++) {
            for (size_t k = 0; k < sizeof(k_confirm_tools) / sizeof(k_confirm_tools[0]); k++) {
                assert(strcmp(defs[i].function.name, k_confirm_tools[k]) != 0);
            }
        }

        size_t ro_cnt = 0;
        const csilk_ai_tool_t* ro_defs = ai_tool_get_readonly_csilk_definitions(&ro_cnt);
        assert(ro_defs != NULL && ro_cnt > 0);
        for (size_t i = 0; i < ro_cnt; i++) {
            for (size_t k = 0; k < sizeof(k_confirm_tools) / sizeof(k_confirm_tools[0]); k++) {
                assert(strcmp(ro_defs[i].function.name, k_confirm_tools[k]) != 0);
            }
            for (size_t k = 0; k < sizeof(k_propose_tools) / sizeof(k_propose_tools[0]); k++) {
                assert(strcmp(ro_defs[i].function.name, k_propose_tools[k]) != 0);
            }
        }

        /* 但是通过 ai_tool_find 内部仍可查到供人类交互确认调用 */
        for (size_t k = 0; k < sizeof(k_confirm_tools) / sizeof(k_confirm_tools[0]); k++) {
            const ai_tool_t* ct = ai_tool_find(k_confirm_tools[k]);
            assert(ct != NULL && ct->internal_only && ct->is_mutation && ct->requires_id);
        }
        for (size_t k = 0; k < sizeof(k_propose_tools) / sizeof(k_propose_tools[0]); k++) {
            const ai_tool_t* pt = ai_tool_find(k_propose_tools[k]);
            assert(pt != NULL && !pt->internal_only && pt->is_mutation && pt->requires_id);
        }

        /* action_type -> confirm_* 动态路由 */
        assert(strcmp(ai_tool_find_confirm_tool_by_action("daily_expense"),
                      "confirm_proposed_expense") == 0);
        assert(strcmp(ai_tool_find_confirm_tool_by_action("transfer"),
                      "confirm_proposed_transfer") == 0);
        assert(strcmp(ai_tool_find_confirm_tool_by_action("create_category"),
                      "confirm_proposed_category") == 0);
        assert(strcmp(ai_tool_find_confirm_tool_by_action("create_tag"),
                      "confirm_proposed_tag") == 0);
        assert(strcmp(ai_tool_find_confirm_tool_by_action("savings_goal"),
                      "confirm_proposed_savings_goal") == 0);
        assert(strcmp(ai_tool_find_confirm_tool_by_action("transaction"),
                      "confirm_proposed_transaction") == 0);
        assert(strcmp(ai_tool_find_confirm_tool_by_action("execute_l3_skill"),
                      "confirm_l3_skill") == 0);
        assert(ai_tool_find_confirm_tool_by_action("non_existent_action") == NULL);
    }

    test_im_bookkeeping_tool_subset();
    test_registry_thread_safety();

    ai_tool_context_t* ctx = ai_tool_context_create(pool, user_id, 1, "test_trace_123");

    /* 1. Invalid schema / Malformed JSON */
    printf("[Test 1] Testing Invalid Schema & Malformed JSON...\n");
    {
        char* res = ai_tool_dispatch(ctx, "get_assets", "{malformed_json");
        assert(res != NULL);
        assert(strstr(res, "invalid json") != NULL);
        free(res);
    }

    /* 2. Missing required field */
    printf("[Test 2] Testing Missing Required Field...\n");
    {
        char* res = ai_tool_dispatch(ctx, "get_asset_detail", "{}");
        assert(res != NULL);
        assert(strstr(res, "Missing required field") != NULL);
        free(res);
    }

    /* 3. Unknown tool */
    printf("[Test 3] Testing Unknown Tool...\n");
    {
        char* res = ai_tool_dispatch(ctx, "non_existent_tool", "{}");
        assert(res != NULL);
        assert(strstr(res, "unknown tool") != NULL);
        free(res);
    }

    /* 4. Unauthorized user */
    printf("[Test 4] Testing Unauthorized User...\n");
    {
        ai_tool_context_t* unauth_ctx = ai_tool_context_create(pool, -1, 0, NULL);
        char* res = ai_tool_dispatch(unauth_ctx, "get_assets", "{}");
        assert(res != NULL);
        assert(strstr(res, "unauthorized") != NULL || strstr(res, "invalid context") != NULL);
        free(res);
        ai_tool_context_free(unauth_ctx);
    }

    /* 5. Successful Query Tools */
    printf("[Test 5] Testing Query Tools Execution...\n");
    {
        char* res_time = ai_tool_dispatch(ctx, "get_current_time", "{}");
        assert(res_time != NULL);
        assert(strstr(res_time, "datetime") != NULL);
        free(res_time);

        char* res_assets = ai_tool_dispatch(ctx, "get_assets", "{\"page\":1,\"page_size\":10}");
        assert(res_assets != NULL);
        assert(strstr(res_assets, "\"assets\"") != NULL);
        assert(strstr(res_assets, "\"total\"") != NULL);
        free(res_assets);

        char* res_range = ai_tool_dispatch(ctx, "calculate_date_range", "{\"range_type\":\"this_month\"}");
        assert(res_range != NULL);
        assert(strstr(res_range, "start_date") != NULL);
        free(res_range);

        char* res_calc = ai_tool_dispatch(ctx, "calculate_compound_interest", "{\"principal\":10000,\"annual_rate_pct\":8.0,\"monthly_contribution\":500,\"years\":5}");
        assert(res_calc != NULL);
        assert(strstr(res_calc, "final_balance") != NULL);
        free(res_calc);
    }

    /* 6. Propose & Confirmation Token Lifecycle */
    printf("[Test 6] Testing Mutation Policy & Confirmation Token Lifecycle...\n");
    {
        /* Propose Daily Expense */
        char* prop_res = ai_tool_dispatch(ctx, "propose_daily_expense", "{\"amount\":150.0,\"category_name\":\"餐饮美食\",\"asset_name\":\"招商储蓄卡\",\"note\":\"工作日午餐\"}");
        assert(prop_res != NULL);
        assert(strstr(prop_res, "propose_success") != NULL);
        assert(strstr(prop_res, "draft_token") != NULL);

        csilk_json_t* prop_obj = csilk_json_parse(prop_res);
        assert(prop_obj != NULL);
        const char* draft_token = csilk_json_get_string(prop_obj, "draft_token");
        const char* date_str = csilk_json_get_string(prop_obj, "date");
        assert(draft_token != NULL && draft_token[0] != '\0');

        /* Test 6a: Modified Proposal (Tampering amount 150.0 -> 300.0) -> Must fail */
        printf("  [6a] Testing Tampered Proposal (modified amount)...\n");
        {
            csilk_json_t* tampered = csilk_json_object();
            csilk_json_add_number(tampered, "amount", 300.0);
            csilk_json_add_string(tampered, "type", "expense");
            csilk_json_add_string(tampered, "date", date_str ? date_str : "2026-09-02");
            csilk_json_add_number(tampered, "category_id", 10.0);
            csilk_json_add_number(tampered, "asset_id", 101.0);
            csilk_json_add_string(tampered, "draft_token", draft_token);
            size_t slen = 0;
            char* tamp_str = csilk_json_serialize(tampered, &slen);
            csilk_json_free(tampered);

            char* exec_fail = ai_tool_dispatch(ctx, "confirm_proposed_expense", tamp_str);
            free(tamp_str);
            assert(exec_fail != NULL);
            assert(strstr(exec_fail, "error") != NULL && (strstr(exec_fail, "篡改") != NULL || strstr(exec_fail, "不一致") != NULL || strstr(exec_fail, "invalid") != NULL));
            free(exec_fail);
#include "test_ai_tools_internal2.h"


        /* 13d. propose_transaction (buy stock funded by cash) -> confirm -> replay */
        assert(csilk_db_exec(pool,
                             "INSERT INTO categories (id, user_id, name, type, asset_type) "
                             "VALUES (20, 1, '股票投资', 'asset', 'stock')") == 0);
        assert(csilk_db_exec(pool,
                             "INSERT INTO assets (id, user_id, category_id, name, current_value, "
                             "quantity, cost_basis, net_value, currency, ledger_id) "
                             "VALUES (103, 1, 20, '沪深300ETF', 0.0, 0.0, 0.0, 1.0, 'CNY', 1)") == 0);
        /* Give 微信零钱 enough balance and bind ledger_id=1 so cross-ledger check aligns */
        assert(csilk_db_exec(pool, "UPDATE assets SET current_value=2000.0, ledger_id=1 WHERE id=102") == 0);

        char* prop_tx = ai_tool_dispatch(
            ctx,
            "propose_transaction",
            "{\"transaction_type\":\"buy\",\"amount\":1000.0,\"quantity\":10.0,"
            "\"asset_name\":\"沪深300ETF\",\"linked_asset_name\":\"微信零钱\",\"note\":\"定投买入\"}");
        assert(prop_tx != NULL && strstr(prop_tx, "propose_success") != NULL);
        csilk_json_t* tx_obj = csilk_json_parse(prop_tx);
        assert(db_get_num(tx_obj, "price") == 100.0);
        const char* tx_tok = csilk_json_get_string(tx_obj, "draft_token");
        char*       ok_tx_str =
            make_confirm_json(csilk_json_get_string(tx_obj, "draft_args_json"), tx_tok, NULL, NULL);

        char* tx_ok_res = ai_tool_dispatch(ctx, "confirm_proposed_transaction", ok_tx_str);
        assert(tx_ok_res != NULL && strstr(tx_ok_res, "\"success\":true") != NULL);
        free(tx_ok_res);

        char* tx_replay_res = ai_tool_dispatch(ctx, "confirm_proposed_transaction", ok_tx_str);
        free(ok_tx_str);
        assert(tx_replay_res != NULL && strstr(tx_replay_res, "\"error\"") != NULL);
        free(tx_replay_res);

        /* Verify linked cash debited (2000 - 1000 = 1000) and stock position updated */
        csilk_json_t* a102 = asset_get(pool, user_id, 0, 102);
        csilk_json_t* a103 = asset_get(pool, user_id, 0, 103);
        assert(a102 != NULL && csilk_json_array_size(a102) > 0);
        assert(a103 != NULL && csilk_json_array_size(a103) > 0);
        assert(db_get_num(csilk_json_array_get(a102, 0), "current_value") == 1000.0);
        assert(db_get_num(csilk_json_array_get(a103, 0), "quantity") == 10.0);
        csilk_json_free(a102);
        csilk_json_free(a103);

        csilk_json_free(tx_obj);
        free(prop_tx);

        printf("[Test 13] PASS: Proposal write tools lifecycle verified\n");
    }

    /* 14. asset_type filter + multi-ledger isolation + ratio_only weights */
    printf("[Test 14] Testing asset_type filter and multi-ledger AI tool isolation...\n");
    {
        assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, name, type, asset_type) VALUES (3, 1, 'A股证券', 'asset', 'stock')") == 0);
        assert(csilk_db_exec(pool, "UPDATE assets SET ledger_id=1 WHERE id IN (101, 102, 103)") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) VALUES (104, 1, 3, '中证红利', 3000.0, 'CNY', 1)") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) VALUES (105, 1, 3, '纳指ETF', 4000.0, 'CNY', 2)") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO daily_expenses (id, user_id, ledger_id, category_id, asset_id, amount, currency, expense_type, expense_date, note) VALUES (901, 1, 1, 10, 101, 50.0, 'CNY', 'expense', '2026-12-01', '账本一消费')") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO daily_expenses (id, user_id, ledger_id, category_id, asset_id, amount, currency, expense_type, expense_date, note) VALUES (902, 1, 2, 10, 105, 80.0, 'CNY', 'expense', '2026-12-01', '账本二消费')") == 0);

        ai_tool_context_t* lctx = ai_tool_context_create(pool, user_id, 1, "test_trace_ledger_14");
        assert(lctx != NULL && lctx->metadata != NULL);
        csilk_json_add_int(lctx->metadata, "ledger_id", 1);

        /* 14a. asset_type="stock" filters by category asset_type and scopes to ledger_id=1 */
        char* stock_res = ai_tool_dispatch(lctx, "get_assets", "{\"asset_type\":\"stock\"}");
        assert(stock_res != NULL);
        assert(strstr(stock_res, "中证红利") != NULL);
        assert(strstr(stock_res, "沪深300ETF") != NULL);
        assert(strstr(stock_res, "招商储蓄卡") == NULL);
        assert(strstr(stock_res, "纳指ETF") == NULL);
        csilk_json_t* stock_json = csilk_json_parse(stock_res);
        assert(stock_json != NULL);
        assert(db_get_int(stock_json, "total") == 2);
        csilk_json_free(stock_json);
        free(stock_res);

        /* 14b. get_asset_detail respects active ledger_id unless explicit ledger_id=2 overrides */
        char* detail_cross = ai_tool_dispatch(lctx, "get_asset_detail", "{\"asset_id\":105}");
        assert(detail_cross != NULL);
        assert(strstr(detail_cross, "纳指ETF") == NULL);
        assert(strstr(detail_cross, "error") != NULL);
        free(detail_cross);

        char* detail_explicit = ai_tool_dispatch(lctx, "get_asset_detail", "{\"asset_id\":105,\"ledger_id\":2}");
        assert(detail_explicit != NULL && strstr(detail_explicit, "纳指ETF") != NULL);
        free(detail_explicit);

        /* 14c. get_daily_expenses scopes to ledger_id=1 */
        char* exp_res = ai_tool_dispatch(lctx, "get_daily_expenses", "{}");
        assert(exp_res != NULL);
        assert(strstr(exp_res, "账本一消费") != NULL);
        assert(strstr(exp_res, "账本二消费") == NULL);
        free(exp_res);

        /* 14d. get_asset_breakdown under ratio_only computes weights using ledger 1 only (not ledger 2's 4000) */
        csilk_json_add_string(lctx->metadata, "privacy_mode", "ratio_only");
        char* bd_res = ai_tool_dispatch(lctx, "get_asset_breakdown", "{}");
        assert(bd_res != NULL);
        assert(strstr(bd_res, "ratio_only") != NULL);
        assert(strstr(bd_res, "纳指ETF") == NULL);
        csilk_json_t* bd_json = csilk_json_parse(bd_res);
        assert(bd_json != NULL);
        const csilk_json_t* by_type_weights = csilk_json_get(bd_json, "by_type_weights");
        assert(by_type_weights && csilk_json_is_array(by_type_weights));
        double stock_pct = -1.0;
        for (size_t i = 0; i < csilk_json_array_size(by_type_weights); i++) {
            const csilk_json_t* row = csilk_json_array_get(by_type_weights, i);
            const char*         at = csilk_json_get_string(row, "asset_type");
            if (at && strcmp(at, "stock") == 0) {
                stock_pct = db_get_num(row, "weight_pct");
            }
        }
        assert(stock_pct > 0.0 && stock_pct < 50.0);
        csilk_json_free(bd_json);
        free(bd_res);

        ai_tool_context_free(lctx);
        printf("[Test 14] PASS: asset_type filter and multi-ledger isolation verified\n");
    }

    /* 15. Omit current_value in update_asset + Standard user confirm_proposed_transfer */
    printf("[Test 15] Testing update_asset omitted current_value & standard user transfer...\n");
    {
        csilk_json_t* before_a = asset_get_raw(pool, user_id, 101);
        assert(before_a != NULL && csilk_json_array_size(before_a) > 0);
        double expected_val = db_get_num(csilk_json_array_get(before_a, 0), "current_value");
        assert(expected_val > 0.0);
        csilk_json_free(before_a);

        char* prop_upd = ai_tool_dispatch(
            ctx, "propose_update_asset", "{\"asset_id\":101,\"note\":\"仅改备注不改估值\"}");
        assert(prop_upd != NULL && strstr(prop_upd, "\"propose_success\":true") != NULL);
        csilk_json_t* upd_json = csilk_json_parse(prop_upd);
        assert(upd_json != NULL);
        const char* upd_tok = csilk_json_get_string(upd_json, "draft_token");
        const char* upd_dargs = csilk_json_get_string(upd_json, "draft_args_json");
        assert(upd_tok && upd_tok[0] && upd_dargs && upd_dargs[0]);
        assert(strstr(upd_dargs, "\"current_value\"") == NULL);
        char* conf_upd_str = make_confirm_json(upd_dargs, upd_tok, NULL, NULL);
        free(prop_upd);
        csilk_json_free(upd_json);

        char* upd_ok = ai_tool_dispatch(ctx, "confirm_proposed_update_asset", conf_upd_str);
        free(conf_upd_str);
        assert(upd_ok != NULL && strstr(upd_ok, "\"success\":true") != NULL);
        free(upd_ok);

        csilk_json_t* after_a = asset_get_raw(pool, user_id, 101);
        assert(after_a != NULL && csilk_json_array_size(after_a) > 0);
        assert(db_get_num(csilk_json_array_get(after_a, 0), "current_value") == expected_val);
        csilk_json_free(after_a);

        /* Standard (non-admin) user transfer confirm must be allowed */
        assert(ai_permission_get_level("confirm_proposed_transfer") == AI_PERM_WRITE);
        assert(csilk_db_exec(pool, "INSERT INTO ledgers (id, name, owner_id) VALUES (10, '普通账本', 2)") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, name, type, asset_type) VALUES (220, 2, '现金', 'asset', 'cash')") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) VALUES (201, 2, 220, '普通卡A', 1000.0, 'CNY', 10)") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) VALUES (202, 2, 220, '普通卡B', 200.0, 'CNY', 10)") == 0);

        ai_tool_context_t* std_ctx = ai_tool_context_create(pool, 2, 22, "std_transfer_trace");
        assert(std_ctx != NULL);
        char* std_prop = ai_tool_dispatch(
            std_ctx,
            "propose_transfer",
            "{\"amount\":250.0,\"from_asset_name\":\"普通卡A\",\"to_asset_name\":\"普通卡B\"}");
        assert(std_prop != NULL && strstr(std_prop, "\"propose_success\":true") != NULL);
        csilk_json_t* std_pobj = csilk_json_parse(std_prop);
        assert(std_pobj != NULL);
        const char* std_tok = csilk_json_get_string(std_pobj, "draft_token");
        const char* std_dargs = csilk_json_get_string(std_pobj, "draft_args_json");
        assert(std_tok && std_tok[0] && std_dargs && std_dargs[0]);
        char* std_conf = make_confirm_json(std_dargs, std_tok, NULL, NULL);
        free(std_prop);
        csilk_json_free(std_pobj);

        char* std_res = ai_tool_dispatch(std_ctx, "confirm_proposed_transfer", std_conf);
        free(std_conf);
        assert(std_res != NULL && strstr(std_res, "\"success\":true") != NULL);
        free(std_res);
        ai_tool_context_free(std_ctx);

        csilk_json_t* s201 = asset_get_raw(pool, 2, 201);
        csilk_json_t* s202 = asset_get_raw(pool, 2, 202);
        assert(db_get_num(csilk_json_array_get(s201, 0), "current_value") == 750.0);
        assert(db_get_num(csilk_json_array_get(s202, 0), "current_value") == 450.0);
        csilk_json_free(s201);
        csilk_json_free(s202);

        printf("[Test 15] PASS: update_asset preserves omitted current_value & standard user transfer allowed\n");
    }

    /* 16. mf_ai_message_list paginates from latest page in chronological order */
    printf("[Test 16] Testing mf_ai_message_list reverse-page chronological ordering...\n");
    {
        int64_t sid = mf_ai_session_insert(pool, user_id, "MsgPageTest", "m", "p");
        assert(sid > 0);
        for (int i = 1; i <= 5; i++) {
            char body[32];
            snprintf(body, sizeof(body), "msg-%d", i);
            int64_t mid = mf_ai_message_insert(
                pool, sid, (i % 2) ? "user" : "assistant", body, "m", NULL, NULL);
            assert(mid > 0);
        }

        int64_t       total = 0;
        csilk_json_t* p1 = mf_ai_message_list(pool, sid, 1, 2, &total);
        assert(total == 5 && p1 != NULL && csilk_json_array_size(p1) == 2);
        assert(strcmp(csilk_json_get_string(csilk_json_array_get(p1, 0), "content"), "msg-4") == 0);
        assert(strcmp(csilk_json_get_string(csilk_json_array_get(p1, 1), "content"), "msg-5") == 0);
        csilk_json_free(p1);

        csilk_json_t* p2 = mf_ai_message_list(pool, sid, 2, 2, &total);
        assert(total == 5 && p2 != NULL && csilk_json_array_size(p2) == 2);
        assert(strcmp(csilk_json_get_string(csilk_json_array_get(p2, 0), "content"), "msg-2") == 0);
        assert(strcmp(csilk_json_get_string(csilk_json_array_get(p2, 1), "content"), "msg-3") == 0);
        csilk_json_free(p2);

        csilk_json_t* p3 = mf_ai_message_list(pool, sid, 3, 2, &total);
        assert(total == 5 && p3 != NULL && csilk_json_array_size(p3) == 1);
        assert(strcmp(csilk_json_get_string(csilk_json_array_get(p3, 0), "content"), "msg-1") == 0);
        csilk_json_free(p3);

        printf("[Test 16] PASS: mf_ai_message_list pagination order verified\n");
    }

    /* 17. Ledger-scoped summary/trend, FX error on unknown pair, date ranges, DCA update diff */
    printf("[Test 17] Testing Stage 6 AI tool precision & multi-ledger scoping...\n");
    {
        /* 17a. get_exchange_rate rejects unknown pair and resolves known pair */
        char* r_unk_fx = ai_tool_dispatch(
            ctx, "get_exchange_rate", "{\"base_currency\":\"ZZZ\",\"target_currency\":\"CNY\"}");
        assert(r_unk_fx != NULL && strstr(r_unk_fx, "\"error\"") != NULL);
        free(r_unk_fx);

        char* r_usd_fx = ai_tool_dispatch(
            ctx, "get_exchange_rate", "{\"base_currency\":\"USD\",\"target_currency\":\"CNY\"}");
        assert(r_usd_fx != NULL && strstr(r_usd_fx, "\"error\"") == NULL);
        csilk_json_t* fx_j = csilk_json_parse(r_usd_fx);
        assert(fx_j != NULL && db_get_num(fx_j, "rate") > 0.0);
        csilk_json_free(fx_j);
        free(r_usd_fx);

        /* 17b. calculate_date_range last_year & last_month */
        char* r_ly = ai_tool_dispatch(ctx, "calculate_date_range", "{\"range_type\":\"last_year\"}");
        assert(r_ly != NULL);
        csilk_json_t* ly_j = csilk_json_parse(r_ly);
        assert(ly_j != NULL);
        const char* ly_s = csilk_json_get_string(ly_j, "start_date");
        const char* ly_e = csilk_json_get_string(ly_j, "end_date");
        assert(ly_s && strlen(ly_s) == 10 && strcmp(ly_s + 4, "-01-01") == 0);
        assert(ly_e && strlen(ly_e) == 10 && strcmp(ly_e + 4, "-12-31") == 0);
        assert(strncmp(ly_s, ly_e, 4) == 0);
        csilk_json_free(ly_j);
        free(r_ly);

        char* r_lm = ai_tool_dispatch(ctx, "calculate_date_range", "{\"range_type\":\"last_month\"}");
        assert(r_lm != NULL);
        csilk_json_t* lm_j = csilk_json_parse(r_lm);
        assert(lm_j != NULL);
        const char* lm_s = csilk_json_get_string(lm_j, "start_date");
        const char* lm_e = csilk_json_get_string(lm_j, "end_date");
        assert(lm_s && strlen(lm_s) == 10 && strcmp(lm_s + 7, "-01") == 0);
        assert(lm_e && strlen(lm_e) == 10 && strncmp(lm_s, lm_e, 7) == 0);
        int lm_yr = 0, lm_mo = 0, lm_day = 0;
        assert(sscanf(lm_e, "%d-%d-%d", &lm_yr, &lm_mo, &lm_day) == 3);
        static const int mdays_ref[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        int              exp_end = mdays_ref[lm_mo - 1];
        if (lm_mo == 2 && ((lm_yr % 4 == 0 && lm_yr % 100 != 0) || (lm_yr % 400 == 0))) {
            exp_end = 29;
        }
        assert(lm_day == exp_end);
        csilk_json_free(lm_j);
        free(r_lm);

        /* 17c. get_summary ledger isolation */
        assert(csilk_db_exec(pool, "INSERT INTO ledgers (id, name, owner_id) VALUES (30, '隔离账本', 1)") == 0);
        assert(csilk_db_exec(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (30, 1, 'owner')") == 0);
        assert(csilk_db_exec(pool,
                             "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) "
                             "VALUES (301, 1, 1, '隔离卡', 7777.0, 'CNY', 30)") == 0);
        char* r_sum30 = ai_tool_dispatch(ctx, "get_summary", "{\"ledger_id\":30}");
        assert(r_sum30 != NULL);
        csilk_json_t* sum30_j = csilk_json_parse(r_sum30);
        assert(sum30_j != NULL && db_get_num(sum30_j, "total_assets") == 7777.0);
        csilk_json_free(sum30_j);
        free(r_sum30);

        char* r_sum1 = ai_tool_dispatch(ctx, "get_summary", "{\"ledger_id\":1}");
        assert(r_sum1 != NULL);
        csilk_json_t* sum1_j = csilk_json_parse(r_sum1);
        assert(sum1_j != NULL && db_get_num(sum1_j, "total_assets") != 7777.0);
        csilk_json_free(sum1_j);
        free(r_sum1);

        /* 17d. get_expense_trend respects months parameter in normal mode */
        assert(csilk_db_exec(
                   pool,
                   "INSERT INTO daily_expenses (user_id, ledger_id, category_id, asset_id, expense_type, amount, currency, expense_date, note) VALUES "
                   "(1, 30, 1, 301, 'expense', 10, 'CNY', '2025-01-10', 'm1'), "
                   "(1, 30, 1, 301, 'expense', 20, 'CNY', '2025-02-10', 'm2'), "
                   "(1, 30, 1, 301, 'expense', 30, 'CNY', '2025-03-10', 'm3'), "
                   "(1, 30, 1, 301, 'expense', 40, 'CNY', '2025-04-10', 'm4')") == 0);
        char* r_tr2 = ai_tool_dispatch(ctx, "get_expense_trend", "{\"ledger_id\":30,\"months\":2}");
        assert(r_tr2 != NULL);
        csilk_json_t* tr2_j = csilk_json_parse(r_tr2);
        assert(tr2_j != NULL);
        csilk_json_t* tr2_arr = csilk_json_get(tr2_j, "trend");
        assert(tr2_arr != NULL && csilk_json_array_size(tr2_arr) == 2);
        csilk_json_free(tr2_j);
        free(r_tr2);

        /* 17e. propose_update_dca_plan includes target_total_amount and target_total_periods in diff */
        assert(csilk_db_exec(
                   pool,
                   "INSERT INTO dca_plans (id, user_id, ledger_id, name, target_asset_id, funding_asset_id, amount, frequency, day_of_period, target_profit_rate, target_total_amount, target_total_periods, status) "
                   "VALUES (55, 1, 1, '测试定投', 101, 101, 500.0, 'monthly', 10, 15.0, 10000.0, 20, 'active')") == 0);
        char* r_dca = ai_tool_dispatch(
            ctx,
            "propose_update_dca_plan",
            "{\"plan_id\":55,\"target_total_amount\":15000.0,\"target_total_periods\":30}");
        assert(r_dca != NULL && strstr(r_dca, "\"propose_success\":true") != NULL);
        assert(strstr(r_dca, "target_total_amount") != NULL);
        assert(strstr(r_dca, "target_total_periods") != NULL);
        free(r_dca);

        printf("[Test 17] PASS: Stage 6 AI tool precision & multi-ledger scoping verified\n");
    }

    ai_tool_context_free(ctx);
    unlink(db_file);

    printf("🎉 ALL AI TOOL FRAMEWORK TESTS PASSED!\n");
    return 0;
}
