#include "common/db.h"
#include "domain/recurring/rules.h"
#include "infrastructure/repositories/recurring_bill_repo_impl.h"
#include "test_db_setup.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static money_t
m_cny(const char* s)
{
    money_t m;
    assert(money_from_string(s, currency_from_str("CNY"), &m) == DECIMAL_OK);
    return m;
}

static decimal_t
d_str(const char* s)
{
    decimal_t d;
    assert(decimal_from_string(s, &d) == DECIMAL_OK);
    return d;
}

int
main(void)
{
    printf("Running test_recurring_repo...\n");
    const char*      db_path = "/tmp/minefolio_test_recurring_repo.db";
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);

    /* 种子用户、账本、账户、资产与分类 */
    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password, role) VALUES (1, 'alice', 'h', 'admin');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO ledgers (id, owner_id, name) VALUES (1, 1, 'Main');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO accounts (id, user_id, ledger_id, name) VALUES (1, 1, 1, 'Bank');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, asset_type) VALUES (1, 1, 1, 'Cash', 'cash');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, asset_type) VALUES (2, 1, 1, 'Loan', 'loan');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                               "VALUES (10, 1, 1, 1, 1, 'CMB Debit', 'CNY', '50000.00');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                               "VALUES (11, 1, 1, 1, 2, 'Mortgage Liability', 'CNY', '-1000000.00');") == 0);

    mf_recurring_bill_t bill = {
        .user_id = 1,
        .ledger_id = 1,
        .name = "Home Loan",
        .bill_type = "loan",
        .funding_asset_id = 10,
        .liability_asset_id = 11,
        .category_id = 1,
        .tag_ids_json = "[1,2]",
        .currency = currency_from_str("CNY"),
        .amount = m_cny("1000000.00"),
        .amortization_method = "equal_installment",
        .annual_rate_pct = d_str("3.45"),
        .total_periods = 360,
        .completed_periods = 0,
        .frequency = "monthly",
        .day_of_period = 20,
        .start_date = "2026-12-20",
        .lead_days = 3,
        .auto_post = true,
        .idempotency_key = "idem-loan-1",
        .note = "monthly mortgage",
    };
    char err[128];
    assert(mf_recurring_rule_validate_and_normalize(&bill, err, sizeof(err)) == 0);
    assert(mf_recurring_rule_init_progress(&bill, money_zero(bill.currency)) == 0);

    int64_t bill_id = 0;
    assert(mf_recurring_repo_create(pool, &bill, &bill_id) == 0);
    assert(bill_id > 0);

    int64_t found_idem = 0;
    assert(mf_recurring_repo_find_by_idempotency(pool, 1, "idem-loan-1", &found_idem) == 0);
    assert(found_idem == bill_id);

    mf_recurring_bill_t loaded;
    assert(mf_recurring_repo_get(pool, 1, 1, bill_id, &loaded) == 0);
    assert(strcmp(loaded.name, "Home Loan") == 0);
    assert(loaded.auto_post == true);
    assert(money_cmp(loaded.amount, m_cny("1000000.00")) == 0);
    assert(money_cmp(loaded.remaining_principal, m_cny("1000000.00")) == 0);

    int64_t       total = 0;
    csilk_json_t* list = recurring_repo_list_paged(pool, 1, 1, "loan", "active", 1, 10, &total);
    assert(list != NULL && total == 1 && csilk_json_array_size(list) == 1);
    csilk_json_free(list);

    /* 插入期次并验证 UNIQUE(bill_id, period_date) 防重 */
    mf_recurring_occurrence_t occ = {
        .bill_id = bill_id,
        .user_id = 1,
        .ledger_id = 1,
        .period_no = 1,
        .period_date = "2026-12-20",
        .principal_amount = m_cny("1585.44"),
        .interest_amount = m_cny("2875.00"),
        .fee_amount = m_cny("0.00"),
        .total_amount = m_cny("4460.44"),
        .actual_amount = m_cny("0.00"),
        .status = "pending",
        .idempotency_key = "rec:1:2026-12-20",
    };
    int64_t occ_id1 = 0, occ_id2 = 0;
    bool    ins1 = false, ins2 = false;
    assert(mf_recurring_occ_insert_if_absent(pool, &occ, &occ_id1, &ins1) == 0);
    assert(ins1 == true && occ_id1 > 0);
    assert(mf_recurring_occ_insert_if_absent(pool, &occ, &occ_id2, &ins2) == 0);
    assert(ins2 == false && occ_id2 == occ_id1);

    mf_recurring_occurrence_t occ_loaded;
    assert(mf_recurring_occ_get(pool, 1, 1, occ_id1, &occ_loaded) == 0);
    assert(money_cmp(occ_loaded.total_amount, m_cny("4460.44")) == 0);

    assert(mf_recurring_occ_mark_posted(
               pool, occ_id1, "confirmed", m_cny("4460.44"), 0, 0, "2026-12-20 08:00:00") == 0);
    /* 二次 mark_posted 必须被 WHERE status = 'pending' 拦截 */
    assert(mf_recurring_occ_mark_posted(
               pool, occ_id1, "confirmed", m_cny("4460.44"), 0, 0, "2026-12-20 08:01:00") == -1);

    assert(mf_recurring_repo_delete(pool, 1, 1, bill_id) == 0);
    assert(mf_recurring_repo_get(pool, 1, 1, bill_id, &loaded) == -1);

    csilk_db_pool_free(pool);
    printf("All test_recurring_repo tests passed!\n");
    return 0;
}
