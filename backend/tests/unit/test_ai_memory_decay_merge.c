#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/memory_ranker.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/user_memory.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

static void
format_days_ago(int days_ago, char out[static 32])
{
    time_t    t = time(NULL) - (time_t)days_ago * 86400;
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(out, 32, "%Y-%m-%d %H:%M:%S", &tmv);
}

static void
test_continuous_decay_scoring(csilk_db_pool_t* pool)
{
    printf("Testing continuous half-life decay scoring...\n");

    char today_s[32], d100_s[32], d200_s[32];
    format_days_ago(0, today_s);
    format_days_ago(100, d100_s);
    format_days_ago(200, d200_s);

    assert(ai_memory_days_since_activity(today_s, d100_s, d200_s) == 0);
    assert(ai_memory_days_since_activity(NULL, d100_s, d200_s) >= 99);
    assert(ai_memory_days_since_activity("", "not-a-date", "2099-12-31 00:00:00") == 0);

    assert(fabs(ai_memory_effective_age_days(90, -5) - 90.0) < 1e-6);
    assert(ai_memory_effective_age_days(90, 20) < ai_memory_effective_age_days(90, 0));

    assert(ai_memory_decay_prior("fact", 0, 0) == 8);
    assert(ai_memory_decay_prior("fact", 30, 0) == -3);
    assert(ai_memory_decay_prior("fact", 120, 0) <= -12);
    assert(ai_memory_decay_prior("preference", 0, 0) == 0);
    assert(ai_memory_decay_prior("preference", 180, 0) <= -8);
    int r_prior = ai_memory_decay_prior("rule", 365, 0);
    assert(r_prior >= -4 && r_prior <= 0);

    int64_t fresh_hit_id = 0, stale_unhit_id = 0, pin_id = 0;
    assert(mf_ai_memory_repo_upsert(pool,
                                    1,
                                    1,
                                    "fact",
                                    "decay_order_old",
                                    "基金定投历史记录旧",
                                    "每月15日定投沪深300基金500元",
                                    "ai",
                                    0,
                                    1,
                                    &stale_unhit_id) == 0);
    assert(mf_ai_memory_repo_upsert(pool,
                                    1,
                                    1,
                                    "fact",
                                    "decay_order_fresh",
                                    "基金定投历史记录新",
                                    "每月15日定投沪深300基金500元",
                                    "ai",
                                    0,
                                    1,
                                    &fresh_hit_id) == 0);
    assert(mf_ai_memory_repo_upsert(pool,
                                    1,
                                    1,
                                    "fact",
                                    "decay_order_pin",
                                    "置顶定投事实",
                                    "沪深300基金置顶",
                                    "user",
                                    1,
                                    1,
                                    &pin_id) == 0);

    char sql[512];
    snprintf(sql,
             sizeof(sql),
             "UPDATE ai_user_memories SET updated_at = '%s', created_at = '%s', last_hit_at = NULL "
             "WHERE id IN (%lld, %lld)",
             d100_s,
             d100_s,
             (long long)stale_unhit_id,
             (long long)fresh_hit_id);
    assert(csilk_db_exec(pool, sql) == 0);
    snprintf(sql,
             sizeof(sql),
             "UPDATE ai_user_memories SET last_hit_at = '%s', hit_count = 3 WHERE id = %lld",
             today_s,
             (long long)fresh_hit_id);
    assert(csilk_db_exec(pool, sql) == 0);

    char          prompt[4096];
    csilk_json_t* refs = NULL;
    size_t        plen = ai_user_memory_retrieve_prompt(
        pool, 1, 1, "沪深300基金", NULL, AI_PRIVACY_FULL, 10, prompt, sizeof(prompt), &refs);
    assert(plen > 0 && refs != NULL && csilk_json_array_size(refs) >= 3);
    assert(db_get_int(csilk_json_array_get(refs, 0), "id") == pin_id);

    int fresh_pos = -1, stale_pos = -1;
    for (size_t i = 0; i < csilk_json_array_size(refs); i++) {
        int64_t rid = db_get_int(csilk_json_array_get(refs, i), "id");
        if (rid == fresh_hit_id) {
            fresh_pos = (int)i;
        } else if (rid == stale_unhit_id) {
            stale_pos = (int)i;
        }
    }
    assert(fresh_pos > 0 && stale_pos > 0 && fresh_pos < stale_pos);
    csilk_json_free(refs);
}

static void
set_mem_age_and_hits(csilk_db_pool_t* pool, int64_t id, int days_ago, int64_t hits)
{
    char ts[32], sql[256];
    format_days_ago(days_ago, ts);
    snprintf(sql,
             sizeof(sql),
             "UPDATE ai_user_memories SET updated_at = '%s', created_at = '%s', "
             "last_hit_at = NULL, hit_count = %lld WHERE id = %lld",
             ts,
             ts,
             (long long)hits,
             (long long)id);
    assert(csilk_db_exec(pool, sql) == 0);
}

static void
test_decay_and_candidate_archival(csilk_db_pool_t* pool)
{
    printf("Testing automatic decay archival & stale candidate cleanup...\n");

    int64_t ai_fact_old = 0, ai_fact_hot = 0, ai_pref_old = 0, ai_rule_old = 0, ai_prof_old = 0;
    int64_t usr_fact_old = 0, pin_fact_old = 0, lock_fact_old = 0;
    int64_t cand_old = 0, cand_fresh = 0, cand_usr_old = 0;

    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_ai_fact_old",
                                       "旧AI事实",
                                       "100天未用临时偏好数据",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_fact_old) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_ai_fact_hot",
                                       "高命中AI事实",
                                       "常用基金账户信息",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_fact_hot) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "preference",
                                       "d_ai_pref_old",
                                       "旧AI偏好",
                                       "喜欢短周期图表",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_pref_old) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "rule",
                                       "d_ai_rule_old",
                                       "长期规则",
                                       "单笔风控上限10%",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_rule_old) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "profile",
                                       "d_ai_prof_old",
                                       "长期画像",
                                       "稳健平衡型投资者",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &ai_prof_old) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_usr_fact_old",
                                       "手动事实",
                                       "房贷合同编号12345",
                                       "user",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &usr_fact_old) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_pin_fact_old",
                                       "置顶事实",
                                       "家庭备用金基线30万",
                                       "ai",
                                       1,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &pin_fact_old) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_lock_fact_old",
                                       "锁定事实",
                                       "税号与报销主体",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       1,
                                       NULL,
                                       0,
                                       &lock_fact_old) == 0);

    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_cand_old",
                                       "旧候选",
                                       "候选久未审核",
                                       "ai",
                                       0,
                                       1,
                                       "candidate",
                                       0,
                                       NULL,
                                       0,
                                       &cand_old) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_cand_fresh",
                                       "新候选",
                                       "近期新提炼候选",
                                       "ai",
                                       0,
                                       1,
                                       "candidate",
                                       0,
                                       NULL,
                                       0,
                                       &cand_fresh) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "d_cand_usr_old",
                                       "导入候选",
                                       "用户手动导入候选",
                                       "user",
                                       0,
                                       1,
                                       "candidate",
                                       0,
                                       NULL,
                                       0,
                                       &cand_usr_old) == 0);

    set_mem_age_and_hits(pool, ai_fact_old, 100, 0);
    set_mem_age_and_hits(pool, ai_fact_hot, 100, 20);
    set_mem_age_and_hits(pool, ai_pref_old, 200, 0);
    set_mem_age_and_hits(pool, ai_rule_old, 365, 0);
    set_mem_age_and_hits(pool, ai_prof_old, 365, 0);
    set_mem_age_and_hits(pool, usr_fact_old, 200, 0);
    set_mem_age_and_hits(pool, pin_fact_old, 200, 0);
    set_mem_age_and_hits(pool, lock_fact_old, 200, 0);
    set_mem_age_and_hits(pool, cand_old, 35, 0);
    set_mem_age_and_hits(pool, cand_fresh, 10, 0);
    set_mem_age_and_hits(pool, cand_usr_old, 35, 0);

    csilk_json_t* dry_res = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_consolidate(pool, 2, true, &dry_res, &code, msg, sizeof(msg)) == 0);
    assert(dry_res != NULL);
    assert(db_get_int(dry_res, "decayed_count") == 2);
    assert(db_get_int(dry_res, "candidate_expired_count") == 1);
    csilk_json_free(dry_res);

    /* dry_run must not mutate DB */
    csilk_json_t* check_dry = mf_ai_memory_repo_get(pool, 2, ai_fact_old);
    assert(check_dry != NULL && strcmp(csilk_json_get_string(check_dry, "status"), "active") == 0);
    csilk_json_free(check_dry);

    csilk_json_t* run_res = NULL;
    assert(mf_memory_usecase_consolidate(pool, 2, false, &run_res, &code, msg, sizeof(msg)) == 0);
    assert(run_res != NULL);
    assert(db_get_int(run_res, "decayed_count") == 2);
    assert(db_get_int(run_res, "candidate_expired_count") == 1);
    csilk_json_free(run_res);

    const int64_t should_decay[2] = {ai_fact_old, ai_pref_old};
    for (int i = 0; i < 2; i++) {
        csilk_json_t* r = mf_ai_memory_repo_get(pool, 2, should_decay[i]);
        assert(r && strcmp(csilk_json_get_string(r, "status"), "archived") == 0);
        assert(strcmp(csilk_json_get_string(r, "archive_reason"), "decay_unused") == 0);
        csilk_json_free(r);
    }
    const int64_t should_stay_active[5] = {
        ai_fact_hot, ai_rule_old, ai_prof_old, usr_fact_old, pin_fact_old};
    for (int i = 0; i < 5; i++) {
        csilk_json_t* r = mf_ai_memory_repo_get(pool, 2, should_stay_active[i]);
        assert(r && strcmp(csilk_json_get_string(r, "status"), "active") == 0);
        csilk_json_free(r);
    }
    csilk_json_t* r_lock = mf_ai_memory_repo_get(pool, 2, lock_fact_old);
    assert(r_lock && strcmp(csilk_json_get_string(r_lock, "status"), "active") == 0);
    csilk_json_free(r_lock);

    csilk_json_t* r_cand_old = mf_ai_memory_repo_get(pool, 2, cand_old);
    assert(r_cand_old && strcmp(csilk_json_get_string(r_cand_old, "status"), "archived") == 0);
    assert(strcmp(csilk_json_get_string(r_cand_old, "archive_reason"), "candidate_expired") == 0);
    csilk_json_free(r_cand_old);

    csilk_json_t* r_cand_fresh = mf_ai_memory_repo_get(pool, 2, cand_fresh);
    assert(r_cand_fresh && strcmp(csilk_json_get_string(r_cand_fresh, "status"), "candidate") == 0);
    csilk_json_free(r_cand_fresh);

    csilk_json_t* r_cand_usr = mf_ai_memory_repo_get(pool, 2, cand_usr_old);
    assert(r_cand_usr && strcmp(csilk_json_get_string(r_cand_usr, "status"), "candidate") == 0);
    csilk_json_free(r_cand_usr);

    /* Verify outbox delete enqueued for archived active items */
    csilk_json_t* ob = mf_ai_memory_outbox_fetch_pending(pool, 32);
    assert(ob != NULL && csilk_json_array_size(ob) >= 2);
    csilk_json_free(ob);
}

static void
test_maintenance_consolidation_and_dry_run(csilk_db_pool_t* pool)
{
    printf("Testing maintenance 24h consolidation & dry_run isolation...\n");

    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) "
                         "VALUES (4, 'dave', 'h', 'user')") == 0);
    int64_t f_old = 0, p_a = 0, p_b = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       4,
                                       0,
                                       "fact",
                                       "m_maint_old",
                                       "陈旧事实",
                                       "一百天前的单次消费备注记录",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &f_old) == 0);
    set_mem_age_and_hits(pool, f_old, 100, 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       4,
                                       0,
                                       "preference",
                                       "m_maint_pa",
                                       "记账习惯一",
                                       "默认记录消费时备注商家名称",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &p_a) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       4,
                                       0,
                                       "preference",
                                       "m_maint_pb",
                                       "记账习惯二",
                                       "默认记录消费时备注商家名称与地点",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       &p_b) == 0);

    csilk_json_t* ob_before = mf_ai_memory_outbox_fetch_pending(pool, 128);
    size_t        ob_cnt_before = ob_before ? csilk_json_array_size(ob_before) : 0;
    if (ob_before) {
        csilk_json_free(ob_before);
    }

    csilk_json_t* dry_resp = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_consolidate(pool, 4, true, &dry_resp, &code, msg, sizeof(msg)) == 0);
    assert(dry_resp != NULL);
    assert(db_get_int(dry_resp, "decayed_count") == 1);
    assert(db_get_int(dry_resp, "merged_clusters") == 1);
    csilk_json_free(dry_resp);

    csilk_json_t* r_fold = mf_ai_memory_repo_get(pool, 4, f_old);
    csilk_json_t* r_pa = mf_ai_memory_repo_get(pool, 4, p_a);
    assert(r_fold && strcmp(csilk_json_get_string(r_fold, "status"), "active") == 0);
    assert(r_pa && strcmp(csilk_json_get_string(r_pa, "status"), "active") == 0);
    csilk_json_free(r_fold);
    csilk_json_free(r_pa);

    csilk_json_t* ob_after_dry = mf_ai_memory_outbox_fetch_pending(pool, 128);
    size_t        ob_cnt_dry = ob_after_dry ? csilk_json_array_size(ob_after_dry) : 0;
    if (ob_after_dry) {
        csilk_json_free(ob_after_dry);
    }
    assert(ob_cnt_dry == ob_cnt_before);

    assert(ai_memory_sync_maintenance(pool) >= 0);

    r_fold = mf_ai_memory_repo_get(pool, 4, f_old);
    r_pa = mf_ai_memory_repo_get(pool, 4, p_a);
    csilk_json_t* r_pb = mf_ai_memory_repo_get(pool, 4, p_b);
    assert(r_fold && strcmp(csilk_json_get_string(r_fold, "status"), "archived") == 0);
    assert(strcmp(csilk_json_get_string(r_fold, "archive_reason"), "decay_unused") == 0);
    assert(r_pa && strcmp(csilk_json_get_string(r_pa, "status"), "archived") == 0);
    assert(strcmp(csilk_json_get_string(r_pa, "archive_reason"), "merged_duplicate") == 0);
    assert(r_pb && strcmp(csilk_json_get_string(r_pb, "status"), "active") == 0);
    csilk_json_free(r_fold);
    csilk_json_free(r_pa);
    csilk_json_free(r_pb);
}

static void
test_user_scoped_expired_cleanup(csilk_db_pool_t* pool)
{
    printf("Testing user-scoped archive_expired during consolidate...\n");

    int64_t u1_exp = 0, u2_exp = 0;
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       1,
                                       0,
                                       "fact",
                                       "u1_exp_k",
                                       "用户1已过期",
                                       "仅本周有效临时提醒",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       "2020-01-01",
                                       0,
                                       &u1_exp) == 0);
    assert(mf_ai_memory_repo_upsert_ex(pool,
                                       2,
                                       0,
                                       "fact",
                                       "u2_exp_k",
                                       "用户2已过期",
                                       "用户2的过期事实不应被用户1归档",
                                       "ai",
                                       0,
                                       1,
                                       "active",
                                       0,
                                       "2020-01-01",
                                       0,
                                       &u2_exp) == 0);

    csilk_json_t* res = NULL;
    int           code = 0;
    char          msg[128] = {0};
    assert(mf_memory_usecase_consolidate(pool, 1, false, &res, &code, msg, sizeof(msg)) == 0);
    csilk_json_free(res);

    csilk_json_t* r1 = mf_ai_memory_repo_get(pool, 1, u1_exp);
    csilk_json_t* r2 = mf_ai_memory_repo_get(pool, 2, u2_exp);
    assert(r1 && strcmp(csilk_json_get_string(r1, "status"), "archived") == 0);
    /* User 1 consolidate must NOT mutate User 2's expired memory */
    assert(r2 && strcmp(csilk_json_get_string(r2, "status"), "active") == 0);
    csilk_json_free(r1);
    csilk_json_free(r2);
}

int
main(void)
{
    ai_memory_distill_pool_init();
    ai_memory_sync_init();

    csilk_db_pool_t* pool = setup_db();
    seed_base_data(pool);
    test_repo_archive_meta_and_restore(pool);
    test_continuous_decay_scoring(pool);
    test_decay_and_candidate_archival(pool);
    test_maintenance_consolidation_and_dry_run(pool);
    test_user_scoped_expired_cleanup(pool);

    ai_memory_distill_pool_shutdown();
    ai_memory_sync_shutdown();
    csilk_db_pool_free(pool);
    unlink(TEST_DB_PATH);
    printf("ALL test_ai_memory_decay_merge PASSED\n");
    return 0;
}
