#include "application/account/commands.h"
#include "application/account/reconcile_usecases.h"
#include "application/account/usecases.h"
#include "application/asset/commands.h"
#include "application/asset/usecases.h"
#include "application/import_export/holding_import_usecases.h"
#include "application/ledger/commands.h"
#include "application/ledger/usecases.h"
#include "application/transaction/commands.h"
#include "application/transaction/usecases.h"
#include "application/transfer/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_shared_ledger_rbac_closure.db";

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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_rbac_closure_32bytes");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
seed_users_and_ledgers(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) VALUES "
                         "(1, 'owner', 'h', 'user'), "
                         "(2, 'editor', 'h', 'user'), "
                         "(3, 'outsider', 'h', 'user')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO ledgers (id, name, owner_id, currency, is_default, invite_code) "
               "VALUES "
               "(1, 'Owner Default', 1, 'CNY', 1, 'INV111'), "
               "(2, 'Secondary Shared', 1, 'CNY', 0, 'INV222')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(1, 1, 'owner'), (1, 2, 'editor'), "
                         "(2, 1, 'owner'), (2, 2, 'editor')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES "
                         "(100, 1, 1, 'L1 Main', 'bank_card'), "
                         "(101, 1, 1, 'L1 Masked', 'bank_card'), "
                         "(200, 1, 2, 'L2 Main', 'bank_card')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO categories (id, user_id, name, type, asset_type, icon, ledger_id) "
                         "VALUES "
                         "(10, 1, 'Cash', 'asset', 'cash', 'ph:wallet', 1), "
                         "(11, 1, 'Stock', 'asset', 'stock', 'ph:chart', 1), "
                         "(12, 1, 'GlobalCash', 'asset', 'cash', 'ph:wallet', NULL), "
                         "(20, 1, 'L2Cash', 'asset', 'cash', 'ph:wallet', 2)") == 0);
    assert(account_perm_upsert(pool, 1, 101, 2, "operator", 1, 1) == 0);
}

static void
test_shared_write_symmetry_and_removed_member_closure(csilk_db_pool_t* pool)
{
    printf("  1. Testing shared-ledger write symmetry and removed-member closure...\n");

    /* Owner updates an asset created by editor, and editor updates owner's asset */
    create_asset_cmd_t ed_asset_cmd = {
        .user_id = 2,
        .ledger_id = 1,
        .category_id = 10,
        .account_id = 100,
        .name = "Editor Cash",
        .current_value_str = "500.00",
        .currency = "CNY",
    };
    asset_usecase_result_t ares = {0};
    assert(asset_usecase_create(pool, &ed_asset_cmd, &ares) == 0 && ares.id > 0);
    int64_t ed_cash_id = ares.id;

    update_asset_cmd_t owner_upd_ed = {
        .user_id = 1,
        .id = ed_cash_id,
        .name = "Editor Cash Renamed By Owner",
        .current_value_str = "650.00",
    };
    assert(asset_usecase_update(pool, &owner_upd_ed, &ares) == 0);

    /* Editor creates a transaction on owner-updated cash, then owner updates & deletes another */
    create_tx_cmd_t tx_cmd = {
        .user_id = 2,
        .ledger_id = 1,
        .asset_id = ed_cash_id,
        .category_id = 10,
        .type = "income",
        .amount_str = "100.00",
        .currency = "CNY",
        .date = "2026-10-01",
    };
    tx_usecase_result_t tres = {0};
    assert(tx_usecase_create(pool, &tx_cmd, &tres) == 0 && tres.created_id > 0);
    int64_t ed_tx_id = tres.created_id;

    update_tx_cmd_t owner_upd_tx = {
        .user_id = 1,
        .ledger_id = 1,
        .tx_id = ed_tx_id,
        .amount_str = "120.00",
        .note = "updated by owner",
    };
    assert(tx_usecase_update(pool, &owner_upd_tx, &tres) == 0);

    /* Downgrade editor(2) to viewer, then remove completely: must lose write access to ed_cash_id & ed_tx_id */
    update_member_cmd_t downgrade = {
        .user_id = 1,
        .ledger_id = 1,
        .target_user_id = 2,
        .new_role = "viewer",
    };
    ledger_usecase_result_t lres = {0};
    assert(ledger_usecase_update_member(pool, &downgrade, &lres) == 0);

    assert(asset_usecase_update(pool,
                                &(update_asset_cmd_t){.user_id = 2,
                                                      .id = ed_cash_id,
                                                      .name = "Hijack",
                                                      .current_value_str = "999.00"},
                                &ares) != 0 &&
           ares.code == 1004);
    assert(tx_usecase_update(pool,
                             &(update_tx_cmd_t){.user_id = 2,
                                                .ledger_id = 1,
                                                .tx_id = ed_tx_id,
                                                .amount_str = "1.00"},
                             &tres) != 0);

    remove_member_cmd_t rem = {.caller_user_id = 1, .ledger_id = 1, .target_user_id = 2};
    assert(ledger_usecase_remove_member(pool, &rem, &lres) == 0);
    {
        csilk_json_t* removed_rows = asset_get_raw(pool, 2, ed_cash_id);
        assert(!removed_rows || csilk_json_array_size(removed_rows) == 0);
        if (removed_rows) {
            csilk_json_free(removed_rows);
        }
    }
    assert(tx_usecase_delete(pool, &(delete_tx_cmd_t){.user_id = 2, .tx_id = ed_tx_id, .ledger_id = 1}, &tres) != 0);

    /* Restore editor role on ledger 1 for subsequent tests */
    assert(ledger_usecase_add_member(
               pool, &(add_member_cmd_t){.user_id = 1, .ledger_id = 1, .username = "editor", .role = "editor"}, &lres) ==
           0);

    /* Owner deletes ed_tx_id then deletes ed_cash_id cleanly */
    assert(tx_usecase_delete(pool, &(delete_tx_cmd_t){.user_id = 1, .tx_id = ed_tx_id, .ledger_id = 1}, &tres) == 0);
    assert(asset_usecase_delete(pool, &(delete_asset_cmd_t){.user_id = 1, .id = ed_cash_id, .ledger_id = 1}, &ares) ==
           0);
}

static void
test_transfer_import_rebuild_and_reconcile_guards(csilk_db_pool_t* pool)
{
    printf("  2. Testing transfer, holding import, rebuild RBAC/masking, and reconcile guards...\n");

    asset_usecase_result_t ares = {0};
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 10,
                                                      .account_id = 100,
                                                      .name = "L1 Cash",
                                                      .current_value_str = "1000.00",
                                                      .currency = "CNY"},
                                &ares) == 0);
    int64_t l1_cash = ares.id;

    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 11,
                                                      .account_id = 101,
                                                      .name = "Masked Stock",
                                                      .quantity_str = "0",
                                                      .cost_basis_str = "0",
                                                      .net_value_str = "10.00",
                                                      .currency = "CNY"},
                                &ares) == 0);
    int64_t l1_stock = ares.id;

    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 2,
                                                      .category_id = 20,
                                                      .account_id = 200,
                                                      .name = "L2 Cash",
                                                      .current_value_str = "800.00",
                                                      .currency = "CNY"},
                                &ares) == 0);
    int64_t l2_cash = ares.id;

    /* Buy into l1_stock so rebuild has data */
    tx_usecase_result_t tres = {0};
    assert(tx_usecase_create(pool,
                             &(create_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .asset_id = l1_stock,
                                                .type = "buy",
                                                .amount_str = "100.00",
                                                .price_str = "10.00",
                                                .quantity_str = "10.0",
                                                .fee_str = "5.00",
                                                .currency = "CNY",
                                                .date = "2026-10-02"},
                             &tres) == 0);

    /* Transfer into investment holding or across ledgers must fail */
    transfer_usecase_result_t tf_res = {0};
    assert(transfer_usecase_create(pool,
                                   &(create_transfer_cmd_t){.user_id = 1,
                                                            .ledger_id = 1,
                                                            .from_asset_id = l1_cash,
                                                            .to_asset_id = l1_stock,
                                                            .amount_str = "50.00",
                                                            .currency = "CNY",
                                                            .transfer_date = "2026-10-03"},
                                   &tf_res) != 0 &&
           tf_res.code == 1002);
    assert(transfer_usecase_create(pool,
                                   &(create_transfer_cmd_t){.user_id = 1,
                                                            .ledger_id = 1,
                                                            .from_asset_id = l1_cash,
                                                            .to_asset_id = l2_cash,
                                                            .amount_str = "50.00",
                                                            .currency = "CNY",
                                                            .transfer_date = "2026-10-03"},
                                   &tf_res) != 0 &&
           tf_res.code == 1004);

    /* Holding import commit blocks body ledger mismatch & update_value on investment */
    csilk_json_t* imp_body = csilk_json_object();
    csilk_json_add_string(imp_body, "batch_id", "b1");
    csilk_json_add_number(imp_body, "ledger_id", 2);
    csilk_json_add_array(imp_body, "items", csilk_json_array());
    holding_import_commit_result_t hres = {0};
    assert(holding_import_usecase_commit(pool, 1, 1, imp_body, &hres) != 0 && hres.code == 1004);
    csilk_json_free(imp_body);

    csilk_json_t* upd_val_body = csilk_json_object();
    csilk_json_add_string(upd_val_body, "batch_id", "b2");
    csilk_json_t* it = csilk_json_object();
    csilk_json_add_string(it, "action", "update_value");
    csilk_json_add_number(it, "matched_asset_id", (double)l1_stock);
    csilk_json_add_string(it, "target_market_value", "999.00");
    csilk_json_t* arr = csilk_json_array();
    csilk_json_array_append(arr, it);
    csilk_json_add_array(upd_val_body, "items", arr);
    assert(holding_import_usecase_commit(pool, 1, 1, upd_val_body, &hres) != 0 && hres.code == 1002);
    csilk_json_free(upd_val_body);

    /* Rebuild single enforces ledger isolation and masks balance for mask_balance=1 user(2) */
    assert(asset_usecase_validate_rebuild_single_in_ledger(pool, 1, 2, l1_stock, &ares) != 0 &&
           ares.code == 1003);
    csilk_json_t* reb_data = NULL;
    assert(asset_usecase_rebuild_single_in_ledger(pool, 2, 1, l1_stock, &reb_data, &ares) == 0);
    assert(reb_data != NULL && csilk_json_get_bool(reb_data, "is_balance_masked"));
    assert(strcmp(csilk_json_get_string(reb_data, "current_value"), "0.00") == 0);
    csilk_json_free(reb_data);

    /* Reconcile rejects duplicate asset_id */
    csilk_json_t* rec_body = csilk_json_object();
    csilk_json_t* rec_items = csilk_json_array();
    for (int i = 0; i < 2; i++) {
        csilk_json_t* rit = csilk_json_object();
        csilk_json_add_number(rit, "asset_id", (double)l1_cash);
        csilk_json_add_string(rit, "statement_balance", "1000.00");
        csilk_json_array_append(rec_items, rit);
    }
    csilk_json_add_array(rec_body, "items", rec_items);
    int   rec_code = 0;
    char  rec_err[128] = {0};
    csilk_json_t* rec_out = NULL;
    assert(account_reconcile_usecase_commit(
               pool, 1, 1, 100, rec_body, &rec_out, &rec_code, rec_err, sizeof(rec_err)) != 0 &&
           rec_code == 1002);
    csilk_json_free(rec_body);
}

static void
test_lifecycle_validation_and_child_fee_guards(csilk_db_pool_t* pool)
{
    printf("  3. Testing ledger lifecycle, validation, and child fee guards...\n");

    /* Ledger lifecycle: default delete blocked, self-demote blocked, non-owner invite_code hidden, masked total_assets excluded */
    ledger_usecase_result_t lres = {0};
    assert(ledger_usecase_delete(pool, 1, 1, &lres) != 0 && lres.code == 1004);
    assert(ledger_usecase_update_member(
               pool, &(update_member_cmd_t){.user_id = 1, .ledger_id = 1, .target_user_id = 1, .new_role = "viewer"}, &lres) !=
           0 &&
           lres.code == 1002);

    csilk_json_t* ed_detail = ledger_usecase_get(pool, 2, 1, &lres);
    assert(ed_detail != NULL);
    assert(strcmp(csilk_json_get_string(ed_detail, "invite_code"), "") == 0);
    csilk_json_free(ed_detail);

    csilk_json_t* ed_list = ledger_usecase_list(pool, 2);
    assert(ed_list != NULL && csilk_json_array_size(ed_list) >= 1);
    const csilk_json_t* l1_item = csilk_json_array_get(ed_list, 0);
    assert(strcmp(csilk_json_get_string(l1_item, "invite_code"), "") == 0);
    /* l1_cash (1000, unmasked account 100) included; l1_stock (100, masked account 101) excluded */
    assert(db_get_num(l1_item, "total_assets") < 1050.0);
    csilk_json_free(ed_list);

    /* Asset guards: cross-ledger category blocked, global NULL-ledger category allowed, negative inv edit blocked */
    asset_usecase_result_t ares = {0};
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 20,
                                                      .account_id = 100,
                                                      .name = "Bad Cat Asset",
                                                      .current_value_str = "10.00",
                                                      .currency = "CNY"},
                                &ares) != 0 &&
           ares.code == 1002);
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 12,
                                                      .account_id = 100,
                                                      .name = "Global Cat Cash",
                                                      .current_value_str = "10.00",
                                                      .currency = "CNY"},
                                &ares) == 0);

    csilk_json_t* stock_rows = csilk_db_query_param_json(
        pool, "SELECT id FROM assets WHERE name='Masked Stock'", (const char*[]){NULL});
    int64_t stock_id = db_get_int(csilk_json_array_get(stock_rows, 0), "id");
    csilk_json_free(stock_rows);

    assert(asset_usecase_update(pool,
                                &(update_asset_cmd_t){.user_id = 1,
                                                      .id = stock_id,
                                                      .has_quantity = true,
                                                      .quantity_str = "-5"},
                                &ares) != 0 &&
           ares.code == 1002);

    /* Transaction guards: transfer_in rejected, missing-target/investment transfer_out rejected,
     * cash-to-cash transfer_out succeeds & deletes cleanly, negative fee & child fee protected */
    asset_usecase_result_t tmp_ares = {0};
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 10,
                                                      .account_id = 100,
                                                      .name = "Transfer Source Cash",
                                                      .current_value_str = "500.00",
                                                      .currency = "CNY"},
                                &tmp_ares) == 0);
    int64_t src_cash_id = tmp_ares.id;
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 10,
                                                      .account_id = 100,
                                                      .name = "Transfer Target Cash",
                                                      .current_value_str = "200.00",
                                                      .currency = "CNY"},
                                &tmp_ares) == 0);
    int64_t dst_cash_id = tmp_ares.id;

    tx_usecase_result_t tres = {0};
    assert(tx_usecase_create(pool,
                             &(create_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .asset_id = dst_cash_id,
                                                .linked_asset_id = src_cash_id,
                                                .type = "transfer_in",
                                                .amount_str = "10.00",
                                                .currency = "CNY",
                                                .date = "2026-10-04"},
                             &tres) != 0 &&
           tres.code == 1002);
    assert(tx_usecase_create(pool,
                             &(create_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .asset_id = src_cash_id,
                                                .type = "transfer_out",
                                                .amount_str = "10.00",
                                                .currency = "CNY",
                                                .date = "2026-10-04"},
                             &tres) != 0 &&
           tres.code == 1002);
    assert(tx_usecase_create(pool,
                             &(create_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .asset_id = stock_id,
                                                .linked_asset_id = src_cash_id,
                                                .type = "transfer_out",
                                                .amount_str = "10.00",
                                                .currency = "CNY",
                                                .date = "2026-10-04"},
                             &tres) != 0 &&
           tres.code == 1002);
    assert(tx_usecase_create(pool,
                             &(create_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .asset_id = src_cash_id,
                                                .linked_asset_id = stock_id,
                                                .type = "transfer_out",
                                                .amount_str = "10.00",
                                                .currency = "CNY",
                                                .date = "2026-10-04"},
                             &tres) != 0 &&
           tres.code == 1002);
    assert(tx_usecase_create(pool,
                             &(create_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .asset_id = src_cash_id,
                                                .linked_asset_id = dst_cash_id,
                                                .type = "transfer_out",
                                                .amount_str = "25.00",
                                                .currency = "CNY",
                                                .date = "2026-10-04"},
                             &tres) == 0 &&
           tres.created_id > 0);
    assert(tx_usecase_delete(pool,
                             &(delete_tx_cmd_t){.user_id = 1, .tx_id = tres.created_id, .ledger_id = 1},
                             &tres) == 0);
    /* Deleting dst_cash_id keeps orphaned balance logs visible only in owner's default ledger */
    assert(asset_usecase_delete(pool,
                                &(delete_asset_cmd_t){.user_id = 1, .id = dst_cash_id, .ledger_id = 1},
                                &tmp_ares) == 0);
    char dst_id_s[32];
    snprintf(dst_id_s, sizeof(dst_id_s), "%lld", (long long)dst_cash_id);
    int64_t l1_log_total = 0, l2_log_total = 0;
    csilk_json_t* l1_logs = asset_balance_logs_list_for_ledger(
        pool, 1, 1, 1, 1, 20, dst_id_s, &l1_log_total);
    assert(l1_logs != NULL && l1_log_total >= 1);
    csilk_json_free(l1_logs);
    csilk_json_t* l2_logs = asset_balance_logs_list_for_ledger(
        pool, 1, 1, 2, 1, 20, dst_id_s, &l2_log_total);
    assert(l2_logs != NULL && l2_log_total == 0);
    csilk_json_free(l2_logs);
    assert(tx_usecase_create(pool,
                             &(create_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .asset_id = stock_id,
                                                .type = "buy",
                                                .amount_str = "20.00",
                                                .price_str = "10.00",
                                                .quantity_str = "2.0",
                                                .fee_str = "-1.00",
                                                .currency = "CNY",
                                                .date = "2026-10-04"},
                             &tres) != 0 &&
           tres.code == 1002);

    csilk_json_t* fee_rows = csilk_db_query_param_json(
        pool, "SELECT id FROM transactions WHERE transaction_type='fee' AND parent_tx_id > 0 LIMIT 1",
        (const char*[]){NULL});
    assert(fee_rows && csilk_json_array_size(fee_rows) == 1);
    int64_t fee_tx_id = db_get_int(csilk_json_array_get(fee_rows, 0), "id");
    csilk_json_free(fee_rows);

    assert(tx_usecase_update(pool,
                             &(update_tx_cmd_t){.user_id = 1,
                                                .ledger_id = 1,
                                                .tx_id = fee_tx_id,
                                                .amount_str = "99.00"},
                             &tres) != 0 &&
           tres.code == 1002);
    assert(tx_usecase_delete(pool, &(delete_tx_cmd_t){.user_id = 1, .tx_id = fee_tx_id, .ledger_id = 1}, &tres) != 0 &&
           tres.code == 1002);

    /* Recurring-referenced asset cannot be deleted directly (1004); deleting non-default ledger 2 cleans up cleanly */
    csilk_json_t* l2_rows = csilk_db_query_param_json(
        pool, "SELECT id FROM assets WHERE ledger_id=2 LIMIT 1", (const char*[]){NULL});
    assert(l2_rows && csilk_json_array_size(l2_rows) == 1);
    int64_t l2_asset_id = db_get_int(csilk_json_array_get(l2_rows, 0), "id");
    csilk_json_free(l2_rows);

    assert(csilk_db_exec(pool,
                         "INSERT INTO recurring_bills "
                         "(id, user_id, ledger_id, name, bill_type, funding_asset_id, amount, start_date, next_due_date) "
                         "VALUES (50, 1, 2, 'Rent', 'expense', "
                         "(SELECT id FROM assets WHERE ledger_id=2 LIMIT 1), 500.00, '2026-10-01', '2026-11-01')") == 0);
    assert(asset_usecase_delete(pool, &(delete_asset_cmd_t){.user_id = 1, .id = l2_asset_id, .ledger_id = 2}, &ares) !=
               0 &&
           ares.code == 1004);
    assert(ledger_usecase_delete(pool, 1, 2, &lres) == 0);
}

int
main(void)
{
    printf("=== Running Unit Test: Phase 2 Shared-Ledger RBAC & Lifecycle Closure ===\n");
    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = setup_db();
    seed_users_and_ledgers(pool);

    test_shared_write_symmetry_and_removed_member_closure(pool);
    test_transfer_import_rebuild_and_reconcile_guards(pool);
    test_lifecycle_validation_and_child_fee_guards(pool);

    unlink(TEST_DB_PATH);
    printf("🎉 ALL PHASE 2 RBAC & LIFECYCLE CLOSURE TESTS PASSED!\n");
    return 0;
}
