#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/memory_sync.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_ai_memory_decay_merge.db";

static csilk_db_pool_t*
setup_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_decay_merge_32b");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
seed_base_data(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) VALUES "
                         "(1, 'alice', 'h', 'user'), (2, 'bob', 'h', 'user')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
                         "(1, '主账本', 1, 'CNY', 1)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(1, 1, 'owner')") == 0);
}

static void
test_repo_archive_meta_and_restore(csilk_db_pool_t* pool)
{
    printf("Testing repo archive meta, add_hits, restore & upsert reset...\n");

    int64_t primary_id = 0, sec_id = 0, u2_arch = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       1,
                                       "fact",
                                       "primary_fact",
                                       "主要事实",
                                       "持有沪深300定投",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &primary_id) == 0 &&
           primary_id > 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       1,
                                       "fact",
                                       "dup_fact",
                                       "重复事实",
                                       "每月买入沪深300指数",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &sec_id) == 0 &&
           sec_id > 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "u2_only_arch",
                                       "已归档",
                                       "仅归档不参与整理扫描",
                                       "ai",
                                       0,
                                       1,
                                       "archived",
                                       0,
                                       NULL,
                                       0,
                                       &u2_arch) == 0 &&
           u2_arch > 0);

    assert(mf_ai_memory_repo_archive_with_meta(pool, 1, sec_id, "merged_duplicate", primary_id) ==
           0);
    csilk_json_t* archived = mf_ai_memory_repo_get(pool, 1, sec_id);
    assert(archived != NULL);
    assert(strcmp(csilk_json_get_string(archived, "status"), "archived") == 0);
    assert(strcmp(csilk_json_get_string(archived, "archive_reason"), "merged_duplicate") == 0);
    assert(db_get_int(archived, "merged_into_id") == primary_id);
    csilk_json_free(archived);

    assert(mf_ai_memory_repo_add_hits(pool, 1, primary_id, 5) == 0);
    assert(mf_ai_memory_repo_add_hits(pool, 1, primary_id, 0) == 0);
    assert(mf_ai_memory_repo_add_hits(pool, 1, primary_id, -2) == 0);
    csilk_json_t* pri = mf_ai_memory_repo_get(pool, 1, primary_id);
    assert(pri != NULL && db_get_int(pri, "hit_count") == 5);
    csilk_json_free(pri);

    csilk_json_t* restored = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_restore(pool, 1, sec_id, &restored, &code, msg, sizeof(msg)) == 0);
    assert(restored != NULL);
    assert(strcmp(csilk_json_get_string(restored, "status"), "active") == 0);
    assert(strcmp(csilk_json_get_string(restored, "archive_reason"), "") == 0);
    assert(db_get_int(restored, "merged_into_id") == 0);
    csilk_json_free(restored);

    /* Re-archive then re-upsert same key: archive_reason & merged_into_id must reset */
    assert(mf_ai_memory_repo_archive_with_meta(pool, 1, sec_id, "decay_unused", 0) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       1,
                                       "fact",
                                       "dup_fact",
                                       "刷新事实",
                                       "重新激活的指数定投记录",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &sec_id) == 0);
    csilk_json_t* reactivated = mf_ai_memory_repo_get(pool, 1, sec_id);
    assert(reactivated != NULL);
    assert(strcmp(csilk_json_get_string(reactivated, "status"), "active") == 0);
    assert(strcmp(csilk_json_get_string(reactivated, "archive_reason"), "") == 0);
    assert(db_get_int(reactivated, "merged_into_id") == 0);
    csilk_json_free(reactivated);

    csilk_json_t* users = mf_ai_memory_repo_list_consolidation_users(pool, 16);
    assert(users != NULL && csilk_json_is_array(users));
    assert(csilk_json_array_size(users) == 1);
    assert(db_get_int(csilk_json_array_get(users, 0), "user_id") == 1);
    csilk_json_free(users);
}

int
main(void)
{
    ai_memory_distill_pool_init();
    ai_memory_sync_init();

    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);
    test_repo_archive_meta_and_restore(pool);

    ai_memory_distill_pool_shutdown();
    ai_memory_sync_shutdown();
    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("ALL test_ai_memory_decay_merge PASSED\n");
    return 0;
}
