#pragma once
#include "common/db_params.h"
#include "common/pool_fwd.h"

static int
parse_expense_period_parts(const char*      year_str,
                           const char*      month_str,
                           bool             require_month,
                           int*             out_year,
                           int*             out_month,
                           bool*            out_has_month,
                           report_result_t* out_res)
{
    time_t     now = time(NULL);
    struct tm  tm_now_storage;
    struct tm* tm_now = localtime_r(&now, &tm_now_storage);

    int year = tm_now ? (tm_now->tm_year + 1900) : 1970;
    if (year_str && year_str[0] != '\0') {
        int64_t parsed = parse_query_int_strict(year_str, -1);
        if (parsed < 1970 || parsed > 2100) {
            if (out_res) {
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "年份参数非法");
            }
            return -1;
        }
        year = (int)parsed;
    }

    int  month = tm_now ? (tm_now->tm_mon + 1) : 1;
    bool has_month = require_month;
    if (month_str && month_str[0] != '\0') {
        int64_t parsed_m = parse_query_int_strict(month_str, -1);
        if (parsed_m < 1 || parsed_m > 12) {
            if (out_res) {
                out_res->code = 1002;
                snprintf(out_res->message, sizeof(out_res->message), "月份参数非法");
            }
            return -1;
        }
        month = (int)parsed_m;
        has_month = true;
    }

    if (out_year) {
        *out_year = year;
    }
    if (out_month) {
        *out_month = month;
    }
    if (out_has_month) {
        *out_has_month = has_month;
    }
    return 0;
}

void
report_expense_monthly(csilk_db_pool_t* pool, const report_query_t* q, report_result_t* out_res)
{
    if (!pool || !q || !out_res) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        }
        return;
    }
    memset(out_res, 0, sizeof(*out_res));

    int year_val = 0, month_val = 0;
    if (parse_expense_period_parts(q->year, q->month, true, &year_val, &month_val, NULL, out_res) !=
        0) {
        return;
    }
    char date_pattern[32];
    snprintf(date_pattern, sizeof(date_pattern), "%04d-%02d-%%", year_val, month_val);

    const csilk_db_param_t params[] = {db_param_i64(q->ledger_id),
                                       db_param_i64(q->user_id),
                                       db_param_i64(q->user_id),
                                       db_param_i64(q->user_id),
                                       db_param_text(date_pattern),
                                       db_param_i64(q->user_id),
                                       db_param_i64(q->user_id),
                                       csilk_db_params_end()};

    csilk_json_t* rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT de.expense_date, de.expense_type, de.amount, de.currency, c.name as category_name "
        "FROM daily_expenses de LEFT JOIN categories c ON de.category_id=c.id "
        "LEFT JOIN assets a ON de.asset_id=a.id "
        "WHERE de.ledger_id=? AND (de.user_id=? OR EXISTS (SELECT 1 FROM ledgers _l WHERE "
        "_l.id=de.ledger_id AND _l.owner_id=?) OR EXISTS (SELECT 1 FROM ledger_members lm WHERE "
        "lm.ledger_id=de.ledger_id AND lm.user_id=?)) AND CAST(de.expense_date AS TEXT) LIKE ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
                                               "ORDER BY de.expense_date ASC",
        params);

    currency_t base_cur = currency_from_str("CNY");
    money_t    income_m = money_zero(base_cur);
    money_t    expense_m = money_zero(base_cur);

    typedef struct {
        char    name[128];
        char    expense_type[32];
        money_t amount;
    } cat_item_t;

    cat_item_t cats[128];
    int        cat_count = 0;

    typedef struct {
        char    date[32];
        money_t income;
        money_t expense;
    } daily_item_t;

    daily_item_t daily_items[64];
    int          daily_count = 0;

    if (rows) {
        size_t n = csilk_json_array_size(rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            const char*   type = csilk_json_get_string(r, "expense_type");
            const char*   cur_s = csilk_json_get_string(r, "currency");
            currency_t    cur = currency_from_str(cur_s ? cur_s : "CNY");
            const char*   cname = csilk_json_get_string(r, "category_name");
            const char*   dt = csilk_json_get_string(r, "expense_date");
            money_t       amt = exchange_rate_convert_m(db_get_money(r, "amount", cur), base_cur);
            money_t       acc;

            if (type && strcmp(type, "income") == 0) {
                if (money_add(income_m, amt, &acc) == DECIMAL_OK) {
                    income_m = acc;
                }
            } else {
                if (money_add(expense_m, amt, &acc) == DECIMAL_OK) {
                    expense_m = acc;
                }
            }

            if (cname && type) {
                int found = -1;
                for (int k = 0; k < cat_count; k++) {
                    if (strcmp(cats[k].name, cname) == 0 &&
                        strcmp(cats[k].expense_type, type) == 0) {
                        found = k;
                        break;
                    }
                }
                if (found >= 0) {
                    if (money_add(cats[found].amount, amt, &acc) == DECIMAL_OK) {
                        cats[found].amount = acc;
                    }
                } else if (cat_count < 128) {
                    strncpy(cats[cat_count].name, cname, sizeof(cats[0].name) - 1);
                    cats[cat_count].name[sizeof(cats[0].name) - 1] = '\0';
                    strncpy(cats[cat_count].expense_type, type, sizeof(cats[0].expense_type) - 1);
                    cats[cat_count].expense_type[sizeof(cats[0].expense_type) - 1] = '\0';
                    cats[cat_count].amount = amt;
                    cat_count++;
                }
            }

            if (dt) {
                /* Daily breakdown is day-grained even when records carry a time. */
                char day[16];
                snprintf(day, sizeof(day), "%.10s", dt);
                int d_idx = -1;
                for (int d = 0; d < daily_count; d++) {
                    if (strcmp(daily_items[d].date, day) == 0) {
                        d_idx = d;
                        break;
                    }
                }
                if (d_idx < 0 && daily_count < 64) {
                    d_idx = daily_count++;
                    strncpy(daily_items[d_idx].date, day, sizeof(daily_items[0].date) - 1);
                    daily_items[d_idx].date[sizeof(daily_items[0].date) - 1] = '\0';
                    daily_items[d_idx].income = money_zero(base_cur);
                    daily_items[d_idx].expense = money_zero(base_cur);
                }
                if (d_idx >= 0) {
                    if (type && strcmp(type, "income") == 0) {
                        if (money_add(daily_items[d_idx].income, amt, &acc) == DECIMAL_OK) {
                            daily_items[d_idx].income = acc;
                        }
                    } else {
                        if (money_add(daily_items[d_idx].expense, amt, &acc) == DECIMAL_OK) {
                            daily_items[d_idx].expense = acc;
                        }
                    }
                }
            }
        }
        csilk_json_free(rows);
    }

    for (int i = 0; i < cat_count - 1; i++) {
        for (int j = i + 1; j < cat_count; j++) {
            if (money_cmp(cats[j].amount, cats[i].amount) > 0) {
                cat_item_t tmp = cats[i];
                cats[i] = cats[j];
                cats[j] = tmp;
            }
        }
    }

    csilk_json_t* by_cat = csilk_json_array();
    for (int k = 0; k < cat_count; k++) {
        money_t denom_m = (strcmp(cats[k].expense_type, "income") == 0) ? income_m : expense_m;
        double  pct = 0.0;
        if (money_is_positive(denom_m)) {
            percentage_t pct_d;
            if (percentage_calc(cats[k].amount, denom_m, 2, ROUND_HALF_UP, &pct_d) == DECIMAL_OK) {
                pct = percentage_to_double(pct_d);
            }
        }
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "name", cats[k].name);
        csilk_json_add_string(item, "expense_type", cats[k].expense_type);
        csilk_json_add_number(item, "amount", money_to_double(cats[k].amount));
        csilk_json_add_number(item, "pct", pct);
        csilk_json_array_append(by_cat, item);
    }

    csilk_json_t* tag_rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT t.name as tag_name, de.amount, de.currency "
        "FROM daily_expenses de JOIN expense_tags et ON de.id=et.expense_id "
        "JOIN tags t ON et.tag_id=t.id "
        "LEFT JOIN assets a ON de.asset_id=a.id "
        "WHERE de.ledger_id=? AND (de.user_id=? OR EXISTS (SELECT 1 FROM ledgers _l WHERE "
        "_l.id=de.ledger_id AND _l.owner_id=?) OR EXISTS (SELECT 1 FROM ledger_members lm WHERE "
        "lm.ledger_id=de.ledger_id AND lm.user_id=?)) AND CAST(de.expense_date AS TEXT) LIKE ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
        params);

    typedef struct {
        char    name[128];
        money_t amount;
        int64_t count;
    } tag_item_t;

    tag_item_t tag_items[128];
    int        tag_count = 0;

    if (tag_rows) {
        size_t n = csilk_json_array_size(tag_rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(tag_rows, i);
            const char*   tname = csilk_json_get_string(r, "tag_name");
            const char*   cur_s = csilk_json_get_string(r, "currency");
            currency_t    cur = currency_from_str(cur_s ? cur_s : "CNY");
            money_t       amt = exchange_rate_convert_m(db_get_money(r, "amount", cur), base_cur);
            if (!tname) {
                continue;
            }

            int found = -1;
            for (int k = 0; k < tag_count; k++) {
                if (strcmp(tag_items[k].name, tname) == 0) {
                    found = k;
                    break;
                }
            }
            money_t acc;
            if (found >= 0) {
                if (money_add(tag_items[found].amount, amt, &acc) == DECIMAL_OK) {
                    tag_items[found].amount = acc;
                }
                tag_items[found].count++;
            } else if (tag_count < 128) {
                strncpy(tag_items[tag_count].name, tname, sizeof(tag_items[0].name) - 1);
                tag_items[tag_count].name[sizeof(tag_items[0].name) - 1] = '\0';
                tag_items[tag_count].amount = amt;
                tag_items[tag_count].count = 1;
                tag_count++;
            }
        }
        csilk_json_free(tag_rows);
    }

    for (int i = 0; i < tag_count - 1; i++) {
        for (int j = i + 1; j < tag_count; j++) {
            if (money_cmp(tag_items[j].amount, tag_items[i].amount) > 0) {
                tag_item_t tmp = tag_items[i];
                tag_items[i] = tag_items[j];
                tag_items[j] = tmp;
            }
        }
    }

    csilk_json_t* by_tag = csilk_json_array();
    for (int k = 0; k < tag_count; k++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "tag_name", tag_items[k].name);
        csilk_json_add_number(item, "amount", money_to_double(tag_items[k].amount));
        csilk_json_add_number(item, "count", (double)tag_items[k].count);
        csilk_json_array_append(by_tag, item);
    }

    csilk_json_t* daily = csilk_json_array();
    for (int d = 0; d < daily_count; d++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "expense_date", daily_items[d].date);
        csilk_json_add_number(item, "income", money_to_double(daily_items[d].income));
        csilk_json_add_number(item, "expense", money_to_double(daily_items[d].expense));
        csilk_json_array_append(daily, item);
    }

    money_t balance_m;
    if (money_sub(income_m, expense_m, &balance_m) != DECIMAL_OK) {
        balance_m = income_m;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "year", (double)year_val);
    csilk_json_add_number(resp, "month", (double)month_val);
    csilk_json_add_number(resp, "total_income", money_to_double(income_m));
    csilk_json_add_number(resp, "total_expense", money_to_double(expense_m));
    csilk_json_add_number(resp, "balance", money_to_double(balance_m));
    csilk_json_add_array(resp, "by_category", by_cat);
    csilk_json_add_array(resp, "by_tag", by_tag);
    csilk_json_add_array(resp, "daily_breakdown", daily);

    out_res->code = 0;
    out_res->data_payload = resp;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
}
