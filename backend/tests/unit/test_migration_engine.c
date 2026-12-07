#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "csilk/csilk.h"
#include "csilk/drivers/db.h"
#include "csilk/drivers/db/migration.h"
#include "common/db.h"

static const char*
get_migrations_path(void)
{
    if (access("sql/migrations", F_OK) == 0) {
        return "sql/migrations";
    }
    if (access("backend/sql/migrations", F_OK) == 0) {
        return "backend/sql/migrations";
    }
    return "../sql/migrations";
}

static void
test_checksum_normalization(void)
{
    printf("--- Running Checksum Normalization Test ---\n");

    const char* content_lf = "CREATE TABLE foo (\n    id INTEGER PRIMARY KEY\n);\n";
    const char* content_crlf = "CREATE TABLE foo (\r\n    id INTEGER PRIMARY KEY\r\n);\r\n   ";

    char hash1[65] = {0};
    char hash2[65] = {0};

    assert(csilk_migration_checksum_content(content_lf, strlen(content_lf), hash1) == 0);
    assert(csilk_migration_checksum_content(content_crlf, strlen(content_crlf), hash2) == 0);

    assert(strlen(hash1) == 64);
    assert(strlen(hash2) == 64);
    assert(strcmp(hash1, hash2) == 0);

    /* Different content produces different hash */
    const char* content_diff = "CREATE TABLE bar (\n    id INTEGER PRIMARY KEY\n);\n";
    char hash3[65] = {0};
    assert(csilk_migration_checksum_content(content_diff, strlen(content_diff), hash3) == 0);
    assert(strcmp(hash1, hash3) != 0);

    printf("Checksum normalization passed.\n");
}

static void
test_discovery_and_ordering(void)
{
    printf("--- Running Migration Discovery & Ordering Test ---\n");

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, get_migrations_path(), &engine) == 0 && engine != NULL);

    csilk_migration_item_t* items = NULL;
    int                     count = 0;
    assert(csilk_migration_discover(engine, &items, &count) == 0);
    assert(count >= 21);

    assert(items[0].version == 1);
    assert(strcmp(items[0].name, "initial_auth_and_system") == 0);
    assert(strlen(items[0].checksum) == 64);

    for (int i = 0; i < count; i++) {
        assert(items[i].version > 0);
        assert(strlen(items[i].name) > 0);
        assert(strlen(items[i].checksum) == 64);
        if (i > 0) {
            assert(items[i].version > items[i - 1].version);
        }
    }

    free(items);
    csilk_migration_engine_free(engine);
    csilk_db_pool_free(pool);

    printf("Migration discovery & ordering passed.\n");
}

static void
test_concurrent_lock(void)
{
    printf("--- Running Migration Mutex Lock Concurrency Test ---\n");

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    assert(csilk_migration_lock_init(pool) == 0);

    /* Worker 1 acquires lock */
    assert(csilk_migration_lock_acquire(pool, "worker_1", 0) == 0);

    /* Worker 2 fails to acquire lock */
    assert(csilk_migration_lock_acquire(pool, "worker_2", 0) != 0);

    /* Worker 1 releases lock */
    assert(csilk_migration_lock_release(pool, "worker_1") == 0);

    /* Worker 2 now acquires lock successfully */
    assert(csilk_migration_lock_acquire(pool, "worker_2", 0) == 0);
    assert(csilk_migration_lock_release(pool, "worker_2") == 0);

    csilk_db_pool_free(pool);
    printf("Migration mutex lock concurrency passed.\n");
}

static void
test_fresh_apply_and_status(void)
{
    printf("--- Running Fresh Apply, Status & Idempotence Test ---\n");

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, get_migrations_path(), &engine) == 0 && engine != NULL);

    /* Status before apply */
    csilk_migration_item_t* items = NULL;
    int                     count = 0;
    assert(csilk_migration_status(engine, &items, &count) == 0);
    assert(count >= 21);
    for (int i = 0; i < count; i++) {
        assert(!items[i].is_applied);
        assert(items[i].execution_time_ms == 0);
    }
    free(items);

    /* Apply all migrations */
    int applied = 0;
    assert(csilk_migration_apply(engine, &applied) == 0);
    assert(applied == count);

    /* Status after apply */
    assert(csilk_migration_status(engine, &items, &count) == 0);
    for (int i = 0; i < count; i++) {
        assert(items[i].is_applied);
        assert(items[i].execution_time_ms >= 0);
    }
    free(items);

    /* Verify core tables were created */
    const char* check_tables[] = {
        "users", "categories", "assets", "transactions", "ledgers", "schema_migrations", "ledger_snapshots", "transaction_lots", NULL
    };
    for (int i = 0; check_tables[i] != NULL; i++) {
        const char* params[] = {check_tables[i], NULL};
        csilk_json_t* res = csilk_db_query_param_json(
            pool, "SELECT 1 FROM sqlite_master WHERE type='table' AND name = ?;", params);
        assert(res != NULL && csilk_json_array_size(res) == 1);
        csilk_json_free(res);
    }

    csilk_json_t* fx_col_res = csilk_db_query_json(
        pool, "SELECT fx_rate_to_cny FROM transactions LIMIT 1;");
    assert(fx_col_res != NULL);
    csilk_json_free(fx_col_res);

    csilk_json_t* cost_col_res = csilk_db_query_json(
        pool, "SELECT cost_method FROM assets LIMIT 1;");
    assert(cost_col_res != NULL);
    csilk_json_free(cost_col_res);

    /* Verify V023 reporting query index */
    csilk_json_t* idx_res = csilk_db_query_json(
        pool, "SELECT 1 FROM sqlite_master WHERE type='index' AND name = 'idx_fx_history_currency_date';");
    assert(idx_res != NULL && csilk_json_array_size(idx_res) == 1);
    csilk_json_free(idx_res);

    /* Idempotent second apply */
    int second_applied = 0;
    assert(csilk_migration_apply(engine, &second_applied) == 0);
    assert(second_applied == 0);

    /* Validation passes */
    assert(csilk_migration_validate(engine) == 0);

    csilk_migration_engine_free(engine);
    csilk_db_pool_free(pool);
    printf("Fresh apply, status & idempotence passed.\n");
}

static void
test_tampering_detection(void)
{
    printf("--- Running Tampering Detection Test ---\n");

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, get_migrations_path(), &engine) == 0 && engine != NULL);

    int applied = 0;
    assert(csilk_migration_apply(engine, &applied) == 0);
    assert(applied >= 21);
    assert(csilk_migration_validate(engine) == 0);

    /* Tamper with checksum of V001 in schema_migrations */
    assert(csilk_db_exec(
               pool,
               "UPDATE schema_migrations SET checksum = "
               "'0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef' "
               "WHERE version = 1;") == 0);

    /* Validate must detect tampering */
    assert(csilk_migration_validate(engine) != 0);

    /* Apply must refuse to execute when tampering is detected */
    int new_applied = 0;
    assert(csilk_migration_apply(engine, &new_applied) != 0);

    csilk_migration_engine_free(engine);
    csilk_db_pool_free(pool);
    printf("Tampering detection passed.\n");
}

static void
test_auto_baseline_existing_database(void)
{
    printf("--- Running Auto-Baseline on Pre-existing Database Test ---\n");

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    /* Simulate legacy production database: users table exists, schema_migrations does NOT */
    assert(csilk_db_exec(
               pool,
               "CREATE TABLE users (id INTEGER PRIMARY KEY, username TEXT UNIQUE, password TEXT);"
               "INSERT INTO users (id, username, password) VALUES (1, 'prod_admin', 'hashed_pw');"
               "CREATE TABLE ledgers (id INTEGER PRIMARY KEY, owner_id INTEGER, is_default INTEGER);"
               "INSERT INTO ledgers (id, owner_id, is_default) VALUES (10, 1, 1);"
               "CREATE TABLE categories (id INTEGER PRIMARY KEY, user_id INTEGER, ledger_id INTEGER, "
               "name TEXT, parent_id INTEGER, type TEXT NOT NULL DEFAULT 'asset', sort_order INTEGER DEFAULT 0);"
               "INSERT INTO categories (id, user_id, ledger_id, name) VALUES (20, 1, NULL, 'legacy');"
               "CREATE TABLE assets (id INTEGER PRIMARY KEY, user_id INTEGER, ledger_id INTEGER, category_id INTEGER, currency TEXT DEFAULT 'CNY');"
               "CREATE TABLE asset_price_history (id INTEGER PRIMARY KEY, asset_id INTEGER, price_date DATE, price DECIMAL(18,4), currency TEXT DEFAULT 'CNY', created_at TIMESTAMP);"
               "CREATE TABLE transactions (id INTEGER PRIMARY KEY, user_id INTEGER, ledger_id INTEGER, "
               "asset_id INTEGER, linked_asset_id INTEGER, category_id INTEGER, transaction_type TEXT, amount DECIMAL(18,2), transaction_date TEXT);"
               "CREATE TABLE tags (id INTEGER PRIMARY KEY, user_id INTEGER, name TEXT, color TEXT, created_at TIMESTAMP);"
               "CREATE TABLE daily_expenses (id INTEGER PRIMARY KEY, user_id INTEGER, ledger_id INTEGER, category_id INTEGER, expense_date TEXT);"
               "CREATE TABLE import_rules (id INTEGER PRIMARY KEY, user_id INTEGER, category_id INTEGER);"
               "CREATE TABLE asset_balance_logs (id INTEGER PRIMARY KEY, user_id INTEGER, asset_id INTEGER, delta DECIMAL(18,2), created_at TIMESTAMP);"
               "CREATE TABLE exchange_rate_history (id INTEGER PRIMARY KEY, rate_date TEXT, base_currency TEXT, target_currency TEXT, rate DECIMAL(18,6));"
               "CREATE TABLE exchange_rates (id INTEGER PRIMARY KEY, base_currency TEXT, target_currency TEXT, rate DECIMAL(18,6), updated_at TIMESTAMP);"
               "CREATE TABLE category_seed_state (user_id INTEGER PRIMARY KEY);"
               "INSERT INTO category_seed_state (user_id) VALUES (1);") == 0);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, get_migrations_path(), &engine) == 0 && engine != NULL);
    assert(csilk_migration_engine_set_baseline(engine, 7, "users") == 0);

    /* Apply on existing database triggers auto-baseline */
    int applied = 0;
    assert(csilk_migration_apply(engine, &applied) == 0);

    /* The legacy user and record remain visible after the upgrade. */
    csilk_json_t* cat_res =
        csilk_db_query_json(pool, "SELECT ledger_id FROM categories WHERE id = 20;");
    assert(cat_res != NULL && csilk_json_array_size(cat_res) == 1);
    const csilk_json_t* cat_row = csilk_json_array_get(cat_res, 0);
    assert(csilk_json_as_int64(csilk_json_get(cat_row, "ledger_id"), 0) == 10);
    csilk_json_free(cat_res);

    /* Legacy data is completely preserved */
    csilk_json_t* user_res =
        csilk_db_query_json(pool, "SELECT username FROM users WHERE id = 1;");
    assert(user_res != NULL && csilk_json_array_size(user_res) == 1);
    const csilk_json_t* user_row = csilk_json_array_get(user_res, 0);
    assert(strcmp(csilk_json_string_value(csilk_json_get(user_row, "username")), "prod_admin") == 0);
    csilk_json_free(user_res);

    /* Baseline records are in schema_migrations with execution_time_ms = 0 */
    csilk_migration_item_t* items = NULL;
    int                     count = 0;
    assert(csilk_migration_status(engine, &items, &count) == 0);
    assert(count >= 21);
    for (int i = 0; i < count; i++) {
        if (items[i].version <= 7) {
            assert(items[i].is_applied == true);
            assert(items[i].execution_time_ms == 0);
        }
    }
    free(items);

    /* Validation passes */
    assert(csilk_migration_validate(engine) == 0);

    csilk_migration_engine_free(engine);
    csilk_db_pool_free(pool);
    printf("Auto-baseline on pre-existing database passed.\n");
}

static int
mock_pg_connect(csilk_db_pool_t* pool, const char* dsn)
{
    (void)pool;
    (void)dsn;
    return 0;
}

static int
mock_pg_disconnect(csilk_db_pool_t* pool)
{
    (void)pool;
    return 0;
}

static csilk_db_driver_t s_mock_pg_driver = {
    .name = "postgres",
    .connect = mock_pg_connect,
    .disconnect = mock_pg_disconnect,
};

static void
test_postgres_migration_dialect(void)
{
    printf("--- Running PostgreSQL Migration Dialect Contract Test ---\n");

    csilk_db_driver_t* orig_driver = csilk_db_get_driver("postgres");

    csilk_db_register_driver("postgres", &s_mock_pg_driver);
    csilk_db_pool_t* pool = csilk_db_pool_new("postgres", "mock_dsn");
    assert(pool != NULL);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, get_migrations_path(), &engine) == 0 && engine != NULL);

    csilk_migration_item_t* items = NULL;
    int                     count = 0;
    assert(csilk_migration_discover(engine, &items, &count) == 0);
    assert(count >= 21);
    assert(strstr(items[0].filepath, "postgres") != NULL);

    /* Pin checksums of released PG migrations V026 & V034 so accidental in-place edits fail CI. */
    bool found_v26 = false;
    bool found_v34 = false;
    for (int i = 0; i < count; i++) {
        if (items[i].version == 26) {
            found_v26 = true;
            assert(strcmp(items[i].checksum,
                          "9a01c6efeea743bb4f028884a3046b9092c360b3d3cf29086a902f0e8ed746f6") ==
                   0);
        } else if (items[i].version == 34) {
            found_v34 = true;
            assert(strcmp(items[i].checksum,
                          "46c4b23533fec31c885fca6fb0f2973a9598748a07efc68d35fdefce99503595") ==
                   0);
        }
    }
    assert(found_v26 && found_v34);

    free(items);
    csilk_migration_engine_free(engine);
    csilk_db_pool_free(pool);

    if (orig_driver) {
        csilk_db_register_driver("postgres", orig_driver);
    }
    printf("PostgreSQL migration dialect contract passed.\n");
}

static void
test_db_run_migrations_checksum_diagnostic(void)
{
    printf("--- Running db_run_migrations Checksum Diagnostic Test ---\n");

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    assert(db_run_migrations(pool) == 0);

    assert(csilk_db_exec(pool,
                         "UPDATE schema_migrations SET checksum = 'badhash_v1' WHERE version = 1;"
                         "UPDATE schema_migrations SET checksum = 'badhash_v2' WHERE version = 2;") ==
           0);

    fflush(stderr);
    FILE* tmp = tmpfile();
    assert(tmp != NULL);
    int saved_fd = dup(STDERR_FILENO);
    assert(saved_fd >= 0);
    assert(dup2(fileno(tmp), STDERR_FILENO) >= 0);

    int rc = db_run_migrations(pool);

    fflush(stderr);
    assert(dup2(saved_fd, STDERR_FILENO) >= 0);
    close(saved_fd);

    rewind(tmp);
    char   buf[8192] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, tmp);
    buf[n] = '\0';
    fclose(tmp);

    assert(rc != 0);
    assert(strstr(buf, "Checksum mismatch for V001") != NULL);
    assert(strstr(buf, "db='badhash_v1'") != NULL);
    assert(strstr(buf, "Checksum mismatch for V002") != NULL);
    assert(strstr(buf, "db='badhash_v2'") != NULL);

    csilk_db_pool_free(pool);
    printf("db_run_migrations checksum diagnostic passed.\n");
}

static void
test_reconcile_transient_postgres_checksums(void)
{
    printf("--- Running Transient PG Checksum Reconciliation Test ---\n");

    csilk_db_pool_t* fresh_pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(fresh_pool != NULL);
    /* Missing schema_migrations table is a clean no-op */
    assert(db_reconcile_known_migration_checksums(fresh_pool, "postgres") == 0);
    csilk_db_pool_free(fresh_pool);

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);
    assert(db_run_migrations(pool) == 0);

    static const char* v26_transient =
        "c2985d211f8714443548f60161f69a4a305c6504544db2d907a18e5a76b01253";
    static const char* v26_canonical =
        "9a01c6efeea743bb4f028884a3046b9092c360b3d3cf29086a902f0e8ed746f6";
    static const char* v34_transient =
        "7b378125554f722555f1339caae81384ce4790939049a1a0d8af1f33ba7d79cb";
    static const char* v34_canonical =
        "46c4b23533fec31c885fca6fb0f2973a9598748a07efc68d35fdefce99503595";

    assert(csilk_db_exec(
               pool,
               "UPDATE schema_migrations SET checksum = "
               "'c2985d211f8714443548f60161f69a4a305c6504544db2d907a18e5a76b01253' "
               "WHERE version = 26;"
               "UPDATE schema_migrations SET checksum = "
               "'7b378125554f722555f1339caae81384ce4790939049a1a0d8af1f33ba7d79cb' "
               "WHERE version = 34;"
               "UPDATE schema_migrations SET checksum = 'tampered_v1_checksum' "
               "WHERE version = 1;") == 0);
    (void)v26_transient;
    (void)v34_transient;

    /* SQLite dialect has no transient aliases and stays untouched */
    assert(db_reconcile_known_migration_checksums(pool, NULL) == 0);

    /* Postgres dialect reconciles only the exact V026 & V034 transient hashes */
    assert(db_reconcile_known_migration_checksums(pool, "postgres") == 2);

    csilk_json_t* rows = csilk_db_query_json(
        pool, "SELECT version, checksum FROM schema_migrations WHERE version IN (1, 26, 34) ORDER BY version ASC;");
    assert(rows != NULL && csilk_json_is_array(rows) && csilk_json_array_size(rows) == 3);

    const csilk_json_t* r1 = csilk_json_array_get(rows, 0);
    const csilk_json_t* r26 = csilk_json_array_get(rows, 1);
    const csilk_json_t* r34 = csilk_json_array_get(rows, 2);
    assert(db_get_int(r1, "version") == 1);
    assert(strcmp(csilk_json_get_string(r1, "checksum"), "tampered_v1_checksum") == 0);
    assert(db_get_int(r26, "version") == 26);
    assert(strcmp(csilk_json_get_string(r26, "checksum"), v26_canonical) == 0);
    assert(db_get_int(r34, "version") == 34);
    assert(strcmp(csilk_json_get_string(r34, "checksum"), v34_canonical) == 0);
    csilk_json_free(rows);

    /* Second invocation is idempotent */
    assert(db_reconcile_known_migration_checksums(pool, "postgres") == 0);

    /* Arbitrary tampered V026 checksum is NOT rewritten */
    assert(csilk_db_exec(pool,
                         "UPDATE schema_migrations SET checksum = 'unexpected_tampered_v26' "
                         "WHERE version = 26;") == 0);
    assert(db_reconcile_known_migration_checksums(pool, "postgres") == 0);

    csilk_json_t* chk = csilk_db_query_json(
        pool, "SELECT checksum FROM schema_migrations WHERE version = 26;");
    assert(chk != NULL && csilk_json_is_array(chk) && csilk_json_array_size(chk) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(chk, 0), "checksum"),
                  "unexpected_tampered_v26") == 0);
    csilk_json_free(chk);

    csilk_db_pool_free(pool);
    printf("Transient PG checksum reconciliation passed.\n");
}

int
main(void)
{
    printf("==================================================\n");
    printf("Starting Database Migration Engine Unit Tests\n");
    printf("==================================================\n");

    csilk_db_init();

    test_checksum_normalization();
    test_discovery_and_ordering();
    test_concurrent_lock();
    test_fresh_apply_and_status();
    test_tampering_detection();
    test_auto_baseline_existing_database();
    test_postgres_migration_dialect();
    test_db_run_migrations_checksum_diagnostic();
    test_reconcile_transient_postgres_checksums();

    printf("==================================================\n");
    printf("All Database Migration Engine Tests Passed (100%%)!\n");
    printf("==================================================\n");
    return 0;
}
