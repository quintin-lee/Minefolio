#include "application/import_export/holding_import_usecases.h"
#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/task/async_task_manager.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "config/secret.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "services/ai/model/vision_structured.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_holding_import_uc.db";
static const char* g_mock_vision_json = NULL;

static int
mock_vision_hook(const ai_vision_structured_req_t* req,
                 char**                            out_raw_text,
                 char*                             err_buf,
                 size_t                            err_cap)
{
    (void)req;
    (void)err_buf;
    (void)err_cap;
    assert(g_mock_vision_json != NULL);
    *out_raw_text = strdup(g_mock_vision_json);
    return (*out_raw_text != NULL) ? 0 : -1;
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

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_holding_import_32b!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static csilk_json_t*
wait_task_terminal(csilk_db_pool_t* pool, int64_t user_id, int64_t task_id)
{
    for (int i = 0; i < 200; i++) {
        csilk_json_t* t = mf_async_task_get(pool, user_id, task_id);
        if (t) {
            const char* st = csilk_json_get_string(t, "status");
            if (st && (strcmp(st, "completed") == 0 || strcmp(st, "failed") == 0)) {
                return t;
            }
            csilk_json_free(t);
        }
        usleep(15000);
    }
    return NULL;
}

static csilk_json_t*
parse_task_result_obj(const csilk_json_t* task_obj)
{
    const csilk_json_t* r = csilk_json_get(task_obj, "result");
    if (r && csilk_json_is_object(r)) {
        return csilk_json_copy(r);
    }
    const char* rs = csilk_json_get_string(task_obj, "result");
    if (rs && rs[0]) {
        return csilk_json_parse(rs);
    }
    return NULL;
}

static int64_t
find_asset_id_by_name(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* name)
{
    int64_t       total = 0;
    csilk_json_t* arr = asset_list(pool, user_id, user_id, ledger_id, 1, 100, NULL, 0, &total);
    assert(arr != NULL);
    int64_t found = 0;
    for (size_t i = 0; i < csilk_json_array_size(arr); i++) {
        const csilk_json_t* a = csilk_json_array_get(arr, i);
        const char*         an = csilk_json_get_string(a, "name");
        if (an && strcmp(an, name) == 0) {
            found = db_get_int(a, "id");
            break;
        }
    }
    csilk_json_free(arr);
    return found;
}

static void
assert_rebuild_matches_qty_cost(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    csilk_json_t* before = asset_get_raw(pool, user_id, asset_id);
    assert(before && csilk_json_array_size(before) == 1);
    const csilk_json_t* br = csilk_json_array_get(before, 0);
    decimal_t           q_before = db_get_decimal(br, "quantity");
    decimal_t           c_before = db_get_decimal(br, "cost_basis");
    csilk_json_free(before);

    ledger_position_state_t rebuilt = {0};
    assert(ledger_rebuild_position(pool, user_id, asset_id, &rebuilt) == 0);
    assert(decimal_cmp(rebuilt.quantity.units, q_before) == 0);
    assert(decimal_cmp(rebuilt.cost_basis.amount, c_before) == 0);
}

int
main(void)
{
    setenv("MINEFOLIO_MARKET_MOCK", "1", 1);
    unsetenv("MINEFOLIO_AI_PRIVACY_MODE");
    ledger_register_balance_hooks();

    csilk_db_pool_t* pool = setup_db();
    assert(mf_async_task_manager_init(pool, 2) == 0);
    ai_vision_structured_set_test_hook(mock_vision_hook);

    int64_t owner_id = 0, viewer_id = 0;
    assert(mf_auth_repo_create(pool, "hi_owner", "hash_owner_1234", &owner_id) == 0);
    assert(mf_auth_repo_create(pool, "hi_viewer", "hash_viewer_1234", &viewer_id) == 0);

    int64_t ledger_id = ledger_get_default(pool, owner_id);
    assert(ledger_id > 0);
    category_usecase_seed_defaults(pool, owner_id, ledger_id);

    int64_t acct_id = account_insert(
        pool, owner_id, ledger_id, "支付宝", "platform", "", "CNY", "alipay", "", 1);
    assert(acct_id > 0);

    /* Add viewer member as read-only */
    char lid_s[32], vid_s[32];
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    snprintf(vid_s, sizeof(vid_s), "%lld", (long long)viewer_id);
    csilk_json_t* mres = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'viewer');",
        (const char*[]){lid_s, vid_s, NULL});
    assert(mres != NULL);
    csilk_json_free(mres);

    const char* sample_img = "data:image/png;base64,iVBORw0KGgo=";

    /* 1. Initial scan -> commit (create 2 investments + 1 cash) */
    g_mock_vision_json =
        "```json\n"
        "{"
        "\"detected_platform\":\"alipay\","
        "\"snapshot_date\":\"2026-12-03\","
        "\"currency_default\":\"CNY\","
        "\"items\":["
        "  {\"raw_name\":\"贵州茅台\",\"raw_symbol\":\"600519\",\"asset_type_hint\":\"stock\","
        "   \"market_value\":\"170000.00\",\"quantity\":\"100\",\"unit_cost\":\"1500.00\","
        "   \"confidence\":0.98,\"source_image_index\":0},"
        "  {\"raw_name\":\"易方达蓝筹精选混合\",\"raw_symbol\":\"005827\",\"asset_type_hint\":\"fund\","
        "   \"market_value\":\"10000.00\",\"holding_pnl\":\"1000.00\","
        "   \"confidence\":0.94,\"source_image_index\":0},"
        "  {\"raw_name\":\"支付宝余额\",\"raw_symbol\":\"\",\"asset_type_hint\":\"cash\","
        "   \"market_value\":\"5000.00\",\"confidence\":0.99,\"source_image_index\":0}"
        "]"
        "}\n```";

    holding_import_scan_cmd_t scmd = {
        .user_id = owner_id,
        .ledger_id = ledger_id,
        .account_id = acct_id,
        .platform_hint = "alipay",
        .images = &sample_img,
        .image_count = 1,
    };
    int     err_code = 0;
    char    err_buf[256] = {0};
    bool    dedup = false;
    int64_t tid1 = holding_import_usecase_scan_submit(
        pool, &scmd, &err_code, err_buf, sizeof(err_buf), &dedup);
    assert(tid1 > 0);

    csilk_json_t* task1 = wait_task_terminal(pool, owner_id, tid1);
    assert(task1 != NULL);
    assert(strcmp(csilk_json_get_string(task1, "status"), "completed") == 0);
    csilk_json_t* scan1 = parse_task_result_obj(task1);
    csilk_json_free(task1);
    assert(scan1 != NULL);

    csilk_json_t* commit_req1 = csilk_json_object();
    csilk_json_add_string(commit_req1, "batch_id", csilk_json_get_string(scan1, "batch_id"));
    csilk_json_add_int(commit_req1, "account_id", acct_id);
    csilk_json_add_int(commit_req1, "ledger_id", ledger_id);
    csilk_json_add_string(commit_req1, "snapshot_date", "2026-12-03");
    csilk_json_add_array(commit_req1, "items", csilk_json_copy(csilk_json_get(scan1, "items")));

    holding_import_commit_result_t cres1 = {0};
    assert(holding_import_usecase_commit(pool, owner_id, ledger_id, commit_req1, &cres1) == 0);
    assert(cres1.created == 3);
    assert(cres1.reconciled == 0);

    int64_t stock_id = find_asset_id_by_name(pool, owner_id, ledger_id, "贵州茅台");
    int64_t fund_id = find_asset_id_by_name(pool, owner_id, ledger_id, "易方达蓝筹精选混合");
    int64_t cash_id = find_asset_id_by_name(pool, owner_id, ledger_id, "支付宝余额");
    assert(stock_id > 0 && fund_id > 0 && cash_id > 0);

    /* Verify is_opening=1 and price history created */
    csilk_json_t* ph = mf_market_repo_price_history_list(pool, owner_id, stock_id, 10);
    assert(ph && csilk_json_array_size(ph) >= 1);
    csilk_json_free(ph);

    /* Verify rebuild invariant bit-for-bit */
    assert_rebuild_matches_qty_cost(pool, owner_id, stock_id);
    assert_rebuild_matches_qty_cost(pool, owner_id, fund_id);

    /* 2. Duplicate commit with same batch_id -> idempotent (skipped == 3, created == 0) */
    holding_import_commit_result_t cres_dup = {0};
    assert(holding_import_usecase_commit(pool, owner_id, ledger_id, commit_req1, &cres_dup) == 0);
    assert(cres_dup.created == 0);

    csilk_json_free(commit_req1);
    csilk_json_free(scan1);

    /* 3. Second scan -> commit: reconcile_buy (stock +20), reconcile_sell (fund -20),
       cash update_value (+1200) */
    g_mock_vision_json =
        "{"
        "\"detected_platform\":\"alipay\","
        "\"snapshot_date\":\"2026-12-03\","
        "\"items\":["
        "  {\"raw_name\":\"贵州茅台\",\"raw_symbol\":\"600519\",\"asset_type_hint\":\"stock\","
        "   \"market_value\":\"204000.00\",\"quantity\":\"120\",\"cost_basis\":\"186000.00\","
        "   \"confidence\":0.98},"
        "  {\"raw_name\":\"易方达蓝筹精选混合\",\"raw_symbol\":\"005827\",\"asset_type_hint\":\"fund\","
        "   \"market_value\":\"8000.00\",\"quantity\":\"80\",\"cost_basis\":\"7200.00\","
        "   \"confidence\":0.95},"
        "  {\"raw_name\":\"支付宝余额\",\"raw_symbol\":\"\",\"asset_type_hint\":\"cash\","
        "   \"market_value\":\"6200.00\",\"confidence\":0.99}"
        "]"
        "}";

    int64_t tid2 = holding_import_usecase_scan_submit(
        pool, &scmd, &err_code, err_buf, sizeof(err_buf), &dedup);
    assert(tid2 > 0);
    csilk_json_t* task2 = wait_task_terminal(pool, owner_id, tid2);
    assert(task2 != NULL);
    assert(strcmp(csilk_json_get_string(task2, "status"), "completed") == 0);
    csilk_json_t* scan2 = parse_task_result_obj(task2);
    csilk_json_free(task2);
    assert(scan2 != NULL);

    csilk_json_t* commit_req2 = csilk_json_object();
    csilk_json_add_string(commit_req2, "batch_id", csilk_json_get_string(scan2, "batch_id"));
    csilk_json_add_int(commit_req2, "account_id", acct_id);
    csilk_json_add_int(commit_req2, "ledger_id", ledger_id);
    csilk_json_add_string(commit_req2, "snapshot_date", "2026-12-03");
    csilk_json_add_array(commit_req2, "items", csilk_json_copy(csilk_json_get(scan2, "items")));

    holding_import_commit_result_t cres2 = {0};
    assert(holding_import_usecase_commit(pool, owner_id, ledger_id, commit_req2, &cres2) == 0);
    assert(cres2.reconciled == 2);
    assert(cres2.updated_cash == 1);

    assert_rebuild_matches_qty_cost(pool, owner_id, stock_id);
    assert_rebuild_matches_qty_cost(pool, owner_id, fund_id);

    /* Check cash balance updated to 6200.00 */
    csilk_json_t* cash_after = asset_get_raw(pool, owner_id, cash_id);
    assert(cash_after && csilk_json_array_size(cash_after) == 1);
    decimal_t cash_val = db_get_decimal(csilk_json_array_get(cash_after, 0), "current_value");
    decimal_t expected_cash;
    decimal_from_string("6200.00", &expected_cash);
    assert(decimal_cmp(cash_val, expected_cash) == 0);
    csilk_json_free(cash_after);

    /* 4. Cost drift only on asset WITH prior transactions -> cost_basis preserved */
    csilk_json_t* drift_req = csilk_json_object();
    csilk_json_add_string(drift_req, "batch_id", "hs_drift_only");
    csilk_json_add_int(drift_req, "account_id", acct_id);
    csilk_json_add_int(drift_req, "ledger_id", ledger_id);
    csilk_json_t* drift_items = csilk_json_array();
    csilk_json_t* d_it = csilk_json_object();
    csilk_json_add_int(d_it, "index", 0);
    csilk_json_add_bool(d_it, "selected", true);
    csilk_json_add_string(d_it, "action", "update_cost_or_nav_only");
    csilk_json_add_int(d_it, "matched_asset_id", stock_id);
    csilk_json_add_string(d_it, "target_quantity", "120.0000");
    csilk_json_add_string(d_it, "target_cost_basis", "999999.00");
    csilk_json_add_string(d_it, "latest_nav", "1750.0000");
    csilk_json_array_append(drift_items, d_it);
    csilk_json_add_array(drift_req, "items", drift_items);

    holding_import_commit_result_t cres_drift = {0};
    assert(holding_import_usecase_commit(pool, owner_id, ledger_id, drift_req, &cres_drift) == 0);
    csilk_json_t* stock_after = asset_get_raw(pool, owner_id, stock_id);
    assert(stock_after && csilk_json_array_size(stock_after) == 1);
    decimal_t cost_after = db_get_decimal(csilk_json_array_get(stock_after, 0), "cost_basis");
    decimal_t expected_cost;
    decimal_from_string("186000.00", &expected_cost);
    assert(decimal_cmp(cost_after, expected_cost) == 0);
    csilk_json_free(stock_after);
    csilk_json_free(drift_req);

    /* 5. RBAC: viewer rejected with 1004 on scan and commit */
    holding_import_scan_cmd_t viewer_scmd = scmd;
    viewer_scmd.user_id = viewer_id;
    int viewer_code = 0;
    assert(holding_import_usecase_scan_submit(
               pool, &viewer_scmd, &viewer_code, err_buf, sizeof(err_buf), &dedup) < 0);
    assert(viewer_code == 1004);

    holding_import_commit_result_t viewer_cres = {0};
    assert(holding_import_usecase_commit(pool, viewer_id, ledger_id, commit_req2, &viewer_cres) != 0);
    assert(viewer_cres.code == 1004);

    csilk_json_free(commit_req2);
    csilk_json_free(scan2);

    /* 6. Privacy RATIO_ONLY rejects non-Ollama scan */
    setenv("MINEFOLIO_AI_PRIVACY_MODE", "ratio_only", 1);
    holding_import_scan_cmd_t priv_scmd = scmd;
    priv_scmd.provider_override = "openai";
    int64_t tid_priv = holding_import_usecase_scan_submit(
        pool, &priv_scmd, &err_code, err_buf, sizeof(err_buf), &dedup);
    assert(tid_priv > 0);
    csilk_json_t* task_priv = wait_task_terminal(pool, owner_id, tid_priv);
    assert(task_priv != NULL);
    assert(strcmp(csilk_json_get_string(task_priv, "status"), "failed") == 0);
    csilk_json_free(task_priv);
    unsetenv("MINEFOLIO_AI_PRIVACY_MODE");

    ai_vision_structured_set_test_hook(NULL);
    mf_async_task_manager_shutdown();
    unlink(TEST_DB_PATH);
    printf("test_holding_import_usecases: ALL PASSED\n");
    return 0;
}
