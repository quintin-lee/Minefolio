#include "interfaces/http/controllers/price_validation_controller.h"
#include "application/market/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include <stdint.h>

void
api_market_correct_price_single(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) return;

    const char* id_str = csilk_ctx_get_param(c, "asset_id");
    int64_t     aid = parse_query_int_strict(id_str, -1);
    if (aid <= 0) { respond_bad_request(c, "缺少或无效的 asset_id"); return; }

    const char* start_date = csilk_ctx_get_query(c, "start_date");
    const char* end_date   = csilk_ctx_get_query(c, "end_date");

    csilk_db_pool_t* pool = db_get_pool();
    market_usecase_result_t res = {0};
    if (market_usecase_validate_backfill_asset(pool, user_id, aid, &res) != 0) {
        if (res.code == 1003) {
            respond_not_found(c);
        } else {
            respond_error(c, res.code ? res.code : 1002, res.message);
        }
        return;
    }

    csilk_json_t* data = NULL;
    if (market_usecase_correct_price_history(pool, user_id, aid, start_date, end_date, &data, &res) != 0) {
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "历史价格校正失败");
        return;
    }
    respond_ok(c, data ? data : csilk_json_object());
}
