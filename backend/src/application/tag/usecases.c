#include "application/tag/usecases.h"
#include "domain/tag/rules.h"
#include "infrastructure/repositories/tag_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <string.h>

int
tag_usecase_list_paged_since(csilk_db_pool_t*          pool,
                             int64_t        user_id,
                             int64_t        page,
                             int64_t        page_size,
                             const char*    updated_since,
                             csilk_json_t** out_list,
                             int64_t*       out_total)
{
    mf_tag_t* tags = NULL;
    size_t    count = 0;
    int64_t   total = 0;
    if (mf_tag_repo_list_paged_since(
            pool, user_id, page, page_size, updated_since, &tags, &count, &total) != 0) {
        return -1;
    }
    csilk_json_t* arr = csilk_json_array();
    for (size_t i = 0; i < count; i++) {
        csilk_json_t* obj = csilk_json_object();
        csilk_json_add_number(obj, "id", (double)tags[i].id);
        csilk_json_add_string(obj, "name", tags[i].name);
        csilk_json_add_string(obj, "color", tags[i].color);
        csilk_json_add_string(obj, "created_at", tags[i].created_at);
        csilk_json_add_string(obj, "updated_at", tags[i].updated_at);
        csilk_json_add_item(arr, obj);
    }
    mf_tag_repo_free_list(tags, count);
    *out_list = arr;
    if (out_total) {
        *out_total = total;
    }
    return 0;
}

int
tag_usecase_list_paged(csilk_db_pool_t*          pool,
                       int64_t        user_id,
                       int64_t        page,
                       int64_t        page_size,
                       csilk_json_t** out_list,
                       int64_t*       out_total)
{
    return tag_usecase_list_paged_since(pool, user_id, page, page_size, NULL, out_list, out_total);
}

int
tag_usecase_list(csilk_db_pool_t* pool, int64_t user_id, csilk_json_t** out_list)
{
    return tag_usecase_list_paged(pool, user_id, 1, 500, out_list, NULL);
}

int
tag_usecase_suggestions(csilk_db_pool_t* pool, int64_t user_id, const char* prefix, csilk_json_t** out_list)
{
    mf_tag_t* tags = NULL;
    size_t    count = 0;
    if (mf_tag_repo_suggestions(pool, user_id, prefix, &tags, &count) != 0) {
        return -1;
    }
    csilk_json_t* arr = csilk_json_array();
    for (size_t i = 0; i < count; i++) {
        csilk_json_t* obj = csilk_json_object();
        csilk_json_add_number(obj, "id", (double)tags[i].id);
        csilk_json_add_string(obj, "name", tags[i].name);
        csilk_json_add_string(obj, "color", tags[i].color);
        csilk_json_add_item(arr, obj);
    }
    mf_tag_repo_free_list(tags, count);
    *out_list = arr;
    return 0;
}

int
tag_usecase_create(csilk_db_pool_t*                   pool,
                   const create_tag_cmd_t* cmd,
                   int64_t*                out_id,
                   tag_usecase_result_t*   out_res)
{
    if (!mf_tag_rule_validate_name(cmd->name)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "标签名称不能为空");
        return -1;
    }
    if (!mf_tag_rule_validate_color(cmd->color)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "颜色格式无效，应为 #RRGGBB");
        return -1;
    }

    char        idem_buf[128] = {0};
    const char* idem_key = NULL;
    if (mf_normalize_idempotency_key(cmd->idempotency_key, idem_buf, sizeof(idem_buf), &idem_key) !=
        0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Idempotency-Key 过长");
        return -1;
    }
    if (idem_key) {
        int64_t existing_id = mf_db_find_id_by_idempotency_key(
            pool, MF_IDEM_TABLE_TAGS, cmd->user_id, idem_key);
        if (existing_id > 0) {
            if (out_id) {
                *out_id = existing_id;
            }
            out_res->code = 0;
            snprintf(out_res->message, sizeof(out_res->message), "OK");
            return 0;
        }
    }

    int rc = mf_tag_repo_create_key(pool, cmd->user_id, cmd->name, cmd->color, idem_key, out_id);
    if (rc != 0 && idem_key) {
        int64_t existing_id = mf_db_find_id_by_idempotency_key(
            pool, MF_IDEM_TABLE_TAGS, cmd->user_id, idem_key);
        if (existing_id > 0) {
            if (out_id) {
                *out_id = existing_id;
            }
            out_res->code = 0;
            snprintf(out_res->message, sizeof(out_res->message), "OK");
            return 0;
        }
    }
    return rc;
}

int
tag_usecase_update(csilk_db_pool_t* pool, const update_tag_cmd_t* cmd, tag_usecase_result_t* out_res)
{
    if (cmd->name && !mf_tag_rule_validate_name(cmd->name)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "标签名称不能为空");
        return -1;
    }
    if (cmd->color && !mf_tag_rule_validate_color(cmd->color)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "颜色格式无效，应为 #RRGGBB");
        return -1;
    }
    int rc = mf_tag_repo_update(pool, cmd->user_id, cmd->tag_id, cmd->name, cmd->color);
    if (rc == 1) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "标签不存在");
    }
    return rc == 1 ? 0 : rc;
}

int
tag_usecase_get(csilk_db_pool_t* pool, int64_t user_id, int64_t tag_id, mf_tag_t* out_tag)
{
    if (!pool || user_id < 0 || tag_id <= 0 || !out_tag) {
        return -1;
    }
    return mf_tag_repo_find_by_id(pool, user_id, tag_id, out_tag);
}

int
tag_usecase_delete(csilk_db_pool_t* pool, const delete_tag_cmd_t* cmd, tag_usecase_result_t* out_res)
{
    int rc = mf_tag_repo_delete(pool, cmd->user_id, cmd->tag_id);
    if (rc == 1) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "标签不存在");
    }
    return rc == 1 ? 0 : rc;
}

typedef struct {
    const char* name;
    const char* color;
} tag_seed_item_t;

#define TAG_SEED_V1 1
#define TAG_SEED_V2 2
#define TAG_SEED_CURRENT TAG_SEED_V2
/* s_default_tags 的前 8 项是 v1 已种入集合；v2 只增量补种其后的 12 项，
 * 避免重建用户已删除/改名的 v1 默认标签。新增批次请追加到数组末尾并提升版本。 */
#define TAG_SEED_V1_COUNT 8

/* 默认标签种子数据：与 category_usecase_seed_defaults 一致放在应用层编排。
 * 名称会被 tags 表的 UNIQUE(user_id, name) 约束去重，颜色仅在新建时生效。 */
static const tag_seed_item_t s_default_tags[] = {
    /* v1 (8) */
    {"固定支出", "#ef4444"},
    {"可报销",   "#3b82f6"},
    {"订阅",     "#8b5cf6"},
    {"家庭",     "#10b981"},
    {"个人",     "#f59e0b"},
    {"人情",     "#ec4899"},
    {"大额",     "#f97316"},
    {"一次性",   "#64748b"},
    /* v2 增量 (12) */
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

void
tag_usecase_seed_defaults(csilk_db_pool_t* pool, int64_t user_id)
{
    if (!pool || user_id <= 0) {
        return;
    }
    int version = mf_tag_repo_seed_version(pool, user_id);
    if (version < 0 || version >= TAG_SEED_CURRENT) {
        return; /* 数据库错误时保守跳过；已是当前版本则无需再种 */
    }

    /* 全新用户种入全部；v1 老用户只补种增量，用户删掉的旧标签不会被重建。
     * 每条语句本身幂等（INSERT OR IGNORE / ON CONFLICT DO NOTHING），
     * 并发或中途失败时下次调用可自愈，无需额外 savepoint 嵌套。 */
    size_t start = (version >= TAG_SEED_V1) ? TAG_SEED_V1_COUNT : 0;
    size_t count = sizeof(s_default_tags) / sizeof(s_default_tags[0]);
    for (size_t i = start; i < count; i++) {
        mf_tag_repo_find_or_create(
            pool, user_id, s_default_tags[i].name, s_default_tags[i].color);
    }
    mf_tag_repo_mark_seeded(pool, user_id, TAG_SEED_CURRENT);
}
