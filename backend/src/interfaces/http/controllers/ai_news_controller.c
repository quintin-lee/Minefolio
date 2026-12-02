/**
 * @file ai_news_controller.c
 * @brief AI 每日资讯分析报告 HTTP 端点 (多账本 RBAC 与持仓隔离)
 *
 * GET    /api/ai/news?limit=7          获取指定账本最近报告列表
 * GET    /api/ai/news/:date            获取指定账本指定日期报告
 * POST   /api/ai/news/trigger          手动触发指定账本分析
 * DELETE /api/ai/news/:id              删除指定账本的某条市场脉搏报告
 */
#include "interfaces/http/controllers/ai_news_controller.h"
#include "services/ai/ai_news_service.h"
#include "common/ctx.h"
#include "common/response.h"
#include "common/db.h"
#include <csilk/csilk.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
api_ai_news_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    int64_t     page = 1;
    int64_t     page_size = 7;
    int         limit = 7;
    int         offset = 0;
    const char* page_str = csilk_get_query(c, "page");
    const char* ps_str = csilk_get_query(c, "page_size");

    if ((page_str && page_str[0]) || (ps_str && ps_str[0])) {
        parse_page_params(c, &page, &page_size);
        if (page_size > 30) {
            page_size = 30;
        }
        limit = (int)page_size;
        int64_t calc_offset = (page - 1) * page_size;
        offset = (calc_offset > INT_MAX) ? INT_MAX : (int)calc_offset;
    } else {
        const char* limit_str = csilk_get_query(c, "limit");
        if (limit_str && limit_str[0]) {
            int64_t parsed = parse_query_int_strict(limit_str, -1);
            if (parsed <= 0) {
                respond_bad_request(c, "Invalid limit parameter");
                return;
            }
            limit = (parsed <= 30) ? (int)parsed : 30;
        }

        const char* offset_str = csilk_get_query(c, "offset");
        if (offset_str && offset_str[0]) {
            int64_t parsed = parse_query_int_strict(offset_str, -1);
            if (parsed < 0 || parsed > INT_MAX) {
                respond_bad_request(c, "Invalid offset parameter");
                return;
            }
            offset = (int)parsed;
        }
        page = (offset / limit) + 1;
        page_size = limit;
    }

    csilk_db_pool_t* pool = db_get_pool();
    int64_t          total = 0;
    int              has_more = 0;
    csilk_json_t*    result =
        ai_news_list_ledger_paged(pool, user_id, ledger_id, limit, offset, &total, &has_more);
    if (!result) {
        result = csilk_json_array();
    }
    /* 包一层信封: { list, total, page, page_size, has_more } */
    csilk_json_t* envelope = csilk_json_object();
    csilk_json_add_array(envelope, "list", result);
    csilk_json_add_number(envelope, "total", (double)total);
    csilk_json_add_number(envelope, "page", (double)page);
    csilk_json_add_number(envelope, "page_size", (double)page_size);
    csilk_json_add_int(envelope, "has_more", has_more);
    respond_ok(c, envelope);
}

static void
api_ai_news_get_date(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char* date_str = csilk_get_param(c, "date");
    if (!date_str || !date_str[0] || strlen(date_str) != 10) {
        respond_bad_request(c, "Invalid report_date format");
        return;
    }

    csilk_db_pool_t* pool = db_get_pool();
    csilk_json_t*    result = ai_news_get_by_date_ledger(pool, user_id, ledger_id, date_str);
    if (!result || csilk_json_array_size(result) == 0) {
        respond_not_found(c);
        csilk_json_free(result);
        return;
    }
    csilk_json_t* first = csilk_json_copy(csilk_json_array_get(result, 0));
    csilk_json_free(result);
    respond_ok(c, first);
}

static void
api_ai_news_trigger(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    csilk_db_pool_t* pool = db_get_pool();
    int64_t          report_id = ai_news_trigger_ledger(pool, user_id, ledger_id);
    if (report_id < 0) {
        respond_error(c, 1004, "Failed to trigger news analysis");
        return;
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_int(resp, "report_id", report_id);
    csilk_json_add_int(resp, "ledger_id", ledger_id);
    csilk_json_add_string(resp, "message", "分析任务已触发");
    respond_ok(c, resp);
}

static void
api_ai_news_delete(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    const char* id_str = csilk_get_param(c, "id");
    int64_t     report_id = (id_str && id_str[0]) ? parse_query_int_strict(id_str, -1) : -1;
    if (report_id <= 0) {
        respond_bad_request(c, "Invalid report id");
        return;
    }

    csilk_db_pool_t* pool = db_get_pool();
    int              rc = ai_news_delete_ledger(pool, user_id, ledger_id, report_id);
    if (rc == 1) {
        respond_not_found(c);
        return;
    }
    if (rc != 0) {
        respond_error(c, 1004, "Failed to delete news report");
        return;
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_bool(resp, "deleted", 1);
    csilk_json_add_int(resp, "id", report_id);
    respond_ok(c, resp);
}

void
register_ai_news_routes(csilk_app_t* app)
{
    if (!app) {
        return;
    }
    csilk_app_get(app, "/api/ai/news", api_ai_news_list);
    csilk_app_get(app, "/api/ai/news/:date", api_ai_news_get_date);
    csilk_app_post(app, "/api/ai/news/trigger", api_ai_news_trigger);
    csilk_app_delete(app, "/api/ai/news/:id", api_ai_news_delete);
}
