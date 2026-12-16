/** IM 全量写入提案与双通道确认引擎单元测试 (V067). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "application/ai/im_bot_confirm_usecases.h"
#include "application/ai/im_bot_gateway_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "services/ai/policy/confirmation.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/registry.h"

static const char* TEST_DB = "/tmp/test_mf_im_unified_confirm.db";

static void
cleanup_db(void)
{
    unlink(TEST_DB);
    char buf[256];
    snprintf(buf, sizeof(buf), "%s-shm", TEST_DB);
    unlink(buf);
    snprintf(buf, sizeof(buf), "%s-wal", TEST_DB);
    unlink(buf);
}

static csilk_db_pool_t*
setup_db(void)
{
    cleanup_db();
    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB);
    config_secret_set_test_override("JWT_SECRET", "test_im_unified_secret_32bytes!!");
    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    ai_tool_registry_init();
    return pool;
}

static void
seed_user_portfolio(csilk_db_pool_t* pool, int64_t uid)
{
    char uid_s[32], uname[64], cat_exp[32], cat_stk[32], a_cash[32], a_bank[32], a_stk[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)uid);
    snprintf(uname, sizeof(uname), "im_uni_%lld", (long long)uid);
    snprintf(cat_exp, sizeof(cat_exp), "%lld", (long long)(1000 + uid));
    snprintf(cat_stk, sizeof(cat_stk), "%lld", (long long)(1100 + uid));
    snprintf(a_cash, sizeof(a_cash), "%lld", (long long)(2000 + uid));
    snprintf(a_bank, sizeof(a_bank), "%lld", (long long)(2100 + uid));
    snprintf(a_stk, sizeof(a_stk), "%lld", (long long)(2200 + uid));

    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO users (id, username, password) VALUES (?, ?, 'hash')",
        (const char*[]){uid_s, uname, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (id, owner_id, name, is_default) VALUES (1, ?, '默认账本', 1)",
        (const char*[]){uid_s, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (1, ?, 'owner')",
        (const char*[]){uid_s, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO categories (id, user_id, name, type, icon) VALUES (?, ?, '餐饮美食', 'expense', '')",
        (const char*[]){cat_exp, uid_s, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO categories (id, user_id, name, type, asset_type, icon) VALUES (?, ?, '股票', 'asset', 'stock', '')",
        (const char*[]){cat_stk, uid_s, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) "
              "VALUES (?, ?, ?, '现金钱包', 1000.00, 'CNY', 1)",
        (const char*[]){a_cash, uid_s, cat_exp, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) "
              "VALUES (?, ?, ?, '招行储蓄', 5000.00, 'CNY', 1)",
        (const char*[]){a_bank, uid_s, cat_exp, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool, "INSERT INTO assets (id, user_id, category_id, name, current_value, quantity, cost_basis, currency, ledger_id) "
              "VALUES (?, ?, ?, 'AAPL', 0.00, 0.0, 0.00, 'CNY', 1)",
        (const char*[]){a_stk, uid_s, cat_stk, NULL}));
}

static void
insert_from_propose_tool(csilk_db_pool_t* pool,
                         int64_t          uid,
                         int64_t          sid,
                         const char*      plat,
                         const char*      im_uid,
                         const char*      tool_name,
                         const char*      action_type,
                         const char*      code_str,
                         csilk_json_t*    propose_args)
{
    ai_tool_context_t* ctx = ai_tool_context_create(pool, uid, sid, NULL);
    assert(ctx != NULL);
    csilk_json_add_int(ctx->metadata, "ledger_id", 1);
    char* res_json = ai_tool_dispatch_parsed(ctx, tool_name, propose_args);
    ai_tool_context_free(ctx);
    assert(res_json != NULL);
    csilk_json_t* res = csilk_json_parse(res_json);
    free(res_json);
    assert(res != NULL);
    const char* tok = csilk_json_get_string(res, "draft_token");
    const char* raw_args = csilk_json_get_string(res, "draft_args_json");
    assert(tok && tok[0] && raw_args && raw_args[0]);
    char* sum = im_bot_build_action_summary_json(action_type, res);
    mf_im_pending_action_create_t req = {
        .code = code_str,
        .user_id = uid,
        .session_id = sid,
        .ledger_id = 1,
        .platform = plat,
        .im_user_id = im_uid,
        .action_type = action_type,
        .source = "chat",
        .draft_token = tok,
        .args_json = raw_args,
        .summary_json = sum ? sum : "{}",
        .expires_at = (int64_t)time(NULL) + 300,
    };
    assert(mf_im_bot_pending_action_insert_v2(pool, &req) == 0);
    free(sum);
    csilk_json_free(res);
}

static void
test_binding_scope_and_v067(csilk_db_pool_t* pool)
{
    const int64_t uid = 801;
    seed_user_portfolio(pool, uid);
    assert(mf_im_bot_repo_upsert(pool, "qq", "qq_801", uid, "readonly") == 0);

    int   code = 0;
    char  err[256] = {0};
    assert(im_bot_usecase_set_binding_scope(pool, uid + 1, "qq", "qq_801", "query+confirm", &code, err, sizeof(err)) != 0);
    assert(code == 1003);
    assert(im_bot_usecase_set_binding_scope(pool, uid, "qq", "qq_801", "invalid", &code, err, sizeof(err)) != 0);
    assert(code == 1002);
    assert(im_bot_usecase_set_binding_scope(pool, uid, "qq", "qq_801", "query+confirm", &code, err, sizeof(err)) == 0);

    char scope[32] = {0};
    assert(mf_im_bot_repo_lookup(pool, "qq", "qq_801", scope, sizeof(scope)) == uid);
    assert(strcmp(scope, "query+confirm") == 0);
    printf("[Test Binding Scope] PASS\n");
}

static void
test_transfer_and_transaction_confirm(csilk_db_pool_t* pool)
{
    const int64_t uid = 802;
    seed_user_portfolio(pool, uid);
    assert(mf_im_bot_repo_upsert(pool, "qq", "qq_802", uid, "query+confirm") == 0);
    int64_t sid = mf_ai_session_insert(pool, uid, "IM: qq@qq_802", "im-bot", "system");
    assert(sid > 0);

    /* 1) Transfer propose -> gateway confirm */
    csilk_json_t* trf_args = csilk_json_object();
    csilk_json_add_number(trf_args, "amount", 200.50);
    csilk_json_add_string(trf_args, "from_asset_name", "招行储蓄");
    csilk_json_add_string(trf_args, "to_asset_name", "现金钱包");
    csilk_json_add_string(trf_args, "date", "2026-12-16");
    csilk_json_add_string(trf_args, "note", "取现");
    insert_from_propose_tool(pool, uid, sid, "qq", "qq_802", "propose_transfer", "transfer", "TRF80201", trf_args);
    csilk_json_free(trf_args);

    char* reply = NULL;
    int   code = 0;
    char  err[256] = {0};
    assert(im_bot_gateway_confirm(pool, "qq", "qq_802", "trf80201", &reply, &code, err, sizeof(err)) == 0);
    assert(reply != NULL && strstr(reply, "转账") != NULL);
    free(reply);
    reply = NULL;
    /* Replay blocked */
    assert(im_bot_gateway_confirm(pool, "qq", "qq_802", "TRF80201", &reply, &code, err, sizeof(err)) != 0);
    assert(code == 1004);

    /* 2) Transaction propose -> gateway confirm */
    csilk_json_t* tx_args = csilk_json_object();
    csilk_json_add_string(tx_args, "transaction_type", "buy");
    csilk_json_add_number(tx_args, "asset_id", (double)(2200 + uid));
    csilk_json_add_number(tx_args, "linked_asset_id", (double)(2100 + uid));
    csilk_json_add_number(tx_args, "amount", 1000.00);
    csilk_json_add_number(tx_args, "quantity", 10.0);
    csilk_json_add_number(tx_args, "price", 100.0);
    csilk_json_add_number(tx_args, "fee", 5.0);
    csilk_json_add_string(tx_args, "date", "2026-12-16");
    csilk_json_add_string(tx_args, "note", "买入美股");
    insert_from_propose_tool(pool, uid, sid, "qq", "qq_802", "propose_transaction", "transaction", "ATX80202", tx_args);
    csilk_json_free(tx_args);

    assert(im_bot_gateway_confirm(pool, "qq", "qq_802", "ATX80202", &reply, &code, err, sizeof(err)) == 0);
    assert(reply != NULL && strstr(reply, "buy") != NULL);
    free(reply);
    printf("[Test Transfer & Transaction Confirm] PASS\n");
}

static void
test_app_overrides_and_cancel_isolation(csilk_db_pool_t* pool)
{
    const int64_t uid = 803;
    seed_user_portfolio(pool, uid);
    assert(mf_im_bot_repo_upsert(pool, "qq", "qq_803", uid, "query+confirm") == 0);
    int64_t sid = mf_ai_session_insert(pool, uid, "IM: qq@qq_803", "im-bot", "system");
    assert(sid > 0);

    csilk_json_t* exp1 = csilk_json_object();
    csilk_json_add_string(exp1, "type", "expense");
    csilk_json_add_number(exp1, "amount", 50.0);
    csilk_json_add_string(exp1, "category_name", "餐饮美食");
    csilk_json_add_string(exp1, "asset_name", "现金钱包");
    csilk_json_add_string(exp1, "date", "2026-12-16");
    csilk_json_add_string(exp1, "note", "原备注");
    insert_from_propose_tool(pool, uid, sid, "qq", "qq_803", "propose_daily_expense", "daily_expense", "APP80301", exp1);
    insert_from_propose_tool(pool, uid, sid, "qq", "qq_803", "propose_daily_expense", "daily_expense", "CAN80302", exp1);
    csilk_json_free(exp1);

    /* List pending: 2 items, no draft_token exposed */
    csilk_json_t* list = im_bot_usecase_list_pending_actions(pool, uid, "qq", "qq_803", "pending");
    assert(list != NULL && csilk_json_array_size(list) == 2);
    assert(csilk_json_get(csilk_json_array_get(list, 0), "draft_token") == NULL);
    csilk_json_free(list);

    /* App edit-then-confirm */
    csilk_json_t* ov = csilk_json_object();
    csilk_json_add_string(ov, "amount", "88.88");
    csilk_json_add_string(ov, "note", "App 修正备注");
    char*   reply = NULL;
    int64_t rec_id = 0;
    int     code = 0;
    char    err[256] = {0};
    assert(im_bot_usecase_confirm_action(
               pool, uid, NULL, NULL, 0, "APP80301", ov, false, &reply, &rec_id, &code, err, sizeof(err)) == 0);
    csilk_json_free(ov);
    assert(rec_id > 0 && reply != NULL && strstr(reply, "88.88") != NULL);
    free(reply);
    reply = NULL;

    /* IM cannot confirm after App consumed */
    assert(im_bot_gateway_confirm(pool, "qq", "qq_803", "APP80301", &reply, &code, err, sizeof(err)) != 0);

    /* Cancel second draft via gateway */
    assert(im_bot_gateway_cancel(pool, "qq", "qq_803", "CAN80302", &code, err, sizeof(err)) == 0);
    assert(im_bot_gateway_confirm(pool, "qq", "qq_803", "CAN80302", &reply, &code, err, sizeof(err)) != 0);
    printf("[Test App Overrides & Cancel] PASS\n");
}

int
main(void)
{
    printf("=== Running IM Unified Confirm Tests ===\n");
    csilk_db_pool_t* pool = setup_db();
    test_binding_scope_and_v067(pool);
    test_transfer_and_transaction_confirm(pool);
    test_app_overrides_and_cancel_isolation(pool);
    cleanup_db();
    printf("ALL IM UNIFIED CONFIRM TESTS PASSED!\n");
    return 0;
}
