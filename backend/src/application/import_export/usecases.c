/**
 * @file usecases.c
 * @brief 导入导出用例实现 (Application Layer)
 *
 * 用例层将跨域依赖隔离，委托给现有的 service 函数执行。
 */

#include "application/import_export/usecases.h"
#include "application/import_export/bill_import_usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include "services/export_service.h"
#include "services/import_service.h"

void
import_export_usecase_transactions_export(csilk_ctx_t* c)
{
    transactions_export_csv(c);
}

void
import_export_usecase_transactions_import(csilk_ctx_t* c)
{
    transactions_import_csv(c);
}

void
import_export_usecase_daily_expenses_export(csilk_ctx_t* c)
{
    daily_expenses_export_csv(c);
}

void
import_export_usecase_daily_expenses_import(csilk_ctx_t* c)
{
    daily_expenses_import_csv(c);
}

static void
handle_bill_import_request(csilk_ctx_t* c, bool is_commit)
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
    if (!body || !csilk_json_is_object(body)) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "请求体必须为 JSON 对象");
        return;
    }

    csilk_json_t* out_data = NULL;
    int           err_code = 0;
    char          err_buf[256] = {0};
    int           rc = is_commit ? bill_import_usecase_commit(
                           db_get_pool(), user_id, ledger_id, body, &out_data, &err_code, err_buf, sizeof(err_buf))
                                 : bill_import_usecase_preview(
                           db_get_pool(), user_id, ledger_id, body, &out_data, &err_code, err_buf, sizeof(err_buf));
    csilk_json_free(body);

    if (rc != 0) {
        if (out_data) {
            csilk_json_free(out_data);
        }
        respond_error(c, err_code ? err_code : 1002, err_buf[0] ? err_buf : "账单导入处理失败");
        return;
    }
    respond_ok(c, out_data);
}

void
import_export_usecase_bill_preview(csilk_ctx_t* c)
{
    handle_bill_import_request(c, false);
}

void
import_export_usecase_bill_commit(csilk_ctx_t* c)
{
    handle_bill_import_request(c, true);
}
