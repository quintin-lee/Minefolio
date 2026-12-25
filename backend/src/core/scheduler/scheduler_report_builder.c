/**
 * @file scheduler_report_builder.c
 * @brief 定时任务真实业务结果格式化器（结构化报表 + 系统内置任务输出）
 */
#include "core/scheduler/scheduler_engine_internal.h"
#include "application/insight/usecases.h"
#include "application/portfolio/usecases.h"
#include "application/recurring/usecases.h"
#include "application/report/usecases.h"
#include "common/ledger_utils.h"
#include "infrastructure/repositories/market_repo_impl.h"

#include <stdarg.h>
#include <sys/stat.h>

static void
sb_appendf(char* buf, size_t cap, size_t* off, const char* fmt, ...)
{
    if (!buf || !off || cap == 0 || *off >= cap - 1) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int written = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (written <= 0) {
        return;
    }
    if ((size_t)written >= cap - *off) {
        size_t len = cap - 1;
        size_t i = len;
        while (i > 0 && (((unsigned char)buf[i - 1] & 0xC0) == 0x80)) {
            i--;
        }
        if (i == 0) {
            len = 0;
        } else {
            unsigned char lead = (unsigned char)buf[i - 1];
            size_t        expected = 1;
            if ((lead & 0xE0) == 0xC0) {
                expected = 2;
            } else if ((lead & 0xF0) == 0xE0) {
                expected = 3;
            } else if ((lead & 0xF8) == 0xF0) {
                expected = 4;
            } else if (lead >= 0x80) {
                len = i - 1;
                expected = 0;
            }
            if (expected > 0 && len - (i - 1) < expected) {
                len = i - 1;
            }
        }
        *off = len;
        buf[*off] = '\0';
    } else {
        *off += (size_t)written;
    }
}

static void
format_local_today(char* out, size_t cap)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(out, cap, "%Y-%m-%d", &tm_now);
}

static const char*
report_type_label(const char* report_type)
{
    if (!report_type || !report_type[0] || strcmp(report_type, "daily_closing_report") == 0) {
        return "每日资产盘后速报";
    }
    if (strcmp(report_type, "weekly_pnl_summary") == 0) {
        return "周度收益与归因分析";
    }
    if (strcmp(report_type, "monthly_asset_audit") == 0) {
        return "月度资产负债表";
    }
    return report_type;
}

static void
append_holdings_table(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, char* out_md, size_t md_cap,
                      size_t* off, bool include_pnl, size_t max_rows)
{
    if (!pool || user_id <= 0) {
        return;
    }
    query_portfolio_cmd_t pcmd = {
        .user_id = user_id, .ledger_id = ledger_id, .base_currency = "CNY"};
    csilk_json_t*              h_resp = NULL;
    portfolio_usecase_result_t h_res = {0};
    if (portfolio_usecase_get_holdings(pool, &pcmd, &h_resp, &h_res) != 0 || !h_resp) {
        return;
    }

    const csilk_json_t* holdings = csilk_json_get(h_resp, "holdings");
    size_t hn = (holdings && csilk_json_is_array(holdings))
                    ? csilk_json_array_size((csilk_json_t*)holdings)
                    : 0;
    if (hn == 0) {
        sb_appendf(out_md, md_cap, off, "\n暂无在持投资标的。\n");
        csilk_json_free(h_resp);
        return;
    }

    size_t* order = (size_t*)malloc(hn * sizeof(size_t));
    if (!order) {
        csilk_json_free(h_resp);
        return;
    }
    for (size_t i = 0; i < hn; ++i) {
        order[i] = i;
    }
    for (size_t i = 0; i + 1 < hn; ++i) {
        for (size_t j = i + 1; j < hn; ++j) {
            double vi = db_get_num(
                csilk_json_array_get((csilk_json_t*)holdings, order[i]), "current_value");
            double vj = db_get_num(
                csilk_json_array_get((csilk_json_t*)holdings, order[j]), "current_value");
            if (vj > vi) {
                size_t tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    size_t show_n = hn < max_rows ? hn : max_rows;
    if (include_pnl) {
        sb_appendf(out_md, md_cap, off,
                   "\n#### 📊 核心持仓明细（Top %zu / 共 %zu 项）\n\n"
                   "| 标的 | 当前市值 | 浮动盈亏 | 收益率 |\n| --- | ---: | ---: | ---: |\n",
                   show_n, hn);
    } else {
        sb_appendf(out_md, md_cap, off,
                   "\n#### 📈 个人持仓最新行情（Top %zu / 共 %zu 项）\n\n"
                   "| 标的 | 最新净值/现价 | 当日盈亏 | 涨跌幅 |\n| --- | ---: | ---: | ---: |\n",
                   show_n, hn);
    }
    for (size_t i = 0; i < show_n; ++i) {
        csilk_json_t* it = csilk_json_array_get((csilk_json_t*)holdings, order[i]);
        const char*   nm = csilk_json_get_string(it, "name");
        const char*   ccy = csilk_json_get_string(it, "currency");
        const char*   eff_nm = (nm && nm[0]) ? nm : "未命名";
        const char*   eff_ccy = (ccy && ccy[0]) ? ccy : "CNY";
        if (include_pnl) {
            sb_appendf(out_md, md_cap, off, "| %s | %.2f %s | %+.2f | %+.2f%% |\n", eff_nm,
                       db_get_num(it, "current_value"), eff_ccy, db_get_num(it, "floating_pnl"),
                       db_get_num(it, "floating_pct"));
        } else {
            sb_appendf(out_md, md_cap, off, "| %s | %.4f %s | %+.2f | %+.2f%% |\n", eff_nm,
                       db_get_num(it, "net_value"), eff_ccy, db_get_num(it, "daily_pnl"),
                       db_get_num(it, "daily_pnl_pct"));
        }
    }

    free(order);
    csilk_json_free(h_resp);
}

void
mf_sched_build_structured_report(csilk_db_pool_t* pool, int64_t user_id, const char* job_name,
                                 const char* trigger_reason, const char* now_str,
                                 const char* payload_cfg, char* out_md, size_t md_cap,
                                 char* out_summary, size_t summary_cap)
{
    const char* report_type = "daily_closing_report";
    bool        include_positions = true;
    bool        include_cashflow = true;

    csilk_json_t* pjson = (payload_cfg && payload_cfg[0]) ? csilk_json_parse(payload_cfg) : NULL;
    if (pjson) {
        const char* rt = csilk_json_get_string(pjson, "report_type");
        if (rt && rt[0]) {
            report_type = rt;
        }
        if (csilk_json_get(pjson, "include_positions")) {
            include_positions = csilk_json_get_bool(pjson, "include_positions");
        }
        if (csilk_json_get(pjson, "include_cashflow")) {
            include_cashflow = csilk_json_get_bool(pjson, "include_cashflow");
        }
    }

    size_t off = 0;
    out_md[0] = '\0';
    sb_appendf(out_md, md_cap, &off,
               "### 📑 %s\n\n> **报表类型**: %s | **触发源**: %s | **时间**: %s\n",
               (job_name && job_name[0]) ? job_name : "Minefolio 周期报表",
               report_type_label(report_type), trigger_reason ? trigger_reason : "cron_tick",
               now_str ? now_str : "");

    if (!pool || user_id <= 0) {
        sb_appendf(out_md, md_cap, &off, "\n暂无可用用户账本上下文，无法生成报表明细。\n");
        snprintf(out_summary, summary_cap, "结构化报表生成失败：缺少用户上下文");
        if (pjson) {
            csilk_json_free(pjson);
        }
        return;
    }

    int64_t ledger_id = ledger_get_default(pool, user_id);
    if (ledger_id <= 0) {
        ledger_id = 0;
    }

    double          net_worth = 0.0;
    double          daily_pnl = 0.0;
    bool            has_overview = false;
    report_query_t  rq = {.user_id = user_id, .ledger_id = ledger_id, .base_currency = "CNY"};
    report_result_t rres = {0};
    if (report_usecase_position_overview(pool, &rq, &rres) == 0 && rres.code == 0 &&
        rres.data_payload) {
        has_overview = true;
        csilk_json_t* d = rres.data_payload;
        net_worth = db_get_num(d, "net_worth");
        daily_pnl = db_get_num(d, "daily_pnl");
        const char* dp_date = csilk_json_get_string(d, "daily_pnl_date");
        const char* max_name = csilk_json_get_string(d, "max_holding_name");
        double      max_w = db_get_num(d, "max_holding_weight");

        sb_appendf(out_md, md_cap, &off,
                   "\n#### 💰 资产与收益总览 (CNY)\n"
                   "- **总资产**: ¥%.2f | **总负债**: ¥%.2f | **净资产**: ¥%.2f\n"
                   "- **今日盈亏%s**: %+.2f 元 (%+.2f%%)\n"
                   "- **累计盈亏**: %+.2f 元 (%+.2f%%)\n",
                   db_get_num(d, "total_assets"), db_get_num(d, "total_liabilities"), net_worth,
                   (dp_date && dp_date[0]) ? "" : "（按最新净值日）", daily_pnl,
                   db_get_num(d, "daily_pnl_pct"), db_get_num(d, "total_pnl"),
                   db_get_num(d, "total_return_pct"));
        if (max_name && max_name[0] && max_w > 0.0) {
            sb_appendf(out_md, md_cap, &off, "- **最大单一持仓**: %s (占比 %.1f%%)\n", max_name,
                       max_w * 100.0);
        }

        const csilk_json_t* by_cat = csilk_json_get(d, "by_category");
        size_t cn = (by_cat && csilk_json_is_array(by_cat))
                        ? csilk_json_array_size((csilk_json_t*)by_cat)
                        : 0;
        if (cn > 0) {
            size_t show_c = cn < 8 ? cn : 8;
            sb_appendf(out_md, md_cap, &off, "\n**资产配置分布**:\n");
            for (size_t i = 0; i < show_c; ++i) {
                csilk_json_t* citem = csilk_json_array_get((csilk_json_t*)by_cat, i);
                const char*   cname = csilk_json_get_string(citem, "name");
                sb_appendf(out_md, md_cap, &off, "- %s: ¥%.2f (%.1f%%)\n",
                           (cname && cname[0]) ? cname : "未分类", db_get_num(citem, "value"),
                           db_get_num(citem, "pct"));
            }
        }
        csilk_json_free(rres.data_payload);
    }

    if (include_positions) {
        append_holdings_table(pool, user_id, ledger_id, out_md, md_cap, &off, true, 10);
    }

    if (include_cashflow) {
        report_result_t eres = {0};
        if (report_usecase_expense_monthly(pool, &rq, &eres) == 0 && eres.code == 0 &&
            eres.data_payload) {
            csilk_json_t* ed = eres.data_payload;
            sb_appendf(out_md, md_cap, &off,
                       "\n#### 🧾 %04d年%02d月收支概览\n"
                       "- **本月收入**: ¥%.2f | **本月支出**: ¥%.2f | **本月结余**: %+.2f 元\n",
                       (int)db_get_int(ed, "year"), (int)db_get_int(ed, "month"),
                       db_get_num(ed, "total_income"), db_get_num(ed, "total_expense"),
                       db_get_num(ed, "balance"));

            const csilk_json_t* by_cat = csilk_json_get(ed, "by_category");
            size_t cn = (by_cat && csilk_json_is_array(by_cat))
                            ? csilk_json_array_size((csilk_json_t*)by_cat)
                            : 0;
            int shown_exp = 0;
            for (size_t i = 0; i < cn && shown_exp < 5; ++i) {
                csilk_json_t* ci = csilk_json_array_get((csilk_json_t*)by_cat, i);
                const char*   et = csilk_json_get_string(ci, "expense_type");
                if (et && strcmp(et, "expense") == 0) {
                    if (shown_exp == 0) {
                        sb_appendf(out_md, md_cap, &off, "\n**支出分类 Top 5**:\n");
                    }
                    const char* cn_s = csilk_json_get_string(ci, "name");
                    sb_appendf(out_md, md_cap, &off, "- %s: ¥%.2f (%.1f%%)\n",
                               (cn_s && cn_s[0]) ? cn_s : "未分类", db_get_num(ci, "amount"),
                               db_get_num(ci, "pct"));
                    shown_exp++;
                }
            }

            const csilk_json_t* daily = csilk_json_get(ed, "daily_breakdown");
            size_t dn = (daily && csilk_json_is_array(daily))
                            ? csilk_json_array_size((csilk_json_t*)daily)
                            : 0;
            if (dn > 0) {
                size_t start = dn > 7 ? dn - 7 : 0;
                sb_appendf(out_md, md_cap, &off, "\n**近期收支流水（最近 %zu 个有记录日）**:\n",
                           dn - start);
                for (size_t i = start; i < dn; ++i) {
                    csilk_json_t* di = csilk_json_array_get((csilk_json_t*)daily, i);
                    const char*   dt = csilk_json_get_string(di, "expense_date");
                    sb_appendf(out_md, md_cap, &off, "- %s: 收入 ¥%.2f / 支出 ¥%.2f\n",
                               dt ? dt : "", db_get_num(di, "income"), db_get_num(di, "expense"));
                }
            }
            csilk_json_free(eres.data_payload);
        }
    }

    sb_appendf(out_md, md_cap, &off, "\n---\n*Minefolio 自动化调度中心生成*");
    if (has_overview) {
        snprintf(out_summary, summary_cap, "%s生成完毕 (净资产 ¥%.2f, 今日盈亏 %+.2f)",
                 report_type_label(report_type), net_worth, daily_pnl);
    } else {
        snprintf(out_summary, summary_cap, "%s生成完毕", report_type_label(report_type));
    }
    if (pjson) {
        csilk_json_free(pjson);
    }
}

int
mf_sched_format_indices_markdown(csilk_db_pool_t* pool, const char* trigger_reason, const char* now_str,
                                 int synced_hint, char* out_md, size_t md_cap, char* out_summary,
                                 size_t summary_cap)
{
    size_t off = 0;
    out_md[0] = '\0';
    sb_appendf(out_md, md_cap, &off,
               "### 🌐 全球大盘指数行情\n\n> **触发源**: %s | **时间**: %s\n",
               trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "");

    csilk_json_t* rows = pool ? mf_market_repo_get_indices(pool, NULL) : NULL;
    size_t        rn = (rows && csilk_json_is_array(rows)) ? csilk_json_array_size(rows) : 0;
    if (rn == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        sb_appendf(out_md, md_cap, &off,
                   "\n同步完成（更新 %d 条），当前数据库暂无全球指数快照。\n\n"
                   "---\n*Minefolio 系统内置任务调度*",
                   synced_hint);
        snprintf(out_summary, summary_cap, "全球大盘指数同步完成 (更新 %d 条)", synced_hint);
        return 0;
    }

    size_t show_n = rn < 15 ? rn : 15;
    sb_appendf(out_md, md_cap, &off,
               "\n| 指数 | 最新点位 | 涨跌幅 |\n| --- | ---: | ---: |\n");
    char   brief[256] = "";
    size_t boff = 0;
    for (size_t i = 0; i < show_n; ++i) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        const char*   name = csilk_json_get_string(r, "name");
        const char*   sym = csilk_json_get_string(r, "symbol");
        double        price = db_get_num(r, "current_price");
        double        chg_pct = db_get_num(r, "change_percent");
        const char*   label = (name && name[0]) ? name : (sym ? sym : "未知");
        sb_appendf(out_md, md_cap, &off, "| %s | %.2f | %+.2f%% |\n", label, price, chg_pct);
        if (i < 3) {
            sb_appendf(brief, sizeof(brief), &boff, "%s%s %.2f (%+.2f%%)", i > 0 ? " / " : "",
                       label, price, chg_pct);
        }
    }
    sb_appendf(out_md, md_cap, &off, "\n---\n*Minefolio 系统内置任务调度*");
    snprintf(out_summary, summary_cap, "全球大盘指数同步完成 (共 %zu 个): %s", rn, brief);
    csilk_json_free(rows);
    return (int)rn;
}

int
mf_sched_format_forex_markdown(csilk_db_pool_t* pool, const char* trigger_reason, const char* now_str,
                               char* out_md, size_t md_cap, char* out_summary, size_t summary_cap)
{
    size_t off = 0;
    out_md[0] = '\0';
    sb_appendf(out_md, md_cap, &off,
               "### 💱 实时外汇基准汇率 (折算人民币 CNY)\n\n> **触发源**: %s | **时间**: %s\n",
               trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "");

    csilk_json_t* rates = pool ? mf_market_repo_get_all_exchange_rates(pool) : NULL;
    if (!rates) {
        rates = exchange_rate_list_all();
    }

    static const char* const k_currencies[] = {
        "USD", "HKD", "EUR", "GBP", "JPY", "SGD", "AUD", "CAD", "CHF", "KRW", "TWD"};
    size_t n_cur = sizeof(k_currencies) / sizeof(k_currencies[0]);
    int    found = 0;
    char   brief[256] = "";
    size_t boff = 0;

    if (rates) {
        for (size_t i = 0; i < n_cur; ++i) {
            double v = db_get_num(rates, k_currencies[i]);
            if (v > 0.0) {
                if (found == 0) {
                    sb_appendf(out_md, md_cap, &off,
                               "\n| 币种 | 折算 CNY |\n| --- | ---: |\n");
                }
                sb_appendf(out_md, md_cap, &off, "| %s/CNY | %.4f |\n", k_currencies[i], v);
                if (found < 3) {
                    sb_appendf(brief, sizeof(brief), &boff, "%s%s %.4f", found > 0 ? " / " : "",
                               k_currencies[i], v);
                }
                found++;
            }
        }
        csilk_json_free(rates);
    }

    if (found == 0) {
        sb_appendf(out_md, md_cap, &off, "\n当前暂无可展示的外汇汇率数据。\n");
        snprintf(out_summary, summary_cap, "外汇基准汇率同步完成（暂无汇率记录）");
    } else {
        snprintf(out_summary, summary_cap, "实时外汇汇率同步完成 (%d 币种): %s", found, brief);
    }
    sb_appendf(out_md, md_cap, &off, "\n---\n*Minefolio 系统内置任务调度*");
    return found;
}

static void
append_dca_pending_section(csilk_db_pool_t* pool, int64_t user_id, const char* today_str, char* out_md,
                           size_t md_cap, size_t* off, int* out_due_cnt, int* out_pending_cnt)
{
    int due_cnt = 0;
    int pending_cnt = 0;
    if (pool && user_id > 0) {
        char uid_s[32];
        snprintf(uid_s, sizeof(uid_s), "%lld", (long long)user_id);
        csilk_json_t* rows = csilk_db_query_param_json(
            pool,
            "SELECT p.name AS plan_name, e.period_date, "
            "CAST(e.planned_amount AS TEXT) AS planned_amount "
            "FROM dca_executions e JOIN dca_plans p ON p.id = e.plan_id "
            "WHERE e.user_id = ? AND e.status = 'pending' ORDER BY e.period_date DESC LIMIT 15",
            (const char*[]){uid_s, NULL});
        size_t rn = (rows && csilk_json_is_array(rows)) ? csilk_json_array_size(rows) : 0;
        pending_cnt = (int)rn;
        if (rn > 0) {
            sb_appendf(out_md, md_cap, off, "\n**待确认定投执行流水**:\n");
            for (size_t i = 0; i < rn; ++i) {
                csilk_json_t* r = csilk_json_array_get(rows, i);
                const char*   pname = csilk_json_get_string(r, "plan_name");
                const char*   pdate = csilk_json_get_string(r, "period_date");
                double        amt = db_get_num(r, "planned_amount");
                bool          is_today = (pdate && today_str && strncmp(pdate, today_str, 10) == 0);
                if (is_today) {
                    due_cnt++;
                }
                sb_appendf(out_md, md_cap, off, "- %s (%s): 计划金额 ¥%.2f%s\n",
                           (pname && pname[0]) ? pname : "定投计划", pdate ? pdate : "", amt,
                           is_today ? " **[今日到期]**" : "");
            }
        } else {
            sb_appendf(out_md, md_cap, off, "\n当前暂无待确认的定投执行流水。\n");
        }
        if (rows) {
            csilk_json_free(rows);
        }
    } else if (pool) {
        csilk_json_t* rows = csilk_db_query_param_json(
            pool,
            "SELECT COUNT(*) AS cnt FROM dca_executions WHERE period_date = ? AND status = 'pending'",
            (const char*[]){today_str ? today_str : "", NULL});
        if (rows && csilk_json_is_array(rows) && csilk_json_array_size(rows) > 0) {
            due_cnt = (int)db_get_int(csilk_json_array_get(rows, 0), "cnt");
            pending_cnt = due_cnt;
        }
        if (rows) {
            csilk_json_free(rows);
        }
        sb_appendf(out_md, md_cap, off, "\n- **检查日期**: %s\n- **今日待确认定投流水**: %d 笔\n",
                   today_str ? today_str : "", due_cnt);
    }
    if (out_due_cnt) {
        *out_due_cnt = due_cnt;
    }
    if (out_pending_cnt) {
        *out_pending_cnt = pending_cnt;
    }
}

static void
build_ai_news_digest_result(csilk_db_pool_t* pool, const char* trigger_reason, const char* now_str,
                            char* out_md, size_t md_cap, char* out_summary, size_t summary_cap)
{
    ai_news_tick_stats_t tick_stats = {0};
    ai_news_scheduler_tick_ex(pool, &tick_stats);

    char today_ymd[16];
    format_local_today(today_ymd, sizeof(today_ymd));

    csilk_json_t* rows =
        pool ? csilk_db_query_param_json(
                   pool,
                   "SELECT digest_date, title, macro_summary, sector_impacts "
                   "FROM market_news_digests WHERE digest_date = ? LIMIT 1",
                   (const char*[]){today_ymd, NULL})
             : NULL;

    size_t off = 0;
    out_md[0] = '\0';

    if (rows && csilk_json_is_array(rows) && csilk_json_array_size(rows) > 0) {
        csilk_json_t* d = csilk_json_array_get(rows, 0);
        const char*   title = csilk_json_get_string(d, "title");
        const char*   ddate = csilk_json_get_string(d, "digest_date");
        const char*   macro = csilk_json_get_string(d, "macro_summary");
        const char*   eff_title = (title && title[0]) ? title : "AI 每日金融快讯与研报提炼";

        sb_appendf(out_md, md_cap, &off,
                   "### 📰 %s\n\n> **日期**: %s | **触发源**: %s | **时间**: %s\n\n%s\n",
                   eff_title, (ddate && ddate[0]) ? ddate : today_ymd,
                   trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "",
                   (macro && macro[0]) ? macro : "暂无宏观摘要正文。");

        const csilk_json_t* sec_node = csilk_json_get(d, "sector_impacts");
        csilk_json_t*       parsed_sec = NULL;
        const csilk_json_t* sec_arr = NULL;
        if (sec_node && csilk_json_is_array(sec_node)) {
            sec_arr = sec_node;
        } else {
            const char* sec_str = csilk_json_get_string(d, "sector_impacts");
            if (sec_str && sec_str[0]) {
                parsed_sec = csilk_json_parse(sec_str);
                if (parsed_sec && csilk_json_is_array(parsed_sec)) {
                    sec_arr = parsed_sec;
                }
            }
        }
        size_t sn = sec_arr ? csilk_json_array_size((csilk_json_t*)sec_arr) : 0;
        if (sn > 0) {
            sb_appendf(out_md, md_cap, &off, "\n#### 🏭 重点板块影响\n");
            for (size_t i = 0; i < sn && i < 10; ++i) {
                csilk_json_t* si = csilk_json_array_get((csilk_json_t*)sec_arr, i);
                const char*   sec = csilk_json_get_string(si, "sector");
                const char*   trend = csilk_json_get_string(si, "trend");
                const char*   reason = csilk_json_get_string(si, "reason");
                sb_appendf(out_md, md_cap, &off, "- **%s**（%s）：%s\n",
                           (sec && sec[0]) ? sec : "板块", (trend && trend[0]) ? trend : "中性",
                           (reason && reason[0]) ? reason : "");
            }
        }
        if (parsed_sec) {
            csilk_json_free(parsed_sec);
        }
        if (tick_stats.generated > 0 || tick_stats.skipped > 0 || tick_stats.failed > 0) {
            sb_appendf(out_md, md_cap, &off,
                       "\n> **个人账本市场脉搏生成**: 新生成 %d 份 · 已存在跳过 %d 份 · 失败 %d 份\n",
                       tick_stats.generated, tick_stats.skipped, tick_stats.failed);
        }
        sb_appendf(out_md, md_cap, &off, "\n---\n*Minefolio 系统内置任务调度*");
        snprintf(out_summary, summary_cap, "AI 金融快讯提炼完成: %s", eff_title);
    } else {
        sb_appendf(out_md, md_cap, &off,
                   "### 📰 AI 每日金融快讯提炼\n\n> **触发源**: %s | **时间**: %s\n\n"
                   "当前账本暂无投资类持仓，今日未生成新的大盘资讯摘要。\n\n"
                   "---\n*Minefolio 系统内置任务调度*",
                   trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "");
        snprintf(out_summary, summary_cap, "当前无投资类持仓，未生成每日金融快讯");
    }

    if (rows) {
        csilk_json_free(rows);
    }
}

void
mf_sched_build_builtin_result(csilk_db_pool_t* pool, const char* handler, int64_t user_id,
                              const char* trigger_reason, const char* now_str, char* out_md,
                              size_t md_cap, char* out_summary, size_t summary_cap)
{
    size_t off = 0;
    out_md[0] = '\0';
    out_summary[0] = '\0';

    if (handler && strcmp(handler, "market_quote_sync") == 0) {
        int synced = 0, failed = 0;
        market_usecase_do_sync_user(pool, 0, &synced, &failed);
        snprintf(out_summary, summary_cap,
                 "全市场行情与基金净值同步完成 (成功: %d, 失败: %d)", synced, failed);
        sb_appendf(out_md, md_cap, &off,
                   "### 📈 全市场行情与基金净值同步\n\n> **触发源**: %s | **执行时间**: %s\n\n"
                   "- **同步成功标的**: %d 个\n- **同步失败标的**: %d 个\n",
                   trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "", synced,
                   failed);
        if (user_id > 0) {
            int64_t lid = ledger_get_default(pool, user_id);
            append_holdings_table(pool, user_id, lid > 0 ? lid : 0, out_md, md_cap, &off, false,
                                  10);
        }
        sb_appendf(out_md, md_cap, &off, "\n---\n*Minefolio 系统内置任务调度*");
    } else if (handler && strcmp(handler, "global_indices_sync") == 0) {
        int synced_cnt = quote_engine_sync_indices_to_db(pool);
        mf_sched_format_indices_markdown(pool, trigger_reason, now_str, synced_cnt, out_md, md_cap,
                                         out_summary, summary_cap);
    } else if (handler && strcmp(handler, "forex_rates_sync") == 0) {
        exchange_rate_refresh_all();
        mf_sched_format_forex_markdown(pool, trigger_reason, now_str, out_md, md_cap, out_summary,
                                       summary_cap);
    } else if (handler && strcmp(handler, "dca_plan_trigger") == 0) {
        time_t    now_sec = time(NULL);
        struct tm tm_now;
        localtime_r(&now_sec, &tm_now);
        market_scheduler_check_and_trigger_dca(pool, &tm_now);
        char today_str[16];
        strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);
        sb_appendf(out_md, md_cap, &off,
                   "### 📅 定投划转计划每日巡检\n\n> **触发源**: %s | **执行时间**: %s\n",
                   trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "");
        int due_cnt = 0, pending_cnt = 0;
        append_dca_pending_section(pool, user_id, today_str, out_md, md_cap, &off, &due_cnt,
                                   &pending_cnt);
        sb_appendf(out_md, md_cap, &off, "\n---\n*Minefolio 系统内置任务调度*");
        snprintf(out_summary, summary_cap,
                 "定投计划巡检完成 (今日到期: %d 笔, 待确认总计: %d 笔)", due_cnt, pending_cnt);
    } else if (handler && strcmp(handler, "recurring_bill_tick") == 0) {
        char today_str[16];
        format_local_today(today_str, sizeof(today_str));
        int created = 0, auto_posted = 0, failed = 0, shortfalls = 0;
        recurring_usecase_run_daily_tick(
            pool, today_str, &created, &auto_posted, &failed, &shortfalls);
        snprintf(out_summary, summary_cap,
                 "周期账单巡检完成 (新生成: %d, 自动入账: %d, 失败转待确认: %d, 余额预警: %d)",
                 created, auto_posted, failed, shortfalls);
        sb_appendf(out_md, md_cap, &off,
                   "### 🧾 周期账单与还款每日巡检\n\n> **触发源**: %s | **执行时间**: %s\n\n"
                   "- **新生成期次**: %d 笔\n- **自动入账**: %d 笔\n"
                   "- **失败降级待确认**: %d 笔\n- **7日余额缺口预警**: %d 条\n\n"
                   "---\n*Minefolio 系统内置任务调度*",
                   trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "",
                   created, auto_posted, failed, shortfalls);
    } else if (handler && strcmp(handler, "ai_news_digest") == 0) {
        build_ai_news_digest_result(pool, trigger_reason, now_str, out_md, md_cap, out_summary,
                                    summary_cap);
    } else if (handler && strcmp(handler, "mcp_pool_cleanup") == 0) {
        int evicted = mf_mcp_stdio_pool_evict_idle();
        snprintf(out_summary, summary_cap, "MCP 进程池空闲回收完成 (释放 %d 个空闲进程)",
                 evicted);
        sb_appendf(out_md, md_cap, &off,
                   "### 🧹 MCP 外部进程池空闲回收\n\n> **触发源**: %s | **执行时间**: %s\n\n"
                   "- **已回收空闲超时 MCP 子进程**: %d 个\n\n"
                   "---\n*Minefolio 系统内置任务调度*",
                   trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "", evicted);
    } else if (handler && strcmp(handler, "db_auto_backup") == 0) {
        char backup_fn[128] = {0};
        int  brc = db_backup_create(pool, "data/backups", backup_fn,
                                    sizeof(backup_fn));
        if (brc == 0) {
            double      size_kb = 0.0;
            char        full_path[256];
            struct stat st;
            snprintf(full_path, sizeof(full_path), "data/backups/%s", backup_fn);
            if (stat(full_path, &st) == 0 && st.st_size > 0) {
                size_kb = (double)st.st_size / 1024.0;
            }
            snprintf(out_summary, summary_cap, "数据库自动在线热备份成功: %s (%.1f KB)",
                     backup_fn, size_kb);
            sb_appendf(out_md, md_cap, &off,
                       "### 💾 数据库自动在线热备份成功\n\n"
                       "> **触发源**: %s | **备份文件**: `%s` | **执行时间**: %s\n\n"
                       "- **备份体积**: %.1f KB\n- **轮转策略**: 自动保留最近 7 份历史备份\n\n"
                       "---\n*Minefolio 系统内置任务调度*",
                       trigger_reason ? trigger_reason : "cron_tick", backup_fn,
                       now_str ? now_str : "", size_kb);
        } else {
            snprintf(out_summary, summary_cap, "数据库自动在线热备份失败");
            sb_appendf(out_md, md_cap, &off,
                       "### ⚠️ 数据库自动在线热备份失败\n\n> **触发源**: %s | **执行时间**: %s\n\n"
                       "请检查磁盘可用存储空间或目录写权限。\n\n---\n*Minefolio 系统内置任务调度*",
                       trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "");
        }
    } else if (handler && strcmp(handler, "proactive_insights_digest") == 0) {
        if (mf_sched_get_push_hooks()->run_insight_digest) {
            mf_sched_get_push_hooks()->run_insight_digest(pool);
        }
        sb_appendf(out_md, md_cap, &off,
                   "### 🔔 AI 主动财务预警每日汇总\n\n> **触发源**: %s | **执行时间**: %s\n",
                   trigger_reason ? trigger_reason : "cron_tick", now_str ? now_str : "");
        if (user_id > 0) {
            int64_t                  lid = ledger_get_default(pool, user_id);
            csilk_json_t*            eval_resp = NULL;
            insight_usecase_result_t ires = {0};
            if (insight_usecase_evaluate(pool, user_id, lid > 0 ? lid : 0, &eval_resp, &ires) ==
                    0 &&
                eval_resp) {
                const csilk_json_t* items = csilk_json_get(eval_resp, "items");
                size_t in = (items && csilk_json_is_array(items))
                                ? csilk_json_array_size((csilk_json_t*)items)
                                : 0;
                if (in > 0) {
                    sb_appendf(out_md, md_cap, &off, "\n**当前命中预警 (%zu 条)**:\n", in);
                    for (size_t i = 0; i < in && i < 10; ++i) {
                        csilk_json_t* it = csilk_json_array_get((csilk_json_t*)items, i);
                        const char*   sev = csilk_json_get_string(it, "severity");
                        const char*   it_title = csilk_json_get_string(it, "title");
                        const char*   it_msg = csilk_json_get_string(it, "message");
                        sb_appendf(out_md, md_cap, &off, "- [%s] **%s**：%s\n",
                                   (sev && sev[0]) ? sev : "info",
                                   (it_title && it_title[0]) ? it_title : "财务提醒",
                                   (it_msg && it_msg[0]) ? it_msg : "");
                    }
                    snprintf(out_summary, summary_cap, "主动财务预警巡检完成 (命中 %zu 条预警)", in);
                } else {
                    sb_appendf(out_md, md_cap, &off, "\n当前暂无高优财务预警。\n");
                    snprintf(out_summary, summary_cap, "主动财务预警巡检完成 (暂无高优预警)");
                }
                csilk_json_free(eval_resp);
            } else {
                sb_appendf(out_md, md_cap, &off, "\n已完成主动财务预警每日巡检。\n");
                snprintf(out_summary, summary_cap, "AI 主动财务预警每日汇总巡检完成");
            }
        } else {
            sb_appendf(out_md, md_cap, &off,
                       "\n已完成主动财务预警每日巡检，命中预警的用户已分别投递个性化汇总。\n");
            snprintf(out_summary, summary_cap, "AI 主动财务预警每日汇总巡检完成");
        }
        sb_appendf(out_md, md_cap, &off, "\n---\n*Minefolio 系统内置任务调度*");
    } else {
        snprintf(out_summary, summary_cap, "系统内置任务执行完毕: %s",
                 handler ? handler : "未知");
        sb_appendf(out_md, md_cap, &off,
                   "### ⚙️ 系统内置任务执行完毕\n\n> **任务标识**: %s | **触发时间**: %s\n\n"
                   "---\n*Minefolio 系统内置任务调度*",
                   handler ? handler : "未知", now_str ? now_str : "");
    }
}

bool
mf_sched_build_builtin_user_result(csilk_db_pool_t* pool, const char* handler, int64_t target_user_id,
                                   const char* base_markdown, char* out_md, size_t md_cap)
{
    if (!pool || !handler || target_user_id <= 0 || !out_md || md_cap == 0) {
        return false;
    }
    if (strcmp(handler, "market_quote_sync") == 0) {
        size_t off = 0;
        out_md[0] = '\0';
        sb_appendf(out_md, md_cap, &off, "%s", base_markdown ? base_markdown : "");
        int64_t lid = ledger_get_default(pool, target_user_id);
        append_holdings_table(pool, target_user_id, lid > 0 ? lid : 0, out_md, md_cap, &off,
                              false, 10);
        return true;
    }
    if (strcmp(handler, "dca_plan_trigger") == 0) {
        size_t off = 0;
        out_md[0] = '\0';
        sb_appendf(out_md, md_cap, &off, "%s", base_markdown ? base_markdown : "");
        char today_ymd[16];
        format_local_today(today_ymd, sizeof(today_ymd));
        append_dca_pending_section(pool, target_user_id, today_ymd, out_md, md_cap, &off, NULL,
                                   NULL);
        return true;
    }
    return false;
}
