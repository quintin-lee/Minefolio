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
resolve_expense_category_id(void* pool, int64_t user_id, int64_t ledger_id, int64_t preferred_id)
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
recurring_usecase_confirm_occurrence(void*                              pool,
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
recurring_usecase_skip_occurrence(void*                       pool,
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

typedef struct {
    int64_t    asset_id;
    int64_t    user_id;
    int64_t    ledger_id;
    char       asset_name[128];
    currency_t currency;
    money_t    due_total;
    money_t    balance;
    bool       is_masked;
    int        bill_count;
} asset_due_bucket_t;

static void
accumulate_shortfall_bucket(asset_due_bucket_t*        buckets,
                            size_t*                    bucket_cnt,
                            size_t                     max_buckets,
                            const mf_recurring_bill_t* bill,
                            money_t                    amt)
{
    if (!money_is_positive(amt)) {
        return;
    }
    for (size_t i = 0; i < *bucket_cnt; i++) {
        if (buckets[i].asset_id == bill->funding_asset_id && buckets[i].user_id == bill->user_id) {
            money_t sum;
            if (money_add(buckets[i].due_total, amt, &sum) == DECIMAL_OK) {
                buckets[i].due_total = sum;
                buckets[i].bill_count += 1;
            }
            return;
        }
    }
    if (*bucket_cnt >= max_buckets) {
        return;
    }
    asset_due_bucket_t* b = &buckets[(*bucket_cnt)++];
    memset(b, 0, sizeof(*b));
    b->asset_id = bill->funding_asset_id;
    b->user_id = bill->user_id;
    b->ledger_id = bill->ledger_id;
    b->currency = bill->currency;
    b->due_total = amt;
    b->bill_count = 1;
}

int
mf_recurring_collect_shortfalls(void*          pool,
                                int64_t        user_id,
                                int64_t        ledger_id,
                                const char*    today_ymd,
                                int            horizon_days,
                                csilk_json_t** out_warnings)
{
    if (!pool || user_id <= 0 || !today_ymd || !out_warnings) {
        return -1;
    }
    *out_warnings = csilk_json_array();

    mf_recurring_bill_t* bills = NULL;
    size_t               count = 0;
    if (mf_recurring_repo_list_active_ledger(pool, user_id, ledger_id, &bills, &count) != 0) {
        return 0;
    }

    char end_ymd[16];
    mf_recurring_add_days_ymd(today_ymd, horizon_days > 0 ? horizon_days : 7, end_ymd, sizeof(end_ymd));

    asset_due_bucket_t buckets[32];
    size_t             bcnt = 0;
    for (size_t i = 0; i < count; i++) {
        const mf_recurring_bill_t* b = &bills[i];
        char                       cursor[16];
        snprintf(cursor, sizeof(cursor), "%s", b->next_due_date);
        for (int step = 0; step < 32; step++) {
            if (strcmp(cursor, end_ymd) > 0 || (b->end_date[0] && strcmp(cursor, b->end_date) > 0)) {
                break;
            }
            if (b->total_periods > 0 && b->completed_periods + step >= b->total_periods) {
                break;
            }
            mf_amort_period_t per;
            money_t           card_debt = money_zero(b->currency);
            if (strcmp(b->bill_type, "credit_card_bill") == 0 && b->liability_asset_id > 0) {
                char bal_s[64] = {0};
                if (recurring_repo_get_asset_balance_info(pool,
                                                          user_id,
                                                          b->liability_asset_id,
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
                    mf_parse_money_str(bal_s, b->currency, &card_debt);
                    if (!money_is_positive(card_debt)) {
                        card_debt = money_zero(b->currency);
                    }
                }
            }
            if (mf_recurring_rule_calc_next_period(b, card_debt, &per) == 0) {
                accumulate_shortfall_bucket(buckets, &bcnt, 32, b, per.total);
            }
            if (mf_amort_next_due_date(
                    b->next_due_date, b->frequency, b->day_of_period, step + 1, cursor, sizeof(cursor)) !=
                0) {
                break;
            }
        }
    }
    mf_recurring_repo_free_bills(bills);

    for (size_t i = 0; i < bcnt; i++) {
        char bal_s[64] = {0}, cur[16] = {0}, aname[128] = {0};
        bool is_masked = false, is_arch = false;
        if (recurring_repo_get_asset_balance_info(pool,
                                                  user_id,
                                                  buckets[i].asset_id,
                                                  bal_s,
                                                  sizeof(bal_s),
                                                  cur,
                                                  sizeof(cur),
                                                  NULL,
                                                  0,
                                                  aname,
                                                  sizeof(aname),
                                                  &is_masked,
                                                  &is_arch) != 0) {
            continue;
        }
        money_t bal_m = money_zero(buckets[i].currency);
        mf_parse_money_str(bal_s, buckets[i].currency, &bal_m);
        if (money_cmp(bal_m, buckets[i].due_total) < 0) {
            csilk_json_t* w = csilk_json_object();
            csilk_json_add_int(w, "asset_id", (int)buckets[i].asset_id);
            csilk_json_add_string(w, "asset_name", aname);
            csilk_json_add_string(w, "currency", currency_code(&buckets[i].currency));
            csilk_json_add_int(w, "bill_count", buckets[i].bill_count);
            csilk_json_add_bool(w, "masked", is_masked);
            if (is_masked) {
                /* 余额脱敏权限开启时绝不泄漏真实账户余额或精确缺口 */
                csilk_json_add_string(w, "available_balance", "***");
                csilk_json_add_string(w, "due_total", "***");
                csilk_json_add_string(w, "shortfall", "***");
            } else {
                char av_s[64], due_s[64], sf_s[64];
                money_t sf_m;
                if (money_sub(buckets[i].due_total, bal_m, &sf_m) != DECIMAL_OK) {
                    sf_m = money_zero(buckets[i].currency);
                }
                money_to_string(bal_m, av_s, sizeof(av_s));
                money_to_string(buckets[i].due_total, due_s, sizeof(due_s));
                money_to_string(sf_m, sf_s, sizeof(sf_s));
                csilk_json_add_string(w, "available_balance", av_s);
                csilk_json_add_string(w, "due_total", due_s);
                csilk_json_add_string(w, "shortfall", sf_s);
            }
            csilk_json_array_append(*out_warnings, w);
        }
    }
    return 0;
}

int
recurring_usecase_run_daily_tick(void*       pool,
                                 const char* today_ymd,
                                 int*        out_created,
                                 int*        out_auto_posted,
                                 int*        out_failed,
                                 int*        out_shortfalls)
{
    if (!pool || !today_ymd || !today_ymd[0]) {
        return -1;
    }
    int created = 0, auto_posted = 0, failed = 0, shortfalls = 0;

    char max_cutoff[16];
    mf_recurring_add_days_ymd(today_ymd, 30, max_cutoff, sizeof(max_cutoff));

    mf_recurring_bill_t* bills = NULL;
    size_t               count = 0;
    if (mf_recurring_repo_list_due(pool, max_cutoff, &bills, &count) != 0) {
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        const mf_recurring_bill_t* b = &bills[i];
        char                       bill_cutoff[16];
        mf_recurring_add_days_ymd(today_ymd, b->lead_days, bill_cutoff, sizeof(bill_cutoff));
        if (strcmp(b->next_due_date, bill_cutoff) > 0) {
            continue;
        }

        money_t card_debt = money_zero(b->currency);
        if (strcmp(b->bill_type, "credit_card_bill") == 0 && b->liability_asset_id > 0) {
            char bal_s[64] = {0};
            if (recurring_repo_get_asset_balance_info(pool,
                                                      b->user_id,
                                                      b->liability_asset_id,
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
                mf_parse_money_str(bal_s, b->currency, &card_debt);
                if (!money_is_positive(card_debt)) {
                    card_debt = money_zero(b->currency);
                }
            }
        }

        mf_amort_period_t per;
        if (mf_recurring_rule_calc_next_period(b, card_debt, &per) != 0) {
            continue;
        }

        mf_recurring_occurrence_t occ = {0};
        occ.bill_id = b->id;
        occ.user_id = b->user_id;
        occ.ledger_id = b->ledger_id;
        occ.period_no = per.period_no;
        snprintf(occ.period_date, sizeof(occ.period_date), "%s", b->next_due_date);
        occ.principal_amount = per.principal;
        occ.interest_amount = per.interest;
        occ.fee_amount = per.fee;
        occ.total_amount = per.total;
        occ.actual_amount = money_zero(b->currency);
        snprintf(occ.status, sizeof(occ.status), "pending");
        snprintf(occ.idempotency_key,
                 sizeof(occ.idempotency_key),
                 "rec:%lld:%s",
                 (long long)b->id,
                 b->next_due_date);

        int64_t occ_id = 0;
        bool    inserted = false;
        if (mf_recurring_occ_insert_if_absent(pool, &occ, &occ_id, &inserted) != 0 || occ_id <= 0) {
            continue;
        }
        if (inserted) {
            created++;
        }

        if (b->auto_post && strcmp(b->next_due_date, today_ymd) <= 0) {
            mf_recurring_occurrence_t cur_occ;
            if (mf_recurring_occ_get(pool, b->user_id, b->ledger_id, occ_id, &cur_occ) == 0 &&
                strcmp(cur_occ.status, "pending") == 0) {
                confirm_recurring_occ_cmd_t ccmd = {
                    .user_id = b->user_id,
                    .ledger_id = b->ledger_id,
                    .occ_id = occ_id,
                    .is_auto_post = true,
                };
                recurring_usecase_result_t cres = {0};
                if (recurring_usecase_confirm_occurrence(pool, &ccmd, NULL, &cres) == 0) {
                    auto_posted++;
                    char tot_s[64], ntitle[200], nmsg[320], dkey[120];
                    money_to_string(per.total, tot_s, sizeof(tot_s));
                    snprintf(ntitle, sizeof(ntitle), "周期账单已自动入账: %s", b->name);
                    snprintf(nmsg,
                             sizeof(nmsg),
                             "%s (%s %s) 已于到期日 %s 自动入账。",
                             b->name,
                             currency_code(&b->currency),
                             tot_s,
                             b->next_due_date);
                    snprintf(dkey, sizeof(dkey), "rec_auto_%lld_%s", (long long)b->id, b->next_due_date);
                    notification_emit_cmd_t ncmd = {
                        .user_id = b->user_id,
                        .ledger_id = b->ledger_id,
                        .category = "scheduler",
                        .severity = "info",
                        .title = ntitle,
                        .content = nmsg,
                        .action_url = "/plans?tab=recurring",
                        .dedup_key = dkey,
                    };
                    notification_usecase_emit(pool, &ncmd, NULL);
                } else {
                    failed++;
                    mf_recurring_occ_record_error(pool, occ_id, cres.message);
                    char ntitle[200], nmsg[320], dkey[120];
                    snprintf(ntitle, sizeof(ntitle), "周期账单自动入账失败，已转待确认: %s", b->name);
                    snprintf(nmsg,
                             sizeof(nmsg),
                             "%s (%s) 自动入账失败: %s，请前往计划中心手动确认。",
                             b->name,
                             b->next_due_date,
                             cres.message);
                    snprintf(dkey, sizeof(dkey), "rec_fail_%lld_%s", (long long)b->id, b->next_due_date);
                    notification_emit_cmd_t ncmd = {
                        .user_id = b->user_id,
                        .ledger_id = b->ledger_id,
                        .category = "scheduler",
                        .severity = "warning",
                        .title = ntitle,
                        .content = nmsg,
                        .action_url = "/plans?tab=recurring",
                        .dedup_key = dkey,
                    };
                    notification_usecase_emit(pool, &ncmd, NULL);
                }
            }
        } else if (inserted) {
            char tot_s[64], ntitle[200], nmsg[320], dkey[120];
            money_to_string(per.total, tot_s, sizeof(tot_s));
            snprintf(ntitle, sizeof(ntitle), "账单即将到期: %s", b->name);
            snprintf(nmsg,
                     sizeof(nmsg),
                     "%s 将于 %s 到期（预计 %s %s），请及时确认。",
                     b->name,
                     b->next_due_date,
                     currency_code(&b->currency),
                     tot_s);
            snprintf(dkey, sizeof(dkey), "rec_due_%lld_%s", (long long)b->id, b->next_due_date);
            notification_emit_cmd_t ncmd = {
                .user_id = b->user_id,
                .ledger_id = b->ledger_id,
                .category = "scheduler",
                .severity = "info",
                .title = ntitle,
                .content = nmsg,
                .action_url = "/plans?tab=recurring",
                .dedup_key = dkey,
            };
            notification_usecase_emit(pool, &ncmd, NULL);
        }
    }

    /* 检查按用户/账本维度的 7 天余额缺口 */
    int64_t seen_users[64];
    size_t  seen_cnt = 0;
    for (size_t i = 0; i < count; i++) {
        bool dup = false;
        for (size_t k = 0; k < seen_cnt; k++) {
            if (seen_users[k] == bills[i].user_id) {
                dup = true;
                break;
            }
        }
        if (dup || seen_cnt >= 64) {
            continue;
        }
        seen_users[seen_cnt++] = bills[i].user_id;

        csilk_json_t* warnings = NULL;
        mf_recurring_collect_shortfalls(pool, bills[i].user_id, 0, today_ymd, 7, &warnings);
        if (warnings) {
            size_t wn = csilk_json_array_size(warnings);
            for (size_t w = 0; w < wn; w++) {
                shortfalls++;
                const csilk_json_t* item = csilk_json_array_get(warnings, w);
                const char*         aname = csilk_json_get_string(item, "asset_name");
                bool                masked = db_get_bool(item, "masked") != 0;
                char                ntitle[200], nmsg[320], dkey[120];
                snprintf(ntitle, sizeof(ntitle), "未来 7 天账单付款余额预警: %s", aname ? aname : "");
                if (masked) {
                    snprintf(nmsg,
                             sizeof(nmsg),
                             "账户 %s 未来 7 天待付账单总额可能超过当前可用余额，请及时核查。",
                             aname ? aname : "");
                } else {
                    snprintf(nmsg,
                             sizeof(nmsg),
                             "账户 %s 未来 7 天待付 %s %s，当前可用余额 %s，预计缺口 %s。",
                             aname ? aname : "",
                             csilk_json_get_string(item, "currency"),
                             csilk_json_get_string(item, "due_total"),
                             csilk_json_get_string(item, "available_balance"),
                             csilk_json_get_string(item, "shortfall"));
                }
                snprintf(dkey,
                         sizeof(dkey),
                         "rec_shortfall_%lld_%d_%s",
                         (long long)bills[i].user_id,
                         (int)db_get_int(item, "asset_id"),
                         today_ymd);
                notification_emit_cmd_t ncmd = {
                    .user_id = bills[i].user_id,
                    .ledger_id = bills[i].ledger_id,
                    .category = "insight",
                    .severity = "warning",
                    .title = ntitle,
                    .content = nmsg,
                    .action_url = "/plans?tab=recurring",
                    .dedup_key = dkey,
                };
                notification_usecase_emit(pool, &ncmd, NULL);
            }
            csilk_json_free(warnings);
        }
    }

    mf_recurring_repo_free_bills(bills);
    if (out_created) {
        *out_created = created;
    }
    if (out_auto_posted) {
        *out_auto_posted = auto_posted;
    }
    if (out_failed) {
        *out_failed = failed;
    }
    if (out_shortfalls) {
        *out_shortfalls = shortfalls;
    }
    return 0;
}

int
recurring_usecase_build_calendar_outflows(void*          pool,
                                          int64_t        user_id,
                                          int64_t        ledger_id,
                                          const char*    start_ymd,
                                          const char*    end_ymd,
                                          int            horizon_days,
                                          csilk_json_t** out_events,
                                          char*          out_total_str,
                                          size_t         total_cap,
                                          csilk_json_t** out_shortfalls)
{
    if (!pool || user_id <= 0 || !start_ymd || !end_ymd || !out_events) {
        return -1;
    }
    *out_events = csilk_json_array();
    if (out_total_str && total_cap > 0) {
        snprintf(out_total_str, total_cap, "0.00");
    }

    mf_recurring_bill_t* bills = NULL;
    size_t               count = 0;
    if (mf_recurring_repo_list_active_ledger(pool, user_id, ledger_id, &bills, &count) != 0) {
        if (out_shortfalls) {
            *out_shortfalls = csilk_json_array();
        }
        return 0;
    }

    currency_t base_cur = currency_from_str("CNY");
    money_t    projected_total = money_zero(base_cur);

    for (size_t i = 0; i < count; i++) {
        const mf_recurring_bill_t* b = &bills[i];
        char                       cursor[16];
        snprintf(cursor, sizeof(cursor), "%s", b->next_due_date);

        for (int step = 0; step < 64; step++) {
            if (strcmp(cursor, end_ymd) > 0 || (b->end_date[0] && strcmp(cursor, b->end_date) > 0)) {
                break;
            }
            if (b->total_periods > 0 && b->completed_periods + step >= b->total_periods) {
                break;
            }
            if (strcmp(cursor, start_ymd) >= 0) {
                mf_amort_period_t per;
                money_t           card_debt = money_zero(b->currency);
                if (strcmp(b->bill_type, "credit_card_bill") == 0 && b->liability_asset_id > 0) {
                    char bal_s[64] = {0};
                    if (recurring_repo_get_asset_balance_info(pool,
                                                              user_id,
                                                              b->liability_asset_id,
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
                        mf_parse_money_str(bal_s, b->currency, &card_debt);
                        if (!money_is_positive(card_debt)) {
                            card_debt = money_zero(b->currency);
                        }
                    }
                }
                if (mf_recurring_rule_calc_next_period(b, card_debt, &per) == 0) {
                    char amt_s[64];
                    money_to_string(per.total, amt_s, sizeof(amt_s));
                    csilk_json_t* ev = csilk_json_object();
                    csilk_json_add_int(ev, "bill_id", (int)b->id);
                    csilk_json_add_string(ev, "date", cursor);
                    csilk_json_add_string(ev, "name", b->name);
                    csilk_json_add_string(ev, "bill_type", b->bill_type);
                    csilk_json_add_string(ev, "amount", amt_s);
                    csilk_json_add_string(ev, "currency", currency_code(&b->currency));
                    csilk_json_add_string(ev, "direction", "outflow");
                    csilk_json_add_string(ev, "status", "projected");
                    csilk_json_array_append(*out_events, ev);

                    money_t cny_m = exchange_rate_convert_m(per.total, base_cur);
                    money_t acc;
                    if (money_add(projected_total, cny_m, &acc) == DECIMAL_OK) {
                        projected_total = acc;
                    }
                }
            }
            if (mf_amort_next_due_date(
                    b->next_due_date, b->frequency, b->day_of_period, step + 1, cursor, sizeof(cursor)) !=
                0) {
                break;
            }
        }
    }

    mf_recurring_repo_free_bills(bills);
    if (out_total_str && total_cap > 0) {
        money_to_string(projected_total, out_total_str, total_cap);
    }
    if (out_shortfalls) {
        mf_recurring_collect_shortfalls(
            pool, user_id, ledger_id, start_ymd, horizon_days > 0 ? horizon_days : 30, out_shortfalls);
    }
    return 0;
}
