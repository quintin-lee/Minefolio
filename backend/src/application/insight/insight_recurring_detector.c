#include "common/pool_fwd.h"
#include "application/insight/insight_internal.h"
#include "application/recurring/usecases.h"
#include "core/financial/currency.h"
#include "core/financial/money.h"

size_t
mf_insight_detect_recurring_shortfalls(csilk_db_pool_t*              pool,
                                       int64_t            user_id,
                                       int64_t            ledger_id,
                                       const char*        today_ymd,
                                       mf_insight_item_t* out_items,
                                       size_t             cap)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !today_ymd || !today_ymd[0] || !out_items ||
        cap == 0) {
        return 0;
    }

    int y = 2026, m = 1, d = 1;
    if (sscanf(today_ymd, "%d-%d-%d", &y, &m, &d) != 3) {
        return 0;
    }
    struct tm tm_base = {0};
    tm_base.tm_year = y - 1900;
    tm_base.tm_mon = m - 1;
    tm_base.tm_mday = d + 7;
    tm_base.tm_hour = 12;
    mktime(&tm_base);

    char end_ymd[16];
    snprintf(end_ymd,
             sizeof(end_ymd),
             "%04d-%02d-%02d",
             tm_base.tm_year + 1900,
             tm_base.tm_mon + 1,
             tm_base.tm_mday);
    char cur_ym[16];
    snprintf(cur_ym, sizeof(cur_ym), "%.7s", today_ymd);

    csilk_json_t* events = NULL;
    csilk_json_t* shortfalls = NULL;
    char          total_str[64] = "0.00";
    if (recurring_usecase_build_calendar_outflows(
            pool, user_id, ledger_id, today_ymd, end_ymd, 7, &events, total_str, sizeof(total_str), &shortfalls) !=
        0) {
        if (events) csilk_json_free(events);
        if (shortfalls) csilk_json_free(shortfalls);
        return 0;
    }
    if (events) {
        csilk_json_free(events);
    }
    if (!shortfalls || !csilk_json_is_array(shortfalls)) {
        if (shortfalls) csilk_json_free(shortfalls);
        return 0;
    }

    size_t n = csilk_json_array_size(shortfalls);
    size_t added = 0;
    size_t max_emit = cap < 2 ? cap : 2;

    for (size_t i = 0; i < n && added < max_emit; i++) {
        const csilk_json_t* w = csilk_json_array_get(shortfalls, i);
        int64_t             asset_id = db_get_int(w, "asset_id");
        const char*         asset_name = csilk_json_get_string(w, "asset_name");
        const char*         cur_s = csilk_json_get_string(w, "currency");
        bool                masked = db_get_bool(w, "masked") != 0;
        const char*         av_s = csilk_json_get_string(w, "available_balance");
        const char*         due_s = csilk_json_get_string(w, "due_total");
        const char*         sf_s = csilk_json_get_string(w, "shortfall");

        mf_insight_item_t* it = &out_items[added++];
        memset(it, 0, sizeof(*it));
        snprintf(it->fingerprint,
                 sizeof(it->fingerprint),
                 "recurring_shortfall:%lld:%s",
                 (long long)asset_id,
                 cur_ym);
        snprintf(it->rule_code, sizeof(it->rule_code), "recurring_balance_shortfall");
        snprintf(it->category, sizeof(it->category), "cashflow");
        it->rule_priority = 4;
        it->is_amount_sensitive = true;

        if (masked) {
            it->severity = MF_INSIGHT_SEV_WARNING;
            it->deviation_score = 100.0;
            snprintf(it->title,
                     sizeof(it->title),
                     "未来 7 天付款账户余额可能不足: %s",
                     asset_name ? asset_name : "");
            snprintf(it->summary,
                     sizeof(it->summary),
                     "账户 %s 未来 7 天即将到期的周期账单总额预计超过可用余额（余额已脱敏），请及时核查备付资金。",
                     asset_name ? asset_name : "");
            snprintf(it->metric_label, sizeof(it->metric_label), "预计缺口");
            snprintf(it->metric_value, sizeof(it->metric_value), "***");
        } else {
            currency_t cur = currency_from_str(cur_s && cur_s[0] ? cur_s : "CNY");
            if (!currency_is_valid(cur)) {
                cur = currency_from_str("CNY");
            }
            money_t av_m = money_zero(cur);
            money_t due_m = money_zero(cur);
            money_t sf_m = money_zero(cur);
            (void)mf_parse_money_str(av_s && av_s[0] ? av_s : "0", cur, &av_m);
            (void)mf_parse_money_str(due_s && due_s[0] ? due_s : "0", cur, &due_m);
            (void)mf_parse_money_str(sf_s && sf_s[0] ? sf_s : "0", cur, &sf_m);

            money_t twice_sf = money_zero(cur);
            bool    half_or_more =
                (money_add(sf_m, sf_m, &twice_sf) == DECIMAL_OK && money_cmp(twice_sf, due_m) >= 0);
            double due_val = money_to_double(due_m);
            double sf_val = money_to_double(sf_m);
            double ratio = due_val > 0.0 ? (sf_val / due_val) : 1.0;

            it->severity = (!money_is_positive(av_m) || half_or_more)
                               ? MF_INSIGHT_SEV_CRITICAL
                               : MF_INSIGHT_SEV_WARNING;
            it->deviation_score = ratio * 100.0;
            snprintf(it->title,
                     sizeof(it->title),
                     "未来 7 天周期账单余额缺口: %s",
                     asset_name ? asset_name : "");
            snprintf(it->summary,
                     sizeof(it->summary),
                     "账户 %s 未来 7 天到期账单共 %s %s，当前可用余额 %s，预计缺口 %s。",
                     asset_name ? asset_name : "",
                     cur_s ? cur_s : "CNY",
                     due_s ? due_s : "0.00",
                     av_s ? av_s : "0.00",
                     sf_s ? sf_s : "0.00");
            snprintf(it->metric_label, sizeof(it->metric_label), "预计缺口");
            snprintf(it->metric_value,
                     sizeof(it->metric_value),
                     "%s %s",
                     cur_s ? cur_s : "CNY",
                     sf_s ? sf_s : "0.00");
        }

        snprintf(it->action_link, sizeof(it->action_link), "minefolio://plans");
        it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
        snprintf(it->copilot_label, sizeof(it->copilot_label), "查看7日资金缺口");
        snprintf(it->copilot_prompt,
                 sizeof(it->copilot_prompt),
                 "分析未来 7 天即将到期的周期账单与账户「%s」余额缺口，给出资金调拨建议。",
                 asset_name ? asset_name : "");
        snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "plans");
    }

    csilk_json_free(shortfalls);
    return added;
}
