#include "application/account/usecases.h"
#include "application/asset/commands.h"
#include "application/asset/dtos.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/import_export/bill_import_usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "config/secret.h"
#include "core/financial/decimal.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "services/import_service.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_bill_import.db";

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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_bill_import_32b!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
teardown_db(csilk_db_pool_t* pool)
{
    (void)pool;
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);
    config_secret_clear_test_overrides();
    config_secret_set_test_mode(false);
}

static int64_t
create_cat(csilk_db_pool_t* pool,
           int64_t          user_id,
           int64_t          ledger_id,
           const char*      name,
           const char*      type,
           const char*      asset_type)
{
    char uid_s[32], lid_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)user_id);
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    csilk_json_t* r = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES "
        "(?, ?, ?, ?, ?) RETURNING id;",
        (const char*[]){uid_s, lid_s, name, type, asset_type ? asset_type : "cash", NULL});
    assert(r && csilk_json_array_size(r) == 1);
    int64_t id = db_get_int(csilk_json_array_get(r, 0), "id");
    csilk_json_free(r);
    assert(id > 0);
    return id;
}

static double
get_asset_value(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    csilk_json_t* raw = asset_get_raw(pool, user_id, asset_id);
    assert(raw && csilk_json_array_size(raw) == 1);
    double val = db_get_num(csilk_json_array_get(raw, 0), "current_value");
    csilk_json_free(raw);
    return val;
}

int
main(void)
{
    setenv("MINEFOLIO_MARKET_MOCK", "1", 1);
    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = setup_db();

    int64_t owner_id = 0, viewer_id = 0;
    assert(mf_auth_repo_create(pool, "bill_owner", "hash_owner_1234", &owner_id) == 0);
    assert(mf_auth_repo_create(pool, "bill_viewer", "hash_viewer_1234", &viewer_id) == 0);

    int64_t ledger_id = ledger_get_default(pool, owner_id);
    assert(ledger_id > 0);

    char lid_s[32], vid_s[32];
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    snprintf(vid_s, sizeof(vid_s), "%lld", (long long)viewer_id);
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'editor');",
        (const char*[]){lid_s, vid_s, NULL});

    int64_t cat_cash = create_cat(pool, owner_id, ledger_id, "CashCat", "asset", "cash");
    int64_t cat_stock = create_cat(pool, owner_id, ledger_id, "StockCat", "asset", "stock");
    int64_t cat_food = create_cat(pool, owner_id, ledger_id, "餐饮美食", "expense", "cash");
    int64_t cat_coffee = create_cat(pool, owner_id, ledger_id, "咖啡饮品", "expense", "cash");

    account_usecase_result_t acres = {0};
    create_account_cmd_t     ac_op = {
            .user_id = owner_id, .ledger_id = ledger_id, .name = "WalletAcct", .institution = "other", .currency = "CNY"};
    create_account_cmd_t ac_vw = {
        .user_id = owner_id, .ledger_id = ledger_id, .name = "ViewerAcct", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_no = {
        .user_id = owner_id, .ledger_id = ledger_id, .name = "HiddenAcct", .institution = "bank_card", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_op, &acres) == 0);
    int64_t acct_op = acres.id;
    assert(account_usecase_create(pool, &ac_vw, &acres) == 0);
    int64_t acct_vw = acres.id;
    assert(account_usecase_create(pool, &ac_no, &acres) == 0);
    int64_t acct_no = acres.id;

    assert(account_permission_usecase_set(
               pool, owner_id, ledger_id, acct_vw, viewer_id, "viewer", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(
               pool, owner_id, ledger_id, acct_no, viewer_id, "none", 0, 0, &acres) == 0);

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t     as_cash = {.user_id = owner_id,
                                      .ledger_id = ledger_id,
                                      .category_id = cat_cash,
                                      .account_id = acct_op,
                                      .name = "支付宝余额",
                                      .current_value_str = "1000.00",
                                      .currency = "CNY"};
    create_asset_cmd_t     as_stock = {.user_id = owner_id,
                                       .ledger_id = ledger_id,
                                       .category_id = cat_stock,
                                       .account_id = acct_op,
                                       .name = "比特币持仓",
                                       .symbol = "BTC",
                                       .current_value_str = "0.00",
                                       .currency = "CNY"};
    create_asset_cmd_t     as_vw = {.user_id = owner_id,
                                    .ledger_id = ledger_id,
                                    .category_id = cat_cash,
                                    .account_id = acct_vw,
                                    .name = "只读卡",
                                    .current_value_str = "500.00",
                                    .currency = "CNY"};
    create_asset_cmd_t     as_no = {.user_id = owner_id,
                                    .ledger_id = ledger_id,
                                    .category_id = cat_cash,
                                    .account_id = acct_no,
                                    .name = "隐藏卡",
                                    .current_value_str = "500.00",
                                    .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_cash, &ares) == 0);
    int64_t cash_id = ares.id;
    assert(asset_usecase_create(pool, &as_stock, &ares) == 0);
    int64_t stock_id = ares.id;
    assert(asset_usecase_create(pool, &as_vw, &ares) == 0);
    int64_t vw_asset_id = ares.id;
    assert(asset_usecase_create(pool, &as_no, &ares) == 0);
    int64_t no_asset_id = ares.id;

    assert(mf_import_rule_insert(
               pool, owner_id, "星巴克", "counterparty", "contains", cat_coffee, "expense", 10, 1) >
           0);

    /* 1. Daily expenses preview-dedup: rule match + in-batch duplicate + commit + DB duplicate */
    const char* exp_req_json =
        "{"
        "\"target\":\"daily_expenses\","
        "\"source\":\"alipay\","
        "\"rows\":["
        "  {\"row_index\":0,\"date\":\"2026-12-01\",\"asset_name\":\"支付宝余额\","
        "   \"type\":\"expense\",\"amount\":\"35.50\",\"currency\":\"CNY\","
        "   \"counterparty\":\"星巴克咖啡\",\"note\":\"拿铁\",\"external_id\":\"ALP_001\"},"
        "  {\"row_index\":1,\"date\":\"2026-12-01\",\"asset_name\":\"支付宝余额\","
        "   \"type\":\"expense\",\"amount\":\"35.50\",\"currency\":\"CNY\","
        "   \"counterparty\":\"星巴克咖啡\",\"note\":\"拿铁\",\"external_id\":\"ALP_001\"},"
        "  {\"row_index\":2,\"date\":\"2026-12-01\",\"asset_name\":\"支付宝余额\","
        "   \"category_name\":\"餐饮美食\",\"type\":\"expense\",\"amount\":\"44.50\","
        "   \"currency\":\"CNY\",\"note\":\"午餐\",\"external_id\":\"ALP_002\"}"
        "]"
        "}";
    csilk_json_t* exp_req = csilk_json_parse(exp_req_json);
    assert(exp_req != NULL);

    csilk_json_t* prev1 = NULL;
    int           err_code = 0;
    char          err_buf[256] = {0};
    assert(bill_import_usecase_preview(
               pool, owner_id, ledger_id, exp_req, &prev1, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(prev1, "total") == 3);
    assert(db_get_int(prev1, "ready_count") == 2);
    assert(db_get_int(prev1, "duplicate_count") == 1);
    assert(db_get_int(prev1, "invalid_count") == 0);
    assert(db_get_int(prev1, "matched_rules_count") >= 1);

    const csilk_json_t* prev_rows = csilk_json_get(prev1, "rows");
    const csilk_json_t* r0 = csilk_json_array_get(prev_rows, 0);
    const csilk_json_t* r1 = csilk_json_array_get(prev_rows, 1);
    assert(strcmp(csilk_json_get_string(r0, "status"), "ready") == 0);
    assert(db_get_int(r0, "resolved_category_id") == cat_coffee);
    assert(db_get_bool(r0, "matched_rule") == 1);
    assert(strcmp(csilk_json_get_string(r1, "status"), "duplicate") == 0);
    assert(strcmp(csilk_json_get_string(r1, "duplicate_reason"), "batch") == 0);
    csilk_json_free(prev1);

    /* Commit: imports 2, skips 1 in-batch duplicate, balance becomes 1000 - 35.50 - 44.50 = 920 */
    csilk_json_t* com1 = NULL;
    assert(bill_import_usecase_commit(
               pool, owner_id, ledger_id, exp_req, &com1, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(com1, "imported") == 2);
    assert(db_get_int(com1, "skipped_duplicates") == 1);
    assert(db_get_int(com1, "errors") == 0);
    csilk_json_free(com1);
    assert(get_asset_value(pool, owner_id, cash_id) == 920.0);

    /* Second preview: all 3 rows are now database duplicates with existing_id > 0 */
    csilk_json_t* prev2 = NULL;
    assert(bill_import_usecase_preview(
               pool, owner_id, ledger_id, exp_req, &prev2, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(prev2, "ready_count") == 0);
    assert(db_get_int(prev2, "duplicate_count") == 3);
    const csilk_json_t* r0_db = csilk_json_array_get(csilk_json_get(prev2, "rows"), 0);
    assert(strcmp(csilk_json_get_string(r0_db, "duplicate_reason"), "database") == 0);
    assert(db_get_int(r0_db, "existing_id") > 0);
    csilk_json_free(prev2);

    /* Second commit is completely idempotent */
    csilk_json_t* com2 = NULL;
    assert(bill_import_usecase_commit(
               pool, owner_id, ledger_id, exp_req, &com2, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(com2, "imported") == 0);
    assert(db_get_int(com2, "skipped_duplicates") == 3);
    csilk_json_free(com2);
    csilk_json_free(exp_req);
    assert(get_asset_value(pool, owner_id, cash_id) == 920.0);

    /* 2. Transactions preview + commit with symbol resolution & 8-decimal precision */
    const char* tx_req_json =
        "{"
        "\"target\":\"transactions\","
        "\"source\":\"broker\","
        "\"rows\":[{"
        "  \"row_index\":0,\"date\":\"2026-12-02\",\"symbol\":\"btc\","
        "  \"linked_asset_name\":\"支付宝余额\",\"type\":\"buy\",\"source_type\":\"expense\","
        "  \"amount\":\"8078.04\",\"price\":\"65432.125\",\"quantity\":\"0.12345678\","
        "  \"fee\":\"10.00\",\"currency\":\"CNY\",\"note\":\"定投BTC\",\"external_id\":\"ORD_9001\""
        "}]"
        "}";
    csilk_json_t* tx_req = csilk_json_parse(tx_req_json);
    assert(tx_req != NULL);

    csilk_json_t* tx_prev = NULL;
    assert(bill_import_usecase_preview(
               pool, owner_id, ledger_id, tx_req, &tx_prev, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(tx_prev, "ready_count") == 1);
    const csilk_json_t* tr0 = csilk_json_array_get(csilk_json_get(tx_prev, "rows"), 0);
    assert(db_get_int(tr0, "resolved_asset_id") == stock_id);
    assert(db_get_int(tr0, "resolved_linked_asset_id") == cash_id);
    csilk_json_free(tx_prev);

    csilk_json_t* tx_com1 = NULL;
    assert(bill_import_usecase_commit(
               pool, owner_id, ledger_id, tx_req, &tx_com1, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(tx_com1, "imported") == 1);
    assert(db_get_int(tx_com1, "errors") == 0);
    csilk_json_free(tx_com1);

    /* Verify exact 8-decimal quantity preserved in DB */
    csilk_json_t* raw_stk = asset_get_raw(pool, owner_id, stock_id);
    assert(raw_stk && csilk_json_array_size(raw_stk) == 1);
    decimal_t q_got = db_get_decimal(csilk_json_array_get(raw_stk, 0), "quantity");
    decimal_t q_exp = decimal_zero();
    assert(decimal_from_string("0.12345678", &q_exp) == DECIMAL_OK);
    assert(decimal_cmp(q_got, q_exp) == 0);
    csilk_json_free(raw_stk);

    /* Re-commit skips duplicate transaction */
    csilk_json_t* tx_com2 = NULL;
    assert(bill_import_usecase_commit(
               pool, owner_id, ledger_id, tx_req, &tx_com2, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(tx_com2, "imported") == 0);
    assert(db_get_int(tx_com2, "skipped_duplicates") == 1);
    csilk_json_free(tx_com2);
    csilk_json_free(tx_req);

    /* 3. RBAC enforcement for viewer and hidden accounts */
    char rbac_json[512];
    snprintf(rbac_json,
             sizeof(rbac_json),
             "{\"target\":\"daily_expenses\",\"source\":\"custom\",\"rows\":["
             "{\"date\":\"2026-12-03\",\"asset_id\":%lld,\"category_id\":%lld,\"type\":\"expense\",\"amount\":\"10\"},"
             "{\"date\":\"2026-12-03\",\"asset_id\":%lld,\"category_id\":%lld,\"type\":\"expense\",\"amount\":\"10\"}"
             "]}",
             (long long)vw_asset_id,
             (long long)cat_food,
             (long long)no_asset_id,
             (long long)cat_food);
    csilk_json_t* rbac_req = csilk_json_parse(rbac_json);
    csilk_json_t* rbac_prev = NULL;
    assert(bill_import_usecase_preview(
               pool, viewer_id, ledger_id, rbac_req, &rbac_prev, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(rbac_prev, "invalid_count") == 2);
    const csilk_json_t* rr0 = csilk_json_array_get(csilk_json_get(rbac_prev, "rows"), 0);
    const csilk_json_t* rr1 = csilk_json_array_get(csilk_json_get(rbac_prev, "rows"), 1);
    assert(strstr(csilk_json_get_string(rr0, "error"), "账户无记账权限") != NULL);
    assert(strstr(csilk_json_get_string(rr1, "error"), "找不到可用资产") != NULL);
    csilk_json_free(rbac_prev);
    csilk_json_free(rbac_req);

    /* 4. Legacy CSV re-import skips duplicates */
    const char* raw_csv =
        "date,asset,category,type,amount,currency,note\n"
        "2026-12-04,支付宝余额,餐饮美食,expense,20.00,CNY,晚饭\n";
    char* res_json1 = NULL;
    assert(import_daily_expenses_csv_execute(
               pool, 0, owner_id, ledger_id, raw_csv, strlen(raw_csv), &res_json1, err_buf, sizeof(err_buf)) ==
           0);
    csilk_json_t* p1 = csilk_json_parse(res_json1);
    assert(db_get_int(p1, "imported") == 1 && db_get_int(p1, "skipped_duplicates") == 0);
    csilk_json_free(p1);
    free(res_json1);

    char* res_json2 = NULL;
    assert(import_daily_expenses_csv_execute(
               pool, 0, owner_id, ledger_id, raw_csv, strlen(raw_csv), &res_json2, err_buf, sizeof(err_buf)) ==
           0);
    csilk_json_t* p2 = csilk_json_parse(res_json2);
    assert(db_get_int(p2, "imported") == 0 && db_get_int(p2, "skipped_duplicates") == 1);
    csilk_json_free(p2);
    free(res_json2);

    teardown_db(pool);
    printf("PASS: test_bill_import completed successfully\n");
    return 0;
}
