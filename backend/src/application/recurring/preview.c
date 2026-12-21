#include "application/recurring/internal.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
copy_str(const char* src, char* dst, size_t cap)
{
    if (!dst || cap == 0) {
        return;
    }
    snprintf(dst, cap, "%s", src ? src : "");
}

static csilk_json_t*
parse_tag_ids_array(const char* raw_json)
{
    csilk_json_t* parsed = (raw_json && raw_json[0]) ? csilk_json_parse(raw_json) : NULL;
    if (parsed && csilk_json_is_array(parsed)) {
        return parsed;
    }
    if (parsed) {
        csilk_json_free(parsed);
    }
    return csilk_json_array();
}

money_t
mf_recurring_lookup_card_debt(csilk_db_pool_t* pool, const mf_recurring_bill_t* bill)
{
    if (!pool || !bill || strcmp(bill->bill_type, "credit_card_bill") != 0 ||
        bill->liability_asset_id <= 0) {
        return money_zero(bill ? bill->currency : currency_from_str("CNY"));
    }
    money_t debt = money_zero(bill->currency);
    char    bal_s[64] = {0};
    if (recurring_repo_get_asset_balance_info(pool,
                                              bill->user_id,
                                              bill->liability_asset_id,
                                              bal_s,
                                              sizeof(bal_s),
                                              NULL,
                                              0,
                                              NULL,
                                              0,
                                              NULL,
                                              0,
                                              NULL,
                                              NULL) == 0) {
        mf_parse_money_str(bal_s, bill->currency, &debt);
        if (!money_is_positive(debt)) {
            debt = money_zero(bill->currency);
        }
    }
    return debt;
}

csilk_json_t*
mf_recurring_format_bill_row(const csilk_json_t* row)
{
    if (!row || !csilk_json_is_object(row)) {
        return NULL;
    }
    csilk_json_t* out = csilk_json_object();
    csilk_json_add_int(out, "id", (int)db_get_int(row, "id"));
    csilk_json_add_int(out, "user_id", (int)db_get_int(row, "user_id"));
    csilk_json_add_int(out, "ledger_id", (int)db_get_int(row, "ledger_id"));
    csilk_json_add_string(out, "name", csilk_json_get_string(row, "name"));
    csilk_json_add_string(out, "bill_type", csilk_json_get_string(row, "bill_type"));
    csilk_json_add_int(out, "funding_asset_id", (int)db_get_int(row, "funding_asset_id"));
    csilk_json_add_string(
        out, "funding_asset_name", csilk_json_get_string(row, "funding_asset_name"));
    int64_t lia_id = db_get_int(row, "liability_asset_id");
    if (lia_id > 0) {
        csilk_json_add_int(out, "liability_asset_id", (int)lia_id);
        csilk_json_add_string(
            out, "liability_asset_name", csilk_json_get_string(row, "liability_asset_name"));
    } else {
        csilk_json_add_null(out, "liability_asset_id");
        csilk_json_add_string(out, "liability_asset_name", "");
    }
    int64_t cat_id = db_get_int(row, "category_id");
    if (cat_id > 0) {
        csilk_json_add_int(out, "category_id", (int)cat_id);
        csilk_json_add_string(out, "category_name", csilk_json_get_string(row, "category_name"));
    } else {
        csilk_json_add_null(out, "category_id");
        csilk_json_add_string(out, "category_name", "");
    }
    const char* cur_raw = csilk_json_get_string(row, "currency");
    currency_t  cur = currency_from_str((cur_raw && cur_raw[0]) ? cur_raw : "CNY");
    char        amt_s[64], rem_s[64], rate_s[64];
    money_to_string(db_get_money(row, "amount", cur), amt_s, sizeof(amt_s));
    money_to_string(db_get_money(row, "remaining_principal", cur), rem_s, sizeof(rem_s));
    decimal_to_string(db_get_decimal(row, "annual_rate_pct"), rate_s, sizeof(rate_s));

    csilk_json_add_object(
        out, "tag_ids", parse_tag_ids_array(csilk_json_get_string(row, "tag_ids_json")));
    csilk_json_add_string(out, "currency", currency_code(&cur));
    csilk_json_add_string(out, "amount", amt_s);
    csilk_json_add_string(out, "remaining_principal", rem_s);
    csilk_json_add_string(
        out, "amortization_method", csilk_json_get_string(row, "amortization_method"));
    csilk_json_add_string(out, "annual_rate_pct", rate_s);
    csilk_json_add_int(out, "total_periods", (int)db_get_int(row, "total_periods"));
    csilk_json_add_int(out, "completed_periods", (int)db_get_int(row, "completed_periods"));
    csilk_json_add_string(out, "frequency", csilk_json_get_string(row, "frequency"));
    csilk_json_add_int(out, "day_of_period", (int)db_get_int(row, "day_of_period"));
    csilk_json_add_int(out, "statement_day", (int)db_get_int(row, "statement_day"));
    csilk_json_add_string(out, "start_date", csilk_json_get_string(row, "start_date"));
    csilk_json_add_string(out, "end_date", csilk_json_get_string(row, "end_date"));
    csilk_json_add_string(out, "next_due_date", csilk_json_get_string(row, "next_due_date"));
    csilk_json_add_int(out, "lead_days", (int)db_get_int(row, "lead_days"));
    csilk_json_add_bool(out, "auto_post", db_get_int(row, "auto_post") != 0);
    csilk_json_add_string(out, "status", csilk_json_get_string(row, "status"));
    csilk_json_add_string(out, "note", csilk_json_get_string(row, "note"));
    csilk_json_add_string(out, "created_at", csilk_json_get_string(row, "created_at"));
    csilk_json_add_string(out, "updated_at", csilk_json_get_string(row, "updated_at"));
    return out;
}

csilk_json_t*
mf_recurring_format_occ_row(const csilk_json_t* row)
{
    if (!row || !csilk_json_is_object(row)) {
        return NULL;
    }
    const char* cur_raw = csilk_json_get_string(row, "currency");
    currency_t  cur = currency_from_str((cur_raw && cur_raw[0]) ? cur_raw : "CNY");
    char        p_s[64], i_s[64], f_s[64], t_s[64];
    money_to_string(db_get_money(row, "principal_amount", cur), p_s, sizeof(p_s));
    money_to_string(db_get_money(row, "interest_amount", cur), i_s, sizeof(i_s));
    money_to_string(db_get_money(row, "fee_amount", cur), f_s, sizeof(f_s));
    money_to_string(db_get_money(row, "total_amount", cur), t_s, sizeof(t_s));

    csilk_json_t* out = csilk_json_object();
    csilk_json_add_int(out, "id", (int)db_get_int(row, "id"));
    csilk_json_add_int(out, "bill_id", (int)db_get_int(row, "bill_id"));
    csilk_json_add_int(out, "period_no", (int)db_get_int(row, "period_no"));
    csilk_json_add_string(out, "period_date", csilk_json_get_string(row, "period_date"));
    csilk_json_add_string(out, "principal_amount", p_s);
    csilk_json_add_string(out, "interest_amount", i_s);
    csilk_json_add_string(out, "fee_amount", f_s);
    csilk_json_add_string(out, "total_amount", t_s);
    if (csilk_json_get(row, "actual_amount")) {
        char a_s[64];
        money_to_string(db_get_money(row, "actual_amount", cur), a_s, sizeof(a_s));
        csilk_json_add_string(out, "actual_amount", a_s);
    }
    csilk_json_add_string(out, "status", csilk_json_get_string(row, "status"));
    int64_t exp_id = db_get_int(row, "expense_id");
    int64_t tr_id = db_get_int(row, "transfer_id");
    if (exp_id > 0) {
        csilk_json_add_int(out, "expense_id", (int)exp_id);
    } else {
        csilk_json_add_null(out, "expense_id");
    }
    if (tr_id > 0) {
        csilk_json_add_int(out, "transfer_id", (int)tr_id);
    } else {
        csilk_json_add_null(out, "transfer_id");
    }
    csilk_json_add_string(out, "last_error", csilk_json_get_string(row, "last_error"));
    csilk_json_add_string(out, "executed_at", csilk_json_get_string(row, "executed_at"));
    if (csilk_json_get(row, "bill_name")) {
        csilk_json_add_string(out, "bill_name", csilk_json_get_string(row, "bill_name"));
        csilk_json_add_string(out, "bill_type", csilk_json_get_string(row, "bill_type"));
        csilk_json_add_string(out, "currency", csilk_json_get_string(row, "currency"));
        csilk_json_add_int(out, "funding_asset_id", (int)db_get_int(row, "funding_asset_id"));
        csilk_json_add_string(
            out, "funding_asset_name", csilk_json_get_string(row, "funding_asset_name"));
        int64_t lia_id = db_get_int(row, "liability_asset_id");
        if (lia_id > 0) {
            csilk_json_add_int(out, "liability_asset_id", (int)lia_id);
        } else {
            csilk_json_add_null(out, "liability_asset_id");
        }
        csilk_json_add_string(
            out, "liability_asset_name", csilk_json_get_string(row, "liability_asset_name"));
    }
    return out;
}

int
recurring_usecase_preview_amortization(csilk_db_pool_t*                             pool,
                                       const preview_amortization_cmd_t* cmd,
                                       csilk_json_t**                    out_resp,
                                       recurring_usecase_result_t*       out_res)
{
    (void)pool;
    if (!cmd || !out_resp || !out_res) {
        return -1;
    }
    *out_resp = NULL;

    const char* cur_s = (cmd->currency && cmd->currency[0]) ? cmd->currency : "CNY";
    currency_t  cur = currency_from_str(cur_s);
    if (!currency_is_valid(cur)) {
        mf_recurring_set_res(out_res, 1002, "不支持的币种代码", 0);
        return -1;
    }
    money_t principal;
    if (!cmd->principal_str || mf_parse_money_str(cmd->principal_str, cur, &principal) != 0 ||
        !money_is_positive(principal)) {
        mf_recurring_set_res(out_res, 1002, "本金必须为正数", 0);
        return -1;
    }
    mf_amort_method_t method = MF_AMORT_EQUAL_INSTALLMENT;
    if (cmd->amortization_method && cmd->amortization_method[0] &&
        !mf_amort_method_from_str(cmd->amortization_method, &method)) {
        mf_recurring_set_res(out_res, 1002, "无效的摊还方式", 0);
        return -1;
    }
    decimal_t rate = decimal_zero();
    if (cmd->annual_rate_pct_str && cmd->annual_rate_pct_str[0] &&
        (mf_parse_decimal_str(cmd->annual_rate_pct_str, &rate) != 0 ||
         decimal_is_negative(rate) || decimal_cmp(rate, decimal_from_int(100)) > 0)) {
        mf_recurring_set_res(out_res, 1002, "年利率必须在 0 到 100 之间", 0);
        return -1;
    }

    mf_amort_params_t params = {
        .principal = principal,
        .annual_rate_pct = rate,
        .total_periods = cmd->total_periods,
        .method = method,
        .day_of_period = cmd->day_of_period,
    };
    copy_str((cmd->start_date && cmd->start_date[0]) ? cmd->start_date : "2026-01-01",
             params.start_date,
             sizeof(params.start_date));
    copy_str((cmd->frequency && cmd->frequency[0]) ? cmd->frequency : "monthly",
             params.frequency,
             sizeof(params.frequency));

    mf_amort_period_t* rows = (mf_amort_period_t*)calloc(MF_AMORT_MAX_PERIODS, sizeof(*rows));
    if (!rows) {
        mf_recurring_set_res(out_res, 500, "内存不足", 0);
        return -1;
    }
    size_t             cnt = 0;
    mf_amort_summary_t sum;
    if (mf_amort_generate_schedule(&params, rows, MF_AMORT_MAX_PERIODS, &cnt, &sum) != 0) {
        free(rows);
        mf_recurring_set_res(out_res, 1002, "摊还试算参数无效（期数范围 1-600）", 0);
        return -1;
    }

    char pt_s[64], it_s[64], ft_s[64], rt_s[64], fp_s[64], lp_s[64];
    money_to_string(sum.principal_total, pt_s, sizeof(pt_s));
    money_to_string(sum.interest_total, it_s, sizeof(it_s));
    money_to_string(sum.fee_total, ft_s, sizeof(ft_s));
    money_to_string(sum.repayment_total, rt_s, sizeof(rt_s));
    money_to_string(sum.first_period_amount, fp_s, sizeof(fp_s));
    money_to_string(sum.last_period_amount, lp_s, sizeof(lp_s));

    csilk_json_t* sum_obj = csilk_json_object();
    csilk_json_add_string(sum_obj, "principal_total", pt_s);
    csilk_json_add_string(sum_obj, "interest_total", it_s);
    csilk_json_add_string(sum_obj, "fee_total", ft_s);
    csilk_json_add_string(sum_obj, "repayment_total", rt_s);
    csilk_json_add_string(sum_obj, "first_period_amount", fp_s);
    csilk_json_add_string(sum_obj, "last_period_amount", lp_s);

    csilk_json_t* arr = csilk_json_array();
    for (size_t i = 0; i < cnt; i++) {
        char p_s[64], i_s[64], f_s[64], t_s[64], r_s[64];
        money_to_string(rows[i].principal, p_s, sizeof(p_s));
        money_to_string(rows[i].interest, i_s, sizeof(i_s));
        money_to_string(rows[i].fee, f_s, sizeof(f_s));
        money_to_string(rows[i].total, t_s, sizeof(t_s));
        money_to_string(rows[i].remaining_principal, r_s, sizeof(r_s));

        csilk_json_t* item = csilk_json_object();
        csilk_json_add_int(item, "period_no", rows[i].period_no);
        csilk_json_add_string(item, "due_date", rows[i].due_date);
        csilk_json_add_string(item, "principal_amount", p_s);
        csilk_json_add_string(item, "interest_amount", i_s);
        csilk_json_add_string(item, "fee_amount", f_s);
        csilk_json_add_string(item, "total_amount", t_s);
        csilk_json_add_string(item, "remaining_principal", r_s);
        csilk_json_array_append(arr, item);
    }
    free(rows);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_object(resp, "summary", sum_obj);
    csilk_json_add_object(resp, "schedule", arr);
    *out_resp = resp;
    mf_recurring_set_res(out_res, 0, "ok", 0);
    return 0;
}
