#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/transaction/usecases.h"
#include "application/daily_expense/usecases.h"
#include "application/dca/usecases.h"
#include "application/cashflow/usecases.h"
#include "domain/account/rules.h"
#include "domain/auth/repository.h"
#include "domain/ai/repository.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/sync_repo_impl.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/dca_repo_impl.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "services/report_asset_service.h"
#include "services/export_service.h"
#include "services/import_service.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/batch_tool.h"
#include "services/ai/policy/confirmation.h"
#include "services/ai/policy/permission.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/ledger/ledger_engine.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_account_rbac.db";

static csilk_db_pool_t* setup_test_db(void) {
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_account_rbac_32bytes!");

    csilk_db_pool_t* pool = NULL;
    int rc = db_init(&pool);
    assert(rc == 0 && pool != NULL);

    rc = db_run_migrations(pool);
    assert(rc == 0);

    return pool;
}

#include "test_account_rbac_internal1.h"

test_csv_export_rbac_and_shared_ledger(csilk_db_pool_t* pool)
{
    printf("--- Testing CSV Export Shared Ledger & Account RBAC ---\n");
    int64_t owner_id = 0, member_id = 0;
    assert(mf_auth_repo_create(pool, "exp_owner", "hash1", &owner_id) == 0 && owner_id > 0);
    assert(mf_auth_repo_create(pool, "exp_member", "hash2", &member_id) == 0 && member_id > 0);

    char s_oid[32], s_mid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_mid, sizeof(s_mid), "%lld", (long long)member_id);

    csilk_json_t* lrow = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'ExportShared', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    assert(lrow && csilk_json_array_size(lrow) == 1);
    int64_t ledger_id = db_get_int(csilk_json_array_get(lrow, 0), "id");
    csilk_json_free(lrow);

    char s_lid[32];
    snprintf(s_lid, sizeof(s_lid), "%lld", (long long)ledger_id);
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner'), (?, ?, 'viewer');",
        (const char*[]){s_lid, s_oid, s_lid, s_mid, NULL});

    // Seed categories for owner
    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES (?, ?, 'ExportCash', 'asset', 'cash');",
        (const char*[]){s_oid, s_lid, NULL});
    csilk_json_t* crow = csilk_db_query_param_json(
        pool,
        "SELECT id FROM categories WHERE user_id=? AND ledger_id=? AND name='ExportCash';",
        (const char*[]){s_oid, s_lid, NULL});
    int64_t cash_cat = db_get_int(csilk_json_array_get(crow, 0), "id");
    csilk_json_free(crow);

    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type) VALUES (?, ?, 'ExportFood', 'expense');",
        (const char*[]){s_oid, s_lid, NULL});
    crow = csilk_db_query_param_json(
        pool,
        "SELECT id FROM categories WHERE user_id=? AND ledger_id=? AND name='ExportFood';",
        (const char*[]){s_oid, s_lid, NULL});
    int64_t exp_cat = db_get_int(csilk_json_array_get(crow, 0), "id");
    csilk_json_free(crow);

    account_usecase_result_t acres = {0};
    create_account_cmd_t ac_open = {.user_id = owner_id, .ledger_id = ledger_id, .name = "ExpOpen", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_mask = {.user_id = owner_id, .ledger_id = ledger_id, .name = "ExpMask", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_none = {.user_id = owner_id, .ledger_id = ledger_id, .name = "ExpNone", .institution = "bank_card", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_open, &acres) == 0);
    int64_t acct_open = acres.id;
    assert(account_usecase_create(pool, &ac_mask, &acres) == 0);
    int64_t acct_mask = acres.id;
    assert(account_usecase_create(pool, &ac_none, &acres) == 0);
    int64_t acct_none = acres.id;

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t as_open = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = cash_cat, .account_id = acct_open, .name = "OpenCash", .current_value_str = "1000.00", .currency = "CNY"};
    create_asset_cmd_t as_mask = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = cash_cat, .account_id = acct_mask, .name = "MaskCash", .current_value_str = "2000.00", .currency = "CNY"};
    create_asset_cmd_t as_none = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = cash_cat, .account_id = acct_none, .name = "NoneCash", .current_value_str = "3000.00", .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_open, &ares) == 0);
    int64_t asset_open = ares.id;
    assert(asset_usecase_create(pool, &as_mask, &ares) == 0);
    int64_t asset_mask = ares.id;
    assert(asset_usecase_create(pool, &as_none, &ares) == 0);
    int64_t asset_none = ares.id;

    tx_usecase_result_t txres = {0};
    create_tx_cmd_t tx_open = {.user_id = owner_id, .ledger_id = ledger_id, .asset_id = asset_open, .category_id = exp_cat, .type = "income", .amount_str = "111.00", .currency = "CNY", .date = "2026-11-21", .note = "open_tx"};
    create_tx_cmd_t tx_mask = {.user_id = owner_id, .ledger_id = ledger_id, .asset_id = asset_mask, .category_id = exp_cat, .type = "income", .amount_str = "222.00", .currency = "CNY", .date = "2026-11-21", .note = "mask_tx"};
    create_tx_cmd_t tx_none = {.user_id = owner_id, .ledger_id = ledger_id, .asset_id = asset_none, .category_id = exp_cat, .type = "income", .amount_str = "333.00", .currency = "CNY", .date = "2026-11-21", .note = "none_tx"};
    create_tx_cmd_t tx_cross = {.user_id = owner_id, .ledger_id = ledger_id, .asset_id = asset_open, .linked_asset_id = asset_mask, .category_id = exp_cat, .type = "income", .amount_str = "444.00", .currency = "CNY", .date = "2026-11-21", .note = "linked_mask_tx"};
    assert(tx_usecase_create(pool, &tx_open, &txres) == 0);
    assert(tx_usecase_create(pool, &tx_mask, &txres) == 0);
    assert(tx_usecase_create(pool, &tx_none, &txres) == 0);
    assert(tx_usecase_create(pool, &tx_cross, &txres) == 0);

    daily_expense_usecase_result_t deres = {0};
    create_daily_expense_cmd_t de_open = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = exp_cat, .asset_id = asset_open, .expense_type = "expense", .amount_str = "15.00", .currency = "CNY", .expense_date = "2026-11-21", .note = "open_exp"};
    create_daily_expense_cmd_t de_mask = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = exp_cat, .asset_id = asset_mask, .expense_type = "expense", .amount_str = "25.00", .currency = "CNY", .expense_date = "2026-11-21", .note = "mask_exp"};
    create_daily_expense_cmd_t de_none = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = exp_cat, .asset_id = asset_none, .expense_type = "expense", .amount_str = "35.00", .currency = "CNY", .expense_date = "2026-11-21", .note = "none_exp"};
    assert(daily_expense_usecase_create(pool, &de_open, NULL, &deres) == 0);
    assert(daily_expense_usecase_create(pool, &de_mask, NULL, &deres) == 0);
    assert(daily_expense_usecase_create(pool, &de_none, NULL, &deres) == 0);

    // Restrict member: mask on acct_mask, none on acct_none
    assert(account_permission_usecase_set(pool, owner_id, ledger_id, acct_mask, member_id, "viewer", 1, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, ledger_id, acct_none, member_id, "none", 0, 0, &acres) == 0);

    // Member exports: sees ONLY open_tx and open_exp (owner rows shared, masked/none excluded)
    csilk_json_t* tx_rows = export_query_transactions_rows(pool, member_id, ledger_id);
    assert(tx_rows != NULL && csilk_json_array_size(tx_rows) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(tx_rows, 0), "note"), "open_tx") == 0);
    csilk_json_free(tx_rows);

    csilk_json_t* de_rows = export_query_daily_expenses_rows(pool, member_id, ledger_id);
    assert(de_rows != NULL && csilk_json_array_size(de_rows) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(de_rows, 0), "note"), "open_exp") == 0);
    csilk_json_free(de_rows);

    // Owner still exports all 4 tx and 3 expenses
    tx_rows = export_query_transactions_rows(pool, owner_id, ledger_id);
    assert(tx_rows != NULL && csilk_json_array_size(tx_rows) == 4);
    csilk_json_free(tx_rows);

    de_rows = export_query_daily_expenses_rows(pool, owner_id, ledger_id);
    assert(de_rows != NULL && csilk_json_array_size(de_rows) == 3);
    csilk_json_free(de_rows);
    printf("  [OK] CSV export shares owner rows and excludes masked/none accounts\n");
}

#include "test_account_rbac_internal2.h"

static void
test_ai_confirm_shared_ledger_and_rbac(csilk_db_pool_t* pool)
{
    printf("--- Testing AI Action Confirm Account RBAC Enforcement ---\n");
    ai_tool_registry_init();

    int64_t owner_id = 0, editor_id = 0;
    assert(mf_auth_repo_create(pool, "ai_rbac_owner", "h1", &owner_id) == 0);
    assert(mf_auth_repo_create(pool, "ai_rbac_editor", "h2", &editor_id) == 0);

    char s_oid[32], s_eid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_eid, sizeof(s_eid), "%lld", (long long)editor_id);

    csilk_json_t* lr = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'AiRbacL', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t lid = db_get_int(csilk_json_array_get(lr, 0), "id");
    csilk_json_free(lr);

    char s_lid[32];
    snprintf(s_lid, sizeof(s_lid), "%lld", (long long)lid);
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner'), (?, ?, 'editor');",
        (const char*[]){s_lid, s_oid, s_lid, s_eid, NULL});

    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES "
        "(?, ?, 'AiCash', 'asset', 'cash');",
        (const char*[]){s_oid, s_lid, NULL});
    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type) VALUES (?, ?, 'AiExp', 'expense');",
        (const char*[]){s_oid, s_lid, NULL});
    csilk_json_t* cr = csilk_db_query_param_json(
        pool, "SELECT id, name FROM categories WHERE user_id=?;", (const char*[]){s_oid, NULL});
    int64_t cash_cat = 0, exp_cat = 0;
    for (size_t i = 0; i < csilk_json_array_size(cr); i++) {
        csilk_json_t* r = csilk_json_array_get(cr, i);
        if (strcmp(csilk_json_get_string(r, "name"), "AiCash") == 0) cash_cat = db_get_int(r, "id");
        if (strcmp(csilk_json_get_string(r, "name"), "AiExp") == 0) exp_cat = db_get_int(r, "id");
    }
    csilk_json_free(cr);
    assert(cash_cat > 0 && exp_cat > 0);

    account_usecase_result_t acres = {0};
    create_account_cmd_t ac_ro = {.user_id = owner_id, .ledger_id = lid, .name = "AiRO", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_rw = {.user_id = owner_id, .ledger_id = lid, .name = "AiRW", .institution = "bank_card", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_ro, &acres) == 0);
    int64_t acct_ro = acres.id;
    assert(account_usecase_create(pool, &ac_rw, &acres) == 0);
    int64_t acct_rw = acres.id;

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t as_ro = {.user_id = owner_id, .ledger_id = lid, .category_id = cash_cat, .account_id = acct_ro, .name = "AiAssetRO", .current_value_str = "1000.00", .currency = "CNY"};
    create_asset_cmd_t as_rw = {.user_id = owner_id, .ledger_id = lid, .category_id = cash_cat, .account_id = acct_rw, .name = "AiAssetRW", .current_value_str = "1000.00", .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_ro, &ares) == 0);
    int64_t asset_ro = ares.id;
    assert(asset_usecase_create(pool, &as_rw, &ares) == 0);
    int64_t asset_rw = ares.id;

    assert(account_permission_usecase_set(pool, owner_id, lid, acct_ro, editor_id, "viewer", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid, acct_rw, editor_id, "operator", 0, 0, &acres) == 0);

    ai_tool_context_t* ed_ctx = ai_tool_context_create(pool, editor_id, 55, "trace_ai_rbac");
    assert(ed_ctx != NULL);
    csilk_json_add_int(ed_ctx->metadata, "ledger_id", lid);

    /* Expense confirm on viewer account -> 1004 */
    csilk_json_t* ea = csilk_json_object();
    csilk_json_add_number(ea, "amount", 50.0);
    csilk_json_add_string(ea, "type", "expense");
    csilk_json_add_string(ea, "date", "2026-11-20");
    csilk_json_add_number(ea, "category_id", (double)exp_cat);
    csilk_json_add_number(ea, "asset_id", (double)asset_ro);
    csilk_json_add_string(ea, "note", "Forbidden");
    char* et = ai_confirmation_create_bound_token(editor_id, 55, "confirm_proposed_expense", ea, AI_RISK_HIGH, 300);
    csilk_json_add_string(ea, "draft_token", et);
    char* er = ai_tool_dispatch_parsed(ed_ctx, "confirm_proposed_expense", ea);
    csilk_json_t* ep = csilk_json_parse(er);
    assert(ep != NULL && !csilk_json_get_bool(ep, "success") && db_get_int(ep, "code") == 1004);
    csilk_json_free(ep); free(er); free(et); csilk_json_free(ea);

    /* Transfer confirm on viewer account -> 1004 */
    ai_permission_set_user_role(editor_id, AI_USER_ROLE_ADMIN);
    csilk_json_t* ta = csilk_json_object();
    csilk_json_add_number(ta, "amount", 100.0);
    csilk_json_add_number(ta, "from_asset_id", (double)asset_rw);
    csilk_json_add_number(ta, "to_asset_id", (double)asset_ro);
    csilk_json_add_string(ta, "date", "2026-11-20");
    csilk_json_add_string(ta, "note", "Forbidden transfer");
    char* tt = ai_confirmation_create_bound_token(editor_id, 55, "confirm_proposed_transfer", ta, AI_RISK_HIGH, 300);
    csilk_json_add_string(ta, "draft_token", tt);
    char* tr = ai_tool_dispatch_parsed(ed_ctx, "confirm_proposed_transfer", ta);
    csilk_json_t* tp = csilk_json_parse(tr);
    assert(tp != NULL && !csilk_json_get_bool(tp, "success") && db_get_int(tp, "code") == 1004);
    csilk_json_free(tp); free(tr); free(tt); csilk_json_free(ta);

    /* Batch confirm on viewer account -> 1004 */
    csilk_json_t* ba = csilk_json_array();
    csilk_json_t* bi = csilk_json_object();
    csilk_json_add_string(bi, "action_type", "daily_expense");
    csilk_json_add_number(bi, "amount", 30.0);
    csilk_json_add_string(bi, "type", "expense");
    csilk_json_add_number(bi, "category_id", (double)exp_cat);
    csilk_json_add_number(bi, "asset_id", (double)asset_ro);
    csilk_json_add_string(bi, "date", "2026-11-20");
    csilk_json_array_append(ba, bi);
    char* bt = ai_confirmation_create_batch_token(editor_id, 55, ba, AI_RISK_HIGH, 300);
    csilk_json_t* bout = NULL;
    int bcode = 0;
    char berr[128] = {0};
    assert(ai_batch_actions_execute_for_session(pool, editor_id, 55, ba, bt, &bout, &bcode, berr, sizeof(berr)) < 0);
    assert(bcode == 1004);
    free(bt); csilk_json_free(ba);

    ai_tool_context_free(ed_ctx);

    /* Positive operator confirm path: editor's metadata defaults to personal ledger, asset is in shared ledger `lid` */
    int64_t personal_lid = 0;
    csilk_json_t* plr = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) VALUES (?, 'EditorPersonal', 'CNY', 1) RETURNING id;",
        (const char*[]){s_eid, NULL});
    personal_lid = db_get_int(csilk_json_array_get(plr, 0), "id");
    csilk_json_free(plr);
    assert(personal_lid > 0 && personal_lid != lid);

    create_account_cmd_t ac_rw2 = {.user_id = owner_id, .ledger_id = lid, .name = "AiRW2", .institution = "bank_card", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_rw2, &acres) == 0);
    int64_t acct_rw2 = acres.id;
    create_asset_cmd_t as_rw2 = {.user_id = owner_id, .ledger_id = lid, .category_id = cash_cat, .account_id = acct_rw2, .name = "AiAssetRW2", .current_value_str = "500.00", .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_rw2, &ares) == 0);
    int64_t asset_rw2 = ares.id;
    assert(account_permission_usecase_set(pool, owner_id, lid, acct_rw2, editor_id, "operator", 0, 0, &acres) == 0);

    ai_tool_context_t* ed_def_ctx = ai_tool_context_create(pool, editor_id, 56, "trace_ai_op");
    assert(ed_def_ctx != NULL);
    csilk_json_add_int(ed_def_ctx->metadata, "ledger_id", personal_lid);

    /* Expense confirm on operator asset_rw -> succeeds, updates balance, stamps shared lid */
    csilk_json_t* ok_ea = csilk_json_object();
    csilk_json_add_number(ok_ea, "amount", 50.0);
    csilk_json_add_string(ok_ea, "type", "expense");
    csilk_json_add_string(ok_ea, "date", "2026-11-20");
    csilk_json_add_number(ok_ea, "category_id", (double)exp_cat);
    csilk_json_add_number(ok_ea, "asset_id", (double)asset_rw);
    csilk_json_add_string(ok_ea, "note", "Op expense");
    char* ok_et = ai_confirmation_create_bound_token(editor_id, 56, "confirm_proposed_expense", ok_ea, AI_RISK_HIGH, 300);
    csilk_json_add_string(ok_ea, "draft_token", ok_et);
    char* ok_er = ai_tool_dispatch_parsed(ed_def_ctx, "confirm_proposed_expense", ok_ea);
    csilk_json_t* ok_ep = csilk_json_parse(ok_er);
    assert(ok_ep != NULL && csilk_json_get_bool(ok_ep, "success"));
    int64_t ok_de_id = db_get_int(ok_ep, "id");
    csilk_json_free(ok_ep); free(ok_er); free(ok_et); csilk_json_free(ok_ea);

    char de_id_s[32];
    snprintf(de_id_s, sizeof(de_id_s), "%lld", (long long)ok_de_id);
    csilk_json_t* de_row = csilk_db_query_param_json(
        pool, "SELECT ledger_id FROM daily_expenses WHERE id=?;", (const char*[]){de_id_s, NULL});
    assert(de_row != NULL && csilk_json_array_size(de_row) == 1);
    assert(db_get_int(csilk_json_array_get(de_row, 0), "ledger_id") == lid);
    csilk_json_free(de_row);

    /* Transfer confirm on operator assets asset_rw -> asset_rw2 -> succeeds, updates balances, stamps shared lid */
    csilk_json_t* ok_ta = csilk_json_object();
    csilk_json_add_number(ok_ta, "amount", 100.0);
    csilk_json_add_number(ok_ta, "from_asset_id", (double)asset_rw);
    csilk_json_add_number(ok_ta, "to_asset_id", (double)asset_rw2);
    csilk_json_add_string(ok_ta, "date", "2026-11-20");
    csilk_json_add_string(ok_ta, "note", "Op transfer");
    char* ok_tt = ai_confirmation_create_bound_token(editor_id, 56, "confirm_proposed_transfer", ok_ta, AI_RISK_HIGH, 300);
    csilk_json_add_string(ok_ta, "draft_token", ok_tt);
    char* ok_tr = ai_tool_dispatch_parsed(ed_def_ctx, "confirm_proposed_transfer", ok_ta);
    csilk_json_t* ok_tp = csilk_json_parse(ok_tr);
    assert(ok_tp != NULL && csilk_json_get_bool(ok_tp, "success"));
    int64_t ok_tf_id = db_get_int(ok_tp, "id");
    csilk_json_free(ok_tp); free(ok_tr); free(ok_tt); csilk_json_free(ok_ta);

    char tf_id_s[32];
    snprintf(tf_id_s, sizeof(tf_id_s), "%lld", (long long)ok_tf_id);
    csilk_json_t* tf_row = csilk_db_query_param_json(
        pool, "SELECT ledger_id, from_tx_id, to_tx_id FROM transfers WHERE id=?;", (const char*[]){tf_id_s, NULL});
    assert(tf_row != NULL && csilk_json_array_size(tf_row) == 1);
    assert(db_get_int(csilk_json_array_get(tf_row, 0), "ledger_id") == lid);
    int64_t ok_ftx = db_get_int(csilk_json_array_get(tf_row, 0), "from_tx_id");
    int64_t ok_ttx = db_get_int(csilk_json_array_get(tf_row, 0), "to_tx_id");
    csilk_json_free(tf_row);
    char ftx_s[32], ttx_s[32];
    snprintf(ftx_s, sizeof(ftx_s), "%lld", (long long)ok_ftx);
    snprintf(ttx_s, sizeof(ttx_s), "%lld", (long long)ok_ttx);
    csilk_json_t* ttx_rows = csilk_db_query_param_json(
        pool, "SELECT ledger_id FROM transactions WHERE id IN (?, ?);", (const char*[]){ftx_s, ttx_s, NULL});
    assert(ttx_rows != NULL && csilk_json_array_size(ttx_rows) == 2);
    assert(db_get_int(csilk_json_array_get(ttx_rows, 0), "ledger_id") == lid);
    assert(db_get_int(csilk_json_array_get(ttx_rows, 1), "ledger_id") == lid);
    csilk_json_free(ttx_rows);

    csilk_json_t* arw_chk = asset_get_raw(pool, owner_id, asset_rw);
    csilk_json_t* arw2_chk = asset_get_raw(pool, owner_id, asset_rw2);
    assert(db_get_num(csilk_json_array_get(arw_chk, 0), "current_value") == 850.0);
    assert(db_get_num(csilk_json_array_get(arw2_chk, 0), "current_value") == 600.0);
    csilk_json_free(arw_chk);
    csilk_json_free(arw2_chk);

    ai_tool_context_free(ed_def_ctx);
    printf("  [OK] AI expense/transfer/batch confirm enforce shared-ledger account RBAC (1004) & operator ledger alignment\n");
}

static void test_price_history_range_rbac(csilk_db_pool_t* pool) {
    printf("--- Testing Price History Range RBAC (permission_level='none') ---\n");

    int64_t owner_id = 0, member_id = 0;
    assert(mf_auth_repo_create(pool, "ph_owner", "hash_ph_owner_1234", &owner_id) == 0 && owner_id > 0);
    assert(mf_auth_repo_create(pool, "ph_member", "hash_ph_member_1234", &member_id) == 0 && member_id > 0);

    char s_oid[32], s_mid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_mid, sizeof(s_mid), "%lld", (long long)member_id);

    csilk_json_t* lrow = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) VALUES (?, 'PriceHistLedger', 'CNY', 0) RETURNING id;",
        (const char*[]){s_oid, NULL});
    assert(lrow != NULL && csilk_json_array_size(lrow) == 1);
    int64_t lid = db_get_int(csilk_json_array_get(lrow, 0), "id");
    csilk_json_free(lrow);
    assert(lid > 0);

    char s_lid[32];
    snprintf(s_lid, sizeof(s_lid), "%lld", (long long)lid);
    assert(csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner');",
        (const char*[]){s_lid, s_oid, NULL}) == 0);
    assert(csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'editor');",
        (const char*[]){s_lid, s_mid, NULL}) == 0);

    csilk_json_t* crow = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type) VALUES (?, ?, 'PHStock', 'asset') RETURNING id;",
        (const char*[]){s_oid, s_lid, NULL});
    assert(crow != NULL && csilk_json_array_size(crow) == 1);
    int64_t cat_id = db_get_int(csilk_json_array_get(crow, 0), "id");
    csilk_json_free(crow);
    assert(cat_id > 0);

    account_usecase_result_t acres = {0};
    create_account_cmd_t ac_vis = {
        .user_id = owner_id, .ledger_id = lid, .name = "PHVisibleAcct", .institution = "broker", .currency = "CNY"};
    create_account_cmd_t ac_none = {
        .user_id = owner_id, .ledger_id = lid, .name = "PHHiddenAcct", .institution = "broker", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_vis, &acres) == 0);
    int64_t acct_vis = acres.id;
    assert(account_usecase_create(pool, &ac_none, &acres) == 0);
    int64_t acct_none = acres.id;

    assert(account_permission_usecase_set(pool, owner_id, lid, acct_vis, member_id, "viewer", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid, acct_none, member_id, "none", 0, 0, &acres) == 0);

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t as_vis = {
        .user_id = owner_id, .ledger_id = lid, .category_id = cat_id, .account_id = acct_vis,
        .name = "VisibleStock", .current_value_str = "1000.00", .currency = "CNY"};
    create_asset_cmd_t as_none = {
        .user_id = owner_id, .ledger_id = lid, .category_id = cat_id, .account_id = acct_none,
        .name = "HiddenStock", .current_value_str = "2000.00", .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_vis, &ares) == 0);
    int64_t asset_vis = ares.id;
    assert(asset_usecase_create(pool, &as_none, &ares) == 0);
    int64_t asset_none = ares.id;

    price_t p_vis = {0}, p_none = {0};
    assert(price_from_double(12.34, 4, CURRENCY_CNY, &p_vis) == DECIMAL_OK);
    assert(price_from_double(56.78, 4, CURRENCY_CNY, &p_none) == DECIMAL_OK);
    assert(mf_market_repo_record_price_history(pool, asset_vis, "2026-11-20", p_vis, CURRENCY_CNY) == 0);
    assert(mf_market_repo_record_price_history(pool, asset_none, "2026-11-20", p_none, CURRENCY_CNY) == 0);

    /* Owner sees both visible and hidden account price history */
    csilk_json_t* own_vis = mf_market_repo_price_history_range(pool, owner_id, asset_vis, "2026-11-01", "2026-11-30");
    assert(own_vis != NULL && csilk_json_array_size(own_vis) == 1);
    csilk_json_free(own_vis);

    csilk_json_t* own_none = mf_market_repo_price_history_range(pool, owner_id, asset_none, "2026-11-01", "2026-11-30");
    assert(own_none != NULL && csilk_json_array_size(own_none) == 1);
    csilk_json_free(own_none);

    /* Member sees viewer account price history, but MUST NOT see permission_level='none' account */
    csilk_json_t* mem_vis = mf_market_repo_price_history_range(pool, member_id, asset_vis, "2026-11-01", "2026-11-30");
    assert(mem_vis != NULL && csilk_json_array_size(mem_vis) == 1);
    csilk_json_free(mem_vis);

    csilk_json_t* mem_none = mf_market_repo_price_history_range(pool, member_id, asset_none, "2026-11-01", "2026-11-30");
    assert(mem_none == NULL || csilk_json_array_size(mem_none) == 0);
    if (mem_none) csilk_json_free(mem_none);

    printf("  [OK] mf_market_repo_price_history_range hides permission_level='none' account assets\n");
}

static void
test_optimistic_lock_rbac_and_ledger_isolation(csilk_db_pool_t* pool)
{
    printf("--- Testing Optimistic Lock Cross-Ledger & Account RBAC Guard ---\n");
    int64_t owner_id = 0, editor_id = 0;
    assert(mf_auth_repo_create(pool, "ol_owner", "h1", &owner_id) == 0 && owner_id > 0);
    assert(mf_auth_repo_create(pool, "ol_editor", "h2", &editor_id) == 0 && editor_id > 0);

    char s_oid[32], s_eid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_eid, sizeof(s_eid), "%lld", (long long)editor_id);

    /* Personal ledger L1 owned by editor */
    csilk_json_t* l1r = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'OL_L1', 'CNY') RETURNING id;",
        (const char*[]){s_eid, NULL});
    int64_t l1 = db_get_int(csilk_json_array_get(l1r, 0), "id");
    csilk_json_free(l1r);

    /* Shared ledger L2 owned by owner, editor has viewer or editor role */
    csilk_json_t* l2r = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'OL_L2', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t l2 = db_get_int(csilk_json_array_get(l2r, 0), "id");
    csilk_json_free(l2r);

    char s_l1[32], s_l2[32];
    snprintf(s_l1, sizeof(s_l1), "%lld", (long long)l1);
    snprintf(s_l2, sizeof(s_l2), "%lld", (long long)l2);
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner');",
        (const char*[]){s_l1, s_eid, NULL});
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner'), (?, ?, 'editor');",
        (const char*[]){s_l2, s_oid, s_l2, s_eid, NULL});

    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES (?, ?, 'OLCash', 'asset', 'cash');",
        (const char*[]){s_oid, s_l2, NULL});
    csilk_json_t* cr = csilk_db_query_param_json(
        pool,
        "SELECT id FROM categories WHERE user_id=? AND ledger_id=? AND name='OLCash';",
        (const char*[]){s_oid, s_l2, NULL});
    int64_t cat_id = db_get_int(csilk_json_array_get(cr, 0), "id");
    csilk_json_free(cr);

    create_account_cmd_t ac_hidden = {
        .user_id = owner_id, .ledger_id = l2, .name = "OLHidden", .currency = "CNY", .account_no = "62220001"
    };
    account_usecase_result_t acr = {0};
    assert(account_usecase_create(pool, &ac_hidden, &acr) == 0);
    int64_t acct_hidden = acr.id;

    create_account_cmd_t ac_mask = {
        .user_id = owner_id, .ledger_id = l2, .name = "OLMask", .currency = "CNY", .account_no = "62229999"
    };
    assert(account_usecase_create(pool, &ac_mask, &acr) == 0);
    int64_t acct_mask = acr.id;

    assert(account_perm_upsert(pool, l2, acct_hidden, editor_id, "none", 1, 1) == 0);
    assert(account_perm_upsert(pool, l2, acct_mask, editor_id, "operator", 1, 1) == 0);

    create_asset_cmd_t as_h = {
        .user_id = owner_id, .ledger_id = l2, .account_id = acct_hidden, .category_id = cat_id,
        .name = "SecretAsset", .account_no = "88887777", .current_value_str = "99999.00", .currency = "CNY"
    };
    asset_usecase_result_t asr = {0};
    assert(asset_usecase_create(pool, &as_h, &asr) == 0);
    int64_t asset_hidden = asr.id;

    create_asset_cmd_t as_m = {
        .user_id = owner_id, .ledger_id = l2, .account_id = acct_mask, .category_id = cat_id,
        .name = "MaskedAsset", .account_no = "12345678", .current_value_str = "54321.00", .currency = "CNY"
    };
    assert(asset_usecase_create(pool, &as_m, &asr) == 0);
    int64_t asset_mask = asr.id;

    csilk_json_t* remote = NULL;
    char          sts[32] = {0};
    /* 1. Cross-ledger probe: passing L1 must NOT leak L2 asset */
    assert(mf_sync_check_expected_updated_at(pool,
                                             MF_IDEM_TABLE_ASSETS,
                                             asset_mask,
                                             editor_id,
                                             l1,
                                             "1970-01-01 00:00:00",
                                             &remote,
                                             sts,
                                             sizeof(sts)) == 0);
    assert(remote == NULL);

    /* 2. Hidden account (permission_level='none') must NOT leak 409 payload */
    assert(mf_sync_check_expected_updated_at(pool,
                                             MF_IDEM_TABLE_ASSETS,
                                             asset_hidden,
                                             editor_id,
                                             l2,
                                             "1970-01-01 00:00:00",
                                             &remote,
                                             sts,
                                             sizeof(sts)) == 0);
    assert(remote == NULL);

    /* 3. Masked editor account returns conflict but redacts balance and account_no */
    assert(mf_sync_check_expected_updated_at(pool,
                                             MF_IDEM_TABLE_ASSETS,
                                             asset_mask,
                                             editor_id,
                                             l2,
                                             "1970-01-01 00:00:00",
                                             &remote,
                                             sts,
                                             sizeof(sts)) == 1);
    assert(remote != NULL);
    assert(csilk_json_is_null(csilk_json_get(remote, "current_value")));
    assert(strcmp(csilk_json_get_string(remote, "account_no"), "****") == 0);
    csilk_json_free(remote);
    printf("  [OK] optimistic lock enforces ledger scope, account RBAC, and field masking\n");
}

int main(void) {
    printf("========================================\n");
    printf("Starting Account RBAC & Field Masking Tests\n");
    printf("========================================\n");

    ledger_register_balance_hooks();
    test_domain_rules();

    csilk_db_pool_t* pool = setup_test_db();
    test_repo_crud(pool);
    test_usecases_and_masking(pool);
    test_csv_export_rbac_and_shared_ledger(pool);
    test_csv_import_rbac_and_isolation(pool);
    test_portfolio_shared_ledger_rbac(pool);
    test_dca_shared_ledger_and_rbac(pool);
    test_cashflow_shared_ledger_and_rbac(pool);
    test_ai_confirm_shared_ledger_and_rbac(pool);
    test_price_history_range_rbac(pool);
    test_optimistic_lock_rbac_and_ledger_isolation(pool);

    printf("========================================\n");
    printf("All Account RBAC Tests Passed Successfully!\n");
    printf("========================================\n");
    return 0;
}
