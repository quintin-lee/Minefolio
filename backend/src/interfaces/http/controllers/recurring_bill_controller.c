#include "interfaces/http/controllers/recurring_bill_controller.h"
#include "application/recurring/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include <stdlib.h>
#include <string.h>

static char*
serialize_tag_ids_field(const csilk_json_t* body)
{
    const csilk_json_t* tags = csilk_json_get(body, "tag_ids");
    if (tags && csilk_json_is_array(tags)) {
        return csilk_json_serialize((csilk_json_t*)tags, NULL);
    }
    return NULL;
}

static void
respond_recurring_err(csilk_ctx_t* c, const recurring_usecase_result_t* res)
{
    int         code = (res && res->code) ? res->code : 1002;
    const char* msg = (res && res->message[0]) ? res->message : "请求处理失败";
    if (code == 1003) {
        respond_not_found(c);
    } else {
        respond_error(c, code, msg);
    }
}

void
api_recurring_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id <= 0) {
        return;
    }

    int64_t page = 1;
    int64_t page_size = 20;
    parse_page_params(c, &page, &page_size);

    const char* bill_type = csilk_ctx_get_query(c, "bill_type");
    const char* status = csilk_ctx_get_query(c, "status");

    csilk_json_t*              list = NULL;
    int64_t                    total = 0;
    recurring_usecase_result_t res = {0};
    recurring_usecase_list(
        db_get_pool(), user_id, ledger_id, bill_type, status, page, page_size, &list, &total, &res);
    respond_page_ok(c, list ? list : csilk_json_array(), total, page, page_size);
}

void
api_recurring_get(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id <= 0) {
        return;
    }

    int64_t id = parse_query_int_strict(csilk_ctx_get_param(c, "id"), -1);
    if (id <= 0) {
        respond_bad_request(c, "缺少或无效的周期账单 ID");
        return;
    }

    csilk_json_t*              item = NULL;
    recurring_usecase_result_t res = {0};
    if (recurring_usecase_get(db_get_pool(), user_id, ledger_id, id, &item, &res) == 0 && item) {
        respond_ok(c, item);
    } else {
        respond_recurring_err(c, &res);
    }
}

void
api_recurring_create(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id <= 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "Invalid JSON body");
        return;
    }

    char  amt_buf[64] = {0}, rem_buf[64] = {0}, rate_buf[64] = {0};
    char* tag_ids_str = serialize_tag_ids_field(body);

    create_recurring_bill_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .funding_asset_id = db_get_int(body, "funding_asset_id"),
        .liability_asset_id = db_get_int(body, "liability_asset_id"),
        .category_id = db_get_int(body, "category_id"),
        .tag_ids_json = tag_ids_str ? tag_ids_str : "[]",
        .name = csilk_json_get_string(body, "name"),
        .bill_type = csilk_json_get_string(body, "bill_type"),
        .currency = csilk_json_get_string(body, "currency"),
        .amount_str = db_get_decimal_str(body, "amount", amt_buf, sizeof(amt_buf)),
        .remaining_principal_str =
            db_get_decimal_str(body, "remaining_principal", rem_buf, sizeof(rem_buf)),
        .amortization_method = csilk_json_get_string(body, "amortization_method"),
        .annual_rate_pct_str =
            db_get_decimal_str(body, "annual_rate_pct", rate_buf, sizeof(rate_buf)),
        .total_periods = (int)db_get_int(body, "total_periods"),
        .completed_periods = (int)db_get_int(body, "completed_periods"),
        .frequency = csilk_json_get_string(body, "frequency"),
        .day_of_period =
            csilk_json_get(body, "day_of_period") ? (int)db_get_int(body, "day_of_period") : 1,
        .statement_day = (int)db_get_int(body, "statement_day"),
        .start_date = csilk_json_get_string(body, "start_date"),
        .end_date = csilk_json_get_string(body, "end_date"),
        .lead_days = csilk_json_get(body, "lead_days") ? (int)db_get_int(body, "lead_days") : 3,
        .auto_post = db_get_bool(body, "auto_post") != 0,
        .idempotency_key = csilk_ctx_get_header(c, "Idempotency-Key"),
        .note = csilk_json_get_string(body, "note"),
    };

    csilk_json_t*              resp = NULL;
    recurring_usecase_result_t res = {0};
    int rc = recurring_usecase_create(db_get_pool(), &cmd, &resp, &res);
    free(tag_ids_str);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0 && resp) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_recurring_err(c, &res);
    }
}

void
api_recurring_update(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id <= 0) {
        return;
    }

    int64_t id = parse_query_int_strict(csilk_ctx_get_param(c, "id"), -1);
    if (id <= 0) {
        respond_bad_request(c, "缺少或无效的周期账单 ID");
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "Invalid JSON body");
        return;
    }

    char  amt_buf[64] = {0}, rem_buf[64] = {0}, rate_buf[64] = {0};
    char* tag_ids_str = serialize_tag_ids_field(body);

    update_recurring_bill_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .id = id,
        .funding_asset_id = db_get_int(body, "funding_asset_id"),
        .liability_asset_id =
            csilk_json_get(body, "liability_asset_id") ? db_get_int(body, "liability_asset_id") : -1,
        .category_id = csilk_json_get(body, "category_id") ? db_get_int(body, "category_id") : -1,
        .tag_ids_json = tag_ids_str,
        .name = csilk_json_get_string(body, "name"),
        .bill_type = csilk_json_get_string(body, "bill_type"),
        .currency = csilk_json_get_string(body, "currency"),
        .amount_str = db_get_decimal_str(body, "amount", amt_buf, sizeof(amt_buf)),
        .remaining_principal_str =
            db_get_decimal_str(body, "remaining_principal", rem_buf, sizeof(rem_buf)),
        .amortization_method = csilk_json_get_string(body, "amortization_method"),
        .annual_rate_pct_str =
            db_get_decimal_str(body, "annual_rate_pct", rate_buf, sizeof(rate_buf)),
        .total_periods =
            csilk_json_get(body, "total_periods") ? (int)db_get_int(body, "total_periods") : -1,
        .completed_periods = csilk_json_get(body, "completed_periods")
                                 ? (int)db_get_int(body, "completed_periods")
                                 : -1,
        .frequency = csilk_json_get_string(body, "frequency"),
        .day_of_period =
            csilk_json_get(body, "day_of_period") ? (int)db_get_int(body, "day_of_period") : 0,
        .statement_day =
            csilk_json_get(body, "statement_day") ? (int)db_get_int(body, "statement_day") : -1,
        .start_date = csilk_json_get_string(body, "start_date"),
        .end_date = csilk_json_get_string(body, "end_date"),
        .lead_days = csilk_json_get(body, "lead_days") ? (int)db_get_int(body, "lead_days") : -1,
        .auto_post = db_get_bool(body, "auto_post") != 0,
        .status = csilk_json_get_string(body, "status"),
        .note = csilk_json_get_string(body, "note"),
    };

    recurring_usecase_result_t res = {0};
    int rc = recurring_usecase_update(db_get_pool(), &cmd, &res);
    free(tag_ids_str);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0) {
        respond_ok_null(c);
    } else {
        respond_recurring_err(c, &res);
    }
}

void
api_recurring_delete(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id <= 0) {
        return;
    }

    int64_t id = parse_query_int_strict(csilk_ctx_get_param(c, "id"), -1);
    if (id <= 0) {
        respond_bad_request(c, "缺少或无效的周期账单 ID");
        return;
    }

    recurring_usecase_result_t res = {0};
    if (recurring_usecase_delete(db_get_pool(), user_id, ledger_id, id, &res) == 0) {
        respond_ok_null(c);
    } else {
        respond_recurring_err(c, &res);
    }
}

void
api_recurring_preview_amortization(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "Invalid JSON body");
        return;
    }

    char prin_buf[64] = {0}, rate_buf[64] = {0};
    preview_amortization_cmd_t cmd = {
        .principal_str = db_get_decimal_str(body, "principal", prin_buf, sizeof(prin_buf)),
        .currency = csilk_json_get_string(body, "currency"),
        .amortization_method = csilk_json_get_string(body, "amortization_method"),
        .annual_rate_pct_str =
            db_get_decimal_str(body, "annual_rate_pct", rate_buf, sizeof(rate_buf)),
        .total_periods = (int)db_get_int(body, "total_periods"),
        .start_date = csilk_json_get_string(body, "start_date"),
        .frequency = csilk_json_get_string(body, "frequency"),
        .day_of_period = (int)db_get_int(body, "day_of_period"),
    };

    csilk_json_t*              resp = NULL;
    recurring_usecase_result_t res = {0};
    int rc = recurring_usecase_preview_amortization(db_get_pool(), &cmd, &resp, &res);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0 && resp) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_recurring_err(c, &res);
    }
}

void
api_recurring_pending(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id <= 0) {
        return;
    }

    csilk_json_t*              resp = NULL;
    recurring_usecase_result_t res = {0};
    if (recurring_usecase_list_pending(db_get_pool(), user_id, ledger_id, &resp, &res) == 0 &&
        resp) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_recurring_err(c, &res);
    }
}

void
api_recurring_list_occurrences(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id <= 0) {
        return;
    }

    int64_t bill_id = parse_query_int_strict(csilk_ctx_get_param(c, "id"), -1);
    if (bill_id <= 0) {
        respond_bad_request(c, "缺少或无效的周期账单 ID");
        return;
    }

    int64_t page = 1;
    int64_t page_size = 20;
    parse_page_params(c, &page, &page_size);

    csilk_json_t*              list = NULL;
    int64_t                    total = 0;
    recurring_usecase_result_t res = {0};
    recurring_usecase_list_occurrences(
        db_get_pool(), user_id, ledger_id, bill_id, page, page_size, &list, &total, &res);
    respond_page_ok(c, list ? list : csilk_json_array(), total, page, page_size);
}

void
api_recurring_confirm_occurrence(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id <= 0) {
        return;
    }

    int64_t occ_id = parse_query_int_strict(csilk_ctx_get_param(c, "occ_id"), -1);
    if (occ_id <= 0) {
        respond_bad_request(c, "缺少或无效的期次 ID");
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    char          p_buf[64] = {0}, i_buf[64] = {0}, f_buf[64] = {0};

    confirm_recurring_occ_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .occ_id = occ_id,
        .funding_asset_id = body ? db_get_int(body, "funding_asset_id") : 0,
        .actual_date = body ? csilk_json_get_string(body, "actual_date") : NULL,
        .actual_principal_str =
            body ? db_get_decimal_str(body, "actual_principal", p_buf, sizeof(p_buf)) : NULL,
        .actual_interest_str =
            body ? db_get_decimal_str(body, "actual_interest", i_buf, sizeof(i_buf)) : NULL,
        .actual_fee_str =
            body ? db_get_decimal_str(body, "actual_fee", f_buf, sizeof(f_buf)) : NULL,
        .note = body ? csilk_json_get_string(body, "note") : NULL,
        .is_auto_post = false,
    };

    csilk_json_t*              resp = NULL;
    recurring_usecase_result_t res = {0};
    int rc = recurring_usecase_confirm_occurrence(db_get_pool(), &cmd, &resp, &res);
    if (body) {
        csilk_json_free(body);
    }

    if (rc == 0 && res.code == 0 && resp) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_recurring_err(c, &res);
    }
}

void
api_recurring_skip_occurrence(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id <= 0) {
        return;
    }

    int64_t occ_id = parse_query_int_strict(csilk_ctx_get_param(c, "occ_id"), -1);
    if (occ_id <= 0) {
        respond_bad_request(c, "缺少或无效的期次 ID");
        return;
    }

    csilk_json_t*              resp = NULL;
    recurring_usecase_result_t res = {0};
    if (recurring_usecase_skip_occurrence(db_get_pool(), user_id, ledger_id, occ_id, &resp, &res) ==
            0 &&
        resp) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_recurring_err(c, &res);
    }
}

void
register_recurring_bill_routes(csilk_app_t* app)
{
    csilk_app_post_ext(app,
                       "/api/recurring-bills/preview-amortization",
                       api_recurring_preview_amortization,
                       NULL,
                       NULL,
                       "Preview loan amortization",
                       "Stateless 128-bit fixed-point loan amortization schedule preview");
    csilk_app_get_ext(app,
                      "/api/recurring-bills/pending",
                      api_recurring_pending,
                      NULL,
                      NULL,
                      "List pending recurring occurrences",
                      "Returns pending recurring bill occurrences and 7-day balance shortfall warnings");
    csilk_app_post_ext(app,
                       "/api/recurring-bills/occurrences/:occ_id/confirm",
                       api_recurring_confirm_occurrence,
                       NULL,
                       NULL,
                       "Confirm recurring occurrence",
                       "Atomically posts principal transfer and interest/subscription expense");
    csilk_app_post_ext(app,
                       "/api/recurring-bills/occurrences/:occ_id/skip",
                       api_recurring_skip_occurrence,
                       NULL,
                       NULL,
                       "Skip recurring occurrence",
                       "Skips current occurrence and advances next due date");
    csilk_app_get_ext(app,
                      "/api/recurring-bills",
                      api_recurring_list,
                      NULL,
                      NULL,
                      "List recurring bills",
                      "Returns paginated recurring bills and loan schedules");
    csilk_app_post_ext(app,
                       "/api/recurring-bills",
                       api_recurring_create,
                       NULL,
                       NULL,
                       "Create recurring bill",
                       "Creates a recurring bill, subscription, loan, or credit card repayment schedule");
    csilk_app_get_ext(app,
                      "/api/recurring-bills/:id/occurrences",
                      api_recurring_list_occurrences,
                      NULL,
                      NULL,
                      "List bill occurrences",
                      "Returns paginated occurrence history for a recurring bill");
    csilk_app_get_ext(app,
                      "/api/recurring-bills/:id",
                      api_recurring_get,
                      NULL,
                      NULL,
                      "Get recurring bill",
                      "Returns single recurring bill details");
    csilk_app_put_ext(app,
                      "/api/recurring-bills/:id",
                      api_recurring_update,
                      NULL,
                      NULL,
                      "Update recurring bill",
                      "Updates recurring bill parameters or status");
    csilk_app_delete_ext(app,
                         "/api/recurring-bills/:id",
                         api_recurring_delete,
                         NULL,
                         NULL,
                         "Delete recurring bill",
                         "Deletes a recurring bill while preserving posted ledger entries");
}
