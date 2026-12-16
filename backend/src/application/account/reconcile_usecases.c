#include "application/account/reconcile_usecases.h"
#include "application/account/dtos.h"
#include "application/account/usecases.h"
#include "common/balance.h"
#include "common/db.h"
#include "core/financial/currency.h"
#include "core/financial/money.h"
#include "core/ledger/ledger_engine.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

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
is_valid_ymd(const char* s)
{
    if (!s || strlen(s) < 10) {
        return false;
    }
    return isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[1]) &&
           isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3]) && s[4] == '-' &&
           isdigit((unsigned char)s[5]) && isdigit((unsigned char)s[6]) && s[7] == '-' &&
           isdigit((unsigned char)s[8]) && isdigit((unsigned char)s[9]);
}

static void
resolve_reconcile_date(const csilk_json_t* body, char out[16])
{
    const char* raw = body ? csilk_json_get_string(body, "reconcile_date") : NULL;
    if (is_valid_ymd(raw)) {
        snprintf(out, 16, "%.10s", raw);
        return;
    }
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(out, 16, "%Y-%m-%d", &tm_now);
}

static int
verify_account_reconcile_access(csilk_db_pool_t* pool,
                                int64_t          user_id,
                                int64_t          ledger_id,
                                int64_t          account_id,
                                int*             out_code,
                                char*            out_err,
                                size_t           err_cap)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || account_id <= 0) {
        set_err(out_code, out_err, err_cap, 1002, "参数错误");
        return -1;
    }

    csilk_json_t*            acct_obj = NULL;
    account_usecase_result_t ares = {0};
    if (account_usecase_get(pool, user_id, ledger_id, account_id, &acct_obj, &ares) != 0 ||
        !acct_obj) {
        if (acct_obj) {
            csilk_json_free(acct_obj);
        }
        set_err(out_code,
                out_err,
                err_cap,
                ares.code ? ares.code : 1003,
                ares.message[0] ? ares.message : "账户不存在");
        return -1;
    }
    bool masked = db_get_bool(acct_obj, "is_balance_masked") != 0;
    csilk_json_free(acct_obj);

    if (masked) {
        set_err(out_code, out_err, err_cap, 1004, "Forbidden: 余额已掩码，无法执行对账");
        return -1;
    }

    if (account_usecase_check_permission(
            pool, ledger_id, user_id, account_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
        set_err(out_code, out_err, err_cap, 1004, "Forbidden: 该账户无对账写入权限");
        return -1;
    }
    return 0;
}

static const csilk_json_t*
find_asset_in_list(const csilk_json_t* assets, int64_t asset_id)
{
    if (!assets || asset_id <= 0) {
        return NULL;
    }
    size_t n = csilk_json_array_size(assets);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* row = csilk_json_array_get(assets, i);
        if (db_get_int(row, "id") == asset_id) {
            return row;
        }
    }
    return NULL;
}

typedef struct {
    int64_t    asset_id;
    int64_t    category_id;
    char       asset_name[128];
    char       asset_type[32];
    char       currency[16];
    bool       reconcilable;
    bool       is_liability;
    char       status[32];
    char       tx_type[24];
    char       book_str[64];
    char       stmt_str[64];
    char       delta_str[64];
    char       abs_delta_str[64];
    money_t    abs_diff;
    char       error_msg[160];
} reconcile_eval_t;

static void
eval_reconcile_item(const csilk_json_t* asset_row,
                    const char*         stmt_raw,
                    bool                has_stmt,
                    int64_t             req_asset_id,
                    reconcile_eval_t*   out)
{
    memset(out, 0, sizeof(*out));
    out->asset_id = req_asset_id;
    if (!asset_row) {
        snprintf(out->status, sizeof(out->status), "invalid");
        snprintf(out->error_msg, sizeof(out->error_msg), "资产不属于该账户或不可见");
        return;
    }

    out->asset_id = db_get_int(asset_row, "id");
    out->category_id = db_get_int(asset_row, "category_id");
    const char* name = csilk_json_get_string(asset_row, "name");
    const char* atype = csilk_json_get_string(asset_row, "asset_type");
    const char* cur_s = csilk_json_get_string(asset_row, "currency");
    snprintf(out->asset_name, sizeof(out->asset_name), "%s", name ? name : "");
    snprintf(out->asset_type, sizeof(out->asset_type), "%s", (atype && atype[0]) ? atype : "cash");
    snprintf(out->currency, sizeof(out->currency), "%s", (cur_s && cur_s[0]) ? cur_s : "CNY");

    currency_t cur = currency_from_str(out->currency);
    money_t    book_m = db_get_money(asset_row, "current_value", cur);
    money_to_string(book_m, out->book_str, sizeof(out->book_str));

    out->is_liability = (balance_direction(out->asset_type) < 0);
    if (is_investment_type(out->asset_type)) {
        out->reconcilable = false;
        snprintf(out->status, sizeof(out->status), "unsupported_investment");
        snprintf(out->stmt_str, sizeof(out->stmt_str), "%s", out->book_str);
        snprintf(out->delta_str, sizeof(out->delta_str), "0.00");
        snprintf(out->abs_delta_str, sizeof(out->abs_delta_str), "0.00");
        snprintf(out->error_msg, sizeof(out->error_msg), "投资标的请使用持仓校准");
        return;
    }
    out->reconcilable = true;

    if (!has_stmt) {
        snprintf(out->stmt_str, sizeof(out->stmt_str), "%s", out->book_str);
        snprintf(out->delta_str, sizeof(out->delta_str), "0.00");
        snprintf(out->abs_delta_str, sizeof(out->abs_delta_str), "0.00");
        snprintf(out->status, sizeof(out->status), "matched");
        return;
    }

    money_t stmt_m = money_zero(cur);
    if (!stmt_raw || !stmt_raw[0] || money_from_string(stmt_raw, cur, &stmt_m) != DECIMAL_OK) {
        snprintf(out->status, sizeof(out->status), "invalid");
        snprintf(out->error_msg, sizeof(out->error_msg), "无效的对账金额");
        return;
    }
    money_to_string(stmt_m, out->stmt_str, sizeof(out->stmt_str));

    money_t diff_m = money_zero(cur);
    if (money_sub(stmt_m, book_m, &diff_m) != DECIMAL_OK) {
        snprintf(out->status, sizeof(out->status), "invalid");
        snprintf(out->error_msg, sizeof(out->error_msg), "金额计算溢出");
        return;
    }
    money_to_string(diff_m, out->delta_str, sizeof(out->delta_str));

    if (money_is_zero(diff_m)) {
        snprintf(out->abs_delta_str, sizeof(out->abs_delta_str), "0.00");
        snprintf(out->status, sizeof(out->status), "matched");
        return;
    }

    bool    is_pos = money_is_positive(diff_m);
    money_t abs_diff = is_pos ? diff_m : money_neg(diff_m);
    out->abs_diff = abs_diff;
    money_to_string(abs_diff, out->abs_delta_str, sizeof(out->abs_delta_str));

    const char* tx_type =
        out->is_liability ? (is_pos ? "withdrawal" : "deposit") : (is_pos ? "deposit" : "withdrawal");
    snprintf(out->tx_type, sizeof(out->tx_type), "%s", tx_type);
    snprintf(out->status, sizeof(out->status), "needs_adjustment");
}

static csilk_json_t*
eval_to_json(const reconcile_eval_t* e)
{
    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_int(obj, "asset_id", e->asset_id);
    csilk_json_add_string(obj, "asset_name", e->asset_name);
    csilk_json_add_string(obj, "asset_type", e->asset_type);
    csilk_json_add_string(obj, "currency", e->currency);
    csilk_json_add_bool(obj, "reconcilable", e->reconcilable);
    csilk_json_add_bool(obj, "is_liability", e->is_liability);
    csilk_json_add_string(obj, "status", e->status);
    csilk_json_add_string(obj, "tx_type", e->tx_type);
    csilk_json_add_string(obj, "book_balance", e->book_str);
    csilk_json_add_string(obj, "statement_balance", e->stmt_str);
    csilk_json_add_string(obj, "delta", e->delta_str);
    csilk_json_add_string(obj, "abs_delta", e->abs_delta_str);
    if (e->error_msg[0]) {
        csilk_json_add_string(obj, "error", e->error_msg);
    }
    return obj;
}

int
account_reconcile_usecase_preview(void*               raw_pool,
                                  int64_t             user_id,
                                  int64_t             ledger_id,
                                  int64_t             account_id,
                                  const csilk_json_t* body,
                                  csilk_json_t**      out_data,
                                  int*                out_code,
                                  char*               out_err,
                                  size_t              err_cap)
{
    csilk_db_pool_t* pool = (csilk_db_pool_t*)raw_pool;
    if (!out_data) {
        set_err(out_code, out_err, err_cap, 1002, "参数错误");
        return -1;
    }
    if (verify_account_reconcile_access(
            pool, user_id, ledger_id, account_id, out_code, out_err, err_cap) != 0) {
        return -1;
    }

    char rec_date[16];
    resolve_reconcile_date(body, rec_date);

    const csilk_json_t* req_items = body ? csilk_json_get(body, "items") : NULL;
    if (req_items && !csilk_json_is_array(req_items)) {
        set_err(out_code, out_err, err_cap, 1002, "items 必须为数组");
        return -1;
    }
    size_t req_cnt = req_items ? csilk_json_array_size(req_items) : 0;
    if (req_cnt > MF_ACCOUNT_RECONCILE_MAX_ITEMS) {
        set_err(out_code, out_err, err_cap, 1002, "对账条目数超过上限 200");
        return -1;
    }

    csilk_json_t* assets = account_list_reconcile_assets(pool, user_id, ledger_id, account_id);
    if (!assets) {
        set_err(out_code, out_err, err_cap, 500, "查询账户资产失败");
        return -1;
    }

    csilk_json_t* items_out = csilk_json_array();
    int           needs_adj = 0, matched = 0, unsupported = 0, invalid = 0;

    if (req_cnt == 0) {
        size_t n = csilk_json_array_size(assets);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* row = csilk_json_array_get(assets, i);
            reconcile_eval_t    ev;
            eval_reconcile_item(row, NULL, false, db_get_int(row, "id"), &ev);
            if (!ev.reconcilable) {
                unsupported++;
            } else {
                matched++;
            }
            csilk_json_array_append(items_out, eval_to_json(&ev));
        }
    } else {
        for (size_t i = 0; i < req_cnt; i++) {
            const csilk_json_t* it = csilk_json_array_get(req_items, i);
            int64_t             aid = it ? db_get_int(it, "asset_id") : 0;
            char                stmt_buf[64] = {0};
            const char*         stmt_s =
                it ? db_get_decimal_str(it, "statement_balance", stmt_buf, sizeof(stmt_buf)) : NULL;
            const csilk_json_t* asset_row = find_asset_in_list(assets, aid);
            reconcile_eval_t    ev;
            eval_reconcile_item(asset_row, stmt_s, true, aid, &ev);
            if (strcmp(ev.status, "needs_adjustment") == 0) {
                needs_adj++;
            } else if (strcmp(ev.status, "matched") == 0) {
                matched++;
            } else if (strcmp(ev.status, "unsupported_investment") == 0) {
                unsupported++;
            } else {
                invalid++;
            }
            csilk_json_array_append(items_out, eval_to_json(&ev));
        }
    }

    csilk_json_free(assets);

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_int(data, "account_id", account_id);
    csilk_json_add_string(data, "reconcile_date", rec_date);
    csilk_json_add_int(data, "needs_adjustment_count", needs_adj);
    csilk_json_add_int(data, "matched_count", matched);
    csilk_json_add_int(data, "unsupported_count", unsupported);
    csilk_json_add_int(data, "invalid_count", invalid);
    csilk_json_add_array(data, "items", items_out);
    *out_data = data;
    return 0;
}

static void
sanitize_batch_id(const char* raw, char out[64])
{
    out[0] = '\0';
    if (!raw) {
        return;
    }
    size_t j = 0;
    for (size_t i = 0; raw[i] && j < 63; i++) {
        unsigned char ch = (unsigned char)raw[i];
        if (isalnum(ch) || ch == '_' || ch == '-') {
            out[j++] = (char)ch;
        }
    }
    out[j] = '\0';
}

int
account_reconcile_usecase_commit(void*               raw_pool,
                                 int64_t             user_id,
                                 int64_t             ledger_id,
                                 int64_t             account_id,
                                 const csilk_json_t* body,
                                 csilk_json_t**      out_data,
                                 int*                out_code,
                                 char*               out_err,
                                 size_t              err_cap)
{
    csilk_db_pool_t* pool = (csilk_db_pool_t*)raw_pool;
    if (!out_data || !body || !csilk_json_is_object(body)) {
        set_err(out_code, out_err, err_cap, 1002, "请求体必须为 JSON 对象");
        return -1;
    }
    if (verify_account_reconcile_access(
            pool, user_id, ledger_id, account_id, out_code, out_err, err_cap) != 0) {
        return -1;
    }

    const csilk_json_t* req_items = csilk_json_get(body, "items");
    if (!req_items || !csilk_json_is_array(req_items)) {
        set_err(out_code, out_err, err_cap, 1002, "items 必须为非空数组");
        return -1;
    }
    size_t req_cnt = csilk_json_array_size(req_items);
    if (req_cnt == 0 || req_cnt > MF_ACCOUNT_RECONCILE_MAX_ITEMS) {
        set_err(out_code, out_err, err_cap, 1002, "items 数量必须在 1~200 之间");
        return -1;
    }

    for (size_t i = 0; i < req_cnt; i++) {
        const csilk_json_t* it_i = csilk_json_array_get(req_items, i);
        int64_t             aid_i = it_i ? db_get_int(it_i, "asset_id") : 0;
        if (aid_i <= 0) {
            continue;
        }
        for (size_t j = i + 1; j < req_cnt; j++) {
            const csilk_json_t* it_j = csilk_json_array_get(req_items, j);
            if (it_j && db_get_int(it_j, "asset_id") == aid_i) {
                set_err(out_code, out_err, err_cap, 1002, "items 中存在重复的 asset_id");
                return -1;
            }
        }
    }

    char rec_date[16];
    resolve_reconcile_date(body, rec_date);
    const char* user_note = csilk_json_get_string(body, "note");
    char        batch_clean[64];
    sanitize_batch_id(csilk_json_get_string(body, "batch_id"), batch_clean);

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_acct_reconcile", &scope) != 0) {
        set_err(out_code, out_err, err_cap, 500, "开启对账事务失败");
        return -1;
    }

    csilk_json_t* assets = account_list_reconcile_assets(pool, user_id, ledger_id, account_id);
    if (!assets) {
        db_tx_scope_rollback(pool, &scope);
        set_err(out_code, out_err, err_cap, 500, "查询账户资产失败");
        return -1;
    }

    int           reconciled_cnt = 0, matched_cnt = 0, skipped_cnt = 0;
    csilk_json_t* tx_ids = csilk_json_array();
    csilk_json_t* items_out = csilk_json_array();

    for (size_t i = 0; i < req_cnt; i++) {
        const csilk_json_t* it = csilk_json_array_get(req_items, i);
        int64_t             aid = it ? db_get_int(it, "asset_id") : 0;
        char                stmt_buf[64] = {0};
        const char*         stmt_s =
            it ? db_get_decimal_str(it, "statement_balance", stmt_buf, sizeof(stmt_buf)) : NULL;
        const csilk_json_t* asset_row = find_asset_in_list(assets, aid);
        reconcile_eval_t    ev;
        eval_reconcile_item(asset_row, stmt_s, true, aid, &ev);

        if (strcmp(ev.status, "invalid") == 0 ||
            strcmp(ev.status, "unsupported_investment") == 0) {
            db_tx_scope_rollback(pool, &scope);
            csilk_json_free(tx_ids);
            csilk_json_free(items_out);
            csilk_json_free(assets);
            set_err(out_code, out_err, err_cap, 1002, ev.error_msg[0] ? ev.error_msg : "对账项无效");
            return -1;
        }

        char idem_key[128] = {0};
        if (batch_clean[0]) {
            snprintf(idem_key,
                     sizeof(idem_key),
                     "rec:%lld:%lld:%s",
                     (long long)account_id,
                     (long long)ev.asset_id,
                     batch_clean);
            if (tx_find_id_by_idempotency_key(pool, user_id, idem_key) > 0) {
                skipped_cnt++;
                snprintf(ev.status, sizeof(ev.status), "skipped_duplicate");
                csilk_json_array_append(items_out, eval_to_json(&ev));
                continue;
            }
        }

        if (strcmp(ev.status, "matched") == 0) {
            matched_cnt++;
            csilk_json_array_append(items_out, eval_to_json(&ev));
            continue;
        }

        char note_buf[320];
        if (user_note && user_note[0]) {
            snprintf(note_buf, sizeof(note_buf), "[对账校准] %s", user_note);
        } else {
            snprintf(note_buf,
                     sizeof(note_buf),
                     "[对账校准] 账面 %s -> 实际 %s",
                     ev.book_str,
                     ev.stmt_str);
        }

        ledger_tx_t ltx = {
            .id = 0,
            .user_id = user_id,
            .asset_id = ev.asset_id,
            .linked_asset_id = 0,
            .category_id = ev.category_id,
            .type = ledger_tx_type_from_str(ev.tx_type),
            .type_str = ev.tx_type,
            .amount = ev.abs_diff,
            .price = price_zero(currency_from_str(ev.currency)),
            .quantity = quantity_zero(),
            .fee = money_zero(currency_from_str(ev.currency)),
            .tx_date = rec_date,
            .note = note_buf,
            .idempotency_key = idem_key[0] ? idem_key : NULL,
            .parent_tx_id = 0,
            .ledger_id = ledger_id,
        };
        if (ledger_apply_tx(pool, &ltx) != 0 || ltx.id <= 0) {
            db_tx_scope_rollback(pool, &scope);
            csilk_json_free(tx_ids);
            csilk_json_free(items_out);
            csilk_json_free(assets);
            set_err(out_code, out_err, err_cap, 500, "应用对账校准交易失败");
            return -1;
        }
        reconciled_cnt++;
        csilk_json_array_append(tx_ids, csilk_json_number((double)ltx.id));
        csilk_json_array_append(items_out, eval_to_json(&ev));
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        csilk_json_free(tx_ids);
        csilk_json_free(items_out);
        csilk_json_free(assets);
        set_err(out_code, out_err, err_cap, 500, "提交对账事务失败");
        return -1;
    }
    csilk_json_free(assets);

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_int(data, "account_id", account_id);
    csilk_json_add_string(data, "reconcile_date", rec_date);
    csilk_json_add_int(data, "reconciled_count", reconciled_cnt);
    csilk_json_add_int(data, "matched_count", matched_cnt);
    csilk_json_add_int(data, "skipped_count", skipped_cnt);
    csilk_json_add_array(data, "tx_ids", tx_ids);
    csilk_json_add_array(data, "items", items_out);
    *out_data = data;
    return 0;
}
