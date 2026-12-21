#include "application/recurring/internal.h"
#include "application/notification/usecases.h"
#include "common/db.h"
#include "services/market/exchange_rate_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
mf_recurring_collect_shortfalls(csilk_db_pool_t*          pool,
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
            money_t           card_debt = mf_recurring_lookup_card_debt(pool, b);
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
                csilk_json_add_string(w, "available_balance", "***");
                csilk_json_add_string(w, "due_total", "***");
                csilk_json_add_string(w, "shortfall", "***");
            } else {
                char    av_s[64], due_s[64], sf_s[64];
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

static void
emit_bill_notif(csilk_db_pool_t*       pool,
                int64_t     user_id,
                int64_t     ledger_id,
                const char* cat,
                const char* sev,
                const char* title,
                const char* msg,
                const char* dedup)
{
    notification_emit_cmd_t ncmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .category = cat,
        .severity = sev,
        .title = title,
        .content = msg,
        .action_url = "/plans?tab=recurring",
        .dedup_key = dedup,
    };
    notification_usecase_emit(pool, &ncmd, NULL);
}

int
recurring_usecase_run_daily_tick(csilk_db_pool_t*       pool,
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

        money_t           card_debt = mf_recurring_lookup_card_debt(pool, b);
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
                    snprintf(nmsg, sizeof(nmsg), "%s (%s %s) 已于到期日 %s 自动入账。",
                             b->name, currency_code(&b->currency), tot_s, b->next_due_date);
                    snprintf(dkey, sizeof(dkey), "rec_auto_%lld_%s", (long long)b->id, b->next_due_date);
                    emit_bill_notif(pool, b->user_id, b->ledger_id, "scheduler", "info", ntitle, nmsg, dkey);
                } else {
                    failed++;
                    mf_recurring_occ_record_error(pool, occ_id, cres.message);
                    char ntitle[200], nmsg[320], dkey[120];
                    snprintf(ntitle, sizeof(ntitle), "周期账单自动入账失败，已转待确认: %s", b->name);
                    snprintf(nmsg, sizeof(nmsg), "%s (%s) 自动入账失败: %s，请前往计划中心手动确认。",
                             b->name, b->next_due_date, cres.message);
                    snprintf(dkey, sizeof(dkey), "rec_fail_%lld_%s", (long long)b->id, b->next_due_date);
                    emit_bill_notif(pool, b->user_id, b->ledger_id, "scheduler", "warning", ntitle, nmsg, dkey);
                }
            }
        } else if (inserted) {
            char tot_s[64], ntitle[200], nmsg[320], dkey[120];
            money_to_string(per.total, tot_s, sizeof(tot_s));
            snprintf(ntitle, sizeof(ntitle), "账单即将到期: %s", b->name);
            snprintf(nmsg, sizeof(nmsg), "%s 将于 %s 到期（预计 %s %s），请及时确认。",
                     b->name, b->next_due_date, currency_code(&b->currency), tot_s);
            snprintf(dkey, sizeof(dkey), "rec_due_%lld_%s", (long long)b->id, b->next_due_date);
            emit_bill_notif(pool, b->user_id, b->ledger_id, "scheduler", "info", ntitle, nmsg, dkey);
        }
    }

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
                    snprintf(nmsg, sizeof(nmsg),
                             "账户 %s 未来 7 天待付账单总额可能超过当前可用余额，请及时核查。",
                             aname ? aname : "");
                } else {
                    snprintf(nmsg, sizeof(nmsg),
                             "账户 %s 未来 7 天待付 %s %s，当前可用余额 %s，预计缺口 %s。",
                             aname ? aname : "", csilk_json_get_string(item, "currency"),
                             csilk_json_get_string(item, "due_total"),
                             csilk_json_get_string(item, "available_balance"),
                             csilk_json_get_string(item, "shortfall"));
                }
                snprintf(dkey, sizeof(dkey), "rec_shortfall_%lld_%d_%s",
                         (long long)bills[i].user_id, (int)db_get_int(item, "asset_id"), today_ymd);
                emit_bill_notif(pool, bills[i].user_id, bills[i].ledger_id, "insight", "warning", ntitle, nmsg, dkey);
            }
            csilk_json_free(warnings);
        }
    }

    mf_recurring_repo_free_bills(bills);
    if (out_created) *out_created = created;
    if (out_auto_posted) *out_auto_posted = auto_posted;
    if (out_failed) *out_failed = failed;
    if (out_shortfalls) *out_shortfalls = shortfalls;
    return 0;
}

int
recurring_usecase_build_calendar_outflows(csilk_db_pool_t*          pool,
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
        if (out_shortfalls) *out_shortfalls = csilk_json_array();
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
                money_t           card_debt = mf_recurring_lookup_card_debt(pool, b);
                mf_amort_period_t per;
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
