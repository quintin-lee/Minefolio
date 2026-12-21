#include "application/recurring/internal.h"
#include "application/daily_expense/usecases.h"
#include "application/notification/usecases.h"
#include "application/transfer/usecases.h"
#include "common/db.h"
#include "domain/category/repository.h"
#include "services/market/exchange_rate_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void
mf_recurring_add_days_ymd(const char* base_ymd, int delta_days, char* out_ymd, size_t out_cap)
{
    int y = 2026, m = 1, d = 1;
    if (base_ymd && sscanf(base_ymd, "%d-%d-%d", &y, &m, &d) == 3) {
        struct tm t = {0};
        t.tm_year = y - 1900;
        t.tm_mon = m - 1;
        t.tm_mday = d + delta_days;
        mktime(&t);
        snprintf(out_ymd, out_cap, "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
        return;
    }
    snprintf(out_ymd, out_cap, "2026-01-01");
}

static int64_t
resolve_expense_category_id(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t preferred_id)
{
    if (preferred_id > 0 && mf_category_repo_exists(pool, user_id, ledger_id, preferred_id) == 0) {
        return preferred_id;
    }
    mf_category_t* list = NULL;
    size_t         cnt = 0;
    if (mf_category_repo_list(pool, user_id, ledger_id, "expense", &list, &cnt) == 0 && cnt > 0) {
        int64_t id = list[0].id;
        free(list);
        return id;
    }
    free(list);
    return mf_category_repo_find_or_create(
        pool, user_id, ledger_id, "固定账单与利息", 0, "expense", "cash", "credit-card", 99);
}

static csilk_json_t*
build_expense_tags_payload(const char* tag_ids_json)
{
    csilk_json_t* out = csilk_json_array();
    csilk_json_t* parsed =
        (tag_ids_json && tag_ids_json[0]) ? csilk_json_parse(tag_ids_json) : NULL;
    if (parsed && csilk_json_is_array(parsed)) {
        size_t n = csilk_json_array_size(parsed);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* elem = csilk_json_array_get(parsed, i);
            int64_t             tid = 0;
            if (csilk_json_is_object(elem)) {
                tid = db_get_int(elem, "id");
            } else {
                tid = csilk_json_as_int64(elem, 0);
            }
            if (tid > 0) {
                csilk_json_t* obj = csilk_json_object();
                csilk_json_add_int(obj, "id", (int)tid);
                csilk_json_array_append(out, obj);
            }
        }
    }
    if (parsed) {
        csilk_json_free(parsed);
    }
    return out;
}

static int
parse_opt_money(const char* s, currency_t cur, money_t fallback, money_t* out)
{
    if (!s || !s[0]) {
        *out = fallback;
        return 0;
    }
    if (mf_parse_money_str(s, cur, out) != 0 || money_is_negative(*out)) {
        return -1;
    }
    return 0;
}

int
recurring_usecase_confirm_occurrence(csilk_db_pool_t*                              pool,
                                     const confirm_recurring_occ_cmd_t* cmd,
                                     csilk_json_t**                     out_resp,
                                     recurring_usecase_result_t*        out_res)
{
    if (!pool || !cmd || !out_res) {
        return -1;
    }
    if (out_resp) {
        *out_resp = NULL;
    }
    mf_recurring_set_res(out_res, 0, "ok", 0);

    mf_recurring_occurrence_t occ;
    if (mf_recurring_occ_get(pool, cmd->user_id, cmd->ledger_id, cmd->occ_id, &occ) != 0) {
        mf_recurring_set_res(out_res, 1003, "账单期次不存在", 0);
        return -1;
    }
    if (strcmp(occ.status, "pending") != 0) {
        mf_recurring_set_res(out_res, 1004, "该期账单已处理，无法重复确认", 0);
        return -1;
    }

    mf_recurring_bill_t bill;
    if (mf_recurring_repo_get(pool, cmd->user_id, cmd->ledger_id, occ.bill_id, &bill) != 0) {
        mf_recurring_set_res(out_res, 1003, "关联周期账单不存在", 0);
        return -1;
    }

    int64_t funding_asset_id =
        cmd->funding_asset_id > 0 ? cmd->funding_asset_id : bill.funding_asset_id;
    bool req_lia = mf_recurring_requires_liability(bill.bill_type);
    if (mf_recurring_validate_asset_perm(
            pool, cmd->user_id, bill.ledger_id, funding_asset_id, false, out_res, NULL) != 0) {
        return -1;
    }
    if (bill.liability_asset_id > 0 &&
        mf_recurring_validate_asset_perm(
            pool, cmd->user_id, bill.ledger_id, bill.liability_asset_id, req_lia, out_res, NULL) !=
            0) {
        return -1;
    }

    money_t act_prin, act_int, act_fee;
    if (parse_opt_money(
            cmd->actual_principal_str, bill.currency, occ.principal_amount, &act_prin) != 0 ||
        parse_opt_money(cmd->actual_interest_str, bill.currency, occ.interest_amount, &act_int) !=
            0 ||
        parse_opt_money(cmd->actual_fee_str, bill.currency, occ.fee_amount, &act_fee) != 0) {
        mf_recurring_set_res(out_res, 1002, "实付本金、利息或费用格式非法", 0);
        return -1;
    }

    money_t act_total, exp_part;
    if (money_add(act_int, act_fee, &exp_part) != DECIMAL_OK ||
        money_add(act_prin, exp_part, &act_total) != DECIMAL_OK || !money_is_positive(act_total)) {
        mf_recurring_set_res(out_res, 1002, "实付总金额必须大于 0", 0);
        return -1;
    }

    const char* post_date =
        (cmd->actual_date && cmd->actual_date[0]) ? cmd->actual_date : occ.period_date;
    const char* cur_code = currency_code(&bill.currency);
    char        post_note[256];
    snprintf(post_note,
             sizeof(post_note),
             "%s",
             (cmd->note && cmd->note[0]) ? cmd->note : bill.name);

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "sp_rec_post", &scope) != 0) {
        mf_recurring_set_res(out_res, 500, "开启事务保存点失败", 0);
        return -1;
    }

    int64_t transfer_id = 0;
    int64_t expense_id = 0;

    /* 1. 本金偿还 / 信用卡还款走转账，绝不虚增日常消费支出 */
    if (money_is_positive(act_prin) && bill.liability_asset_id > 0) {
        char prin_s[64];
        money_to_string(act_prin, prin_s, sizeof(prin_s));
        create_transfer_cmd_t tcmd = {
            .user_id = bill.user_id,
            .from_asset_id = funding_asset_id,
            .to_asset_id = bill.liability_asset_id,
            .amount_str = prin_s,
            .currency = cur_code,
            .transfer_date = post_date,
            .note = post_note,
            .ledger_id = bill.ledger_id,
        };
        transfer_usecase_result_t tres = {0};
        if (transfer_usecase_create(pool, &tcmd, &tres) != 0 || tres.code != 0) {
            db_tx_scope_rollback(pool, &scope);
            mf_recurring_set_res(
                out_res, tres.code ? tres.code : 1002, tres.message[0] ? tres.message : "还款转账失败", 0);
            return -1;
        }
        transfer_id = tres.id;
    }

    /* 2. 订阅费用 / 固定支出 / 贷款利息与手续费记入日常支出 */
    if (money_is_positive(exp_part)) {
        int64_t cat_id = resolve_expense_category_id(pool, bill.user_id, bill.ledger_id, bill.category_id);
        if (cat_id <= 0) {
            db_tx_scope_rollback(pool, &scope);
            mf_recurring_set_res(out_res, 1002, "缺少有效的支出分类", 0);
            return -1;
        }
        char exp_s[64];
        money_to_string(exp_part, exp_s, sizeof(exp_s));
        csilk_json_t*              tags = build_expense_tags_payload(bill.tag_ids_json);
        create_daily_expense_cmd_t ecmd = {
            .user_id = bill.user_id,
            .ledger_id = bill.ledger_id,
            .category_id = cat_id,
            .asset_id = funding_asset_id,
            .expense_type = "expense",
            .amount_str = exp_s,
            .currency = cur_code,
            .expense_date = post_date,
            .note = post_note,
            .idempotency_key = occ.idempotency_key,
        };
        daily_expense_usecase_result_t eres = {0};
        int erc = daily_expense_usecase_create(pool, &ecmd, tags, &eres);
        csilk_json_free(tags);
        if (erc != 0 || eres.code != 0) {
            db_tx_scope_rollback(pool, &scope);
            mf_recurring_set_res(
                out_res, eres.code ? eres.code : 1002, eres.message[0] ? eres.message : "支出记账失败", 0);
            return -1;
        }
        expense_id = eres.id;
    }

    const char* next_status = cmd->is_auto_post ? "auto_posted" : "confirmed";
    if (mf_recurring_occ_mark_posted(
            pool, occ.id, next_status, act_total, expense_id, transfer_id, "") != 0) {
        db_tx_scope_rollback(pool, &scope);
        mf_recurring_set_res(out_res, 1004, "期次状态已变化，防止重复入账", 0);
        return -1;
    }

    if (mf_recurring_rule_advance_after_post(&bill, act_prin, false) != 0 ||
        mf_recurring_repo_update_progress(pool, &bill) != 0) {
        db_tx_scope_rollback(pool, &scope);
        mf_recurring_set_res(out_res, 500, "推进账单期次进度失败", 0);
        return -1;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        mf_recurring_set_res(out_res, 500, "提交账单入账事务失败", 0);
        return -1;
    }

    if (out_resp) {
        char rem_s[64];
        money_to_string(bill.remaining_principal, rem_s, sizeof(rem_s));
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_int(resp, "occurrence_id", (int)occ.id);
        csilk_json_add_string(resp, "status", next_status);
        if (transfer_id > 0) {
            csilk_json_add_int(resp, "transfer_id", (int)transfer_id);
        } else {
            csilk_json_add_null(resp, "transfer_id");
        }
        if (expense_id > 0) {
            csilk_json_add_int(resp, "expense_id", (int)expense_id);
        } else {
            csilk_json_add_null(resp, "expense_id");
        }
        csilk_json_add_string(resp, "remaining_principal", rem_s);
        csilk_json_add_string(resp, "next_due_date", bill.next_due_date);
        *out_resp = resp;
    }
    mf_recurring_set_res(out_res, 0, "ok", occ.id);
    return 0;
}

int
recurring_usecase_skip_occurrence(csilk_db_pool_t*                       pool,
                                  int64_t                     user_id,
                                  int64_t                     ledger_id,
                                  int64_t                     occ_id,
                                  csilk_json_t**              out_resp,
                                  recurring_usecase_result_t* out_res)
{
    if (!pool || !out_res) {
        return -1;
    }
    if (out_resp) {
        *out_resp = NULL;
    }

    mf_recurring_occurrence_t occ;
    if (mf_recurring_occ_get(pool, user_id, ledger_id, occ_id, &occ) != 0) {
        mf_recurring_set_res(out_res, 1003, "账单期次不存在", 0);
        return -1;
    }
    if (strcmp(occ.status, "pending") != 0) {
        mf_recurring_set_res(out_res, 1004, "该期账单已处理，无法跳过", 0);
        return -1;
    }
    mf_recurring_bill_t bill;
    if (mf_recurring_repo_get(pool, user_id, ledger_id, occ.bill_id, &bill) != 0) {
        mf_recurring_set_res(out_res, 1003, "关联周期账单不存在", 0);
        return -1;
    }
    if (mf_recurring_validate_asset_perm(
            pool, user_id, bill.ledger_id, bill.funding_asset_id, false, out_res, NULL) != 0) {
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "sp_rec_skip", &scope) != 0) {
        mf_recurring_set_res(out_res, 500, "开启事务保存点失败", 0);
        return -1;
    }
    if (mf_recurring_occ_mark_skipped(pool, occ.id, "") != 0 ||
        mf_recurring_rule_advance_after_post(&bill, money_zero(bill.currency), true) != 0 ||
        mf_recurring_repo_update_progress(pool, &bill) != 0) {
        db_tx_scope_rollback(pool, &scope);
        mf_recurring_set_res(out_res, 1004, "跳过账单期次失败", 0);
        return -1;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        mf_recurring_set_res(out_res, 500, "提交跳过事务失败", 0);
        return -1;
    }

    if (out_resp) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_int(resp, "occurrence_id", (int)occ.id);
        csilk_json_add_string(resp, "status", "skipped");
        csilk_json_add_string(resp, "next_due_date", bill.next_due_date);
        *out_resp = resp;
    }
    mf_recurring_set_res(out_res, 0, "ok", occ.id);
    return 0;
}
