/**
 * @file test_file_repo.c
 * @brief 文件导入仓储单元测试 (infrastructure/repositories/file_repo_impl.c)
 */

#include "infrastructure/repositories/file_repo_impl.h"
#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "test_db_setup.h"
#include "csilk/csilk.h"
#include "common/db.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int
main(void)
{
    printf("Running test_file_repo...\n");
    const char*      db_path = "/tmp/minefolio_test_file_repo.db";
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);

    /* 种子: 用户、账本、账户、分类、资产 */
    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password, role) VALUES (1, 'alice', 'h', 'admin');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO ledgers (id, owner_id, name) VALUES (1, 1, 'Main');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO accounts (id, user_id, ledger_id, name) VALUES (1, 1, 1, 'Bank');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, asset_type) VALUES (1, 1, 1, 'Food', 'cash');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, asset_type) VALUES (2, 1, 1, 'Transport', 'cash');") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                         "VALUES (10, 1, 1, 1, 1, 'CMB Debit', 'CNY', '50000.00');") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                         "VALUES (11, 1, 1, 1, 1, 'ICBC Credit', 'CNY', '0.00');") == 0);

    /* find_asset_by_name: 命中与未命中 */
    assert(mf_file_repo_find_asset_by_name(pool, 1, "CMB Debit") == 10);
    assert(mf_file_repo_find_asset_by_name(pool, 1, "ICBC Credit") == 11);
    assert(mf_file_repo_find_asset_by_name(pool, 1, "Does Not Exist") == 0);
    /* 用户隔离 */
    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password, role) VALUES (2, 'bob', 'h', 'user');") == 0);
    assert(mf_file_repo_find_asset_by_name(pool, 2, "CMB Debit") == 0);

    /* find_category_by_name: 命中与未命中 */
    assert(mf_file_repo_find_category_by_name(pool, 1, "Food") == 1);
    assert(mf_file_repo_find_category_by_name(pool, 1, "Transport") == 2);
    assert(mf_file_repo_find_category_by_name(pool, 1, "Nonexistent") == 0);

    /* get_import_rules: 空表返回空数组; 插入后返回对应条目 */
    csilk_json_t* rules = mf_file_repo_get_import_rules(pool, 1);
    assert(rules != NULL && csilk_json_array_size(rules) == 0);
    csilk_json_free(rules);

    int64_t rule_id =
        mf_import_rule_insert(pool, 1, "Coffee", "note", "contains", 1, "expense", 10, 1);
    assert(rule_id > 0);
    int64_t rule_id2 = mf_import_rule_insert(pool, 2, "Rent", "note", "contains", 1, "income", 5, 1);
    assert(rule_id2 > 0);

    rules = mf_file_repo_get_import_rules(pool, 1);
    assert(rules != NULL && csilk_json_array_size(rules) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(rules, 0), "keyword"), "Coffee") == 0);
    csilk_json_free(rules);

    /* 用户隔离: user 2 的条目不可见于 user 1 */
    rules = mf_file_repo_get_import_rules(pool, 2);
    assert(rules != NULL && csilk_json_array_size(rules) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(rules, 0), "keyword"), "Rent") == 0);
    csilk_json_free(rules);

    printf("test_file_repo passed\n");
    return 0;
}
