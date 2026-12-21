/**
 * @file test_tx_tag_repo.c
 * @brief 交易-标签关联仓储单元测试 (infrastructure/repositories/tx_tag_repo_impl.c)
 */

#include "infrastructure/repositories/tx_tag_repo_impl.h"
#include "test_db_setup.h"
#include "csilk/csilk.h"
#include "common/db.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int
main(void)
{
    printf("Running test_tx_tag_repo...\n");
    const char*      db_path = "/tmp/minefolio_test_tx_tag_repo.db";
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);

    /* 种子: 用户、账本、账户、分类、资产、交易与标签 */
    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password, role) VALUES (1, 'alice', 'h', 'admin');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO ledgers (id, owner_id, name) VALUES (1, 1, 'Main');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO accounts (id, user_id, ledger_id, name) VALUES (1, 1, 1, 'Bank');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO categories (id, user_id, ledger_id, name, asset_type) VALUES (1, 1, 1, 'Cash', 'cash');") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO assets (id, user_id, ledger_id, account_id, category_id, name, currency, current_value) "
                         "VALUES (10, 1, 1, 1, 1, 'CMB Debit', 'CNY', '50000.00');") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO transactions (id, user_id, asset_id, source_type, transaction_type, amount, transaction_date) "
                         "VALUES (100, 1, 10, 'expense', 'expense', '500.00', '2026-12-20 12:00:00');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO tags (id, user_id, name, color) VALUES (1, 1, 'Food', '#ff0000');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO tags (id, user_id, name, color) VALUES (2, 1, 'Urgent', '#00ff00');") == 0);
    assert(csilk_db_exec(pool, "INSERT INTO tags (id, user_id, name, color) VALUES (3, 1, 'Alpha', '#0000ff');") == 0);

    /* 参数校验: 无效输入返回 -1 */
    assert(mf_tx_tag_repo_bind(NULL, 100, 1, 1, 1) == -1);
    assert(mf_tx_tag_repo_bind(pool, 0, 1, 1, 1) == -1);
    assert(mf_tx_tag_repo_bind(pool, 100, 0, 1, 1) == -1);
    assert(mf_tx_tag_repo_bind(pool, 100, 1, 0, 1) == -1);
    assert(mf_tx_tag_repo_unbind(NULL, 100, 1) == -1);
    assert(mf_tx_tag_repo_unbind(pool, 0, 1) == -1);

    /* bind 正常路径 (含 id 重复 ON CONFLICT DO NOTHING) */
    assert(mf_tx_tag_repo_bind(pool, 100, 1, 1, 1) == 0);
    assert(mf_tx_tag_repo_bind(pool, 100, 1, 1, 1) == 0);
    assert(mf_tx_tag_repo_bind(pool, 100, 2, 1, 1) == 0);

    csilk_json_t* rows = csilk_db_query_param_json(
        pool, "SELECT COUNT(*) AS c FROM transaction_tags WHERE transaction_id = 100", (const char*[]){NULL});
    assert(rows && db_get_int(csilk_json_array_get(rows, 0), "c") == 2);
    csilk_json_free(rows);

    /* ledger_id <= 0 时默认 1 */
    assert(mf_tx_tag_repo_bind(pool, 100, 3, 1, 0) == 0);
    rows = csilk_db_query_param_json(pool, "SELECT ledger_id FROM transaction_tags WHERE tag_id = 3", (const char*[]){NULL});
    assert(rows && db_get_int(csilk_json_array_get(rows, 0), "ledger_id") == 1);
    csilk_json_free(rows);

    /* unbind */
    assert(mf_tx_tag_repo_unbind(pool, 100, 2) == 0);
    rows = csilk_db_query_param_json(pool,
                                     "SELECT COUNT(*) AS c FROM transaction_tags WHERE transaction_id = 100",
                                     (const char*[]){NULL});
    assert(rows && db_get_int(csilk_json_array_get(rows, 0), "c") == 2);
    csilk_json_free(rows);

    /* bind_from_csv: 计数成功绑定数 */
    assert(mf_tx_tag_repo_bind_from_csv(pool, 100, "1, 2", 1, 1) == 2);
    assert(mf_tx_tag_repo_bind_from_csv(pool, 100, "0,-1", 1, 1) == 0);   /* 全部非法 id */
    /* 不存在的 tag_id 99 插入被 FK 拦截, 但 repo 忽略执行错误仍计一次绑定 */
    assert(mf_tx_tag_repo_bind_from_csv(pool, 100, "99", 1, 1) == 1);
    assert(mf_tx_tag_repo_bind_from_csv(pool, 0, "1", 1, 1) == 0);          /* 无效 tx_id */
    assert(mf_tx_tag_repo_bind_from_csv(pool, 100, "", 1, 1) == 0);         /* 空串 */
    assert(mf_tx_tag_repo_bind_from_csv(pool, 100, NULL, 1, 1) == 0);
    assert(mf_tx_tag_repo_bind_from_csv(NULL, 100, "1", 1, 1) == 0);

    /* list_by_tx: 按名称排序 + 参数校验 */
    csilk_json_t* listed = mf_tx_tag_repo_list_by_tx(pool, 100);
    assert(listed && csilk_json_array_size(listed) == 3);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(listed, 0), "name"), "Alpha") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(listed, 1), "name"), "Food") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(listed, 2), "name"), "Urgent") == 0);
    csilk_json_free(listed);

    csilk_json_t* empty = mf_tx_tag_repo_list_by_tx(NULL, 100);
    assert(empty && csilk_json_array_size(empty) == 0);
    csilk_json_free(empty);
    empty = mf_tx_tag_repo_list_by_tx(pool, 0);
    assert(empty && csilk_json_array_size(empty) == 0);
    csilk_json_free(empty);

    printf("test_tx_tag_repo passed\n");
    return 0;
}
