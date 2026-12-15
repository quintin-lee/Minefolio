#include "application/ai/config_provider.h"
#include "application/ai/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "services/ai/model/provider.h"
#include "services/ai/policy/policy.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/mask.h"
#include "services/ai/tools/registry.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_privacy_mode.db";
static const char* TEST_AI_CFG_PATH = "/tmp/test_mf_ai_privacy_config.json";

static void
write_dummy_ai_cfg(void)
{
    FILE* f = fopen(TEST_AI_CFG_PATH, "w");
    assert(f != NULL);
    fprintf(f,
            "{\"providers\":[{\"id\":\"openai\",\"name\":\"OpenAI\",\"api_key\":\"sk-test\","
            "\"base_url\":\"https://api.openai.com/v1\",\"models\":[\"gpt-4o\"]}],"
            "\"default_provider\":\"openai\",\"default_model\":\"gpt-4o\","
            "\"context_size\":20,\"system_prompt\":\"test\",\"privacy_mode\":\"full\"}");
    fclose(f);
}

static csilk_db_pool_t*
setup_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);
    unlink(TEST_AI_CFG_PATH);

    setenv("AI_CONFIG", TEST_AI_CFG_PATH, 1);
    unsetenv("MINEFOLIO_AI_PRIVACY_MODE");
    unsetenv("MINEFOLIO_AI_MASK_AMOUNTS");
    write_dummy_ai_cfg();

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_ai_privacy_32bytes");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
seed_portfolio_data(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password, role) VALUES "
                               "(1, 'alice', 'h', 'user')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
                         "(1, '主账本', 1, 'CNY', 1)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(1, 1, 'owner')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO categories (id, user_id, name, type, asset_type, icon, ledger_id) VALUES "
                         "(1, 1, '现金', 'asset', 'cash', 'ph:wallet', 1), "
                         "(2, 1, '股票', 'asset', 'stock', 'ph:chart-line-up', 1), "
                         "(3, 1, '信用卡', 'asset', 'credit_card', 'ph:credit-card', 1), "
                         "(10, 1, '餐饮', 'expense', 'cash', 'ph:fork-knife', 1), "
                         "(11, 1, '交通', 'expense', 'cash', 'ph:car', 1), "
                         "(12, 1, '工资', 'income', 'cash', 'ph:money', 1)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES "
                         "(100, 1, 1, '招商银行', 'bank_card'), "
                         "(101, 1, 1, '雪球证券', 'broker')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, "
               "quantity, cost_basis, current_value, currency, symbol) VALUES "
               "(200, 1, 1, 100, 1, '招商活期', 1, 20000.0, 20000.0, 'CNY', ''), "
               "(201, 1, 2, 101, 1, '茅台持仓', 100, 50000.0, 80000.0, 'CNY', '600519'), "
               "(202, 1, 3, 100, 1, '招行信用卡', 1, 10000.0, 10000.0, 'CNY', '')") == 0);

    time_t    now = time(NULL);
    struct tm tm_cur, tm_prev;
    localtime_r(&now, &tm_cur);
    tm_prev = tm_cur;
    tm_prev.tm_mon -= 1;
    mktime(&tm_prev);

    char cur_d1[32], cur_d2[32], prev_d1[32], cur_mo[16];
    snprintf(cur_d1, sizeof(cur_d1), "%04d-%02d-05", tm_cur.tm_year + 1900, tm_cur.tm_mon + 1);
    snprintf(cur_d2, sizeof(cur_d2), "%04d-%02d-06", tm_cur.tm_year + 1900, tm_cur.tm_mon + 1);
    snprintf(prev_d1, sizeof(prev_d1), "%04d-%02d-10", tm_prev.tm_year + 1900, tm_prev.tm_mon + 1);
    snprintf(cur_mo, sizeof(cur_mo), "%04d-%02d", tm_cur.tm_year + 1900, tm_cur.tm_mon + 1);

    char sql[1024];
    snprintf(
        sql,
        sizeof(sql),
        "INSERT INTO daily_expenses (user_id, ledger_id, category_id, asset_id, expense_type, amount, expense_date, note) VALUES "
        "(1, 1, 12, 200, 'income', 10000.0, '%s', '当月工资'), "
        "(1, 1, 10, 200, 'expense', 3000.0, '%s', '聚餐'), "
        "(1, 1, 11, 200, 'expense', 1000.0, '%s', '打车'), "
        "(1, 1, 12, 200, 'income', 8000.0, '%s', '上月工资'), "
        "(1, 1, 10, 200, 'expense', 2000.0, '%s', '上月餐饮')",
        cur_d1,
        cur_d1,
        cur_d2,
        prev_d1,
        prev_d1);
    assert(csilk_db_exec(pool, sql) == 0);

    snprintf(
        sql,
        sizeof(sql),
        "INSERT INTO transactions (user_id, ledger_id, asset_id, linked_asset_id, transaction_type, amount, quantity, price_per_unit, fee, transaction_date, note) VALUES "
        "(1, 1, 201, 200, 'buy', 50000.0, 100.0, 500.0, 15.0, '%s', '建仓')",
        cur_d1);
    assert(csilk_db_exec(pool, sql) == 0);

    assert(csilk_db_exec(
               pool,
               "INSERT INTO dca_plans (user_id, ledger_id, name, target_asset_id, "
               "funding_asset_id, amount, frequency, day_of_period, status) VALUES "
               "(1, 1, '沪深定投', 201, 200, 1500.0, 'monthly', 5, 'active'), "
               "(1, 1, '备用定投', 201, 200, 500.0, 'monthly', 15, 'active')") == 0);

    int64_t bid = 0;
    assert(mf_budget_repo_upsert(pool, 1, 1, 10, 4000.0, 80.0, "餐饮预算", &bid) == 0);
    assert(bid > 0);
}

static csilk_json_t*
dispatch_json(ai_tool_context_t* ctx, const char* tool_name, csilk_json_t* args)
{
    csilk_json_t* use_args = args ? args : csilk_json_object();
    char*         raw = ai_tool_dispatch_parsed(ctx, tool_name, use_args);
    if (!args) {
        csilk_json_free(use_args);
    }
    assert(raw != NULL);
    csilk_json_t* parsed = csilk_json_parse(raw);
    free(raw);
    assert(parsed != NULL);
    return parsed;
}

static void
assert_no_leak_keys(const csilk_json_t* obj)
{
    static const char* forbidden[] = {
        "current_value",
        "balance",
        "cost_basis",
        "quantity",
        "qty",
        "total_assets",
        "total_liabilities",
        "net_worth",
        "amount",
        "spent_amount",
        "budget_amount",
        "projected_amount",
        "remaining_amount",
        "total_budget_amount",
        "total_value",
        "liquid_cash",
        "avg_monthly_burn",
        "invested_assets",
        "monthly_income",
        "monthly_expense",
        "net_savings",
        "income",
        "expense",
        "fee",
        "price",
        "price_per_unit",
    };
    if (!obj) {
        return;
    }
    if (csilk_json_is_object(obj)) {
        for (size_t i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
            assert(csilk_json_get(obj, forbidden[i]) == NULL);
        }
        size_t sz = csilk_json_object_size(obj);
        for (size_t i = 0; i < sz; i++) {
            assert_no_leak_keys(csilk_json_object_val(obj, i));
        }
    } else if (csilk_json_is_array(obj)) {
        size_t sz = csilk_json_array_size(obj);
        for (size_t i = 0; i < sz; i++) {
            assert_no_leak_keys(csilk_json_array_get(obj, i));
        }
    }
}

static void
test_ratio_only_read_tools(csilk_db_pool_t* pool)
{
    printf("Testing read tools under ratio_only privacy mode...\n");
    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 10, NULL);
    assert(ctx != NULL);
    csilk_json_add_string(ctx->metadata, "privacy_mode", "ratio_only");

    /* 1. get_assets */
    {
        csilk_json_t* j = dispatch_json(ctx, "get_assets", NULL);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        const csilk_json_t* arr = csilk_json_get(j, "assets");
        assert(arr && csilk_json_array_size(arr) == 3);
        bool saw_stock = false;
        for (size_t i = 0; i < csilk_json_array_size(arr); i++) {
            const csilk_json_t* a = csilk_json_array_get(arr, i);
            if (strcmp(csilk_json_get_string(a, "name"), "茅台持仓") == 0) {
                saw_stock = true;
                assert(fabs(csilk_json_get_number(a, "weight_pct") - 80.0) < 0.01);
                assert(fabs(csilk_json_get_number(a, "return_pct") - 60.0) < 0.01);
            }
        }
        assert(saw_stock);
        csilk_json_free(j);
    }

    /* 2. get_asset_detail */
    {
        csilk_json_t* args = csilk_json_object();
        csilk_json_add_number(args, "asset_id", 201);
        csilk_json_t* j = dispatch_json(ctx, "get_asset_detail", args);
        csilk_json_free(args);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        const csilk_json_t* a = csilk_json_get(j, "asset");
        assert(a != NULL);
        assert(fabs(csilk_json_get_number(a, "weight_pct") - 80.0) < 0.01);
        assert(fabs(csilk_json_get_number(a, "return_pct") - 60.0) < 0.01);
        csilk_json_free(j);
    }

    /* 3. get_asset_breakdown */
    {
        csilk_json_t* j = dispatch_json(ctx, "get_asset_breakdown", NULL);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        assert(fabs(csilk_json_get_number(j, "debt_ratio_pct") - 10.0) < 0.01);
        assert(fabs(csilk_json_get_number(j, "net_worth_ratio_pct") - 90.0) < 0.01);
        assert(csilk_json_array_size(csilk_json_get(j, "by_type_weights")) >= 2);
        csilk_json_free(j);
    }

    /* 4. get_summary */
    {
        csilk_json_t* j = dispatch_json(ctx, "get_summary", NULL);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        assert(fabs(csilk_json_get_number(j, "debt_ratio_pct") - 10.0) < 0.01);
        assert(fabs(csilk_json_get_number(j, "savings_rate_pct") - 60.0) < 0.01);
        assert(fabs(csilk_json_get_number(j, "expense_to_income_pct") - 40.0) < 0.01);
        csilk_json_free(j);
    }

    /* 5. analyze_financial_health */
    {
        csilk_json_t* j = dispatch_json(ctx, "analyze_financial_health", NULL);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        assert(fabs(csilk_json_get_number(j, "cash_ratio_pct") - 20.0) < 0.01);
        assert(fabs(csilk_json_get_number(j, "invest_ratio_pct") - 80.0) < 0.01);
        assert(csilk_json_get(j, "runway_months") != NULL);
        csilk_json_free(j);
    }

    /* 6. get_expense_by_category */
    {
        csilk_json_t* j = dispatch_json(ctx, "get_expense_by_category", NULL);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        const csilk_json_t* cats = csilk_json_get(j, "categories");
        assert(cats && csilk_json_array_size(cats) >= 2);
        bool saw_food = false;
        for (size_t i = 0; i < csilk_json_array_size(cats); i++) {
            const csilk_json_t* c = csilk_json_array_get(cats, i);
            if (strcmp(csilk_json_get_string(c, "category_name"), "餐饮") == 0) {
                saw_food = true;
                assert(fabs(csilk_json_get_number(c, "share_pct") - 75.0) < 0.01);
            }
        }
        assert(saw_food);
        csilk_json_free(j);
    }

    /* 7. get_daily_expenses & get_transactions */
    {
        csilk_json_t* je = dispatch_json(ctx, "get_daily_expenses", NULL);
        assert(strcmp(csilk_json_get_string(je, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(je);
        csilk_json_free(je);

        csilk_json_t* jt = dispatch_json(ctx, "get_transactions", NULL);
        assert(strcmp(csilk_json_get_string(jt, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(jt);
        csilk_json_free(jt);
    }

    /* 8. get_expense_trend */
    {
        csilk_json_t* j = dispatch_json(ctx, "get_expense_trend", NULL);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        const csilk_json_t* tr = csilk_json_get(j, "trend");
        assert(tr && csilk_json_array_size(tr) >= 2);
        const csilk_json_t* latest = csilk_json_array_get(tr, 0);
        assert(fabs(csilk_json_get_number(latest, "savings_rate_pct") - 60.0) < 0.01);
        assert(fabs(csilk_json_get_number(latest, "expense_mom_pct") - 100.0) < 0.01);
        csilk_json_free(j);
    }

    /* 9. get_budget_status */
    {
        csilk_json_t* j = dispatch_json(ctx, "get_budget_status", NULL);
        assert(strcmp(csilk_json_get_string(j, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(j);
        const csilk_json_t* cats = csilk_json_get(j, "categories");
        assert(cats && csilk_json_array_size(cats) >= 1);
        bool saw_food = false;
        for (size_t i = 0; i < csilk_json_array_size(cats); i++) {
            const csilk_json_t* c = csilk_json_array_get(cats, i);
            if (strcmp(csilk_json_get_string(c, "category_name"), "餐饮") == 0) {
                saw_food = true;
                assert(fabs(csilk_json_get_number(c, "usage_pct") - 75.0) < 0.01);
                assert(fabs(csilk_json_get_number(c, "spent_share_pct") - 75.0) < 0.01);
            }
        }
        assert(saw_food);
        csilk_json_free(j);
    }

    /* 10. get_dca_plans & get_accounts */
    {
        csilk_json_t* jd = dispatch_json(ctx, "get_dca_plans", NULL);
        assert(strcmp(csilk_json_get_string(jd, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(jd);
        const csilk_json_t* plans = csilk_json_get(jd, "plans");
        assert(plans && csilk_json_array_size(plans) == 2);
        csilk_json_free(jd);

        csilk_json_t* ja = dispatch_json(ctx, "get_accounts", NULL);
        assert(strcmp(csilk_json_get_string(ja, "privacy_mode"), "ratio_only") == 0);
        assert_no_leak_keys(ja);
        const csilk_json_t* accts = csilk_json_get(ja, "accounts");
        assert(accts && csilk_json_array_size(accts) == 2);
        csilk_json_free(ja);
    }

    ai_tool_context_free(ctx);
    printf("  [OK] all read tools in ratio_only passed\n");
}

static void
test_ratio_only_write_gate_and_allowed_tools(csilk_db_pool_t* pool)
{
    printf("Testing dispatcher write gate and allowed tools under ratio_only...\n");
    ai_tool_context_t* ctx = ai_tool_context_create(pool, 1, 11, NULL);
    assert(ctx != NULL);
    csilk_json_add_string(ctx->metadata, "privacy_mode", "ratio_only");

    /* Blocked write proposal tools */
    {
        csilk_json_t* a1 = csilk_json_object();
        csilk_json_add_number(a1, "amount", 50.0);
        csilk_json_add_string(a1, "category_name", "餐饮");
        csilk_json_t* r1 = dispatch_json(ctx, "propose_daily_expense", a1);
        csilk_json_free(a1);
        assert(csilk_json_get_string(r1, "error") != NULL);
        assert(strstr(csilk_json_get_string(r1, "error"), "ratio_only") != NULL);
        csilk_json_free(r1);

        csilk_json_t* a2 = csilk_json_object();
        csilk_json_add_number(a2, "expense_id", 1);
        csilk_json_add_number(a2, "amount", 88.0);
        csilk_json_t* r2 = dispatch_json(ctx, "propose_update_daily_expense", a2);
        csilk_json_free(a2);
        assert(csilk_json_get_string(r2, "error") != NULL);
        csilk_json_free(r2);

        csilk_json_t* a3 = csilk_json_object();
        csilk_json_add_number(a3, "asset_id", 200);
        csilk_json_t* r3 = dispatch_json(ctx, "propose_delete_asset", a3);
        csilk_json_free(a3);
        assert(csilk_json_get_string(r3, "error") != NULL);
        csilk_json_free(r3);

        static const char* const k_blocked_confirm_tools[] = {
            "confirm_proposed_expense",
            "confirm_proposed_update_expense",
            "confirm_proposed_delete_expense",
            "confirm_proposed_transfer",
            "propose_batch_actions",
        };
        for (size_t i = 0;
             i < sizeof(k_blocked_confirm_tools) / sizeof(k_blocked_confirm_tools[0]);
             i++) {
            csilk_json_t* ac = csilk_json_object();
            csilk_json_add_number(ac, "amount", 50.0);
            csilk_json_add_string(ac, "draft_token", "dummy");
            csilk_json_t* rc = dispatch_json(ctx, k_blocked_confirm_tools[i], ac);
            csilk_json_free(ac);
            assert(csilk_json_get_string(rc, "error") != NULL);
            assert(strstr(csilk_json_get_string(rc, "error"), "ratio_only") != NULL);
            csilk_json_free(rc);
        }
    }

    /* Allowed tools: memory + create_category */
    {
        csilk_json_t* am = csilk_json_object();
        csilk_json_add_string(am, "kind", "preference");
        csilk_json_add_string(am, "title", "股票上限偏好");
        csilk_json_add_string(am, "content", "单一股票持仓比例不超过 50%");
        csilk_json_t* rm = dispatch_json(ctx, "save_user_memory", am);
        csilk_json_free(am);
        assert(csilk_json_get_bool(rm, "memory_saved"));
        csilk_json_free(rm);

        csilk_json_t* lm = dispatch_json(ctx, "list_user_memories", NULL);
        assert(db_get_int(lm, "total") >= 1);
        csilk_json_free(lm);

        csilk_json_t* ac = csilk_json_object();
        csilk_json_add_string(ac, "name", "娱乐休闲");
        csilk_json_add_string(ac, "type", "expense");
        csilk_json_t* rc = dispatch_json(ctx, "propose_create_category", ac);
        csilk_json_free(ac);
        assert(csilk_json_get_bool(rc, "propose_success"));
        csilk_json_free(rc);
    }

    ai_tool_context_free(ctx);
    printf("  [OK] write gate and allowed tools passed\n");
}

static void
test_ai_settings_privacy_mode_roundtrip(csilk_db_pool_t* pool)
{
    printf("Testing ai_usecase_settings privacy_mode persistence round-trip...\n");
    ai_config_provider_init(pool);

    ai_usecase_result_t res = {0};
    csilk_json_t*       bad_body = csilk_json_object();
    csilk_json_add_string(bad_body, "privacy_mode", "invalid_mode");
    assert(ai_usecase_settings_update(pool, bad_body, &res) != 0);
    assert(res.code == 1002);
    csilk_json_free(bad_body);

    csilk_json_t* ok_body = csilk_json_object();
    csilk_json_add_string(ok_body, "privacy_mode", "ratio_only");
    assert(ai_usecase_settings_update(pool, ok_body, &res) == 0);
    assert(res.code == 0);
    csilk_json_free(ok_body);

    csilk_json_t* out_data = NULL;
    assert(ai_usecase_settings_get(&out_data, &res) == 0 && out_data != NULL);
    assert(strcmp(csilk_json_get_string(out_data, "privacy_mode"), "ratio_only") == 0);
    assert(strcmp(csilk_json_get_string(out_data, "effective_privacy_mode"), "ratio_only") == 0);
    csilk_json_free(out_data);

    printf("  [OK] settings privacy_mode round-trip passed\n");
}

static void
test_ratio_only_local_ollama_gate(void)
{
    printf("Testing ratio_only local ollama privacy gate...\n");

    ai_provider_t spoofed_id_openai = {0};
    snprintf(spoofed_id_openai.id, sizeof(spoofed_id_openai.id), "ollama");
    snprintf(spoofed_id_openai.driver, sizeof(spoofed_id_openai.driver), "openai");
    snprintf(spoofed_id_openai.base_url,
             sizeof(spoofed_id_openai.base_url),
             "https://api.openai.com/v1");
    assert(!ai_provider_is_local_ollama(&spoofed_id_openai));

    ai_provider_t remote_ollama = {0};
    snprintf(remote_ollama.id, sizeof(remote_ollama.id), "ollama");
    snprintf(remote_ollama.base_url,
             sizeof(remote_ollama.base_url),
             "https://remote.example.com/v1");
    assert(!ai_provider_is_local_ollama(&remote_ollama));

    ai_provider_t userinfo_spoof = {0};
    snprintf(userinfo_spoof.id, sizeof(userinfo_spoof.id), "ollama");
    snprintf(userinfo_spoof.base_url,
             sizeof(userinfo_spoof.base_url),
             "http://127.0.0.1@evil.example.com/v1");
    assert(!ai_provider_is_local_ollama(&userinfo_spoof));

    ai_provider_t custom_local = {0};
    snprintf(custom_local.id, sizeof(custom_local.id), "local-qwen");
    snprintf(custom_local.driver, sizeof(custom_local.driver), "ollama");
    snprintf(custom_local.base_url,
             sizeof(custom_local.base_url),
             "http://127.0.0.1:11434/v1");
    assert(ai_provider_is_local_ollama(&custom_local));

    ai_provider_t docker_local = {0};
    snprintf(docker_local.id, sizeof(docker_local.id), "local-qwen");
    snprintf(docker_local.driver, sizeof(docker_local.driver), "ollama");
    snprintf(docker_local.base_url, sizeof(docker_local.base_url), "http://ollama:11434/v1");
    assert(ai_provider_is_local_ollama(&docker_local));

    ai_provider_t default_local = {0};
    snprintf(default_local.id, sizeof(default_local.id), "ollama");
    assert(ai_provider_is_local_ollama(&default_local));

    assert(!ai_provider_is_local_ollama(NULL));
    printf("  [OK] ratio_only local ollama privacy gate passed\n");
}

int
main(void)
{
    ledger_register_balance_hooks();
    ai_tool_registry_init();

    csilk_db_pool_t* pool = setup_db();
    seed_portfolio_data(pool);

    test_ratio_only_read_tools(pool);
    test_ratio_only_write_gate_and_allowed_tools(pool);
    test_ai_settings_privacy_mode_roundtrip(pool);
    test_ratio_only_local_ollama_gate();

    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    unlink(TEST_AI_CFG_PATH);
    printf("All test_ai_privacy_mode assertions passed!\n");
    return 0;
}
