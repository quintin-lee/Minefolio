#include "application/import_export/bill_import_usecases.h"
#include "application/account/usecases.h"
#include "common/db.h"
#include "common/tx_types.h"
#include "core/financial/currency.h"
#include "core/financial/decimal.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "core/ledger/ledger_engine.h"
#include "domain/daily_expense/repository.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "services/import_helpers.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    BILL_TARGET_UNKNOWN = 0,
    BILL_TARGET_DAILY_EXPENSES = 1,
    BILL_TARGET_TRANSACTIONS = 2,
} bill_target_t;

typedef struct {
    int64_t     row_index;
    const char* date_s;
    char        resolved_type[32];
    const char* source_type;
    const char* currency;
    const char* counterparty;
    const char* note;
    const char* external_id;
    char        amount_buf[64];
    char        price_buf[64];
    char        qty_buf[64];
    char        fee_buf[64];
    decimal_t   amount_d;
    int64_t     asset_id;
    int64_t     account_id;
    int64_t     linked_asset_id;
    int64_t     linked_account_id;
    int64_t     category_id;
    bool        matched_rule;
    char        idem_key[128];
    int64_t     existing_id;
    bool        in_db_duplicate;
    bool        in_batch_duplicate;
    char        error_msg[256];
} bill_row_resolved_t;

static bill_target_t
parse_bill_target(const char* s)
{
    if (!s) {
        return BILL_TARGET_UNKNOWN;
    }
    if (strcmp(s, "daily_expenses") == 0) {
        return BILL_TARGET_DAILY_EXPENSES;
    }
    if (strcmp(s, "transactions") == 0) {
        return BILL_TARGET_TRANSACTIONS;
    }
    return BILL_TARGET_UNKNOWN;
}

static void
set_err(int* out_code, char* out_err, size_t err_cap, int code, const char* msg)
{
    if (out_code) {
        *out_code = code;
    }
    if (out_err && err_cap > 0) {
        snprintf(out_err, err_cap, "%s", msg ? msg : "");
    }
}

static bool
seen_key_exists(char (*seen_keys)[128], size_t count, const char* key)
{
    if (!seen_keys || !key || !key[0]) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (seen_keys[i][0] && strcmp(seen_keys[i], key) == 0) {
            return true;
        }
    }
    return false;
}

static void
resolve_row(csilk_db_pool_t*     pool,
            int64_t              user_id,
            int64_t              ledger_id,
            bill_target_t        target,
            const char*          source,
            int64_t              default_asset_id,
            int64_t              default_category_id,
            csilk_json_t*        rules,
            const csilk_json_t*  row,
            size_t               idx,
            char (*seen_keys)[128],
            size_t               seen_count,
            bill_row_resolved_t* out)
{
    memset(out, 0, sizeof(*out));
    out->row_index = csilk_json_get(row, "row_index") ? db_get_int(row, "row_index") : (int64_t)idx;

    out->date_s = csilk_json_get_string(row, "date");
    if (!out->date_s || !out->date_s[0]) {
        out->date_s = csilk_json_get_string(row, "transaction_date");
    }
    const char* raw_type = csilk_json_get_string(row, "type");
    if (!raw_type || !raw_type[0]) {
        raw_type = (target == BILL_TARGET_DAILY_EXPENSES) ? "expense" : "";
    }
    snprintf(out->resolved_type, sizeof(out->resolved_type), "%s", raw_type);

    out->source_type = csilk_json_get_string(row, "source_type");
    if (!out->source_type || !out->source_type[0]) {
        out->source_type = "expense";
    }
    out->currency = csilk_json_get_string(row, "currency");
    if (!out->currency || !out->currency[0]) {
        out->currency = "CNY";
    }
    out->counterparty = csilk_json_get_string(row, "counterparty");
    out->note = csilk_json_get_string(row, "note");
    out->external_id = csilk_json_get_string(row, "external_id");

    const char* amt_s = db_get_decimal_str(row, "amount", out->amount_buf, sizeof(out->amount_buf));
    if (amt_s && amt_s != out->amount_buf) {
        snprintf(out->amount_buf, sizeof(out->amount_buf), "%s", amt_s);
    }
    const char* price_s = db_get_decimal_str(row, "price", out->price_buf, sizeof(out->price_buf));
    if (!price_s) {
        price_s = db_get_decimal_str(row, "price_per_unit", out->price_buf, sizeof(out->price_buf));
    }
    if (price_s && price_s != out->price_buf) {
        snprintf(out->price_buf, sizeof(out->price_buf), "%s", price_s);
    }
    const char* qty_s = db_get_decimal_str(row, "quantity", out->qty_buf, sizeof(out->qty_buf));
    if (qty_s && qty_s != out->qty_buf) {
        snprintf(out->qty_buf, sizeof(out->qty_buf), "%s", qty_s);
    }
    const char* fee_s = db_get_decimal_str(row, "fee", out->fee_buf, sizeof(out->fee_buf));
    if (fee_s && fee_s != out->fee_buf) {
        snprintf(out->fee_buf, sizeof(out->fee_buf), "%s", fee_s);
    }

    int64_t     req_asset_id = db_get_int(row, "asset_id");
    const char* asset_name = csilk_json_get_string(row, "asset_name");
    const char* symbol = csilk_json_get_string(row, "symbol");
    int         asset_rc = -1;
    if (req_asset_id > 0) {
        asset_rc = mf_import_resolve_asset_by_id(
            pool, user_id, ledger_id, req_asset_id, &out->asset_id, &out->account_id);
    } else if (symbol && symbol[0]) {
        asset_rc = mf_import_resolve_asset_by_symbol(
            pool, user_id, ledger_id, symbol, &out->asset_id, &out->account_id);
    }
    if (asset_rc != 0 && asset_name && asset_name[0]) {
        asset_rc = mf_import_resolve_asset_by_name(
            pool, user_id, ledger_id, asset_name, &out->asset_id, &out->account_id);
    }
    if (asset_rc != 0 && req_asset_id <= 0 && (!symbol || !symbol[0]) &&
        (!asset_name || !asset_name[0]) && default_asset_id > 0) {
        asset_rc = mf_import_resolve_asset_by_id(
            pool, user_id, ledger_id, default_asset_id, &out->asset_id, &out->account_id);
    }

    if (asset_rc != 0 || out->asset_id <= 0) {
        snprintf(out->error_msg, sizeof(out->error_msg), "找不到可用资产");
    } else if (out->account_id > 0 &&
               account_usecase_check_permission(
                   pool, ledger_id, user_id, out->account_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
        snprintf(out->error_msg, sizeof(out->error_msg), "账户无记账权限");
    }

    if (target == BILL_TARGET_TRANSACTIONS) {
        int64_t     req_linked_id = db_get_int(row, "linked_asset_id");
        const char* linked_name = csilk_json_get_string(row, "linked_asset_name");
        if (req_linked_id > 0 || (linked_name && linked_name[0])) {
            int lrc = (req_linked_id > 0)
                          ? mf_import_resolve_asset_by_id(pool,
                                                          user_id,
                                                          ledger_id,
                                                          req_linked_id,
                                                          &out->linked_asset_id,
                                                          &out->linked_account_id)
                          : mf_import_resolve_asset_by_name(pool,
                                                            user_id,
                                                            ledger_id,
                                                            linked_name,
                                                            &out->linked_asset_id,
                                                            &out->linked_account_id);
            if (lrc != 0 || out->linked_asset_id <= 0) {
                if (!out->error_msg[0]) {
                    snprintf(out->error_msg, sizeof(out->error_msg), "找不到关联资产");
                }
            } else if (out->linked_account_id > 0 &&
                       account_usecase_check_permission(pool,
                                                        ledger_id,
                                                        user_id,
                                                        out->linked_account_id,
                                                        MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                if (!out->error_msg[0]) {
                    snprintf(out->error_msg, sizeof(out->error_msg), "关联账户无记账权限");
                }
            }
        }
    }

    int64_t     req_cat_id = db_get_int(row, "category_id");
    const char* cat_name = csilk_json_get_string(row, "category_name");
    if (req_cat_id > 0 && mf_import_category_belongs_to_ledger(pool, user_id, ledger_id, req_cat_id)) {
        out->category_id = req_cat_id;
    } else if (cat_name && cat_name[0]) {
        out->category_id = mf_import_resolve_category_by_name(pool, user_id, ledger_id, cat_name);
    }
    if (out->category_id <= 0) {
        if (mf_import_apply_smart_rules(rules,
                                        out->note,
                                        out->counterparty,
                                        out->note,
                                        &out->category_id,
                                        out->resolved_type,
                                        sizeof(out->resolved_type))) {
            if (out->category_id > 0 &&
                !mf_import_category_belongs_to_ledger(pool, user_id, ledger_id, out->category_id)) {
                out->category_id = 0;
            } else if (out->category_id > 0) {
                out->matched_rule = true;
            }
        }
    }
    if (out->category_id <= 0 && default_category_id > 0 &&
        mf_import_category_belongs_to_ledger(pool, user_id, ledger_id, default_category_id)) {
        out->category_id = default_category_id;
    }

    const char* client_idem = csilk_json_get_string(row, "idempotency_key");
    if (client_idem && client_idem[0] && strlen(client_idem) < sizeof(out->idem_key)) {
        snprintf(out->idem_key, sizeof(out->idem_key), "%s", client_idem);
    } else {
        char canonical[1024];
        snprintf(canonical,
                 sizeof(canonical),
                 "%lld|%lld|%s|%s|%s|%s|%s|%s|%s|%s|%s",
                 (long long)ledger_id,
                 (long long)out->asset_id,
                 out->date_s ? out->date_s : "",
                 out->resolved_type,
                 out->amount_buf,
                 out->price_buf,
                 out->qty_buf,
                 out->currency,
                 symbol ? symbol : "",
                 out->counterparty ? out->counterparty : "",
                 out->note ? out->note : "");
        mf_import_compute_key(
            source, out->external_id, canonical, out->idem_key, sizeof(out->idem_key));
    }

    if (out->idem_key[0]) {
        int64_t found_id =
            (target == BILL_TARGET_TRANSACTIONS)
                ? tx_find_id_by_idempotency_key(pool, user_id, out->idem_key)
                : mf_daily_expense_repo_find_id_by_idempotency_key(pool, user_id, out->idem_key);
        if (found_id > 0) {
            out->in_db_duplicate = true;
            out->existing_id = found_id;
        } else if (seen_key_exists(seen_keys, seen_count, out->idem_key)) {
            out->in_batch_duplicate = true;
        }
    }

    if (!out->error_msg[0]) {
        if (!out->date_s || !out->date_s[0]) {
            snprintf(out->error_msg, sizeof(out->error_msg), "缺少交易日期");
        } else if (mf_import_parse_positive_decimal(out->amount_buf, &out->amount_d) != 0) {
            snprintf(out->error_msg, sizeof(out->error_msg), "无效金额");
        } else if (target == BILL_TARGET_DAILY_EXPENSES) {
            if (out->category_id <= 0) {
                snprintf(out->error_msg, sizeof(out->error_msg), "缺少有效分类");
            } else if (strcmp(out->resolved_type, "income") != 0 &&
                       strcmp(out->resolved_type, "expense") != 0) {
                snprintf(out->error_msg, sizeof(out->error_msg), "收支类型必须为 income 或 expense");
            }
        } else {
            if (!tx_type_lookup(out->resolved_type)) {
                snprintf(out->error_msg, sizeof(out->error_msg), "未知交易类型");
            } else if (strcmp(out->source_type, "income") != 0 &&
                       strcmp(out->source_type, "expense") != 0) {
                snprintf(
                    out->error_msg, sizeof(out->error_msg), "source_type 必须为 income 或 expense");
            } else if (strcmp(out->resolved_type, "buy") == 0 ||
                       strcmp(out->resolved_type, "sell") == 0) {
                decimal_t qd = decimal_zero(), pd = decimal_zero();
                if (mf_import_parse_positive_decimal(out->qty_buf, &qd) != 0 ||
                    mf_import_parse_positive_decimal(out->price_buf, &pd) != 0) {
                    snprintf(out->error_msg,
                             sizeof(out->error_msg),
                             "买入/卖出交易需要有效的正单价与数量");
                }
            }
        }
    }
}

static int
validate_bill_request(const csilk_json_t* body,
                      bill_target_t*      out_target,
                      const char**        out_source,
                      int64_t*            out_default_asset,
                      int64_t*            out_default_cat,
                      const csilk_json_t** out_rows,
                      size_t*             out_count,
                      int*                out_code,
                      char*               out_err,
                      size_t              err_cap)
{
    if (!body || !csilk_json_is_object(body)) {
        set_err(out_code, out_err, err_cap, 1002, "请求体必须为 JSON 对象");
        return -1;
    }
    bill_target_t target = parse_bill_target(csilk_json_get_string(body, "target"));
    if (target == BILL_TARGET_UNKNOWN) {
        set_err(out_code, out_err, err_cap, 1002, "target 必须为 daily_expenses 或 transactions");
        return -1;
    }
    const csilk_json_t* rows = csilk_json_get(body, "rows");
    if (!rows || !csilk_json_is_array(rows)) {
        set_err(out_code, out_err, err_cap, 1002, "rows 必须为 JSON 数组");
        return -1;
    }
    size_t count = csilk_json_array_size(rows);
    if (count == 0 || count > MF_BILL_IMPORT_MAX_ROWS) {
        set_err(out_code, out_err, err_cap, 1002, "rows 数量必须在 1~2000 条之间");
        return -1;
    }
    const char* src = csilk_json_get_string(body, "source");
    *out_target = target;
    *out_source = (src && src[0]) ? src : "custom";
    *out_default_asset = db_get_int(body, "default_asset_id");
    *out_default_cat = db_get_int(body, "default_category_id");
    *out_rows = rows;
    *out_count = count;
    return 0;
}

int
bill_import_usecase_preview(void*               raw_pool,
                            int64_t             user_id,
                            int64_t             ledger_id,
                            const csilk_json_t* body,
                            csilk_json_t**      out_data,
                            int*                out_code,
                            char*               out_err,
                            size_t              err_cap)
{
    csilk_db_pool_t* pool = (csilk_db_pool_t*)raw_pool;
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_data) {
        set_err(out_code, out_err, err_cap, 1002, "参数错误");
        return -1;
    }

    bill_target_t       target = BILL_TARGET_UNKNOWN;
    const char*         source = NULL;
    int64_t             default_asset_id = 0, default_cat_id = 0;
    const csilk_json_t* rows = NULL;
    size_t              count = 0;
    if (validate_bill_request(body,
                              &target,
                              &source,
                              &default_asset_id,
                              &default_cat_id,
                              &rows,
                              &count,
                              out_code,
                              out_err,
                              err_cap) != 0) {
        return -1;
    }

    char (*seen_keys)[128] = calloc(count, sizeof(*seen_keys));
    if (!seen_keys) {
        set_err(out_code, out_err, err_cap, 500, "内存不足");
        return -1;
    }

    csilk_json_t* rules = mf_import_rule_list(pool, user_id);
    csilk_json_t* rows_out = csilk_json_array();
    int           ready_cnt = 0, dup_cnt = 0, invalid_cnt = 0, rule_cnt = 0;

    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        bill_row_resolved_t res;
        if (!r || !csilk_json_is_object(r)) {
            invalid_cnt++;
            csilk_json_t* item = csilk_json_object();
            csilk_json_add_int(item, "row_index", (int64_t)i);
            csilk_json_add_string(item, "status", "invalid");
            csilk_json_add_string(item, "error", "行数据必须为 JSON 对象");
            csilk_json_array_append(rows_out, item);
            continue;
        }
        resolve_row(pool,
                    user_id,
                    ledger_id,
                    target,
                    source,
                    default_asset_id,
                    default_cat_id,
                    rules,
                    r,
                    i,
                    seen_keys,
                    i,
                    &res);

        if (res.idem_key[0]) {
            snprintf(seen_keys[i], sizeof(seen_keys[i]), "%s", res.idem_key);
        }
        if (res.matched_rule) {
            rule_cnt++;
        }

        const char* status = "ready";
        if (res.in_db_duplicate || res.in_batch_duplicate) {
            status = "duplicate";
            dup_cnt++;
        } else if (res.error_msg[0]) {
            status = "invalid";
            invalid_cnt++;
        } else {
            ready_cnt++;
        }

        csilk_json_t* item = csilk_json_object();
        csilk_json_add_int(item, "row_index", res.row_index);
        csilk_json_add_string(item, "status", status);
        if (res.in_db_duplicate) {
            csilk_json_add_string(item, "duplicate_reason", "database");
            csilk_json_add_int(item, "existing_id", res.existing_id);
        } else if (res.in_batch_duplicate) {
            csilk_json_add_string(item, "duplicate_reason", "batch");
        }
        csilk_json_add_string(item, "idempotency_key", res.idem_key);
        csilk_json_add_int(item, "resolved_asset_id", res.asset_id);
        csilk_json_add_int(item, "resolved_linked_asset_id", res.linked_asset_id);
        csilk_json_add_int(item, "resolved_category_id", res.category_id);
        csilk_json_add_string(item, "resolved_type", res.resolved_type);
        csilk_json_add_bool(item, "matched_rule", res.matched_rule);
        if (res.error_msg[0]) {
            csilk_json_add_string(item, "error", res.error_msg);
        }
        csilk_json_array_append(rows_out, item);
    }

    if (rules) {
        csilk_json_free(rules);
    }
    free(seen_keys);

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_int(data, "total", (int64_t)count);
    csilk_json_add_int(data, "ready_count", ready_cnt);
    csilk_json_add_int(data, "duplicate_count", dup_cnt);
    csilk_json_add_int(data, "invalid_count", invalid_cnt);
    csilk_json_add_int(data, "matched_rules_count", rule_cnt);
    csilk_json_add_array(data, "rows", rows_out);
    *out_data = data;
    return 0;
}

static int
commit_single_daily_expense(csilk_db_pool_t*           pool,
                            int64_t                    user_id,
                            int64_t                    ledger_id,
                            const bill_row_resolved_t* res,
                            char*                      err_buf,
                            size_t                     err_cap)
{
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "bill_import_exp", &scope) != 0) {
        snprintf(err_buf, err_cap, "开启事务失败");
        return -1;
    }
    int64_t eid = mf_daily_expense_repo_insert_str_key(pool,
                                                       user_id,
                                                       ledger_id,
                                                       res->category_id,
                                                       res->asset_id,
                                                       res->resolved_type,
                                                       res->amount_buf,
                                                       res->currency,
                                                       res->date_s,
                                                       res->note ? res->note : "",
                                                       res->idem_key[0] ? res->idem_key : NULL);
    if (eid <= 0) {
        db_tx_scope_rollback(pool, &scope);
        snprintf(err_buf, err_cap, "写入日常收支失败");
        return -1;
    }
    currency_t cur = currency_from_str(res->currency);
    money_t    amt_m = money_from_decimal(res->amount_d, cur);
    int        is_income = (strcmp(res->resolved_type, "income") == 0);
    if (ledger_apply_expense_dated(pool,
                                   user_id,
                                   res->asset_id,
                                   amt_m,
                                   is_income,
                                   eid,
                                   res->note ? res->note : "",
                                   res->date_s) != 0) {
        db_tx_scope_rollback(pool, &scope);
        snprintf(err_buf, err_cap, "账本余额更新失败");
        return -1;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        snprintf(err_buf, err_cap, "事务提交失败");
        return -1;
    }
    return 0;
}

static int
commit_single_transaction(csilk_db_pool_t*           pool,
                          int64_t                    user_id,
                          int64_t                    ledger_id,
                          const bill_row_resolved_t* res,
                          char*                      err_buf,
                          size_t                     err_cap)
{
    currency_t cur = currency_from_str(res->currency);
    money_t    amt_m = money_from_decimal(res->amount_d, cur);
    money_t    fee_m = money_zero(cur);
    if (res->fee_buf[0]) {
        decimal_t fee_d = decimal_zero();
        if (decimal_from_string(res->fee_buf, &fee_d) == DECIMAL_OK) {
            fee_m = money_from_decimal(fee_d, cur);
        }
    }
    price_t price_p = price_zero(cur);
    if (res->price_buf[0]) {
        price_from_string(res->price_buf, cur, &price_p);
    }
    quantity_t qty_q = quantity_zero();
    if (res->qty_buf[0]) {
        quantity_from_string(res->qty_buf, &qty_q);
    }
    ledger_tx_t ltx = {
        .id = 0,
        .user_id = user_id,
        .asset_id = res->asset_id,
        .linked_asset_id = res->linked_asset_id,
        .category_id = res->category_id,
        .type = ledger_tx_type_from_str(res->resolved_type),
        .type_str = res->resolved_type,
        .amount = amt_m,
        .price = price_p,
        .quantity = qty_q,
        .fee = fee_m,
        .tx_date = res->date_s,
        .note = res->note ? res->note : "",
        .idempotency_key = res->idem_key[0] ? res->idem_key : NULL,
        .parent_tx_id = 0,
        .ledger_id = ledger_id,
    };
    int rc = ledger_apply_tx(pool, &ltx);
    if (rc != 0) {
        if (rc == LEDGER_ERR_FX_UNAVAILABLE) {
            snprintf(err_buf, err_cap, "币种 %s 缺少可用汇率", currency_code(&amt_m.currency));
        } else {
            snprintf(err_buf, err_cap, "写入交易失败或持有份额不足");
        }
        return -1;
    }
    return 0;
}

int
bill_import_usecase_commit(void*               raw_pool,
                           int64_t             user_id,
                           int64_t             ledger_id,
                           const csilk_json_t* body,
                           csilk_json_t**      out_data,
                           int*                out_code,
                           char*               out_err,
                           size_t              err_cap)
{
    csilk_db_pool_t* pool = (csilk_db_pool_t*)raw_pool;
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_data) {
        set_err(out_code, out_err, err_cap, 1002, "参数错误");
        return -1;
    }

    bill_target_t       target = BILL_TARGET_UNKNOWN;
    const char*         source = NULL;
    int64_t             default_asset_id = 0, default_cat_id = 0;
    const csilk_json_t* rows = NULL;
    size_t              count = 0;
    if (validate_bill_request(body,
                              &target,
                              &source,
                              &default_asset_id,
                              &default_cat_id,
                              &rows,
                              &count,
                              out_code,
                              out_err,
                              err_cap) != 0) {
        return -1;
    }

    bool skip_duplicates =
        csilk_json_get(body, "skip_duplicates") ? (db_get_bool(body, "skip_duplicates") != 0) : true;

    char (*seen_keys)[128] = calloc(count, sizeof(*seen_keys));
    if (!seen_keys) {
        set_err(out_code, out_err, err_cap, 500, "内存不足");
        return -1;
    }

    csilk_json_t* rules = mf_import_rule_list(pool, user_id);
    int           imported = 0, skipped = 0, errors = 0, matched_rules = 0;
    char          errors_detail[2048] = {0};

    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        if (!r || !csilk_json_is_object(r)) {
            errors++;
            mf_import_append_error(
                errors_detail, sizeof(errors_detail), "第%zu行: 行数据格式错误\n", i + 1);
            continue;
        }
        bill_row_resolved_t res;
        resolve_row(pool,
                    user_id,
                    ledger_id,
                    target,
                    source,
                    default_asset_id,
                    default_cat_id,
                    rules,
                    r,
                    i,
                    seen_keys,
                    i,
                    &res);

        if (res.in_db_duplicate || res.in_batch_duplicate) {
            if (skip_duplicates) {
                skipped++;
            } else {
                errors++;
                mf_import_append_error(
                    errors_detail, sizeof(errors_detail), "第%lld行: 重复交易\n", (long long)res.row_index);
            }
            continue;
        }
        if (res.error_msg[0]) {
            errors++;
            mf_import_append_error(errors_detail,
                                   sizeof(errors_detail),
                                   "第%lld行: %s\n",
                                   (long long)res.row_index,
                                   res.error_msg);
            continue;
        }
        if (res.idem_key[0]) {
            snprintf(seen_keys[i], sizeof(seen_keys[i]), "%s", res.idem_key);
        }
        if (res.matched_rule) {
            matched_rules++;
        }

        char row_err[256] = {0};
        int  rc = (target == BILL_TARGET_DAILY_EXPENSES)
                      ? commit_single_daily_expense(pool, user_id, ledger_id, &res, row_err, sizeof(row_err))
                      : commit_single_transaction(pool, user_id, ledger_id, &res, row_err, sizeof(row_err));
        if (rc != 0) {
            errors++;
            mf_import_append_error(errors_detail,
                                   sizeof(errors_detail),
                                   "第%lld行: %s\n",
                                   (long long)res.row_index,
                                   row_err);
            continue;
        }
        imported++;
    }

    if (rules) {
        csilk_json_free(rules);
    }
    free(seen_keys);

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_int(data, "imported", imported);
    csilk_json_add_int(data, "skipped_duplicates", skipped);
    csilk_json_add_int(data, "errors", errors);
    csilk_json_add_int(data, "matched_rules", matched_rules);
    if (errors_detail[0]) {
        csilk_json_add_string(data, "errors_detail", errors_detail);
    }
    *out_data = data;
    return 0;
}
