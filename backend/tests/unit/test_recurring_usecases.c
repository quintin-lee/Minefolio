#include "application/recurring/usecases.h"
#include "common/db.h"
#include "test_db_setup.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void
seed_base_data(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password, role) VALUES (1, 'alice', 'h', 'admin');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO ledgers (id, owner_id, name) VALUES (1, 1, 'Main');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO accounts (id, user_id, ledger_id, name) VALUES (1, 1, 1, 'BankAcct');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO accounts (id, user_id, ledger_id, name, archived) VALUES (2, 1, 1, 'ArchivedAcct', 1);") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) VALUES (1, 1, 1, 'Cash', 'asset', 'cash');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) VALUES (2, 1, 1, 'Loan', 'asset', 'loan');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) VALUES (3, 1, 1, 'Digital', 'expense', 'cash');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) VALUES (4, 1, 1, 'Card', 'asset', 'credit_card');") == 0);

    assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                               "VALUES (10, 1, 1, 1, 1, 'CMB Debit', 'CNY', '10000.00');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                               "VALUES (11, 1, 1, 1, 2, 'Mortgage', 'CNY', '1000000.00');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                               "VALUES (12, 1, 1, 1, 4, 'CMB Credit', 'CNY', '2500.00');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                               "VALUES (13, 1, 1, 2, 1, 'Old Card', 'CNY', '500.00');") == 0);
}

static double
query_asset_value(csilk_db_pool_t* pool, int64_t asset_id)
{
    char id_s[32];
    snprintf(id_s, sizeof(id_s), "%lld", (long long)asset_id);
    csilk_json_t* res = csilk_db_query_param_json(
        pool, "SELECT CAST(current_value AS TEXT) AS v FROM assets WHERE id = ?", (const char*[]){id_s, NULL});
    assert(res && csilk_json_array_size(res) == 1);
    double v = db_get_num(csilk_json_array_get(res, 0), "v");
    csilk_json_free(res);
    return v;
}

static void
test_preview_and_create_validation(csilk_db_pool_t* pool)
{
    preview_amortization_cmd_t pcmd = {
        .principal_str = "120000.00",
        .currency = "CNY",
        .amortization_method = "equal_installment",
        .annual_rate_pct_str = "3.60",
        .total_periods = 12,
        .start_date = "2026-12-01",
        .frequency = "monthly",
        .day_of_period = 1,
    };
    csilk_json_t*              presp = NULL;
    recurring_usecase_result_t res = {0};
    assert(recurring_usecase_preview_amortization(pool, &pcmd, &presp, &res) == 0);
    assert(presp != NULL);
    const csilk_json_t* sched = csilk_json_get(presp, "schedule");
    assert(sched && csilk_json_array_size(sched) == 12);
    csilk_json_free(presp);

    /* 非负债资产绑定贷款必须拒绝 (1002) */
    create_recurring_bill_cmd_t bad_loan = {
        .user_id = 1,
        .ledger_id = 1,
        .funding_asset_id = 10,
        .liability_asset_id = 10,
        .name = "Bad Loan",
        .bill_type = "loan",
        .currency = "CNY",
        .amount_str = "50000.00",
        .amortization_method = "equal_installment",
        .annual_rate_pct_str = "3.5",
        .total_periods = 12,
        .frequency = "monthly",
        .day_of_period = 1,
        .start_date = "2026-12-01",
    };
    csilk_json_t* bad_resp = NULL;
    assert(recurring_usecase_create(pool, &bad_loan, &bad_resp, &res) == -1);
    assert(res.code == 1002);

    /* 归档账户资产必须拒绝 */
    bad_loan.funding_asset_id = 13;
    bad_loan.liability_asset_id = 11;
    assert(recurring_usecase_create(pool, &bad_loan, &bad_resp, &res) == -1);
    assert(res.code == 1002);
    printf("  [PASS] test_preview_and_create_validation\n");
}

static void
test_subscription_auto_post_and_loan_confirm(csilk_db_pool_t* pool)
{
    /* 1. 创建订阅 (auto_post=true) 与 幂等键去重 */
    create_recurring_bill_cmd_t sub_cmd = {
        .user_id = 1,
        .ledger_id = 1,
        .funding_asset_id = 10,
        .category_id = 3,
        .tag_ids_json = "[]",
        .name = "iCloud+",
        .bill_type = "subscription",
        .currency = "CNY",
        .amount_str = "68.00",
        .frequency = "monthly",
        .day_of_period = 5,
        .start_date = "2026-12-05",
        .lead_days = 3,
        .auto_post = true,
        .idempotency_key = "sub-idem-1",
    };
    csilk_json_t*              r1 = NULL, *r2 = NULL;
    recurring_usecase_result_t res = {0};
    assert(recurring_usecase_create(pool, &sub_cmd, &r1, &res) == 0);
    int64_t sub_id = res.id;
    assert(sub_id > 0);
    csilk_json_free(r1);

    assert(recurring_usecase_create(pool, &sub_cmd, &r2, &res) == 0);
    assert(res.id == sub_id);
    csilk_json_free(r2);

    /* 2. 创建房贷 (auto_post=false) + 显式 remaining_principal */
    create_recurring_bill_cmd_t loan_cmd = {
        .user_id = 1,
        .ledger_id = 1,
        .funding_asset_id = 10,
        .liability_asset_id = 11,
        .category_id = 3,
        .name = "Home Mortgage",
        .bill_type = "loan",
        .currency = "CNY",
        .amount_str = "1000000.00",
        .remaining_principal_str = "900000.00",
        .amortization_method = "equal_installment",
        .annual_rate_pct_str = "3.60",
        .total_periods = 360,
        .completed_periods = 36,
        .frequency = "monthly",
        .day_of_period = 7,
        .start_date = "2023-12-07",
        .lead_days = 3,
        .auto_post = false,
    };
    assert(recurring_usecase_create(pool, &loan_cmd, &r1, &res) == 0);
    assert(strcmp(csilk_json_get_string(r1, "remaining_principal"), "900000.00") == 0);
    assert(strcmp(csilk_json_get_string(r1, "next_due_date"), "2026-12-07") == 0);
    int64_t loan_id = res.id;
    csilk_json_free(r1);

    /* 3. 创建信用卡 (强制 auto_post=false) */
    create_recurring_bill_cmd_t cc_cmd = {
        .user_id = 1,
        .ledger_id = 1,
        .funding_asset_id = 10,
        .liability_asset_id = 12,
        .name = "CMB Credit",
        .bill_type = "credit_card_bill",
        .currency = "CNY",
        .amount_str = "0",
        .frequency = "monthly",
        .day_of_period = 8,
        .statement_day = 28,
        .start_date = "2026-12-08",
        .lead_days = 3,
        .auto_post = true,
    };
    assert(recurring_usecase_create(pool, &cc_cmd, &r1, &res) == 0);
    int64_t cc_id = res.id;
    csilk_json_free(r1);

    csilk_json_t* cc_item = NULL;
    assert(recurring_usecase_get(pool, 1, 1, cc_id, &cc_item, &res) == 0);
    assert(!csilk_json_is_true(csilk_json_get(cc_item, "auto_post")));
    csilk_json_free(cc_item);

    /* 4. 执行每日巡检 tick (2026-12-07): 订阅自动入账，房贷和信用卡生成 pending */
    int created = 0, auto_posted = 0, failed = 0, shortfalls = 0;
    assert(recurring_usecase_run_daily_tick(
               pool, "2026-12-07", &created, &auto_posted, &failed, &shortfalls) == 0);
    assert(created == 3);
    assert(auto_posted == 1);
    assert(failed == 0);
    /* 10000 - 68 = 9932 */
    assert(query_asset_value(pool, 10) == 9932.0);

    /* 重放 tick 必须幂等：不再新增期次也不重复扣款 */
    int created2 = 0, auto_posted2 = 0;
    assert(recurring_usecase_run_daily_tick(
               pool, "2026-12-07", &created2, &auto_posted2, &failed, &shortfalls) == 0);
    assert(created2 == 0 && auto_posted2 == 0);
    assert(query_asset_value(pool, 10) == 9932.0);

    /* 5. 查询待确认期次并确认房贷一期（校验转账减负债 + 仅利息进支出） */
    csilk_json_t* pend = NULL;
    assert(recurring_usecase_list_pending(pool, 1, 1, &pend, &res) == 0);
    const csilk_json_t* pitems = csilk_json_get(pend, "items");
    assert(pitems && csilk_json_array_size(pitems) == 2);

    int64_t loan_occ_id = 0, cc_occ_id = 0;
    for (size_t i = 0; i < csilk_json_array_size(pitems); i++) {
        const csilk_json_t* it = csilk_json_array_get(pitems, i);
        if (db_get_int(it, "bill_id") == loan_id) {
            loan_occ_id = db_get_int(it, "id");
        } else if (db_get_int(it, "bill_id") == cc_id) {
            cc_occ_id = db_get_int(it, "id");
            /* 信用卡建议额应等于负债欠款绝对值 2500.00 */
            assert(strcmp(csilk_json_get_string(it, "total_amount"), "2500.00") == 0);
        }
    }
    assert(loan_occ_id > 0 && cc_occ_id > 0);
    csilk_json_free(pend);

    confirm_recurring_occ_cmd_t ccmd = {
        .user_id = 1,
        .ledger_id = 1,
        .occ_id = loan_occ_id,
        .actual_principal_str = "2000.00",
        .actual_interest_str = "2700.00",
        .actual_fee_str = "0.00",
    };
    csilk_json_t* cresp = NULL;
    assert(recurring_usecase_confirm_occurrence(pool, &ccmd, &cresp, &res) == 0);
    assert(db_get_int(cresp, "transfer_id") > 0);
    assert(db_get_int(cresp, "expense_id") > 0);
    assert(strcmp(csilk_json_get_string(cresp, "remaining_principal"), "898000.00") == 0);
    csilk_json_free(cresp);

    /* 10000 - 68 - 2000 - 2700 = 5232；负债欠款从 1000000 减少至 998000 */
    assert(query_asset_value(pool, 10) == 5232.0);
    assert(query_asset_value(pool, 11) == 998000.0);

    /* 二次确认同一期次必须返回 1004 conflict */
    assert(recurring_usecase_confirm_occurrence(pool, &ccmd, &cresp, &res) == -1);
    assert(res.code == 1004);

    /* 跳过信用卡本期并推进到期日 */
    csilk_json_t* sresp = NULL;
    assert(recurring_usecase_skip_occurrence(pool, 1, 1, cc_occ_id, &sresp, &res) == 0);
    assert(strcmp(csilk_json_get_string(sresp, "next_due_date"), "2027-01-08") == 0);
    csilk_json_free(sresp);

    /* 自动入账失败降级为 pending（付款账户归档）：订阅触发失败降级，贷款与信用卡进入3天提醒窗 */
    assert(csilk_db_exec(pool, "UPDATE accounts SET archived = 1 WHERE id = 1;") == 0);
    int created3 = 0, auto_posted3 = 0, failed3 = 0;
    assert(recurring_usecase_run_daily_tick(
               pool, "2027-01-05", &created3, &auto_posted3, &failed3, &shortfalls) == 0);
    assert(created3 == 3 && auto_posted3 == 0 && failed3 == 1);

    printf("  [PASS] test_subscription_auto_post_and_loan_confirm\n");
}

int
main(void)
{
    printf("Running test_recurring_usecases...\n");
    const char*      db_path = "/tmp/minefolio_test_recurring_usecases.db";
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);
    seed_base_data(pool);
    test_preview_and_create_validation(pool);
    test_subscription_auto_post_and_loan_confirm(pool);
    csilk_db_pool_free(pool);
    printf("All test_recurring_usecases tests passed!\n");
    return 0;
}
