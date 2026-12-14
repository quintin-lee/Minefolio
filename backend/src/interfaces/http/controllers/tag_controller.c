#include "interfaces/http/controllers/tag_controller.h"
#include "application/sync/usecases.h"
#include "application/tag/usecases.h"
#include "application/tag/commands.h"
#include "domain/tag/entity.h"
#include "common/response.h"
#include "common/ctx.h"
#include "common/db.h"

void
api_tags_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    /* 懒种子：长期会话/同步拉取场景下也能补种默认标签 */
    tag_usecase_seed_defaults(db_get_pool(), user_id);

    /* Single tag by ID */
    const char* id_str = csilk_ctx_get_param(c, "id");
    if (id_str) {
        int64_t tag_id = parse_query_int_strict(id_str, -1);
        if (tag_id <= 0) {
            respond_bad_request(c, "无效的标签 id");
            return;
        }
        mf_tag_t tag = {0};
        int      rc = tag_usecase_get(db_get_pool(), user_id, tag_id, &tag);
        if (rc == 1) {
            respond_not_found(c);
            return;
        }
        if (rc != 0) {
            respond_error(c, 500, "查询失败");
            return;
        }
        csilk_json_t* obj = csilk_json_object();
        csilk_json_add_number(obj, "id", (double)tag.id);
        csilk_json_add_string(obj, "name", tag.name);
        csilk_json_add_string(obj, "color", tag.color);
        csilk_json_add_string(obj, "created_at", tag.created_at);
        csilk_json_add_string(obj, "updated_at", tag.updated_at);
        respond_ok(c, obj);
        return;
    }

    /* List paginated tags */
    int64_t page = 1;
    int64_t page_size = 20;
    parse_page_params(c, &page, &page_size);
    const char* updated_since = csilk_ctx_get_query(c, "updated_since");

    csilk_json_t* list = NULL;
    int64_t       total = 0;
    if (tag_usecase_list_paged_since(
            db_get_pool(), user_id, page, page_size, updated_since, &list, &total) != 0) {
        respond_error(c, 500, "查询标签列表失败");
        return;
    }
    respond_page_ok(c, list ? list : csilk_json_array(), total, page, page_size);
}

void
api_tags_create(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    create_tag_cmd_t cmd = {
        .user_id = user_id,
        .name = csilk_json_get_string(body, "name"),
        .color = csilk_json_get_string(body, "color"),
        .idempotency_key = csilk_ctx_get_header(c, "Idempotency-Key"),
    };

    int64_t              new_id = 0;
    tag_usecase_result_t res = {0};
    int                  rc = tag_usecase_create(db_get_pool(), &cmd, &new_id, &res);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_number(resp, "id", (double)new_id);
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "创建标签失败");
    }
}

void
api_tags_update(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    int64_t     tag_id = parse_query_int_strict(id_str, -1);
    if (tag_id <= 0) {
        respond_bad_request(c, "缺少或无效的 id");
        return;
    }

    csilk_json_t* conflict_data = NULL;
    if (sync_usecase_check_optimistic_lock(db_get_pool(),
                                           MF_IDEM_TABLE_TAGS,
                                           tag_id,
                                           user_id,
                                           0,
                                           csilk_ctx_get_header(c, "If-Match"),
                                           &conflict_data) == 1) {
        respond_error_key_data(
            c, 1004, "conflict", "记录已被其他设备更新，请刷新后重试", conflict_data);
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    update_tag_cmd_t cmd = {
        .user_id = user_id,
        .tag_id = tag_id,
        .name = csilk_json_get_string(body, "name"),
        .color = csilk_json_get_string(body, "color"),
    };

    tag_usecase_result_t res = {0};
    int                  rc = tag_usecase_update(db_get_pool(), &cmd, &res);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0) {
        respond_ok_null(c);
    } else if (res.code == 1003) {
        respond_not_found(c);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "更新标签失败");
    }
}

void
api_tags_delete(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    int64_t     tag_id = parse_query_int_strict(id_str, -1);
    if (tag_id <= 0) {
        respond_bad_request(c, "缺少或无效的 id");
        return;
    }

    csilk_json_t* conflict_data = NULL;
    if (sync_usecase_check_optimistic_lock(db_get_pool(),
                                           MF_IDEM_TABLE_TAGS,
                                           tag_id,
                                           user_id,
                                           0,
                                           csilk_ctx_get_header(c, "If-Match"),
                                           &conflict_data) == 1) {
        respond_error_key_data(
            c, 1004, "conflict", "记录已被其他设备更新，请刷新后重试", conflict_data);
        return;
    }

    delete_tag_cmd_t cmd = {
        .user_id = user_id,
        .tag_id = tag_id,
    };

    tag_usecase_result_t res = {0};
    int                  rc = tag_usecase_delete(db_get_pool(), &cmd, &res);

    if (rc == 0 && res.code == 0) {
        sync_usecase_record_tombstone(db_get_pool(), user_id, 0, "tags", tag_id);
        respond_ok_null(c);
    } else if (res.code == 1003) {
        respond_not_found(c);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "删除标签失败");
    }
}

void
api_tags_suggestions(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    /* 懒种子：记账输入联想里也能看到默认标签 */
    tag_usecase_seed_defaults(db_get_pool(), user_id);

    const char*   q = csilk_ctx_get_query(c, "q");
    csilk_json_t* list = NULL;
    if (tag_usecase_suggestions(db_get_pool(), user_id, q, &list) != 0) {
        respond_error(c, 500, "查询标签建议失败");
        return;
    }
    respond_ok(c, list ? list : csilk_json_array());
}

/* Backward-compatibility aliases */
void
tags_list(csilk_ctx_t* c)
{
    api_tags_list(c);
}
void
tags_create(csilk_ctx_t* c)
{
    api_tags_create(c);
}
void
tags_update(csilk_ctx_t* c)
{
    api_tags_update(c);
}
void
tags_delete(csilk_ctx_t* c)
{
    api_tags_delete(c);
}
void
tags_suggestions(csilk_ctx_t* c)
{
    api_tags_suggestions(c);
}

void
register_tag_routes(csilk_app_t* app)
{
    csilk_app_get_ext(app,
                      "/api/tags",
                      api_tags_list,
                      nullptr,
                      "tag_resp_t",
                      "List tags",
                      "Returns all tags for the current user");
    csilk_app_post_ext(app,
                       "/api/tags",
                       api_tags_create,
                       "tag_req_t",
                       "tag_resp_t",
                       "Create tag",
                       "Create a new tag");
    csilk_app_put_ext(app,
                      "/api/tags/:id",
                      api_tags_update,
                      "tag_req_t",
                      "tag_resp_t",
                      "Update tag",
                      "Update an existing tag by ID");
    csilk_app_delete_ext(app,
                         "/api/tags/:id",
                         api_tags_delete,
                         nullptr,
                         nullptr,
                         "Delete tag",
                         "Delete a tag by ID");
    csilk_app_get_ext(app,
                      "/api/tags/suggestions",
                      api_tags_suggestions,
                      nullptr,
                      "tag_resp_t",
                      "Tag suggestions",
                      "Returns tag suggestions for autocomplete");
}
