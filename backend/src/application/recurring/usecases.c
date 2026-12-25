#include "application/recurring/internal.h"
#include "application/account/usecases.h"
#include "common/db.h"
#include "domain/asset/entity.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/category_repo_impl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
copy_str(const char* src, char* dst, size_t cap)
{
    if (!dst || cap == 0) {
        return;
    }
    snprintf(dst, cap, "%s", src ? src : "");
}

void
mf_recurring_set_res(recurring_usecase_result_t* res, int code, const char* msg, int64_t id)
{
    if (!res) {
        return;
    }
    res->code = code;
    res->id = id;
    snprintf(res->message, sizeof(res->message), "%s", msg ? msg : "");
}

int
mf_recurring_validate_asset_perm(csilk_db_pool_t*                       pool,
                                 int64_t                     user_id,
                                 int64_t                     req_ledger_id,
                                 int64_t                     asset_id,
                                 bool                        require_liability,
                                 recurring_usecase_result_t* out_res,
                                 int64_t*                    out_asset_ledger_id)
{
    if (out_asset_ledger_id) {
        *out_asset_ledger_id = 0;
    }
    if (asset_id <= 0) {
        return 0;
    }

    char bal_s[64] = {0}, cur[16] = {0}, atype[32] = {0}, aname[128] = {0};
    bool is_masked = false, is_archived = false;
    if (recurring_repo_get_asset_balance_info(pool,
                                              user_id,
                                              asset_id,
                                              bal_s,
                                              sizeof(bal_s),
                                              cur,
                                              sizeof(cur),
                                              atype,
                                              sizeof(atype),
                                              aname,
                                              sizeof(aname),
                                              &is_masked,
                                              &is_archived) != 0) {
        mf_recurring_set_res(out_res, 1003, "关联资产不存在或无权限访问", 0);
        return -1;
    }
    if (is_archived) {
        mf_recurring_set_res(out_res, 1002, "关联账户已归档，请先恢复或更换账户", 0);
        return -1;
    }
    if (require_liability && !mf_asset_is_liability_type_str(atype)) {
        mf_recurring_set_res(
            out_res, 1002, "贷款/分期/信用卡账单的目标资产必须为负债类资产", 0);
        return -1;
    }

    int64_t alid = 0, aaid = 0;
    if (asset_get_ledger_and_account(pool, asset_id, &alid, &aaid) == 0) {
        if (out_asset_ledger_id) {
            *out_asset_ledger_id = alid;
        }
        if (alid > 0 && req_ledger_id > 0 && alid != req_ledger_id) {
            mf_recurring_set_res(out_res, 1004, "Forbidden: 不支持跨账本绑定资产", 0);
            return -1;
        }
        if (alid > 0 || req_ledger_id > 0 || aaid > 0) {
            int64_t chk_lid = alid > 0 ? alid : req_ledger_id;
            if (account_usecase_check_permission(
                    pool, chk_lid, user_id, aaid, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                mf_recurring_set_res(out_res, 1004, "Forbidden: 关联账户无记账权限", 0);
                return -1;
            }
        }
    }
    return 0;
}

static int
populate_bill_from_create(const create_recurring_bill_cmd_t* cmd,
                          int64_t                            resolved_ledger_id,
                          mf_recurring_bill_t*               bill,
                          money_t*                           override_rem,
                          recurring_usecase_result_t*        out_res)
{
    memset(bill, 0, sizeof(*bill));
    bill->user_id = cmd->user_id;
    bill->ledger_id = resolved_ledger_id;
    bill->funding_asset_id = cmd->funding_asset_id;
    bill->liability_asset_id = cmd->liability_asset_id;
    bill->category_id = cmd->category_id;
    copy_str(cmd->tag_ids_json && cmd->tag_ids_json[0] ? cmd->tag_ids_json : "[]",
             bill->tag_ids_json,
             sizeof(bill->tag_ids_json));
    copy_str(cmd->name, bill->name, sizeof(bill->name));
    copy_str(cmd->bill_type, bill->bill_type, sizeof(bill->bill_type));

    const char* cur_s = (cmd->currency && cmd->currency[0]) ? cmd->currency : "CNY";
    bill->currency = currency_from_str(cur_s);
    if (!currency_is_valid(bill->currency)) {
        mf_recurring_set_res(out_res, 1002, "不支持的币种代码", 0);
        return -1;
    }

    const char* amt_raw = (cmd->amount_str && cmd->amount_str[0]) ? cmd->amount_str : "0";
    if (mf_parse_money_str(amt_raw, bill->currency, &bill->amount) != 0) {
        mf_recurring_set_res(out_res, 1002, "金额格式非法", 0);
        return -1;
    }

    *override_rem = money_zero(bill->currency);
    if (cmd->remaining_principal_str && cmd->remaining_principal_str[0]) {
        if (mf_parse_money_str(cmd->remaining_principal_str, bill->currency, override_rem) != 0 ||
            money_is_negative(*override_rem)) {
            mf_recurring_set_res(out_res, 1002, "剩余本金格式非法", 0);
            return -1;
        }
    }

    copy_str(cmd->amortization_method && cmd->amortization_method[0] ? cmd->amortization_method
                                                                     : "none",
             bill->amortization_method,
             sizeof(bill->amortization_method));
    const char* rate_raw =
        (cmd->annual_rate_pct_str && cmd->annual_rate_pct_str[0]) ? cmd->annual_rate_pct_str : "0";
    if (mf_parse_decimal_str(rate_raw, &bill->annual_rate_pct) != 0) {
        mf_recurring_set_res(out_res, 1002, "利率格式非法", 0);
        return -1;
    }

    bill->total_periods = cmd->total_periods;
    bill->completed_periods = cmd->completed_periods;
    copy_str(cmd->frequency && cmd->frequency[0] ? cmd->frequency : "monthly",
             bill->frequency,
             sizeof(bill->frequency));
    bill->day_of_period = cmd->day_of_period > 0 ? cmd->day_of_period : 1;
    bill->statement_day = cmd->statement_day;
    copy_str(cmd->start_date, bill->start_date, sizeof(bill->start_date));
    copy_str(cmd->end_date, bill->end_date, sizeof(bill->end_date));
    bill->lead_days = cmd->lead_days >= 0 ? cmd->lead_days : 3;
    bill->auto_post = cmd->auto_post;
    copy_str("active", bill->status, sizeof(bill->status));
    copy_str(cmd->idempotency_key, bill->idempotency_key, sizeof(bill->idempotency_key));
    copy_str(cmd->note, bill->note, sizeof(bill->note));
    return 0;
}

static csilk_json_t*
build_create_response(csilk_db_pool_t* pool, int64_t id, const mf_recurring_bill_t* bill)
{
    csilk_json_t* out = csilk_json_object();
    csilk_json_add_int(out, "id", (int)id);
    csilk_json_add_string(out, "next_due_date", bill->next_due_date);

    char rem_s[64];
    money_to_string(bill->remaining_principal, rem_s, sizeof(rem_s));
    csilk_json_add_string(out, "remaining_principal", rem_s);

    money_t card_debt = mf_recurring_lookup_card_debt(pool, bill);

    mf_amort_period_t next_p;
    if (strcmp(bill->status, "active") == 0 &&
        mf_recurring_rule_calc_next_period(bill, card_debt, &next_p) == 0) {
        char p_s[64], i_s[64], f_s[64], t_s[64];
        money_to_string(next_p.principal, p_s, sizeof(p_s));
        money_to_string(next_p.interest, i_s, sizeof(i_s));
        money_to_string(next_p.fee, f_s, sizeof(f_s));
        money_to_string(next_p.total, t_s, sizeof(t_s));
        csilk_json_t* pv = csilk_json_object();
        csilk_json_add_int(pv, "period_no", next_p.period_no);
        csilk_json_add_string(pv, "principal_amount", p_s);
        csilk_json_add_string(pv, "interest_amount", i_s);
        csilk_json_add_string(pv, "fee_amount", f_s);
        csilk_json_add_string(pv, "total_amount", t_s);
        csilk_json_add_object(out, "next_period_preview", pv);
    } else {
        csilk_json_add_null(out, "next_period_preview");
    }
    return out;
}

int
recurring_usecase_create(csilk_db_pool_t*                              pool,
                         const create_recurring_bill_cmd_t* cmd,
                         csilk_json_t**                     out_resp,
                         recurring_usecase_result_t*        out_res)
{
    if (!pool || !cmd || !out_resp || !out_res) {
        return -1;
    }
    *out_resp = NULL;
    mf_recurring_set_res(out_res, 0, "ok", 0);

    if (cmd->idempotency_key && cmd->idempotency_key[0]) {
        int64_t existing_id = 0;
        if (mf_recurring_repo_find_by_idempotency(
                pool, cmd->user_id, cmd->idempotency_key, &existing_id) == 0 &&
            existing_id > 0) {
            mf_recurring_bill_t exist;
            if (mf_recurring_repo_get(pool, cmd->user_id, cmd->ledger_id, existing_id, &exist) ==
                0) {
                *out_resp = build_create_response(pool, existing_id, &exist);
                mf_recurring_set_res(out_res, 0, "ok", existing_id);
                return 0;
            }
        }
    }

    bool    req_lia = mf_recurring_requires_liability(cmd->bill_type);
    int64_t f_lid = 0, l_lid = 0;
    if (mf_recurring_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, cmd->funding_asset_id, false, out_res, &f_lid) !=
        0) {
        return -1;
    }
    if (cmd->liability_asset_id > 0 &&
        mf_recurring_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, cmd->liability_asset_id, req_lia, out_res, &l_lid) !=
            0) {
        return -1;
    }
    if (f_lid > 0 && l_lid > 0 && f_lid != l_lid) {
        mf_recurring_set_res(out_res, 1004, "Forbidden: 付款账户与负债账户须在同一账本", 0);
        return -1;
    }

    int64_t eff_lid = (cmd->ledger_id > 0) ? cmd->ledger_id : (f_lid > 0 ? f_lid : l_lid);
    if (cmd->category_id > 0 &&
        mf_category_repo_exists(pool, cmd->user_id, eff_lid, cmd->category_id) <= 0) {
        mf_recurring_set_res(out_res, 1003, "分类不存在或无权访问", 0);
        return -1;
    }
    mf_recurring_bill_t bill;
    money_t             override_rem;
    if (populate_bill_from_create(cmd, eff_lid, &bill, &override_rem, out_res) != 0) {
        return -1;
    }

    char err[128] = {0};
    if (mf_recurring_rule_validate_and_normalize(&bill, err, sizeof(err)) != 0) {
        mf_recurring_set_res(out_res, 1002, err, 0);
        return -1;
    }
    if (mf_recurring_rule_init_progress(&bill, override_rem) != 0) {
        mf_recurring_set_res(out_res, 1002, "计算首期进度或剩余本金失败", 0);
        return -1;
    }

    int64_t new_id = 0;
    if (mf_recurring_repo_create(pool, &bill, &new_id) != 0 || new_id <= 0) {
        if (cmd->idempotency_key && cmd->idempotency_key[0]) {
            int64_t existing_id = 0;
            if (mf_recurring_repo_find_by_idempotency(
                    pool, cmd->user_id, cmd->idempotency_key, &existing_id) == 0 &&
                existing_id > 0) {
                mf_recurring_bill_t exist;
                if (mf_recurring_repo_get(
                        pool, cmd->user_id, cmd->ledger_id, existing_id, &exist) == 0) {
                    *out_resp = build_create_response(pool, existing_id, &exist);
                    mf_recurring_set_res(out_res, 0, "ok", existing_id);
                    return 0;
                }
            }
        }
        mf_recurring_set_res(out_res, 500, "保存周期账单失败", 0);
        return -1;
    }

    *out_resp = build_create_response(pool, new_id, &bill);
    mf_recurring_set_res(out_res, 0, "ok", new_id);
    return 0;
}

int
recurring_usecase_get(csilk_db_pool_t*                       pool,
                      int64_t                     user_id,
                      int64_t                     ledger_id,
                      int64_t                     id,
                      csilk_json_t**              out_item,
                      recurring_usecase_result_t* out_res)
{
    if (!pool || !out_item || !out_res) {
        return -1;
    }
    *out_item = NULL;
    csilk_json_t* raw = recurring_repo_get_detailed(pool, user_id, ledger_id, id);
    if (!raw) {
        mf_recurring_set_res(out_res, 1003, "周期账单不存在", 0);
        return -1;
    }
    *out_item = mf_recurring_format_bill_row(raw);
    csilk_json_free(raw);
    mf_recurring_set_res(out_res, 0, "ok", id);
    return 0;
}

int
recurring_usecase_list(csilk_db_pool_t*                       pool,
                       int64_t                     user_id,
                       int64_t                     ledger_id,
                       const char*                 bill_type,
                       const char*                 status,
                       int64_t                     page,
                       int64_t                     page_size,
                       csilk_json_t**              out_list,
                       int64_t*                    out_total,
                       recurring_usecase_result_t* out_res)
{
    if (!pool || !out_list || !out_res) {
        return -1;
    }
    int64_t       total = 0;
    csilk_json_t* rows = recurring_repo_list_paged(
        pool, user_id, ledger_id, bill_type, status, page, page_size, &total);
    csilk_json_t* arr = csilk_json_array();
    if (rows) {
        size_t n = csilk_json_array_size(rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* fmt = mf_recurring_format_bill_row(csilk_json_array_get(rows, i));
            if (fmt) {
                csilk_json_array_append(arr, fmt);
            }
        }
        csilk_json_free(rows);
    }
    *out_list = arr;
    if (out_total) {
        *out_total = total;
    }
    mf_recurring_set_res(out_res, 0, "ok", 0);
    return 0;
}

int
recurring_usecase_update(csilk_db_pool_t*                              pool,
                         const update_recurring_bill_cmd_t* cmd,
                         recurring_usecase_result_t*        out_res)
{
    if (!pool || !cmd || !out_res || cmd->id <= 0) {
        return -1;
    }
    mf_recurring_bill_t old_bill;
    if (mf_recurring_repo_get(pool, cmd->user_id, cmd->ledger_id, cmd->id, &old_bill) != 0) {
        mf_recurring_set_res(out_res, 1003, "周期账单不存在", 0);
        return -1;
    }

    if (mf_recurring_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, old_bill.funding_asset_id, false, out_res, NULL) !=
        0) {
        return -1;
    }

    int64_t eff_funding = cmd->funding_asset_id > 0 ? cmd->funding_asset_id
                                                    : old_bill.funding_asset_id;
    int64_t eff_liability =
        cmd->liability_asset_id >= 0 ? cmd->liability_asset_id : old_bill.liability_asset_id;
    const char* eff_type = (cmd->bill_type && cmd->bill_type[0]) ? cmd->bill_type : old_bill.bill_type;
    bool        req_lia = mf_recurring_requires_liability(eff_type);

    if (mf_recurring_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, eff_funding, false, out_res, NULL) != 0) {
        return -1;
    }
    if (eff_liability > 0 &&
        mf_recurring_validate_asset_perm(
            pool, cmd->user_id, cmd->ledger_id, eff_liability, req_lia, out_res, NULL) != 0) {
        return -1;
    }

    mf_recurring_bill_t upd = old_bill;
    upd.funding_asset_id = eff_funding;
    upd.liability_asset_id = eff_liability;
    if (cmd->category_id >= 0) {
        if (cmd->category_id > 0 &&
            mf_category_repo_exists(pool, cmd->user_id, old_bill.ledger_id, cmd->category_id) <=
                0) {
            mf_recurring_set_res(out_res, 1003, "分类不存在或无权访问", 0);
            return -1;
        }
        upd.category_id = cmd->category_id;
    }
    if (cmd->tag_ids_json && cmd->tag_ids_json[0]) {
        copy_str(cmd->tag_ids_json, upd.tag_ids_json, sizeof(upd.tag_ids_json));
    }
    if (cmd->name && cmd->name[0]) {
        copy_str(cmd->name, upd.name, sizeof(upd.name));
    }
    copy_str(eff_type, upd.bill_type, sizeof(upd.bill_type));
    if (cmd->currency && cmd->currency[0]) {
        upd.currency = currency_from_str(cmd->currency);
        if (!currency_is_valid(upd.currency)) {
            mf_recurring_set_res(out_res, 1002, "不支持的币种代码", 0);
            return -1;
        }
    }
    if (cmd->amount_str && cmd->amount_str[0]) {
        if (mf_parse_money_str(cmd->amount_str, upd.currency, &upd.amount) != 0) {
            mf_recurring_set_res(out_res, 1002, "金额格式非法", 0);
            return -1;
        }
    }
    money_t override_rem = money_zero(upd.currency);
    bool    has_rem_override = false;
    if (cmd->remaining_principal_str && cmd->remaining_principal_str[0]) {
        if (mf_parse_money_str(cmd->remaining_principal_str, upd.currency, &override_rem) != 0 ||
            money_is_negative(override_rem)) {
            mf_recurring_set_res(out_res, 1002, "剩余本金格式非法", 0);
            return -1;
        }
        has_rem_override = true;
    }
    if (cmd->amortization_method && cmd->amortization_method[0]) {
        copy_str(cmd->amortization_method, upd.amortization_method, sizeof(upd.amortization_method));
    }
    if (cmd->annual_rate_pct_str && cmd->annual_rate_pct_str[0]) {
        if (mf_parse_decimal_str(cmd->annual_rate_pct_str, &upd.annual_rate_pct) != 0) {
            mf_recurring_set_res(out_res, 1002, "利率格式非法", 0);
            return -1;
        }
    }
    if (cmd->total_periods >= 0) {
        upd.total_periods = cmd->total_periods;
    }
    if (cmd->completed_periods >= 0) {
        upd.completed_periods = cmd->completed_periods;
    }
    if (cmd->frequency && cmd->frequency[0]) {
        copy_str(cmd->frequency, upd.frequency, sizeof(upd.frequency));
    }
    if (cmd->day_of_period > 0) {
        upd.day_of_period = cmd->day_of_period;
    }
    if (cmd->statement_day >= 0) {
        upd.statement_day = cmd->statement_day;
    }
    if (cmd->start_date && cmd->start_date[0]) {
        copy_str(cmd->start_date, upd.start_date, sizeof(upd.start_date));
    }
    if (cmd->end_date) {
        copy_str(cmd->end_date, upd.end_date, sizeof(upd.end_date));
    }
    if (cmd->lead_days >= 0) {
        upd.lead_days = cmd->lead_days;
    }
    upd.auto_post = cmd->auto_post;
    if (cmd->status && cmd->status[0]) {
        copy_str(cmd->status, upd.status, sizeof(upd.status));
    }
    if (cmd->note) {
        copy_str(cmd->note, upd.note, sizeof(upd.note));
    }

    char err[128] = {0};
    if (mf_recurring_rule_validate_and_normalize(&upd, err, sizeof(err)) != 0) {
        mf_recurring_set_res(out_res, 1002, err, 0);
        return -1;
    }
    if (has_rem_override) {
        upd.remaining_principal = override_rem;
    } else if (cmd->start_date && cmd->start_date[0]) {
        mf_amort_next_due_date(upd.start_date,
                               upd.frequency,
                               upd.day_of_period,
                               upd.completed_periods,
                               upd.next_due_date,
                               sizeof(upd.next_due_date));
    }

    if (mf_recurring_repo_update(pool, &upd) != 0) {
        mf_recurring_set_res(out_res, 1004, "更新周期账单失败或无修改权限", 0);
        return -1;
    }
    mf_recurring_set_res(out_res, 0, "ok", upd.id);
    return 0;
}

int
recurring_usecase_delete(csilk_db_pool_t*                       pool,
                         int64_t                     user_id,
                         int64_t                     ledger_id,
                         int64_t                     id,
                         recurring_usecase_result_t* out_res)
{
    if (!pool || !out_res) {
        return -1;
    }
    mf_recurring_bill_t bill;
    if (mf_recurring_repo_get(pool, user_id, ledger_id, id, &bill) != 0) {
        mf_recurring_set_res(out_res, 1003, "周期账单不存在", 0);
        return -1;
    }
    if (mf_recurring_validate_asset_perm(
            pool, user_id, ledger_id, bill.funding_asset_id, false, out_res, NULL) != 0) {
        return -1;
    }
    if (mf_recurring_repo_delete(pool, user_id, ledger_id, id) != 0) {
        mf_recurring_set_res(out_res, 1004, "删除周期账单失败或无权限", 0);
        return -1;
    }
    mf_recurring_set_res(out_res, 0, "ok", id);
    return 0;
}

int
recurring_usecase_list_occurrences(csilk_db_pool_t*                       pool,
                                   int64_t                     user_id,
                                   int64_t                     ledger_id,
                                   int64_t                     bill_id,
                                   int64_t                     page,
                                   int64_t                     page_size,
                                   csilk_json_t**              out_list,
                                   int64_t*                    out_total,
                                   recurring_usecase_result_t* out_res)
{
    if (!pool || !out_list || !out_res) {
        return -1;
    }
    int64_t       total = 0;
    csilk_json_t* rows = recurring_repo_list_occurrences_paged(
        pool, user_id, ledger_id, bill_id, page, page_size, &total);
    csilk_json_t* arr = csilk_json_array();
    if (rows) {
        size_t n = csilk_json_array_size(rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* fmt = mf_recurring_format_occ_row(csilk_json_array_get(rows, i));
            if (fmt) {
                csilk_json_array_append(arr, fmt);
            }
        }
        csilk_json_free(rows);
    }
    *out_list = arr;
    if (out_total) {
        *out_total = total;
    }
    mf_recurring_set_res(out_res, 0, "ok", 0);
    return 0;
}

int
recurring_usecase_list_pending(csilk_db_pool_t*                       pool,
                               int64_t                     user_id,
                               int64_t                     ledger_id,
                               csilk_json_t**              out_resp,
                               recurring_usecase_result_t* out_res)
{
    if (!pool || !out_resp || !out_res) {
        return -1;
    }
    *out_resp = NULL;
    csilk_json_t* rows = recurring_repo_list_pending_detailed(pool, user_id, ledger_id);
    csilk_json_t* arr = csilk_json_array();
    if (rows) {
        size_t n = csilk_json_array_size(rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* fmt = mf_recurring_format_occ_row(csilk_json_array_get(rows, i));
            if (fmt) {
                csilk_json_array_append(arr, fmt);
            }
        }
        csilk_json_free(rows);
    }

    char today_ymd[16];
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    snprintf(today_ymd,
             sizeof(today_ymd),
             "%04d-%02d-%02d",
             tm_now.tm_year + 1900,
             tm_now.tm_mon + 1,
             tm_now.tm_mday);

    csilk_json_t* warnings = NULL;
    mf_recurring_collect_shortfalls(pool, user_id, ledger_id, today_ymd, 7, &warnings);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_object(resp, "items", arr);
    csilk_json_add_object(resp, "shortfall_warnings", warnings ? warnings : csilk_json_array());
    *out_resp = resp;
    mf_recurring_set_res(out_res, 0, "ok", 0);
    return 0;
}
