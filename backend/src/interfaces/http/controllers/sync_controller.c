/**
 * @file sync_controller.c
 * @brief 离线增量同步 HTTP 控制器实现
 */

#include "interfaces/http/controllers/sync_controller.h"
#include "application/sync/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"

void
api_sync_tombstones_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char*   since = csilk_ctx_get_query(c, "since");
    csilk_json_t* resp = NULL;
    if (sync_usecase_list_tombstones(db_get_pool(), user_id, ledger_id, since, &resp) != 0 ||
        !resp) {
        respond_error(c, 500, "查询删除墓碑失败");
        return;
    }
    respond_ok(c, resp);
}

void
register_sync_routes(csilk_app_t* app)
{
    csilk_app_get_ext(app,
                      "/api/sync/tombstones",
                      api_sync_tombstones_list,
                      nullptr,
                      "sync_tombstones_resp_t",
                      "List sync tombstones",
                      "Returns deleted record tombstones since the given timestamp for mobile incremental sync");
}
