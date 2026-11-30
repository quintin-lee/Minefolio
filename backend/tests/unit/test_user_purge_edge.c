#include <assert.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <csilk/csilk.h>
#include <csilk/drivers/db.h>
#include "common/user_purge.h"

static void
exec_sql_file_raw(sqlite3* db, const char* rel1, const char* rel2)
{
    FILE* f = fopen(rel1, "rb");
    if (!f && rel2) {
        f = fopen(rel2, "rb");
    }
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    assert(sz > 0);
    fseek(f, 0, SEEK_SET);
    char* buf = (char*)malloc((size_t)sz + 1);
    assert(buf != NULL);
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = '\0';

    char* errmsg = NULL;
    int   rc = sqlite3_exec(db, buf, NULL, NULL, &errmsg);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "sqlite3_exec failed (%s): %s\n", rel1, errmsg ? errmsg : "unknown");
        sqlite3_free(errmsg);
    }
    assert(rc == SQLITE_OK);
    free(buf);
}

static csilk_db_pool_t*
setup_fresh_db(const char* db_path)
{
    unlink(db_path);
    sqlite3* raw = NULL;
    assert(sqlite3_open(db_path, &raw) == SQLITE_OK);
    exec_sql_file_raw(raw, "sql/migration.sql", "backend/sql/migration.sql");
    exec_sql_file_raw(
        raw,
        "sql/migrations/sqlite/V036__deduplicate_categories_and_unique_index.sql",
        "backend/sql/migrations/sqlite/V036__deduplicate_categories_and_unique_index.sql");
    sqlite3_close(raw);

    csilk_db_init();
    csilk_db_pool_t* pool = csilk_db_pool_new_ex("sqlite", db_path, 1);
    assert(pool != NULL);
    assert(csilk_db_exec_param(pool, "PRAGMA foreign_keys = ON", (const char*[]){NULL}) == 0);
    return pool;
}

static int64_t
q_i64(csilk_db_pool_t* pool, const char* sql, const char* p1, const char* p2)
{
    const char*   p_arr[] = {p1, p2, NULL};
    csilk_json_t* rows =
        csilk_db_query_param_json(pool, sql, p1 ? p_arr : (const char*[]){NULL});
    assert(rows != NULL);
    assert(csilk_json_array_size(rows) > 0);
    int64_t v = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(rows, 0), "v"), -1);
    csilk_json_free(rows);
    return v;
}

static int64_t
ins_id(csilk_db_pool_t* pool, const char* sql, const char** params)
{
    csilk_json_t* rows = csilk_db_query_param_json(pool, sql, params);
    assert(rows != NULL && csilk_json_array_size(rows) == 1);
    int64_t id = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(rows, 0), "id"), 0);
    csilk_json_free(rows);
    assert(id > 0);
    return id;
}

static void
exec_ok(csilk_db_pool_t* pool, const char* sql, const char** params)
{
    assert(csilk_db_exec_param(pool, sql, params) == 0);
}

static void
test_v036_nested_same_name_subcategories_and_import_rule_set_null(void)
{
    const char*      db_path = "/tmp/test_user_purge_v036.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t alice_id = ins_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('alice', 'x', 'user') RETURNING id",
        (const char*[]){NULL});
    int64_t bob_id = ins_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('bob', 'x', 'user') RETURNING id",
        (const char*[]){NULL});
    char al_s[32], bob_s[32];
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_id);
    snprintf(bob_s, sizeof(bob_s), "%lld", (long long)bob_id);

    int64_t lid = ins_id(
        pool,
        "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'AliceLedger', 1) RETURNING id",
        (const char*[]){al_s, NULL});
    char ls[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)lid);

    int64_t root_food = ins_id(
        pool,
        "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, '餐饮', 'expense', ?) RETURNING id",
        (const char*[]){al_s, ls, NULL});
    int64_t root_fun = ins_id(
        pool,
        "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, '娱乐', 'expense', ?) RETURNING id",
        (const char*[]){al_s, ls, NULL});
    ins_id(
        pool,
        "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, '其他', 'expense', ?) RETURNING id",
        (const char*[]){al_s, ls, NULL});

    char r1[32], r2[32];
    snprintf(r1, sizeof(r1), "%lld", (long long)root_food);
    snprintf(r2, sizeof(r2), "%lld", (long long)root_fun);

    /* Two subcategories both named '其他' under different parents, alongside root '其他' */
    ins_id(pool,
           "INSERT INTO categories (user_id, name, parent_id, type, ledger_id) "
           "VALUES (?, '其他', ?, 'expense', ?) RETURNING id",
           (const char*[]){al_s, r1, ls, NULL});
    ins_id(pool,
           "INSERT INTO categories (user_id, name, parent_id, type, ledger_id) "
           "VALUES (?, '其他', ?, 'expense', ?) RETURNING id",
           (const char*[]){al_s, r2, ls, NULL});

    /* Another user's import_rule pointing to alice's category must survive with category_id=NULL */
    int64_t bob_rule = ins_id(
        pool,
        "INSERT INTO import_rules (user_id, keyword, category_id) VALUES (?, 'kfc', ?) RETURNING id",
        (const char*[]){bob_s, r1, NULL});
    char brs[32];
    snprintf(brs, sizeof(brs), "%lld", (long long)bob_rule);

    mf_user_purge_options_t opts = {0};
    char                    err[512] = {0};
    int                     rc = mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err));
    if (rc != 0) {
        fprintf(stderr, "v036 nested cat delete failed: %s\n", err);
    }
    assert(rc == 0);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", al_s, NULL) == 0);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM import_rules WHERE id = ?", brs, NULL) == 1);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM import_rules WHERE id = ? AND category_id IS NULL", brs, NULL) == 1);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_v036_nested_same_name_subcategories_and_import_rule_set_null\n");
}

static void
test_reassign_member_refs_nested_cat_asset_and_dca_cashflow(void)
{
    const char*      db_path = "/tmp/test_user_purge_reassign_nested.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t carol_id = ins_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('carol', 'x', 'user') RETURNING id",
        (const char*[]){NULL});
    int64_t alice_id = ins_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('alice', 'x', 'user') RETURNING id",
        (const char*[]){NULL});
    char cs[32], al_s[32];
    snprintf(cs, sizeof(cs), "%lld", (long long)carol_id);
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_id);

    int64_t lid = ins_id(
        pool,
        "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'CarolShared', 1) RETURNING id",
        (const char*[]){cs, NULL});
    char ls[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)lid);
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
            (const char*[]){ls, cs, NULL});
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'editor')",
            (const char*[]){ls, al_s, NULL});

    /* Alice owns parent cat P -> child cat C, account A, and asset Ast(account=A, category=C) */
    int64_t cat_p = ins_id(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, ledger_id) VALUES (?, 'P', 'asset', 'cash', ?) RETURNING id",
        (const char*[]){al_s, ls, NULL});
    char cps[32];
    snprintf(cps, sizeof(cps), "%lld", (long long)cat_p);
    int64_t cat_c = ins_id(
        pool,
        "INSERT INTO categories (user_id, name, parent_id, type, asset_type, ledger_id) "
        "VALUES (?, 'C', ?, 'asset', 'stock', ?) RETURNING id",
        (const char*[]){al_s, cps, ls, NULL});
    int64_t acc_a = ins_id(
        pool,
        "INSERT INTO accounts (user_id, ledger_id, name) VALUES (?, ?, 'AliceAcc') RETURNING id",
        (const char*[]){al_s, ls, NULL});
    char ccs[32], acs[32];
    snprintf(ccs, sizeof(ccs), "%lld", (long long)cat_c);
    snprintf(acs, sizeof(acs), "%lld", (long long)acc_a);
    int64_t ast_al = ins_id(
        pool,
        "INSERT INTO assets (user_id, category_id, name, account_id, ledger_id) VALUES (?, ?, 'AliceStock', ?, ?) RETURNING id",
        (const char*[]){al_s, ccs, acs, ls, NULL});
    char aals[32];
    snprintf(aals, sizeof(aals), "%lld", (long long)ast_al);

    /* Carol owns funding asset using her own category & account */
    int64_t carol_cat = ins_id(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, ledger_id) VALUES (?, 'CarolCash', 'asset', 'cash', ?) RETURNING id",
        (const char*[]){cs, ls, NULL});
    int64_t carol_acc = ins_id(
        pool,
        "INSERT INTO accounts (user_id, ledger_id, name) VALUES (?, ?, 'CarolAcc') RETURNING id",
        (const char*[]){cs, ls, NULL});
    char ccats[32], caccs[32];
    snprintf(ccats, sizeof(ccats), "%lld", (long long)carol_cat);
    snprintf(caccs, sizeof(caccs), "%lld", (long long)carol_acc);
    int64_t ast_carol = ins_id(
        pool,
        "INSERT INTO assets (user_id, category_id, name, account_id, ledger_id) VALUES (?, ?, 'CarolFunding', ?, ?) RETURNING id",
        (const char*[]){cs, ccats, caccs, ls, NULL});
    char acrs[32];
    snprintf(acrs, sizeof(acrs), "%lld", (long long)ast_carol);

    /* Carol ONLY references Ast via dca_plans, cashflow_schedules, and transfers */
    int64_t dca_id = ins_id(
        pool,
        "INSERT INTO dca_plans (user_id, target_asset_id, funding_asset_id, ledger_id, name, amount) "
        "VALUES (?, ?, ?, ?, 'CarolDCA', 100) RETURNING id",
        (const char*[]){cs, aals, acrs, ls, NULL});
    int64_t cf_id = ins_id(
        pool,
        "INSERT INTO cashflow_schedules (user_id, source_asset_id, target_asset_id, ledger_id, "
        "name, start_date, expected_amount) VALUES (?, ?, ?, ?, 'CarolDiv', '2026-11-01', 50) "
        "RETURNING id",
        (const char*[]){cs, aals, acrs, ls, NULL});
    int64_t tr_id = ins_id(
        pool,
        "INSERT INTO transfers (user_id, from_asset_id, to_asset_id, amount, transfer_date, ledger_id) "
        "VALUES (?, ?, ?, 200, '2026-11-01', ?) RETURNING id",
        (const char*[]){cs, acrs, aals, ls, NULL});
    char dcas[32], cfs[32], trs[32];
    snprintf(dcas, sizeof(dcas), "%lld", (long long)dca_id);
    snprintf(cfs, sizeof(cfs), "%lld", (long long)cf_id);
    snprintf(trs, sizeof(trs), "%lld", (long long)tr_id);

    /* Inspect & default execute MUST detect Carol's dca/cashflow/transfer conflict */
    mf_user_purge_options_t opts = {0};
    char                    err[512] = {0};
    assert(mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err)) == -2);

    /* With reassign_member_refs = true, Ast -> A -> P -> C all transfer cleanly */
    opts.reassign_member_refs = true;
    memset(err, 0, sizeof(err));
    int rc = mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err));
    if (rc != 0) {
        fprintf(stderr, "reassign_member_refs failed: %s\n", err);
    }
    assert(rc == 0);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM users WHERE id = ?", al_s, NULL) == 0);
    assert(q_i64(pool, "SELECT user_id AS v FROM assets WHERE id = ?", aals, NULL) == carol_id);
    assert(q_i64(pool, "SELECT user_id AS v FROM accounts WHERE id = ?", acs, NULL) == carol_id);
    assert(q_i64(pool, "SELECT user_id AS v FROM categories WHERE id = ?", cps, NULL) == carol_id);
    assert(q_i64(pool, "SELECT user_id AS v FROM categories WHERE id = ?", ccs, NULL) == carol_id);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM dca_plans WHERE id = ?", dcas, NULL) == 1);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM cashflow_schedules WHERE id = ?", cfs, NULL) == 1);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM transfers WHERE id = ?", trs, NULL) == 1);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_reassign_member_refs_nested_cat_asset_and_dca_cashflow\n");
}

static void
test_orphan_member_data_transfer_and_subtables(void)
{
    const char*      db_path = "/tmp/test_user_purge_orphan_data.db";
    csilk_db_pool_t* pool = setup_fresh_db(db_path);

    int64_t alice_id = ins_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('alice', 'x', 'user') RETURNING id",
        (const char*[]){NULL});
    int64_t bob_id = ins_id(
        pool, "INSERT INTO users (username, password, role) VALUES ('bob', 'x', 'user') RETURNING id",
        (const char*[]){NULL});
    char al_s[32], bob_s[32];
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_id);
    snprintf(bob_s, sizeof(bob_s), "%lld", (long long)bob_id);

    /* Alice owns L_orphan; bob was removed from ledger_members (other_members == 0),
     * yet bob still owns an account/asset in L_orphan and alice owns snapshot/lot on bob's asset */
    int64_t lid = ins_id(
        pool,
        "INSERT INTO ledgers (owner_id, name, is_default) VALUES (?, 'OrphanLedger', 1) RETURNING id",
        (const char*[]){al_s, NULL});
    char ls[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)lid);
    exec_ok(pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
            (const char*[]){ls, al_s, NULL});

    int64_t bob_cat = ins_id(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, ledger_id) VALUES (?, 'BobCat', 'asset', 'stock', ?) RETURNING id",
        (const char*[]){bob_s, ls, NULL});
    int64_t bob_acc = ins_id(
        pool,
        "INSERT INTO accounts (user_id, ledger_id, name) VALUES (?, ?, 'BobAcc') RETURNING id",
        (const char*[]){bob_s, ls, NULL});
    char bcs[32], bas[32];
    snprintf(bcs, sizeof(bcs), "%lld", (long long)bob_cat);
    snprintf(bas, sizeof(bas), "%lld", (long long)bob_acc);
    int64_t bob_ast = ins_id(
        pool,
        "INSERT INTO assets (user_id, category_id, name, account_id, ledger_id) VALUES (?, ?, 'BobStock', ?, ?) RETURNING id",
        (const char*[]){bob_s, bcs, bas, ls, NULL});
    char bast_s[32];
    snprintf(bast_s, sizeof(bast_s), "%lld", (long long)bob_ast);

    int64_t al_tx_on_bob = ins_id(
        pool,
        "INSERT INTO transactions (user_id, asset_id, category_id, source_type, transaction_type, amount, transaction_date, ledger_id) "
        "VALUES (?, ?, ?, 'expense', 'buy', 100, '2026-11-01', ?) RETURNING id",
        (const char*[]){al_s, bast_s, bcs, ls, NULL});
    char atxs[32];
    snprintf(atxs, sizeof(atxs), "%lld", (long long)al_tx_on_bob);

    exec_ok(pool,
            "INSERT INTO transaction_lots "
            "(user_id, asset_id, buy_tx_id, buy_date, original_quantity, remaining_quantity, "
            "cost_per_unit, fee_allocated) VALUES (?, ?, ?, '2026-11-01', '10', '10', '10', '0')",
            (const char*[]){al_s, bast_s, atxs, NULL});
    exec_ok(pool,
            "INSERT INTO ledger_snapshots "
            "(user_id, asset_id, snapshot_date, quantity, cost_basis, net_value, current_value, "
            "realized_pnl, balance, tx_checkpoint_date, tx_checkpoint_id) "
            "VALUES (?, ?, '2026-11-01', '10', '100', '100', '100', '0', '100', '2026-11-01', ?)",
            (const char*[]){al_s, bast_s, atxs, NULL});

    mf_user_purge_options_t opts = {.transfer_ledgers_to_uid = bob_id};
    char                    err[512] = {0};
    int                     rc = mf_user_purge_execute(pool, alice_id, &opts, NULL, err, sizeof(err));
    if (rc != 0) {
        fprintf(stderr, "orphan ledger transfer failed: %s\n", err);
    }
    assert(rc == 0);
    assert(q_i64(pool, "SELECT owner_id AS v FROM ledgers WHERE id = ?", ls, NULL) == bob_id);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM transaction_lots WHERE user_id = ? AND asset_id = ?", bob_s, bast_s) == 1);
    assert(q_i64(pool, "SELECT COUNT(*) AS v FROM ledger_snapshots WHERE user_id = ? AND asset_id = ?", bob_s, bast_s) == 1);

    csilk_db_pool_free(pool);
    unlink(db_path);
    printf("PASS: test_orphan_member_data_transfer_and_subtables\n");
}

int
main(void)
{
    test_v036_nested_same_name_subcategories_and_import_rule_set_null();
    test_reassign_member_refs_nested_cat_asset_and_dca_cashflow();
    test_orphan_member_data_transfer_and_subtables();
    printf("ALL test_user_purge_edge checks passed!\n");
    return 0;
}
