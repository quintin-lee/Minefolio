#ifndef MINEFOLIO_TEST_DB_SETUP_H
#define MINEFOLIO_TEST_DB_SETUP_H

#include <csilk/drivers/db.h>

/*
 * Build a fresh test database from sql/migration.sql plus every V*.sql in the
 * active dialect's migrations directory (globbed and applied in version
 * order). For SQLite, db_path is unlinked first and becomes MINEFOLIO_DB_DSN;
 * for PostgreSQL the caller-supplied DSN env vars are used.
 *
 * Returns the initialized global pool (see db_get_pool()) or NULL on failure.
 */
csilk_db_pool_t* mf_test_db_setup(const char* db_path);

#endif /* MINEFOLIO_TEST_DB_SETUP_H */
