#include "interfaces/http/controllers/transaction_controller.h"
#include "application/transaction/usecases.h"
#include "application/transaction/commands.h"
#include "application/transaction/dtos.h"
#include "application/sync/usecases.h"
#include "common/response.h"
#include "common/ctx.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
api_transactions_create(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    const char* type = csilk_json_get_string(body, "transaction_type");
    if (!type || strlen(type) == 0) {
        type = csilk_json_get_string(body, "type");
    }

    const char* src_type = csilk_json_get_string(body, "source_type");
    if (!src_type) {
        src_type = "expense";
    }

    char amount_buf[64] = {0};
    char price_buf[64] = {0};
    char qty_buf[64] = {0};
    char fee_buf[64] = {0};

    create_tx_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .asset_id = db_get_int(body, "asset_id"),
        .linked_asset_id = db_get_int(body, "linked_asset_id"),
        .category_id = db_get_int(body, "category_id"),
        .type = type,
        .amount_str = db_get_decimal_str(body, "amount", amount_buf, sizeof(amount_buf)),
        .price_str = db_get_decimal_str(body, "price_per_unit", price_buf, sizeof(price_buf)),
        .quantity_str = db_get_decimal_str(body, "quantity", qty_buf, sizeof(qty_buf)),
        .fee_str = db_get_decimal_str(body, "fee", fee_buf, sizeof(fee_buf)),
        .currency = csilk_json_get_string(body, "currency"),
        .note = csilk_json_get_string(body, "note"),
        .date = csilk_json_get_string(body, "transaction_date"),
        .source_type = src_type,
        .idempotency_key = csilk_ctx_get_header(c, "Idempotency-Key"),
        .is_opening =
            (csilk_json_get_bool(body, "is_opening") || db_get_int(body, "is_opening") != 0),
        .allow_overdraft = (csilk_json_get_bool(body, "allow_overdraft") ||
                            db_get_int(body, "allow_overdraft") != 0),
    };

    tx_usecase_result_t res = {0};
    int                 rc = tx_usecase_create(db_get_pool(), &cmd, &res);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0) {
        csilk_json_t* d = csilk_json_object();
        csilk_json_add_number(d, "id", (double)res.created_id);
        respond_ok(c, d);
    } else if (res.code == 1003) {
        respond_not_found(c);
    } else if (res.code == 1002) {
        respond_bad_request(c, res.message);
    } else if (res.code == 1004) {
        respond_conflict(c, res.message);
    } else {
        respond_error(c, 500, res.message[0] ? res.message : "创建交易失败");
    }
}

void
api_transactions_update(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    int64_t     tx_id_val = parse_query_int_strict(id_str, -1);
    if (tx_id_val <= 0) {
        respond_bad_request(c, "缺少或无效的 id");
        return;
    }

    csilk_json_t* conflict_data = NULL;
    if (sync_usecase_check_optimistic_lock(db_get_pool(),
                                           MF_IDEM_TABLE_TRANSACTIONS,
                                           tx_id_val,
                                           user_id,
                                           ledger_id,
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

    const char* type = csilk_json_get_string(body, "transaction_type");
    if (!type || strlen(type) == 0) {
        type = csilk_json_get_string(body, "type");
    }

    const csilk_json_t* aid_node = csilk_json_get(body, "asset_id");
    const csilk_json_t* laid_node = csilk_json_get(body, "linked_asset_id");
    const csilk_json_t* opening_node = csilk_json_get(body, "is_opening");

    char amount_buf[64] = {0};
    char price_buf[64] = {0};
    char qty_buf[64] = {0};
    char fee_buf[64] = {0};

    update_tx_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .tx_id = tx_id_val,
        .asset_id = db_get_int(body, "asset_id"),
        .has_asset_id = (aid_node != NULL),
        .linked_asset_id = db_get_int(body, "linked_asset_id"),
        .has_linked_asset_id = (laid_node != NULL),
        .category_id = db_get_int(body, "category_id"),
        .type = type,
        .amount_str = db_get_decimal_str(body, "amount", amount_buf, sizeof(amount_buf)),
        .price_str = db_get_decimal_str(body, "price_per_unit", price_buf, sizeof(price_buf)),
        .quantity_str = db_get_decimal_str(body, "quantity", qty_buf, sizeof(qty_buf)),
        .fee_str = db_get_decimal_str(body, "fee", fee_buf, sizeof(fee_buf)),
        .currency = csilk_json_get_string(body, "currency"),
        .note = csilk_json_get_string(body, "note"),
        .date = csilk_json_get_string(body, "transaction_date"),
        .is_opening =
            (csilk_json_get_bool(body, "is_opening") || db_get_int(body, "is_opening") != 0),
        .has_is_opening = (opening_node != NULL),
        .allow_overdraft = (csilk_json_get_bool(body, "allow_overdraft") ||
                            db_get_int(body, "allow_overdraft") != 0),
    };

    tx_usecase_result_t res = {0};
    int                 rc = tx_usecase_update(db_get_pool(), &cmd, &res);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0) {
        respond_ok_null(c);
    } else if (res.code == 1003) {
        respond_not_found(c);
    } else if (res.code == 1002) {
        respond_bad_request(c, res.message);
    } else if (res.code == 1004) {
        respond_conflict(c, res.message);
    } else {
        respond_error(c, 500, res.message[0] ? res.message : "更新交易失败");
    }
}

void
api_transactions_delete(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    int64_t     tx_id_val = parse_query_int_strict(id_str, -1);
    if (tx_id_val <= 0) {
        respond_bad_request(c, "缺少或无效的 id");
        return;
    }

    csilk_json_t* conflict_data = NULL;
    if (sync_usecase_check_optimistic_lock(db_get_pool(),
                                           MF_IDEM_TABLE_TRANSACTIONS,
                                           tx_id_val,
                                           user_id,
                                           ledger_id,
                                           csilk_ctx_get_header(c, "If-Match"),
                                           &conflict_data) == 1) {
        respond_error_key_data(
            c, 1004, "conflict", "记录已被其他设备更新，请刷新后重试", conflict_data);
        return;
    }

    delete_tx_cmd_t cmd = {
        .user_id = user_id,
        .tx_id = tx_id_val,
        .ledger_id = ledger_id,
    };

    tx_usecase_result_t res = {0};
    int                 rc = tx_usecase_delete(db_get_pool(), &cmd, &res);

    if (rc == 0 && res.code == 0) {
        sync_usecase_record_tombstone(db_get_pool(), user_id, ledger_id, "transactions", tx_id_val);
        respond_ok_null(c);
    } else if (res.code == 1003) {
        respond_not_found(c);
    } else if (res.code == 1002) {
        respond_bad_request(c, res.message);
    } else if (res.code == 1004) {
        respond_conflict(c, res.message);
    } else {
        respond_error(c, 500, res.message[0] ? res.message : "删除交易失败");
    }
}

void
api_transactions_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    int64_t page = 1, page_size = 20;
    parse_page_params(c, &page, &page_size);

    const char* aid_str = csilk_ctx_get_query(c, "asset_id");
    const char* cid_str = csilk_ctx_get_query(c, "category_id");
    int64_t     aid_val = 0;
    if (aid_str && aid_str[0]) {
        aid_val = parse_query_int_strict(aid_str, -1);
        if (aid_val < 0) {
            respond_bad_request(c, "无效的 asset_id");
            return;
        }
    }
    int64_t cid_val = 0;
    if (cid_str && cid_str[0]) {
        cid_val = parse_query_int_strict(cid_str, -1);
        if (cid_val < 0) {
            respond_bad_request(c, "无效的 category_id");
            return;
        }
    }
    const char* type = csilk_ctx_get_query(c, "transaction_type");
    if (!type || strlen(type) == 0) {
        type = csilk_ctx_get_query(c, "type");
    }
    const char* source_type = csilk_ctx_get_query(c, "source_type");
    const char* start_date = csilk_ctx_get_query(c, "start_date");
    const char* end_date = csilk_ctx_get_query(c, "end_date");
    const char* updated_since = csilk_ctx_get_query(c, "updated_since");

    query_tx_filter_t filter = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .page = page,
        .page_size = page_size,
        .asset_id = aid_val,
        .category_id = cid_val,
        .type = type,
        .source_type = source_type,
        .start_date = start_date,
        .end_date = end_date,
        .updated_since = updated_since,
    };

    tx_usecase_result_t res = {0};
    int                 rc = tx_usecase_query(db_get_pool(), &filter, &res);
    if (rc != 0 || res.code != 0) {
        respond_error(c, 500, res.message[0] ? res.message : "查询交易列表失败");
        return;
    }

    csilk_json_t* list = (csilk_json_t*)res.data_payload;
    respond_page_ok(c, list ? list : csilk_json_array(), res.total, page, page_size);
}

void
api_transactions_monthly(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char*         month = csilk_ctx_get_query(c, "month");
    tx_usecase_result_t res = {0};
    int                 rc = tx_usecase_monthly(db_get_pool(), user_id, ledger_id, month, &res);
    if (rc != 0 || res.code != 0) {
        if (res.code == 1002) {
            respond_bad_request(c, res.message);
        } else {
            respond_error(c, 500, res.message[0] ? res.message : "查询失败");
        }
        return;
    }

    respond_ok(c, (csilk_json_t*)res.data_payload);
}

void
register_transaction_routes(csilk_app_t* app)
{
    csilk_app_get_ext(app,
                      "/api/transactions",
                      api_transactions_list,
                      nullptr,
                      "transaction_resp_t",
                      "List transactions",
                      "Returns paginated transaction list");
    csilk_app_get_ext(app,
                      "/api/transactions/monthly",
                      api_transactions_monthly,
                      nullptr,
                      nullptr,
                      "Monthly transaction summary",
                      "Returns monthly aggregated transaction totals");
    csilk_app_post_ext(app,
                       "/api/transactions",
                       api_transactions_create,
                       "transaction_req_t",
                       "transaction_resp_t",
                       "Create transaction",
                       "Create a new transaction");
    csilk_app_put_ext(app,
                      "/api/transactions/:id",
                      api_transactions_update,
                      "transaction_req_t",
                      "transaction_resp_t",
                      "Update transaction",
                      "Update an existing transaction");
    csilk_app_delete_ext(app,
                         "/api/transactions/:id",
                         api_transactions_delete,
                         nullptr,
                         nullptr,
                         "Delete transaction",
                         "Delete a transaction");
}

void
register_interfaces_transaction_routes(csilk_app_t* app)
{
    register_transaction_routes(app);
}
