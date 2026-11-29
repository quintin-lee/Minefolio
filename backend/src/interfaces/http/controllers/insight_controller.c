#include "interfaces/http/controllers/insight_controller.h"
#include "application/insight/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include "domain/insight/rules.h"
#include <string.h>

static void
api_insights_list_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t*            resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_evaluate(db_get_pool(), user_id, ledger_id, &resp, &res) == 0 && resp) {
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message);
    }
}

static void
api_insights_dismiss_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    insight_dismiss_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.user_id = user_id;
    cmd.ledger_id = ledger_id;
    const char* fp = csilk_json_get_string(body, "fingerprint");
    snprintf(cmd.fingerprint, sizeof(cmd.fingerprint), "%s", fp ? fp : "");
    cmd.days = csilk_json_get(body, "days") ? (int)db_get_int(body, "days") : 7;
    csilk_json_free(body);

    csilk_json_t*            resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_dismiss(db_get_pool(), &cmd, &resp, &res) == 0 && resp) {
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

static void
api_insights_restore_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char*              fp = csilk_get_query(c, "fingerprint");
    int64_t                  restored = 0;
    insight_usecase_result_t res = {0};
    if (insight_usecase_restore_dismissals(
            db_get_pool(), user_id, ledger_id, fp, &restored, &res) == 0) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_int(resp, "restored", restored);
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

static void
api_insights_push_pref_get_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t*            resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_get_push_pref(db_get_pool(), user_id, ledger_id, &resp, &res) == 0 &&
        resp) {
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message);
    }
}

static void
api_insights_push_pref_put_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    bool                  enabled = csilk_json_get_bool(body, "enabled") != 0;
    const char*           sev_str = csilk_json_get_string(body, "min_severity");
    mf_insight_severity_t sev =
        sev_str ? mf_insight_parse_severity(sev_str) : MF_INSIGHT_SEV_WARNING;
    csilk_json_free(body);

    insight_usecase_result_t res = {0};
    if (insight_usecase_set_push_pref(db_get_pool(), user_id, ledger_id, enabled, sev, &res) ==
        0) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_bool(resp, "enabled", enabled);
        csilk_json_add_string(resp, "min_severity", mf_insight_severity_str(sev));
        respond_ok(c, resp);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

void
register_insight_routes(csilk_app_t* app)
{
    csilk_app_get_ext(
        app, "/api/ai/insights", api_insights_list_handler, NULL, NULL, "List proactive insights", "");
    csilk_app_post_ext(
        app, "/api/ai/insights/dismiss", api_insights_dismiss_handler, NULL, NULL, "Dismiss insight", "");
    csilk_app_delete_ext(
        app, "/api/ai/insights/dismiss", api_insights_restore_handler, NULL, NULL, "Restore dismissed insights", "");
    csilk_app_get_ext(
        app, "/api/ai/insights/push-pref", api_insights_push_pref_get_handler, NULL, NULL, "Get insight push pref", "");
    csilk_app_put_ext(
        app, "/api/ai/insights/push-pref", api_insights_push_pref_put_handler, NULL, NULL, "Update insight push pref", "");
}
