#include "test_db_setup.h"

#include "common/db.h"

#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char*
find_sql_root(void)
{
    static const char* candidates[] = { "sql", "../sql", "backend/sql" };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        char probe[512];
        snprintf(probe, sizeof(probe), "%s/migration.sql", candidates[i]);
        if (access(probe, R_OK) == 0) return candidates[i];
    }
    fprintf(stderr, "mf_test_db_setup: cannot locate sql/migration.sql from cwd\n");
    return NULL;
}

static int
apply_sql_file(csilk_db_pool_t* pool, const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "mf_test_db_setup: cannot open %s\n", path);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long sz = ftell(f);
    if (sz <= 0) {
        fclose(f);
        return -1;
    }
    rewind(f);
    char* sql = malloc((size_t)sz + 1);
    if (!sql) {
        fclose(f);
        return -1;
    }
    size_t n = fread(sql, 1, (size_t)sz, f);
    sql[n] = '\0';
    fclose(f);

    int rc = csilk_db_exec(pool, sql);
    if (rc != 0) fprintf(stderr, "mf_test_db_setup: failed to execute %s\n", path);
    free(sql);
    return rc;
}

csilk_db_pool_t*
mf_test_db_setup(const char* db_path)
{
    const char* sql_root = find_sql_root();
    if (!sql_root) return NULL;

    const char* driver = getenv("MINEFOLIO_DB_DRIVER");
    int         sqlite = (!driver || strcmp(driver, "sqlite") == 0);
    if (sqlite) {
        if (db_path) unlink(db_path);
        setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
        if (db_path) setenv("MINEFOLIO_DB_DSN", db_path, 1);
    }
    if (!getenv("MINEFOLIO_JWT_SECRET"))
        setenv("MINEFOLIO_JWT_SECRET", "mf_test_jwt_secret_32bytes_minimum", 1);

    csilk_db_pool_t* pool = NULL;
    if (db_init(&pool) != 0 || !pool) {
        fprintf(stderr, "mf_test_db_setup: db_init failed\n");
        return NULL;
    }

    /* sql/migration.sql is a full schema snapshot; applying it before the
     * incremental V*.sql files would re-add columns/indexes and fail. Build a
     * fresh test DB strictly from the migration chain instead. */
    char pattern[512];
    snprintf(pattern, sizeof(pattern),
             "%s/migrations/%s/V*.sql", sql_root, sqlite ? "sqlite" : "postgres");
    glob_t g;
    int    rc = glob(pattern, 0, NULL, &g);
    if (rc == 0) {
        /* glob() sorts lexically; V001..V999 are zero-padded, so this is version order. */
        for (size_t i = 0; i < g.gl_pathc; i++) {
            if (apply_sql_file(pool, g.gl_pathv[i]) != 0) {
                rc = -1;
                break;
            }
        }
        globfree(&g);
    }
    if (rc != 0 && rc != GLOB_NOMATCH) {
        fprintf(stderr, "mf_test_db_setup: glob %s failed (%d)\n", pattern, rc);
        return NULL;
    }

    if (sqlite) csilk_db_exec(pool, "PRAGMA foreign_keys = ON");
    return pool;
}
