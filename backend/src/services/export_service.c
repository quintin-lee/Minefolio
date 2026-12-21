#include "services/export_service.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/response.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/jwt.h"
#include "common/tx_types.h"
#include "common/balance.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "common/mf_csv.h"
#include <ctype.h>

static void
format_csv_decimal(const csilk_json_t* row,
                   const char*         key,
                   int32_t             min_scale,
                   bool                hide_non_positive,
                   char*               out,
                   size_t              out_sz)
{
    if (!out || out_sz == 0) {
        return;
    }
    out[0] = '\0';
    const csilk_json_t* val = csilk_json_get(row, key);
    if (!val || csilk_json_is_null(val)) {
        if (!hide_non_positive) {
            snprintf(out, out_sz, min_scale == 4 ? "0.0000" : "0.00");
        }
        return;
    }
    decimal_t d = db_get_decimal(row, key);
    if (hide_non_positive && !decimal_is_positive(d)) {
        return;
    }
    int32_t   use_scale = d.scale > min_scale ? (d.scale <= 8 ? d.scale : 8) : min_scale;
    decimal_t rounded = d;
    if (d.scale > use_scale) {
        (void)decimal_round(d, use_scale, ROUND_HALF_UP, &rounded);
    }
    char raw[64];
    if (decimal_to_string_fixed(rounded, use_scale, raw, sizeof(raw)) <= 0) {
        if (!hide_non_positive) {
            snprintf(out, out_sz, min_scale == 4 ? "0.0000" : "0.00");
        }
        return;
    }
    char* dot = strchr(raw, '.');
    if (dot) {
        size_t len = strlen(raw);
        while (len > 0 && raw[len - 1] == '0' && (int32_t)((raw + len - 1) - dot) > min_scale) {
            raw[--len] = '\0';
        }
    }
    snprintf(out, out_sz, "%s", raw);
}

static void
csv_finalize_truncated_quotes(char* out, size_t out_sz)
{
    if (!out || out_sz == 0) {
        return;
    }
    size_t len = strlen(out);
    if (out[0] != '"') {
        return;
    }
    if (out_sz < 3) {
        out[0] = '\0';
        return;
    }
    size_t quotes = 0;
    for (size_t i = 0; i < len; i++) {
        if (out[i] == '"') {
            quotes++;
        }
    }
    if ((quotes % 2) == 0 && len >= 2 && out[len - 1] == '"') {
        return;
    }
    size_t keep = (len < out_sz - 1) ? len : (out_sz - 2);
    while (keep > 1 && ((unsigned char)out[keep - 1] & 0xC0) == 0x80) {
        keep--;
    }
    if (keep > 1 && ((unsigned char)out[keep - 1] & 0x80) != 0) {
        keep--;
    }
    if (keep == 0) {
        keep = 1;
    }
    out[keep] = '"';
    out[keep + 1] = '\0';
}

/**
 * @brief 防御 CSV 公式注入 (CWE-1236) 并执行 RFC 4180 转义
 *
 * 对以 =, +, @, \t, \r 开头或非纯负数格式的 - 开头单元格加单引号前缀，
 * 避免 Excel / LibreOffice / Google Sheets 将导出的用户备注或资产名作为公式执行。
 */
static void
mf_csv_safe_escape(char* out, size_t out_sz, const char* in)
{
    if (!out || out_sz == 0) {
        return;
    }
    if (!in || !in[0]) {
        mf_csv_escape(out, out_sz, "");
        return;
    }
    bool danger = (in[0] == '=' || in[0] == '+' || in[0] == '@' || in[0] == '\t' || in[0] == '\r');
    if (in[0] == '-' && !isdigit((unsigned char)in[1])) {
        danger = true;
    }
    if (!danger) {
        mf_csv_escape(out, out_sz, in);
        csv_finalize_truncated_quotes(out, out_sz);
        return;
    }
    size_t slen = strlen(in);
    char   stack_buf[1024];
    char*  prefixed = (slen + 2 <= sizeof(stack_buf)) ? stack_buf : (char*)malloc(slen + 2);
    if (!prefixed) {
        size_t copy_len = sizeof(stack_buf) - 2;
        stack_buf[0] = '\'';
        memcpy(stack_buf + 1, in, copy_len);
        stack_buf[1 + copy_len] = '\0';
        mf_csv_escape(out, out_sz, stack_buf);
        csv_finalize_truncated_quotes(out, out_sz);
        return;
    }
    prefixed[0] = '\'';
    memcpy(prefixed + 1, in, slen + 1);
    mf_csv_escape(out, out_sz, prefixed);
    csv_finalize_truncated_quotes(out, out_sz);
    if (prefixed != stack_buf) {
        free(prefixed);
    }
}

csilk_json_t*
export_query_transactions_rows(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        return NULL;
    }
    const char* sql = "SELECT t.transaction_date, t.transaction_type, t.source_type, "
                      "CAST(t.amount AS TEXT) AS amount, "
                      "CAST(t.price_per_unit AS TEXT) AS price_per_unit, "
                      "CAST(t.quantity AS TEXT) AS quantity, "
                      "CAST(t.fee AS TEXT) AS fee, "
                      "t.currency, t.note, "
                      "a.name as asset_name, la.name as linked_asset_name, c.name as category_name "
                      "FROM transactions t "
                      "LEFT JOIN assets a ON t.asset_id=a.id "
                      "LEFT JOIN assets la ON t.linked_asset_id=la.id "
                      "LEFT JOIN categories c ON t.category_id=c.id "
                      "WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                          "t") " "
                               "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                                   "a") " "
                                        "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                                            "la") " "
                                                  "ORDER BY t.transaction_date DESC, t.id DESC";
    const csilk_db_param_t params[] = {db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()};
    return csilk_db_query_param_json_typed(pool, sql, params);
}

csilk_json_t*
export_query_daily_expenses_rows(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        return NULL;
    }
    const char* sql = "SELECT de.expense_date, de.expense_type, "
                      "CAST(de.amount AS TEXT) AS amount, de.currency, de.note, "
                      "a.name as asset_name, c.name as category_name "
                      "FROM daily_expenses de "
                      "LEFT JOIN assets a ON de.asset_id=a.id "
                      "LEFT JOIN categories c ON de.category_id=c.id "
                      "WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                          "de") " "
                                "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                                    "a") " "
                                         "ORDER BY de.expense_date DESC, de.id DESC";
    const csilk_db_param_t params[] = {db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()};
    return csilk_db_query_param_json_typed(pool, sql, params);
}

void
transactions_export_csv(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id <= 0) {
        return;
    }

    csilk_json_t* rows = export_query_transactions_rows(db_get_pool(), user_id, ledger_id);

    char*  csv = NULL;
    size_t csv_len = 0;
    size_t csv_cap = 4096;
    csv = malloc(csv_cap);
    if (!csv) {
        if (rows) {
            csilk_json_free(rows);
        }
        respond_error(c, 500, "内存不足");
        return;
    }
    csv_len = snprintf(csv,
                       csv_cap,
                       "date,asset_name,category_name,transaction_type,source_type,amount,price_"
                       "per_unit,quantity,fee,currency,linked_asset_name,note\n");
    /* Prepend UTF-8 BOM */
    {
        unsigned char bom[] = {0xef, 0xbb, 0xbf};
        if (csv_len + 3 <= csv_cap) {
            memmove(csv + 3, csv, csv_len);
            memcpy(csv, bom, 3);
            csv_len += 3;
        }
    }

    char buf[4096];
    if (rows && csilk_json_array_size(rows) > 0) {
        for (size_t i = 0; i < csilk_json_array_size(rows); i++) {
            const csilk_json_t* row = csilk_json_array_get(rows, i);
            const char*         date = csilk_json_get_string(row, "transaction_date");
            const char*         tx_type = csilk_json_get_string(row, "transaction_type");
            const char*         src_type = csilk_json_get_string(row, "source_type");
            const char*         currency = csilk_json_get_string(row, "currency");
            const char*         asset_name = csilk_json_get_string(row, "asset_name");
            const char*         linked_name = csilk_json_get_string(row, "linked_asset_name");
            const char*         cat_name = csilk_json_get_string(row, "category_name");
            const char*         note = csilk_json_get_string(row, "note");

            char escaped_date[64], escaped_type[64], escaped_src[64];
            char escaped_amount[64], escaped_price[64], escaped_qty[64];
            char escaped_fee[64];
            char escaped_currency[32], escaped_asset[256], escaped_linked[256];
            char escaped_cat[256], escaped_note[512];

            mf_csv_safe_escape(escaped_date, sizeof(escaped_date), date ? date : "");
            mf_csv_safe_escape(escaped_type, sizeof(escaped_type), tx_type ? tx_type : "");
            mf_csv_safe_escape(escaped_src, sizeof(escaped_src), src_type ? src_type : "");
            format_csv_decimal(row, "amount", 2, false, escaped_amount, sizeof(escaped_amount));
            format_csv_decimal(
                row, "price_per_unit", 4, true, escaped_price, sizeof(escaped_price));
            format_csv_decimal(row, "quantity", 4, true, escaped_qty, sizeof(escaped_qty));
            format_csv_decimal(row, "fee", 2, true, escaped_fee, sizeof(escaped_fee));
            mf_csv_safe_escape(
                escaped_currency, sizeof(escaped_currency), currency ? currency : "CNY");
            mf_csv_safe_escape(escaped_asset, sizeof(escaped_asset), asset_name ? asset_name : "");
            mf_csv_safe_escape(
                escaped_linked, sizeof(escaped_linked), linked_name ? linked_name : "");
            mf_csv_safe_escape(escaped_cat, sizeof(escaped_cat), cat_name ? cat_name : "");
            mf_csv_safe_escape(escaped_note, sizeof(escaped_note), note ? note : "");

            int raw_len = snprintf(buf,
                                   sizeof(buf),
                                   "%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n",
                                   escaped_date,
                                   escaped_asset,
                                   escaped_cat,
                                   escaped_type,
                                   escaped_src,
                                   escaped_amount,
                                   escaped_price,
                                   escaped_qty,
                                   escaped_fee,
                                   escaped_currency,
                                   escaped_linked,
                                   escaped_note);
            if (raw_len < 0) {
                continue;
            }
            size_t line_len = (size_t)raw_len >= sizeof(buf) ? (sizeof(buf) - 1) : (size_t)raw_len;

            if (csv_len + line_len + 1 > csv_cap) {
                csv_cap = csv_cap * 2 + line_len;
                char* tmp = realloc(csv, csv_cap);
                if (!tmp) {
                    free(csv);
                    if (rows) {
                        csilk_json_free(rows);
                    }
                    respond_error(c, 500, "内存不足");
                    return;
                }
                csv = tmp;
            }
            memcpy(csv + csv_len, buf, line_len);
            csv_len += line_len;
        }
    }
    if (rows) {
        csilk_json_free(rows);
    }

    time_t    now = time(NULL);
    char      date_str[16];
    struct tm tm_local;
    strftime(date_str, sizeof(date_str), "%Y-%m-%d", localtime_r(&now, &tm_local));

    char fname[160];
    snprintf(fname, sizeof(fname), "attachment; filename=\"transactions_%s.csv\"", date_str);

    csilk_status(c, CSILK_STATUS_OK);
    csilk_ctx_set_header(c, "Content-Type", "text/csv; charset=utf-8");
    csilk_ctx_set_header(c, "Content-Disposition", fname);
    csilk_response_write(c, (const uint8_t*)csv, csv_len);
    csilk_response_end(c);
    free(csv);
}
void
daily_expenses_export_csv(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id <= 0) {
        return;
    }

    csilk_json_t* rows = export_query_daily_expenses_rows(db_get_pool(), user_id, ledger_id);

    char*  csv = NULL;
    size_t csv_len = 0, csv_cap = 4096;
    csv = malloc(csv_cap);
    if (!csv) {
        if (rows) {
            csilk_json_free(rows);
        }
        respond_error(c, 500, "内存不足");
        return;
    }
    csv_len =
        snprintf(csv, csv_cap, "date,asset_name,category_name,expense_type,amount,currency,note\n");
    {
        unsigned char bom[] = {0xef, 0xbb, 0xbf};
        if (csv_len + 3 <= csv_cap) {
            memmove(csv + 3, csv, csv_len);
            memcpy(csv, bom, 3);
            csv_len += 3;
        }
    }

    char buf[4096];
    if (rows && csilk_json_array_size(rows) > 0) {
        for (size_t i = 0; i < csilk_json_array_size(rows); i++) {
            const csilk_json_t* row = csilk_json_array_get(rows, i);
            char                e_date[32], e_asset[256], e_cat[256], e_type[16], e_amount[64];
            char                e_currency[16], e_note[512];
            mf_csv_safe_escape(e_date, sizeof(e_date), csilk_json_get_string(row, "expense_date"));
            mf_csv_safe_escape(e_asset, sizeof(e_asset), csilk_json_get_string(row, "asset_name"));
            mf_csv_safe_escape(e_cat, sizeof(e_cat), csilk_json_get_string(row, "category_name"));
            mf_csv_safe_escape(e_type, sizeof(e_type), csilk_json_get_string(row, "expense_type"));
            format_csv_decimal(row, "amount", 2, false, e_amount, sizeof(e_amount));
            mf_csv_safe_escape(
                e_currency, sizeof(e_currency), csilk_json_get_string(row, "currency"));
            mf_csv_safe_escape(e_note, sizeof(e_note), csilk_json_get_string(row, "note"));

            int raw_len = snprintf(buf,
                                   sizeof(buf),
                                   "%s,%s,%s,%s,%s,%s,%s\n",
                                   e_date,
                                   e_asset,
                                   e_cat,
                                   e_type,
                                   e_amount,
                                   e_currency,
                                   e_note);
            if (raw_len < 0) {
                continue;
            }
            size_t line_len = (size_t)raw_len >= sizeof(buf) ? (sizeof(buf) - 1) : (size_t)raw_len;

            if (csv_len + line_len + 1 > csv_cap) {
                csv_cap = csv_cap * 2 + line_len;
                char* tmp = realloc(csv, csv_cap);
                if (!tmp) {
                    free(csv);
                    if (rows) {
                        csilk_json_free(rows);
                    }
                    respond_error(c, 500, "内存不足");
                    return;
                }
                csv = tmp;
            }
            memcpy(csv + csv_len, buf, line_len);
            csv_len += line_len;
        }
    }
    if (rows) {
        csilk_json_free(rows);
    }

    time_t    now = time(NULL);
    char      date_str[16];
    struct tm tm_local;
    strftime(date_str, sizeof(date_str), "%Y-%m-%d", localtime_r(&now, &tm_local));

    char fname[180];
    snprintf(fname, sizeof(fname), "attachment; filename=\"daily_expenses_%s.csv\"", date_str);

    csilk_status(c, CSILK_STATUS_OK);
    csilk_ctx_set_header(c, "Content-Type", "text/csv; charset=utf-8");
    csilk_ctx_set_header(c, "Content-Disposition", fname);
    csilk_response_write(c, (const uint8_t*)csv, csv_len);
    csilk_response_end(c);
    free(csv);
}
