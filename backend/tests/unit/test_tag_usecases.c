#include "application/tag/usecases.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/tag_repo_impl.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_tag_usecases.db";

static int
find_tag_by_name(csilk_db_pool_t* pool, int64_t user_id, const char* name, mf_tag_t* out)
{
    mf_tag_t* list = NULL;
    size_t    count = 0;
    if (mf_tag_repo_list(pool, user_id, &list, &count) != 0) {
        return -1;
    }
    int found = 0;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list[i].name, name) == 0) {
            *out = list[i];
            found = 1;
            break;
        }
    }
    mf_tag_repo_free_list(list, count);
    return found;
}

static csilk_db_pool_t* setup_test_db(void) {
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_tag_usecases_32b_long!");

    csilk_db_pool_t* pool = NULL;
    int rc = db_init(&pool);
    assert(rc == 0 && pool != NULL);

    rc = db_run_migrations(pool);
    assert(rc == 0);

    return pool;
}

int main(void) {
    printf("=== Starting Tag Usecases & Repository Tests ===\n");
    csilk_db_pool_t* pool = setup_test_db();

    int64_t user_id = 0;
    int rc = mf_auth_repo_create(pool, "tag_tester", "hash_tag_123456", &user_id);
    assert(rc == 0 && user_id > 0);

    // 1. tag_usecase_create validation failures
    tag_usecase_result_t res;
    int64_t out_id = 0;

    // Empty name
    create_tag_cmd_t cmd_fail1 = {.user_id = user_id, .name = "", .color = "#1890ff"};
    rc = tag_usecase_create(pool, &cmd_fail1, &out_id, &res);
    assert(rc != 0 && res.code == 1002);

    // Invalid color
    create_tag_cmd_t cmd_fail2 = {.user_id = user_id, .name = "餐饮", .color = "blue"};
    rc = tag_usecase_create(pool, &cmd_fail2, &out_id, &res);
    assert(rc != 0 && res.code == 1002);

    // 2. tag_usecase_create success
    create_tag_cmd_t cmd_ok1 = {.user_id = user_id, .name = "餐饮", .color = "#1890ff"};
    rc = tag_usecase_create(pool, &cmd_ok1, &out_id, &res);
    assert(rc == 0 && out_id > 0);
    int64_t tag1_id = out_id;
    printf("  [OK] tag_usecase_create created tag1_id=%lld\n", (long long)tag1_id);

    int64_t tag2_id = 0;
    create_tag_cmd_t cmd_ok2 = {.user_id = user_id, .name = "餐馆打卡", .color = "#52c41a"};
    rc = tag_usecase_create(pool, &cmd_ok2, &tag2_id, &res);
    assert(rc == 0 && tag2_id > 0);

    int64_t tag3_id = 0;
    create_tag_cmd_t cmd_ok3 = {.user_id = user_id, .name = "旅游出行", .color = ""};
    rc = tag_usecase_create(pool, &cmd_ok3, &tag3_id, &res);
    assert(rc == 0 && tag3_id > 0);

    // 3. tag_usecase_list
    csilk_json_t* list = NULL;
    rc = tag_usecase_list(pool, user_id, &list);
    assert(rc == 0 && list != NULL);
    assert(csilk_json_array_size(list) == 3);
    csilk_json_free(list);
    printf("  [OK] tag_usecase_list returned 3 tags\n");

    csilk_json_t* p1 = NULL;
    int64_t       t_total = 0;
    rc = tag_usecase_list_paged(pool, user_id, 1, 2, &p1, &t_total);
    assert(rc == 0 && p1 != NULL && t_total == 3 && csilk_json_array_size(p1) == 2);
    csilk_json_free(p1);
    csilk_json_t* p2 = NULL;
    rc = tag_usecase_list_paged(pool, user_id, 2, 2, &p2, &t_total);
    assert(rc == 0 && p2 != NULL && t_total == 3 && csilk_json_array_size(p2) == 1);
    csilk_json_free(p2);
    printf("  [OK] tag_usecase_list_paged pagination verified\n");

    // 4. tag_usecase_suggestions
    csilk_json_t* sugg = NULL;
    rc = tag_usecase_suggestions(pool, user_id, "餐", &sugg);
    assert(rc == 0 && sugg != NULL);
    assert(csilk_json_array_size(sugg) == 2);
    csilk_json_free(sugg);
    printf("  [OK] tag_usecase_suggestions prefix '餐' matched 2 tags\n");

    // 5. find_by_id
    mf_tag_t tag_ent = {0};
    rc = mf_tag_repo_find_by_id(pool, user_id, tag1_id, &tag_ent);
    assert(rc == 0);
    assert(tag_ent.id == tag1_id);
    assert(strcmp(tag_ent.name, "餐饮") == 0);
    assert(strcmp(tag_ent.color, "#1890ff") == 0);

    rc = mf_tag_repo_find_by_id(pool, user_id, 999999, &tag_ent);
    assert(rc == 1); // not found

    // 6. tag_usecase_update
    update_tag_cmd_t upd_cmd = {
        .user_id = user_id,
        .tag_id = tag1_id,
        .name = "美食餐饮",
        .color = "#ff4d4f",
    };
    rc = tag_usecase_update(pool, &upd_cmd, &res);
    assert(rc == 0);

    rc = mf_tag_repo_find_by_id(pool, user_id, tag1_id, &tag_ent);
    assert(rc == 0);
    assert(strcmp(tag_ent.name, "美食餐饮") == 0);
    assert(strcmp(tag_ent.color, "#ff4d4f") == 0);
    printf("  [OK] tag_usecase_update successfully changed name and color\n");

    // Update non-existent
    upd_cmd.tag_id = 999999;
    tag_usecase_update(pool, &upd_cmd, &res);
    assert(res.code == 1003);

    // 7. tag_usecase_delete
    delete_tag_cmd_t del_cmd = {.user_id = user_id, .tag_id = tag3_id};
    rc = tag_usecase_delete(pool, &del_cmd, &res);
    assert(rc == 0);

    rc = mf_tag_repo_find_by_id(pool, user_id, tag3_id, &tag_ent);
    assert(rc == 1); // deleted

    // Delete non-existent
    del_cmd.tag_id = 999999;
    tag_usecase_delete(pool, &del_cmd, &res);
    assert(res.code == 1003);
    printf("  [OK] tag_usecase_delete verified\n");

    // 8. 默认标签种子：v1 (8) + v2 增量 (12) = 20 个
    static const struct {
        const char* name;
        const char* color;
    } default_tags[] = {
        /* v1 */
        {"固定支出", "#ef4444"},
        {"可报销",   "#3b82f6"},
        {"订阅",     "#8b5cf6"},
        {"家庭",     "#10b981"},
        {"个人",     "#f59e0b"},
        {"人情",     "#ec4899"},
        {"大额",     "#f97316"},
        {"一次性",   "#64748b"},
        /* v2 增量 */
        {"必需品",   "#0ea5e9"},
        {"改善型",   "#14b8a6"},
        {"冲动消费", "#f43f5e"},
        {"待核对",   "#eab308"},
        {"分摊AA",   "#a855f7"},
        {"工作相关", "#6366f1"},
        {"旅行度假", "#06b6d4"},
        {"医疗健康", "#84cc16"},
        {"学习成长", "#22c55e"},
        {"宠物",     "#d946ef"},
        {"礼物",     "#fb7185"},
        {"退款",     "#94a3b8"},
    };
    const size_t default_count = sizeof(default_tags) / sizeof(default_tags[0]);
    const size_t v1_count = 8;
    assert(default_count == 20);

    assert(mf_tag_repo_seed_version(pool, user_id) == 0);
    tag_usecase_seed_defaults(pool, user_id);
    assert(mf_tag_repo_seed_version(pool, user_id) == 2);

    for (size_t i = 0; i < default_count; i++) {
        mf_tag_t t = {0};
        assert(find_tag_by_name(pool, user_id, default_tags[i].name, &t) == 1);
        assert(strcmp(t.color, default_tags[i].color) == 0);
    }
    /* 用户已有的自定义标签不被覆盖/删除 */
    assert(find_tag_by_name(pool, user_id, "美食餐饮", &(mf_tag_t){0}) == 1);
    assert(find_tag_by_name(pool, user_id, "餐馆打卡", &(mf_tag_t){0}) == 1);

    size_t seeded_count = 0;
    {
        mf_tag_t* all = NULL;
        size_t    n = 0;
        assert(mf_tag_repo_list(pool, user_id, &all, &n) == 0);
        seeded_count = n;
        mf_tag_repo_free_list(all, n);
    }
    assert(seeded_count == 2 + default_count);
    printf("  [OK] tag_usecase_seed_defaults seeded %zu default tags (v2)\n", default_count);

    /* 二次调用幂等：不产生重复行 */
    tag_usecase_seed_defaults(pool, user_id);
    {
        mf_tag_t* all = NULL;
        size_t    n = 0;
        assert(mf_tag_repo_list(pool, user_id, &all, &n) == 0);
        assert(n == seeded_count);
        mf_tag_repo_free_list(all, n);
    }
    printf("  [OK] tag_usecase_seed_defaults is idempotent\n");

    /* 用户删除默认标签后不会被重新种入（版本已是当前版本） */
    mf_tag_t sub_tag = {0};
    assert(find_tag_by_name(pool, user_id, "订阅", &sub_tag) == 1);
    delete_tag_cmd_t del_default = {.user_id = user_id, .tag_id = sub_tag.id};
    assert(tag_usecase_delete(pool, &del_default, &res) == 0);
    tag_usecase_seed_defaults(pool, user_id);
    assert(find_tag_by_name(pool, user_id, "订阅", &(mf_tag_t){0}) == 0);
    printf("  [OK] deleted default tag is not re-seeded\n");

    /* 9. 用户隔离：第二个用户独立获得 20 个默认标签 */
    int64_t user2_id = 0;
    assert(mf_auth_repo_create(pool, "tag_tester_2", "hash_tag_654321", &user2_id) == 0);
    assert(user2_id > 0 && user2_id != user_id);
    assert(mf_tag_repo_seed_version(pool, user2_id) == 0);
    tag_usecase_seed_defaults(pool, user2_id);
    assert(mf_tag_repo_seed_version(pool, user2_id) == 2);
    {
        mf_tag_t* all = NULL;
        size_t    n = 0;
        assert(mf_tag_repo_list(pool, user2_id, &all, &n) == 0);
        assert(n == default_count);
        mf_tag_repo_free_list(all, n);
    }
    for (size_t i = 0; i < default_count; i++) {
        assert(find_tag_by_name(pool, user2_id, default_tags[i].name, &(mf_tag_t){0}) == 1);
    }
    /* 第一个用户的自定义标签不会串到第二个用户 */
    assert(find_tag_by_name(pool, user2_id, "美食餐饮", &(mf_tag_t){0}) == 0);
    printf("  [OK] default tag seed is isolated per user\n");

    /* 10. v1 老用户增量补种：只补 12 个新增标签，不重建已删除的 v1 标签 */
    int64_t user3_id = 0;
    assert(mf_auth_repo_create(pool, "tag_tester_3", "hash_tag_111222", &user3_id) == 0);
    assert(user3_id > 0);
    for (size_t i = 0; i < v1_count; i++) {
        assert(mf_tag_repo_find_or_create(
                   pool, user3_id, default_tags[i].name, default_tags[i].color) > 0);
    }
    mf_tag_repo_mark_seeded(pool, user3_id, 1);
    assert(mf_tag_repo_seed_version(pool, user3_id) == 1);

    /* 删掉一个 v1 标签，模拟用户主动清理 */
    mf_tag_t family_tag = {0};
    assert(find_tag_by_name(pool, user3_id, "家庭", &family_tag) == 1);
    delete_tag_cmd_t del_v1 = {.user_id = user3_id, .tag_id = family_tag.id};
    assert(tag_usecase_delete(pool, &del_v1, &res) == 0);

    tag_usecase_seed_defaults(pool, user3_id);
    assert(mf_tag_repo_seed_version(pool, user3_id) == 2);
    assert(find_tag_by_name(pool, user3_id, "家庭", &(mf_tag_t){0}) == 0);
    for (size_t i = v1_count; i < default_count; i++) {
        mf_tag_t t = {0};
        assert(find_tag_by_name(pool, user3_id, default_tags[i].name, &t) == 1);
        assert(strcmp(t.color, default_tags[i].color) == 0);
    }
    {
        mf_tag_t* all = NULL;
        size_t    n = 0;
        assert(mf_tag_repo_list(pool, user3_id, &all, &n) == 0);
        assert(n == v1_count - 1 + (default_count - v1_count));
        mf_tag_repo_free_list(all, n);
    }
    /* 再次调用不再产生变化 */
    tag_usecase_seed_defaults(pool, user3_id);
    {
        mf_tag_t* all = NULL;
        size_t    n = 0;
        assert(mf_tag_repo_list(pool, user3_id, &all, &n) == 0);
        assert(n == v1_count - 1 + (default_count - v1_count));
        mf_tag_repo_free_list(all, n);
    }
    printf("  [OK] v1 user receives only v2 delta without rebuilding deleted v1 tags\n");

    // 11. Idempotency-Key deduplication on tag create
    int64_t          tag_idem_1 = 0, tag_idem_2 = 0;
    create_tag_cmd_t cmd_tag_idem = {
        .user_id = user_id,
        .name = "幂等标签",
        .color = "#10b981",
        .idempotency_key = "sync:tags:11111111-2222-4333-8444-555555555555",
    };
    rc = tag_usecase_create(pool, &cmd_tag_idem, &tag_idem_1, &res);
    assert(rc == 0 && tag_idem_1 > 0);
    rc = tag_usecase_create(pool, &cmd_tag_idem, &tag_idem_2, &res);
    assert(rc == 0 && tag_idem_2 == tag_idem_1);
    printf("  [OK] tag_usecase_create idempotency_key deduplication verified\n");

    printf("=== Tag Usecases & Repository Tests Passed ===\n");
    return 0;
}
