#include "application/insight/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "services/ai/policy/confirmation.h"
#include "services/ai/policy/policy.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/tool_helpers.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_recurring_ai_insight.db";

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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_rec_ai_insight_32");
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
               "(1, '家庭主账本', 1, 'CNY', 1)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
               "(1, 1, 'owner'), (1, 2, 'viewer')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES "
               "(100, 1, 1, '招行主卡账户', 'bank_card')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO account_permissions "
               "(ledger_id, account_id, user_id, permission_level, mask_balance, mask_account_no) "
               "VALUES (1, 100, 2, 'viewer', 1, 1)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO categories (id, user_id, name, type, asset_type, icon, ledger_id) VALUES "
               "(10, 1, '银行活期', 'asset', 'cash', 'ph:wallet', 1), "
               "(12, 1, '房租水电', 'expense', 'cash', 'ph:house', 1)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, account_id, ledger_id, name, "
               "current_value, quantity, cost_basis, net_value, currency) VALUES "
               "(101, 1, 10, 100, 1, '招行活期', 5000.00, 1.0, 5000.00, 5000.00, 'CNY')") == 0);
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

static void
test_tool_registry(void)
{
    const ai_tool_t* t_get = ai_tool_find("get_recurring_bills");
    const ai_tool_t* t_prop = ai_tool_find("propose_recurring_bill");
    const ai_tool_t* t_conf = ai_tool_find("confirm_proposed_recurring_bill");
    assert(t_get != NULL && !t_get->is_mutation && !t_get->internal_only);
    assert(t_prop != NULL && t_prop->is_mutation && !t_prop->internal_only && t_prop->requires_id);
    assert(t_conf != NULL && t_conf->is_mutation && t_conf->internal_only && t_conf->requires_id);
    assert(strcmp(ai_tool_find_confirm_tool_by_action("create_recurring_bill"),
                  "confirm_proposed_recurring_bill") == 0);

    size_t                 def_cnt = 0;
    const csilk_ai_tool_t* defs = ai_tool_get_csilk_definitions(&def_cnt);
    bool                   saw_get = false, saw_prop = false;
    for (size_t i = 0; i < def_cnt; i++) {
        assert(strcmp(defs[i].function.name, "confirm_proposed_recurring_bill") != 0);
        if (strcmp(defs[i].function.name, "get_recurring_bills") == 0) saw_get = true;
        if (strcmp(defs[i].function.name, "propose_recurring_bill") == 0) saw_prop = true;
    }
    assert(saw_get && saw_prop);
}

int
main(void)
{
    ai_tool_registry_init();
    test_tool_registry();

    csilk_db_pool_t* pool = setup_db();
    seed_data(pool);

    char today_ymd[16];
    ai_tool_today_str(today_ymd, sizeof(today_ymd));
    int day_of_month = 1;
    sscanf(today_ymd, "%*d-%*d-%d", &day_of_month);

    ai_tool_context_t* alice_ctx = ai_tool_context_create(pool, 1, 1001, NULL);
    assert(alice_ctx != NULL);
    csilk_json_add_int(alice_ctx->metadata, "ledger_id", 1);

    /* 1. Propose + confirm recurring bill of 6000.00 due today (exceeds 5000.00 balance) */
    csilk_json_t* pargs = csilk_json_object();
    csilk_json_add_string(pargs, "name", "房屋月租");
    csilk_json_add_string(pargs, "bill_type", "recurring_expense");
    csilk_json_add_string(pargs, "amount", "6000.00");
    csilk_json_add_string(pargs, "funding_asset_name", "招行活期");
    csilk_json_add_int(pargs, "category_id", 12);
    csilk_json_add_string(pargs, "frequency", "monthly");
    csilk_json_add_int(pargs, "day_of_period", day_of_month);
    csilk_json_add_string(pargs, "start_date", today_ymd);

    csilk_json_t* prop = call_tool_json(alice_ctx, "propose_recurring_bill", pargs);
    csilk_json_free(pargs);
    assert(csilk_json_get_bool(prop, "propose_success"));
    const char* token = csilk_json_get_string(prop, "draft_token");
    const char* dargs_str = csilk_json_get_string(prop, "draft_args_json");
    assert(token && token[0] && dargs_str && dargs_str[0]);

    csilk_json_t* parsed = csilk_json_parse(dargs_str);
    assert(parsed != NULL);
    csilk_json_t* cargs = csilk_json_copy(parsed);
    csilk_json_free(parsed);
    assert(cargs != NULL);
    csilk_json_add_string(cargs, "draft_token", token);
    csilk_json_t* conf = call_tool_json(alice_ctx, "confirm_proposed_recurring_bill", cargs);
    csilk_json_free(cargs);
    csilk_json_free(prop);
    if (!csilk_json_get_bool(conf, "success")) {
        char* dbg = csilk_json_serialize(conf, NULL);
        fprintf(stderr, "confirm returned: %s\n", dbg ? dbg : "null");
        free(dbg);
    }
    assert(csilk_json_get_bool(conf, "success"));
    csilk_json_free(conf);

    /* 2. Alice queries get_recurring_bills and sees 1 bill + 1000.00 shortfall */
    csilk_json_t* gargs = csilk_json_object();
    csilk_json_t* gres = call_tool_json(alice_ctx, "get_recurring_bills", gargs);
    csilk_json_free(gargs);
    assert(csilk_json_get_int(gres, "total") == 1);
    const csilk_json_t* sf_arr = csilk_json_get(gres, "shortfall_warnings");
    assert(sf_arr && csilk_json_array_size(sf_arr) == 1);
    const csilk_json_t* sf0 = csilk_json_array_get(sf_arr, 0);
    assert(strcmp(csilk_json_get_string(sf0, "shortfall"), "1000.00") == 0);
    assert(csilk_json_get_bool(sf0, "masked") == false);
    csilk_json_free(gres);
    ai_tool_context_free(alice_ctx);

    /* 3. Alice insight_usecase_evaluate emits unmasked recurring_balance_shortfall */
    csilk_json_t*            ins_resp = NULL;
    insight_usecase_result_t ires = {0};
    assert(insight_usecase_evaluate(pool, 1, 1, &ins_resp, &ires) == 0 && ins_resp != NULL);
    const csilk_json_t* items = csilk_json_get(ins_resp, "items");
    assert(items && csilk_json_is_array(items));
    bool found_alice = false;
    for (size_t i = 0; i < csilk_json_array_size(items); i++) {
        const csilk_json_t* it = csilk_json_array_get(items, i);
        if (strcmp(csilk_json_get_string(it, "rule_code"), "recurring_balance_shortfall") == 0) {
            found_alice = true;
            assert(strstr(csilk_json_get_string(it, "metric_value"), "1000.00") != NULL);
            assert(strstr(csilk_json_get_string(it, "summary"), "5000.00") != NULL);
        }
    }
    assert(found_alice);
    csilk_json_free(ins_resp);

    /* 4. Bob (mask_balance=1 on account 100) must get "***" and zero raw amounts */
    ai_tool_context_t* bob_ctx = ai_tool_context_create(pool, 2, 1002, NULL);
    assert(bob_ctx != NULL);
    csilk_json_add_int(bob_ctx->metadata, "ledger_id", 1);
    csilk_json_t* b_args = csilk_json_object();
    csilk_json_t* b_gres = call_tool_json(bob_ctx, "get_recurring_bills", b_args);
    csilk_json_free(b_args);
    ai_tool_context_free(bob_ctx);
    const csilk_json_t* b_items = csilk_json_get(b_gres, "items");
    assert(b_items && csilk_json_array_size(b_items) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(b_items, 0), "amount"), "***") == 0);
    const csilk_json_t* b_sf = csilk_json_get(b_gres, "shortfall_warnings");
    assert(b_sf && csilk_json_array_size(b_sf) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(b_sf, 0), "shortfall"), "***") == 0);
    csilk_json_free(b_gres);

    csilk_json_t* bob_ins = NULL;
    assert(insight_usecase_evaluate(pool, 2, 1, &bob_ins, &ires) == 0 && bob_ins != NULL);
    const csilk_json_t* bob_items = csilk_json_get(bob_ins, "items");
    bool                found_bob = false;
    for (size_t i = 0; i < csilk_json_array_size(bob_items); i++) {
        const csilk_json_t* it = csilk_json_array_get(bob_items, i);
        if (strcmp(csilk_json_get_string(it, "rule_code"), "recurring_balance_shortfall") == 0) {
            found_bob = true;
            assert(strcmp(csilk_json_get_string(it, "metric_value"), "***") == 0);
            assert(strstr(csilk_json_get_string(it, "summary"), "5000") == NULL);
            assert(strstr(csilk_json_get_string(it, "summary"), "1000") == NULL);
        }
    }
    assert(found_bob);
    csilk_json_free(bob_ins);

    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("ALL recurring AI & insight unit tests passed!\n");
    return 0;
}
