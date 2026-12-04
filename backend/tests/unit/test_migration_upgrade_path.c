#include "application/tag/usecases.h"
#include "common/db.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "csilk/drivers/db.h"
#include "csilk/drivers/db/migration.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"

#include <assert.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char*
resolve_migrations_root(void)
{
    if (access("sql/migrations/sqlite", F_OK) == 0) {
        return "sql/migrations";
    }
    if (access("backend/sql/migrations/sqlite", F_OK) == 0) {
        return "backend/sql/migrations";
    }
    return "../sql/migrations";
}

static void
copy_v001_to_v010(const char* src_root, const char* dst_root)
{
    char src_sqlite[512], dst_sqlite[512];
    snprintf(src_sqlite, sizeof(src_sqlite), "%s/sqlite", src_root);
    snprintf(dst_sqlite, sizeof(dst_sqlite), "%s/sqlite", dst_root);
    assert(mkdir(dst_sqlite, 0755) == 0);

    DIR* d = opendir(src_sqlite);
    assert(d != NULL);
    struct dirent* ent;
    int            copied = 0;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] != 'V') {
            continue;
        }
        int ver = atoi(ent->d_name + 1);
        if (ver >= 1 && ver <= 10) {
            char s_path[1024], d_path[1024];
            snprintf(s_path, sizeof(s_path), "%s/%s", src_sqlite, ent->d_name);
            snprintf(d_path, sizeof(d_path), "%s/%s", dst_sqlite, ent->d_name);
            FILE* in = fopen(s_path, "rb");
            FILE* out = fopen(d_path, "wb");
            assert(in && out);
            char   buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
                assert(fwrite(buf, 1, n, out) == n);
            }
            fclose(in);
            fclose(out);
            copied++;
        }
    }
    closedir(d);
    assert(copied == 10);
}

static void
cleanup_dir(const char* dir)
{
    char sqlite_dir[512];
    snprintf(sqlite_dir, sizeof(sqlite_dir), "%s/sqlite", dir);
    DIR* d = opendir(sqlite_dir);
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            char fpath[1024];
            snprintf(fpath, sizeof(fpath), "%s/%s", sqlite_dir, ent->d_name);
            unlink(fpath);
        }
        closedir(d);
        rmdir(sqlite_dir);
    }
    rmdir(dir);
}

static void
unlink_db_files(const char* db_path)
{
    unlink(db_path);
    char shm[512], wal[512];
    snprintf(shm, sizeof(shm), "%s-shm", db_path);
    snprintf(wal, sizeof(wal), "%s-wal", db_path);
    unlink(shm);
    unlink(wal);
}

int
main(void)
{
    printf("=== Running Historical DB Migration Upgrade & Rebuild Test ===\n");
    ledger_register_balance_hooks();

    const char* db_path = "/tmp/test_mf_upgrade_path.db";
    unlink_db_files(db_path);

    char tmp_mig_tmpl[] = "/tmp/mf_hist_migs_XXXXXX";
    char* tmp_mig_root = mkdtemp(tmp_mig_tmpl);
    assert(tmp_mig_root != NULL);

    const char* full_mig_root = resolve_migrations_root();
    copy_v001_to_v010(full_mig_root, tmp_mig_root);

    /* Phase 1: Boot database at historical V010 schema and seed legacy business rows */
    csilk_db_init();
    csilk_db_pool_t* v10_pool = csilk_db_pool_new("sqlite", db_path);
    assert(v10_pool != NULL);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(v10_pool, tmp_mig_root, &engine) == 0 && engine != NULL);
    int applied = 0;
    assert(csilk_migration_apply(engine, &applied) == 0);
    assert(applied == 10);
    csilk_migration_engine_free(engine);

    assert(csilk_db_exec(v10_pool,
                         "INSERT INTO users (id, username, password) VALUES (1, 'legacy_user', 'hash_123');") ==
           0);
    assert(csilk_db_exec(
               v10_pool,
               "INSERT INTO ledgers (id, owner_id, name, is_default) VALUES (1, 1, '默认账本', 1);"
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (1, 1, 'owner');") == 0);
    assert(csilk_db_exec(
               v10_pool,
               "INSERT INTO categories (id, user_id, name, type, asset_type, ledger_id) "
               "VALUES (10, 1, '现金', 'asset', 'cash', 1);"
               "INSERT INTO categories (id, user_id, name, type, asset_type, ledger_id) "
               "VALUES (20, 1, '股票', 'asset', 'stock', 1);") == 0);
    assert(csilk_db_exec(
               v10_pool,
               "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, "
               "quantity, cost_basis, net_value, ledger_id) "
               "VALUES (101, 1, 10, 'Legacy Wallet', 'CNY', 8995.00, 0, 0, 0, 1);"
               "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, "
               "quantity, cost_basis, net_value, ledger_id) "
               "VALUES (201, 1, 20, 'Legacy Stock', 'CNY', 1000.00, 100, 1005.00, 10.0, 1);") == 0);
    assert(csilk_db_exec(
               v10_pool,
               "INSERT INTO transactions (id, user_id, asset_id, linked_asset_id, category_id, "
               "source_type, transaction_type, direction, amount, price_per_unit, quantity, fee, "
               "currency, transaction_date, note, ledger_id) "
               "VALUES (1, 1, 101, NULL, 10, 'income', 'deposit', 'in', 10000.00, 0, 0, 0, "
               "'CNY', '2025-01-01', 'legacy deposit', 1);"
               "INSERT INTO transactions (id, user_id, asset_id, linked_asset_id, category_id, "
               "source_type, transaction_type, direction, linked_direction, amount, price_per_unit, "
               "quantity, fee, currency, transaction_date, note, ledger_id) "
               "VALUES (2, 1, 201, 101, 20, 'expense', 'buy', 'in', 'out', 1000.00, 10.0, "
               "100.0, 5.00, 'CNY', '2025-01-02', 'legacy buy', 1);"
               "INSERT INTO transactions (id, user_id, asset_id, linked_asset_id, parent_tx_id, "
               "source_type, transaction_type, direction, amount, currency, transaction_date, "
               "note, ledger_id) "
               "VALUES (3, 1, 101, NULL, 2, 'expense', 'fee', 'out', 5.00, 'CNY', '2025-01-02', "
               "'buy fee', 1);"
               "INSERT INTO asset_balance_logs (asset_id, user_id, delta, balance_after, "
               "source_type, source_id, note, created_at) "
               "VALUES (101, 1, 10000.00, 10000.00, 'init', 1, 'init', '2025-01-01 00:00:00');"
               "INSERT INTO asset_balance_logs (asset_id, user_id, delta, balance_after, "
               "source_type, source_id, note, created_at) "
               "VALUES (101, 1, -1000.00, 9000.00, 'transaction', 2, 'buy', '2025-01-02 00:00:00');"
               "INSERT INTO asset_balance_logs (asset_id, user_id, delta, balance_after, "
               "source_type, source_id, note, created_at) "
               "VALUES (101, 1, -5.00, 8995.00, 'transaction', 3, 'fee', '2025-01-02 00:00:01');") == 0);
    csilk_db_pool_free(v10_pool);

    /* Phase 2: Upgrade from V010 to latest via db_init + db_run_migrations */
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_upgrade_path_jwt_secret_32bytes!", 1);

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    /* Verify V017 account backfill created default account and linked legacy assets */
    int64_t def_acct = account_find_default(pool, 1, 1);
    assert(def_acct > 0);
    int64_t got_lid = 0, got_aid = 0;
    assert(asset_get_ledger_and_account(pool, 101, &got_lid, &got_aid) == 0);
    assert(got_lid == 1 && got_aid == def_acct);
    assert(asset_get_ledger_and_account(pool, 201, &got_lid, &got_aid) == 0);
    assert(got_lid == 1 && got_aid == def_acct);

    /* Corrupt cached balances, then verify ledger_rebuild_portfolio restores exact state */
    assert(csilk_db_exec(pool, "UPDATE assets SET current_value = 0, quantity = 0, cost_basis = 0;") ==
           0);
    assert(ledger_rebuild_portfolio(pool, 1) == 0);

    csilk_json_t* cash_rows = asset_get_raw(pool, 1, 101);
    assert(cash_rows != NULL && csilk_json_array_size(cash_rows) == 1);
    assert(fabs(db_get_num(csilk_json_array_get(cash_rows, 0), "current_value") - 8995.0) < 0.01);
    csilk_json_free(cash_rows);

    csilk_json_t* stock_rows = asset_get_raw(pool, 1, 201);
    assert(stock_rows != NULL && csilk_json_array_size(stock_rows) == 1);
    csilk_json_t* srow = csilk_json_array_get(stock_rows, 0);
    assert(fabs(db_get_num(srow, "quantity") - 100.0) < 0.0001);
    assert(fabs(db_get_num(srow, "cost_basis") - 1005.0) < 0.01);
    csilk_json_free(stock_rows);

    /* Verify V041/V042 incremental tag seeding works cleanly on upgraded legacy user */
    tag_usecase_seed_defaults(pool, 1);
    csilk_json_t* tags = NULL;
    assert(tag_usecase_list(pool, 1, &tags) == 0 && tags != NULL);
    assert(csilk_json_array_size(tags) == 20);
    csilk_json_free(tags);

    csilk_db_pool_free(pool);
    cleanup_dir(tmp_mig_root);
    unlink_db_files(db_path);

    printf("ALL HISTORICAL MIGRATION UPGRADE TESTS PASSED\n");
    return 0;
}
