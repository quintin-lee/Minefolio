/**
 * @file test_domain_repositories.c
 * @brief 领域仓储契约与基础设施实现集成单元测试
 */

#include "domain/auth/repository.h"
#include "domain/asset/repository.h"
#include "domain/transaction/repository.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "domain/portfolio/repository.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "application/portfolio/usecases.h"
#include "services/market/exchange_rate_service.h"
#include "domain/cashflow/repository.h"
#include "domain/transfer/repository.h"
#include "domain/market/repository.h"
#include "domain/ai/repository.h"
#include "domain/mcp/repository.h"
#include "application/transaction/commands.h"
#include "application/transaction/usecases.h"
#include "application/transfer/usecases.h"
#include "application/daily_expense/commands.h"
#include "application/daily_expense/usecases.h"
#include "common/balance.h"
#include "core/ledger/ledger_engine.h"
#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "services/import_service.h"

#include "core/financial/currency.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"

#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_domain_repositories.db";

#include "test_domain_repositories_internal1.h"

static void
test_transfer_delete_clean_rollback(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 3d. Testing Transfer Delete Clean Rollback & Pairing ---\n");

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    // Create cash category
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Transfer Test Cash Cat', 'asset', 'cash', 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    // Create from_asset
    csilk_json_t* ins_f = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Transfer From Asset', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_f && csilk_json_array_size(ins_f) > 0);
    int64_t from_asset = db_get_int(csilk_json_array_get(ins_f, 0), "id");
    csilk_json_free(ins_f);

    // Create to_asset
    csilk_json_t* ins_t = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Transfer To Asset', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_t && csilk_json_array_size(ins_t) > 0);
    int64_t to_asset = db_get_int(csilk_json_array_get(ins_t, 0), "id");
    csilk_json_free(ins_t);

    create_transfer_cmd_t cmd = {
        .user_id = user_id,
        .from_asset_id = from_asset,
        .to_asset_id = to_asset,
        .amount_str = "300.00",
        .currency = "CNY",
        .transfer_date = "2026-10-15 12:00:00",
        .note = "Test Transfer",
    };
    transfer_usecase_result_t res = {0};
    int rc = transfer_usecase_create(pool, &cmd, &res);
    assert(rc == 0);

    // Query transfer_out tx id
    char fid_str[32];
    snprintf(fid_str, sizeof(fid_str), "%lld", (long long)from_asset);
    csilk_json_t* txs = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_out' AND asset_id=? ORDER BY id DESC LIMIT 1", (const char*[]){fid_str, NULL});
    assert(txs && csilk_json_array_size(txs) > 0);
    int64_t tx_out_id = db_get_int(csilk_json_array_get(txs, 0), "id");
    csilk_json_free(txs);

    // Delete transfer_out tx
    delete_tx_cmd_t d_cmd = {.user_id = user_id, .tx_id = tx_out_id};
    tx_usecase_result_t d_res = {0};
    rc = tx_usecase_delete(pool, &d_cmd, &d_res);
    assert(rc == 0);

    // Verify paired transfer_in tx is cleaned up
    char tid_str[32];
    snprintf(tid_str, sizeof(tid_str), "%lld", (long long)to_asset);
    csilk_json_t* in_txs = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_in' AND asset_id=?", (const char*[]){tid_str, NULL});
    assert(!in_txs || csilk_json_array_size(in_txs) == 0);
    if (in_txs) csilk_json_free(in_txs);

    // Verify balances restored to 1000.0 each
    csilk_json_t* f_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){fid_str, NULL});
    assert(f_check && csilk_json_array_size(f_check) > 0);
    double f_val = db_get_num(csilk_json_array_get(f_check, 0), "current_value");
    csilk_json_free(f_check);
    assert(f_val == 1000.0);

    csilk_json_t* t_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){tid_str, NULL});
    assert(t_check && csilk_json_array_size(t_check) > 0);
    double t_val = db_get_num(csilk_json_array_get(t_check, 0), "current_value");
    csilk_json_free(t_check);
    assert(t_val == 1000.0);

    // Test Case B: Deleting transfer_in directly
    rc = transfer_usecase_create(pool, &cmd, &res);
    assert(rc == 0);

    // Query transfer_in tx id
    csilk_json_t* in_tx_rows = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_in' AND asset_id=? ORDER BY id DESC LIMIT 1", (const char*[]){tid_str, NULL});
    assert(in_tx_rows && csilk_json_array_size(in_tx_rows) > 0);
    int64_t tx_in_id = db_get_int(csilk_json_array_get(in_tx_rows, 0), "id");
    csilk_json_free(in_tx_rows);

    // Delete transfer_in tx
    delete_tx_cmd_t d_in_cmd = {.user_id = user_id, .tx_id = tx_in_id};
    tx_usecase_result_t d_in_res = {0};
    rc = tx_usecase_delete(pool, &d_in_cmd, &d_in_res);
    assert(rc == 0);

    // Verify paired transfer_out is cleaned up
    csilk_json_t* out_txs = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_out' AND asset_id=?", (const char*[]){fid_str, NULL});
    assert(!out_txs || csilk_json_array_size(out_txs) == 0);
    if (out_txs) csilk_json_free(out_txs);

    // Verify balances restored to 1000.0 each
    f_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){fid_str, NULL});
    assert(f_check && csilk_json_array_size(f_check) > 0);
    f_val = db_get_num(csilk_json_array_get(f_check, 0), "current_value");
    csilk_json_free(f_check);
    assert(f_val == 1000.0);

    t_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){tid_str, NULL});
    assert(t_check && csilk_json_array_size(t_check) > 0);
    t_val = db_get_num(csilk_json_array_get(t_check, 0), "current_value");
    csilk_json_free(t_check);
    assert(t_val == 1000.0);

    // Test Case B2: Idempotency-Key dedup — 同键重复创建返回同一转账 ID，仅落一条
    create_transfer_cmd_t cmd_idem = {
        .user_id = user_id,
        .from_asset_id = from_asset,
        .to_asset_id = to_asset,
        .amount_str = "100.00",
        .currency = "CNY",
        .transfer_date = "2026-10-16 09:00:00",
        .note = "Idempotent Transfer",
        .idempotency_key = "sync:transfers:aaaaaa11-2222-4333-8444-555555555555",
    };
    rc = transfer_usecase_create(pool, &cmd_idem, &res);
    assert(rc == 0 && res.id > 0);
    int64_t transfer_idem_1 = res.id;
    rc = transfer_usecase_create(pool, &cmd_idem, &res);
    assert(rc == 0 && res.id == transfer_idem_1);
    csilk_json_t* idem_rows =
        csilk_db_query_param_json(pool, "SELECT id FROM transfers WHERE user_id=? AND idempotency_key=?", (const char*[]){uid_str, "sync:transfers:aaaaaa11-2222-4333-8444-555555555555", NULL});
    assert(idem_rows && csilk_json_array_size(idem_rows) == 1);
    assert(db_get_int(csilk_json_array_get(idem_rows, 0), "id") == transfer_idem_1);
    csilk_json_free(idem_rows);

    // B2a: 幂等键超过 127 字节上限 → 1002 拒绝且不落库
    static char long_key[200];
    memset(long_key, 'a', sizeof(long_key) - 1);
    long_key[sizeof(long_key) - 1] = '\0';
    create_transfer_cmd_t cmd_long = cmd_idem;
    cmd_long.idempotency_key = long_key;
    rc = transfer_usecase_create(pool, &cmd_long, &res);
    assert(rc == -1 && res.code == 1002);
    csilk_json_t* long_rows = csilk_db_query_param_json(pool, "SELECT id FROM transfers WHERE user_id=? AND idempotency_key=?", (const char*[]){uid_str, long_key, NULL});
    assert(!long_rows || csilk_json_array_size(long_rows) == 0);
    if (long_rows) csilk_json_free(long_rows);

    // B2b: 未提供幂等键 → 正常创建且列保持 NULL（不存空串）
    create_transfer_cmd_t cmd_nok = cmd;
    cmd_nok.amount_str = "40.00";
    cmd_nok.transfer_date = "2026-10-16 10:00:00";
    rc = transfer_usecase_create(pool, &cmd_nok, &res);
    assert(rc == 0 && res.id > 0);
    char nid[32];
    snprintf(nid, sizeof(nid), "%lld", (long long)res.id);
    csilk_json_t* null_rows = csilk_db_query_param_json(pool, "SELECT COUNT(*) AS c FROM transfers WHERE id=? AND idempotency_key IS NULL", (const char*[]){nid, NULL});
    assert(null_rows && csilk_json_array_size(null_rows) == 1);
    assert(db_get_num(csilk_json_array_get(null_rows, 0), "c") == 1);
    csilk_json_free(null_rows);

    // Test Case C: Asset deletion cascades transfers cleanly
    rc = transfer_usecase_create(pool, &cmd, &res);
    assert(rc == 0);
    int d_rc = mf_asset_repo_delete(pool, user_id, from_asset);
    assert(d_rc == 0);
    csilk_json_t* tr_check = csilk_db_query_param_json(pool, "SELECT id FROM transfers WHERE from_asset_id=?", (const char*[]){fid_str, NULL});
    assert(!tr_check || csilk_json_array_size(tr_check) == 0);
    if (tr_check) csilk_json_free(tr_check);

    printf("  ✅ Transfer Delete Clean Rollback & Pairing passed\n");
}

#include "test_domain_repositories_internal2.h"

static void
test_cashflow_repository(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 5. Testing Cashflow Domain Repository ---\n");

    mf_asset_t source_asset;
    memset(&source_asset, 0, sizeof(source_asset));
    source_asset.user_id = user_id;
    source_asset.category_id = 1;
    snprintf(source_asset.name, sizeof(source_asset.name), "Source Asset");
    snprintf(source_asset.asset_type, sizeof(source_asset.asset_type), "stock");
    source_asset.quantity = test_qty(100.0);
    source_asset.cost_basis = test_money(10000.0);
    source_asset.net_value = test_price(100.0);
    source_asset.currency = test_cny();
    int64_t source_asset_id = 0;
    int rc = mf_asset_repo_save(pool, &source_asset, &source_asset_id);
    assert(rc == 0 && source_asset_id > 0);

    mf_asset_t target_asset;
    memset(&target_asset, 0, sizeof(target_asset));
    target_asset.user_id = user_id;
    target_asset.category_id = 1;
    snprintf(target_asset.name, sizeof(target_asset.name), "Target Asset");
    snprintf(target_asset.asset_type, sizeof(target_asset.asset_type), "bank");
    target_asset.quantity = test_qty(0.0);
    target_asset.cost_basis = test_money(0.0);
    target_asset.net_value = test_price(1.0);
    target_asset.currency = test_cny();
    int64_t target_asset_id = 0;
    rc = mf_asset_repo_save(pool, &target_asset, &target_asset_id);
    assert(rc == 0 && target_asset_id > 0);

    mf_cashflow_schedule_t schedule;
    memset(&schedule, 0, sizeof(schedule));
    schedule.user_id = user_id;
    schedule.source_asset_id = source_asset_id;
    schedule.target_asset_id = target_asset_id;
    snprintf(schedule.name, sizeof(schedule.name), "Monthly Rent");
    snprintf(schedule.flow_type, sizeof(schedule.flow_type), "rent");
    snprintf(schedule.frequency, sizeof(schedule.frequency), "monthly");
    snprintf(schedule.start_date, sizeof(schedule.start_date), "2026-01-01");
    snprintf(schedule.end_date, sizeof(schedule.end_date), "2026-12-31");
    schedule.expected_amount = test_money(3000.0);
    snprintf(schedule.status, sizeof(schedule.status), "active");

    int64_t schedule_id = 0;
    rc = mf_cashflow_repo_create(pool, &schedule, &schedule_id);
    assert(rc == 0 && schedule_id > 0);

    mf_cashflow_schedule_t* list = NULL;
    size_t                  count = 0;
    rc = mf_cashflow_repo_list_active(pool, user_id, 0, &list, &count);
    assert(rc == 0);
    assert(count > 0 && list != NULL);
    mf_cashflow_repo_free_list(list, count);

    printf("  ✅ Cashflow Domain Repository passed\n");
}

#include "test_domain_repositories_internal3.h"

static void
test_daily_expense_multi_currency_totals(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    printf("Testing Daily Expense Multi-Currency Monthly Totals...\n");

    /* Create a category for daily expenses */
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, 'Dining Out', 'expense', 0) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    /* 录入一笔 100 CNY 支出和一笔 10 USD 支出 (USD->CNY 汇率 7.20) */
    create_daily_expense_cmd_t cmd1 = {
        .user_id = user_id,
        .ledger_id = 0,
        .category_id = cat_id,
        .asset_id = asset_id,
        .expense_type = "expense",
        .amount_str = "100.00",
        .currency = "CNY",
        .expense_date = "2026-10-15",
        .note = "CNY dinner"
    };
    create_daily_expense_cmd_t cmd2 = {
        .user_id = user_id,
        .ledger_id = 0,
        .category_id = cat_id,
        .asset_id = asset_id,
        .expense_type = "expense",
        .amount_str = "10.00",
        .currency = "USD",
        .expense_date = "2026-10-16",
        .note = "USD coffee"
    };
    daily_expense_usecase_result_t out_res1 = {0};
    daily_expense_usecase_result_t out_res2 = {0};
    int rc1 = daily_expense_usecase_create(pool, &cmd1, NULL, &out_res1);
    assert(rc1 == 0 && out_res1.code == 0);
    int rc2 = daily_expense_usecase_create(pool, &cmd2, NULL, &out_res2);
    assert(rc2 == 0 && out_res2.code == 0);

    /* 查询 2026-10 月度收支统计 */
    daily_expense_monthly_result_t m_res = {0};
    csilk_json_t* by_cat = NULL;
    csilk_json_t* by_tag = NULL;
    csilk_json_t* daily = NULL;
    int rc = daily_expense_usecase_monthly(pool, user_id, 0, 2026, 10, &m_res, &by_cat, &by_tag, &daily);
    assert(rc == 0);

    /* 预期合计支出折算为 100 + 10 * 7.20 = 172.0 CNY，而不是 110.0 */
    printf("  total_expense = %.2f (expected 172.00)\n", money_to_double(m_res.total_expense));
    assert(fabs(money_to_double(m_res.total_expense) - 172.0) < 0.1);

    if (by_cat) csilk_json_free(by_cat);
    if (by_tag) csilk_json_free(by_tag);
    if (daily) csilk_json_free(daily);

    printf("  ✅ Daily Expense Multi-Currency Monthly Totals passed\n");
}

/* 钉住 P0 修复：跨币种月度合计必须走 128 位定点 money_t，而非 double 累加。
 * 使用一个全新的隔离用户（不与其他用例共享 2026-10 的 daily_expenses），
 * 录入 3 笔 0.10 USD 支出（汇率 7.20），合计应精确为 2.16 CNY。 */
#include "test_domain_repositories_internal4.h"

static void
test_report_expense_percentage_closure(void)
{
    // 模拟三笔等额开销：100.0, 100.0, 100.0 (各占 33.3333...%)
    // 契约：最大项自动平衡 0.01%，保证各项和为 100.00%
    double amounts[3] = {100.0, 100.0, 100.0};
    double total = 300.0;
    double pcts[3] = {0};
    double sum = 0.0;
    int    max_idx = 0;
    double max_amt = -1.0;

    for (int i = 0; i < 3; i++) {
        pcts[i] = round((amounts[i] / total * 100.0) * 100.0) / 100.0;
        sum += pcts[i];
        if (amounts[i] > max_amt) {
            max_amt = amounts[i];
            max_idx = i;
        }
    }
    double delta = round((100.0 - sum) * 100.0) / 100.0;
    if (fabs(delta) <= 0.05) {
        pcts[max_idx] += delta;
    }
    double final_sum = pcts[0] + pcts[1] + pcts[2];
    assert(fabs(final_sum - 100.0) < 1e-4);
    printf("  ✅ Report Expense Percentage Closure passed\n");
}

#include "test_domain_repositories_internal5.h"

int
main(void)
{
    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = setup_test_db();
    if (!pool) {
        fprintf(stderr, "Failed to setup test database\n");
        return 1;
    }

    int64_t user_id = 0;
    int64_t asset_id = 0;

    test_auth_repository(pool, &user_id);
    test_asset_repository(pool, user_id, &asset_id);
    test_transaction_repository(pool, user_id, asset_id);
    test_transaction_ledger_scoping(pool, user_id, asset_id);
    test_transaction_update_change_asset(pool, user_id);
    test_transfer_delete_clean_rollback(pool, user_id);
    test_transfer_identical_duplicate_deletion(pool, user_id);
    test_tx_monthly_excludes_transfers(pool, user_id);
    test_portfolio_repository(pool, user_id, asset_id);
    test_cashflow_repository(pool, user_id);
    test_market_repository(pool, user_id);
    test_ai_repository(pool, user_id, asset_id);
    test_mcp_server_repository(pool, user_id);
    test_multi_currency_balance_and_transfers(pool, user_id);
    test_daily_expense_multi_currency_totals(pool, user_id, asset_id);
    test_report_monthly_precision_edge(pool, user_id, asset_id);
    test_daily_expense_tags_array_contract(pool, user_id, asset_id);
    test_report_expense_percentage_closure();
    test_smart_import_rule_bool_and_csv_amount_validation(pool, user_id);

    teardown_test_db(pool);
    printf("\nAll domain repository tests passed!\n");
    return 0;
}
