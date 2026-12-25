/**
 * @file report_controller.c
 * @brief 统计报表、持仓分析与仪表盘数据控制器实现 (DDD 接口层)
 *
 * 路由处理器均解析 HTTP 上下文（user/ledger/query 参数），填充 report_query_t，
 * 委托 application/report 用例或 application/portfolio 用例执行，
 * 并通过 common/response.h 封装 {code, message, data} 响应信封。
 */

#include "interfaces/http/controllers/report_controller.h"
#include "application/report/usecases.h"
#include "application/portfolio/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/request_body.h"
#include "common/response.h"
#include "core/financial/rebalance.h"
#include "csilk/csilk.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* ── 公共解析与响应辅助 ───────────────────────────────────────── */

/**
 * @brief 严格解析有界浮点数查询参数，非法/非数字/NaN/Inf/越界时回落默认值
 */
static double
parse_float_bounded(const char* s, double def, double lo, double hi)
{
    if (!s || !s[0]) {
        return def;
    }
    errno = 0;
    char*  end = NULL;
    double v   = strtod(s, &end);
    if (errno != 0 || !end || end == s) {
        return def;
    }
    while (*end && isspace((unsigned char)*end)) {
        end++;
    }
    if (*end != '\0' || !isfinite(v) || v < lo || v > hi) {
        return def;
    }
    return v;
}

/**
 * @brief 严格解析有界整数查询参数，非法/非数字/越界时回落默认值
 */
static int
parse_int_bounded(const char* s, int def, int lo, int hi)
{
    if (!s || !s[0]) {
        return def;
    }
    int64_t v = parse_query_int_strict(s, (int64_t)def);
    if (v < (int64_t)lo || v > (int64_t)hi) {
        return def;
    }
    return (int)v;
}

/**
 * @brief 解析 user/ledger 并填充 report_query_t 的 user_id/ledger_id 字段
 * @return 0 成功（q->user_id/ledger_id 已填充）；非 0 表示已发送错误响应
 */
static int
report_ctx_resolve(csilk_ctx_t* c, report_query_t* q)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return -1;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return -1;
    }
    q->user_id = user_id;
    q->ledger_id = ledger_id;
    return 0;
}

static void
report_ctx_resolve_year_month(csilk_ctx_t* c, report_query_t* q)
{
    q->year = csilk_ctx_get_query(c, "year");
    q->month = csilk_ctx_get_query(c, "month");
}

static int
report_ctx_resolve_days(csilk_ctx_t* c, report_query_t* q)
{
    const char* s = csilk_ctx_get_query(c, "months");
    if (!s || !s[0]) {
        q->days = 0;
        return 0;
    }
    int64_t parsed = parse_query_int_strict(s, -1);
    if (parsed < 0 || parsed > INT_MAX) {
        respond_bad_request(c, "Invalid months parameter");
        return -1;
    }
    q->days = (int)parsed;
    return 0;
}

static void
report_ctx_resolve_period(csilk_ctx_t* c, report_query_t* q)
{
    q->period = csilk_ctx_get_query(c, "period");
}

static void
report_ctx_resolve_base_currency(csilk_ctx_t* c, report_query_t* q)
{
    q->base_currency = csilk_ctx_get_query(c, "base_currency");
}

/**
 * @brief 封装 report 用例结果到响应信封
 * @param out_res 结果对象。code==0 时 data_payload 所有权转移给 respond_ok
 *                （csilk_respond_ok 内部序列化并释放）；code!=0 时释放
 *                data_payload（可能非 NULL）后走 respond_error。
 */
static void
report_respond(csilk_ctx_t* c, const report_result_t* out_res, bool owned)
{
    (void)owned;
    if (out_res->code == 0) {
        respond_ok(c, out_res->data_payload);
    } else {
        if (owned && out_res->data_payload) {
            csilk_json_free(out_res->data_payload);
        }
        respond_error(c, out_res->code, out_res->message);
    }
}

/* ── 报表 HTTP 处理器 ──────────────────────────────────────────── */

void
report_expense_monthly_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_ctx_resolve_year_month(c, &q);
    report_usecase_expense_monthly(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_expense_trend_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    if (report_ctx_resolve_days(c, &q) != 0) {
        return;
    }
    report_usecase_expense_trend(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_expense_yearly_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_ctx_resolve_year_month(c, &q);
    report_usecase_expense_yearly(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_expense_category_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_ctx_resolve_year_month(c, &q);
    report_usecase_expense_category(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_expense_tag_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_ctx_resolve_year_month(c, &q);
    report_usecase_expense_tag(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_asset_trend_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_ctx_resolve_period(c, &q);
    report_usecase_asset_trend(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_asset_breakdown_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_usecase_asset_breakdown(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_asset_summary_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_usecase_asset_summary(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_multi_currency_summary_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_ctx_resolve_base_currency(c, &q);
    report_usecase_multi_currency_summary(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_fx_pnl_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_ctx_resolve_base_currency(c, &q);
    report_usecase_fx_pnl(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

/* ── 持仓/投资表现/仪表盘：委托 portfolio 域用例 ─────────────── */

void
report_holdings_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char*           req_cur = csilk_ctx_get_query(c, "currency");
    query_portfolio_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .base_currency = (req_cur && req_cur[0]) ? req_cur : "CNY",
    };

    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res = {0};
    int rc = portfolio_usecase_get_holdings(db_get_pool(), &cmd, &resp, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "查询失败");
    }
}


void
report_holdings_daily_pnl_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char* days_s = csilk_ctx_get_query(c, "days");
    const char* month_s = csilk_ctx_get_query(c, "month");
    const char* asset_s = csilk_ctx_get_query(c, "asset_id");
    const char* cur_s = csilk_ctx_get_query(c, "currency");

    query_daily_pnl_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .asset_id = (asset_s && asset_s[0]) ? strtoll(asset_s, NULL, 10) : 0,
        .days = parse_int_bounded(days_s, 30, 1, 365),
        .month = (month_s && month_s[0]) ? month_s : NULL,
        .base_currency = (cur_s && cur_s[0]) ? cur_s : "CNY",
    };

    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res = {0};
    int rc = portfolio_usecase_get_daily_pnl_history(db_get_pool(), &cmd, &resp, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "查询失败");
    }
}


void
report_transaction_performance_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    query_portfolio_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .base_currency = "CNY",
    };

    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res = {0};
    int rc = portfolio_usecase_get_performance(db_get_pool(), &cmd, &resp, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "查询失败");
    }
}


void
report_dashboard_summary_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    query_portfolio_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .base_currency = "CNY",
    };

    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res = {0};
    int rc = portfolio_usecase_get_dashboard_summary(db_get_pool(), &cmd, &resp, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "查询失败");
    }
}

void
report_portfolio_analytics_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char* period_s = csilk_ctx_get_query(c, "period");
    const char* bench_s  = csilk_ctx_get_query(c, "benchmark");
    const char* cur_s    = csilk_ctx_get_query(c, "currency");
    const char* rf_s     = csilk_ctx_get_query(c, "risk_free_rate");

    query_portfolio_analytics_cmd_t cmd = {
        .user_id          = user_id,
        .ledger_id        = ledger_id,
        .period           = (period_s && period_s[0]) ? period_s : "90d",
        .benchmark_symbol = (bench_s && bench_s[0]) ? bench_s : "sh000300",
        .base_currency    = (cur_s && cur_s[0]) ? cur_s : "CNY",
        .as_of_date       = NULL,
        .risk_free_annual = parse_float_bounded(rf_s, 0.02, 0.0, 1.0),
        .allow_backfill   = true,
    };

    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res  = {0};
    int rc = portfolio_usecase_get_analytics(db_get_pool(), &cmd, &resp, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "查询失败");
    }
}

/* ── 路由注册 ──────────────────────────────────────────────────── */

void
report_position_overview_handler(csilk_ctx_t* c)
{
    report_query_t  q = {0};
    report_result_t res = {0};
    if (report_ctx_resolve(c, &q) != 0) {
        return;
    }
    report_usecase_position_overview(db_get_pool(), &q, &res);
    report_respond(c, &res, true);
}

void
report_portfolio_rebalance_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    const char* dim_s  = csilk_ctx_get_query(c, "dimension");
    const char* cur_s  = csilk_ctx_get_query(c, "currency");
    const char* thr_s  = csilk_ctx_get_query(c, "drift_threshold_pct");
    const char* cash_s = csilk_ctx_get_query(c, "additional_cash");

    query_portfolio_rebalance_cmd_t cmd = {
        .user_id             = user_id,
        .ledger_id           = ledger_id,
        .dimension           = (dim_s && dim_s[0]) ? dim_s : "asset_class",
        .base_currency       = (cur_s && cur_s[0]) ? cur_s : "CNY",
        .drift_threshold_pct = parse_float_bounded(thr_s, 5.0, 0.0, 100.0),
        .additional_cash     = parse_float_bounded(cash_s, 0.0, 0.0, 1e12),
    };

    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res  = {0};
    int rc = portfolio_usecase_get_rebalance(db_get_pool(), &cmd, &resp, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "查询失败");
    }
}

void
report_target_allocations_put_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    const char*   dim   = csilk_json_get_string(body, "dimension");
    csilk_json_t* items = csilk_json_get_array(body, "items");
    size_t        n     = items ? csilk_json_array_size(items) : 0;
    if (n > 100) {
        csilk_json_free(body);
        respond_bad_request(c, "目标配置项数量不能超过 100");
        return;
    }

    mf_target_allocation_entry_t* entries =
        n > 0 ? (mf_target_allocation_entry_t*)calloc(n, sizeof(*entries)) : NULL;
    if (n > 0 && !entries) {
        csilk_json_free(body);
        respond_error(c, 500, "内存分配失败");
        return;
    }

    for (size_t i = 0; i < n; i++) {
        csilk_json_t* row = csilk_json_array_get(items, i);
        const char*   key = row ? csilk_json_get_string(row, "bucket_key") : NULL;
        double        w   = row ? db_get_num(row, "target_weight_pct") : -1.0;
        snprintf(entries[i].bucket_key, sizeof(entries[0].bucket_key), "%s", key ? key : "");
        entries[i].target_weight_pct = w;
    }
    csilk_json_free(body);

    save_target_allocations_cmd_t cmd = {
        .user_id    = user_id,
        .ledger_id  = ledger_id,
        .dimension  = dim,
        .items      = entries,
        .item_count = n,
    };

    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res  = {0};
    int rc = portfolio_usecase_save_target_allocations(db_get_pool(), &cmd, &resp, &res);
    free(entries);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, resp);
    } else {
        if (resp) {
            csilk_json_free(resp);
        }
        respond_error(c, res.code ? res.code : 500, res.message[0] ? res.message : "保存失败");
    }
}

/* ── 路由注册 ──────────────────────────────────────────────────── */

void
register_report_routes(csilk_app_t* app)
{
    csilk_app_get_ext(app,
                      "/api/reports/expense/monthly",
                      report_expense_monthly_handler,
                      nullptr,
                      nullptr,
                      "Monthly expense report",
                      "Returns monthly income/expense breakdown by category and tag");
    csilk_app_get_ext(app,
                      "/api/reports/expense/trend",
                      report_expense_trend_handler,
                      nullptr,
                      nullptr,
                      "Expense trend",
                      "Returns expense trend over N months (query param: months)");
    csilk_app_get_ext(app,
                      "/api/reports/expense/yearly",
                      report_expense_yearly_handler,
                      nullptr,
                      nullptr,
                      "Yearly expense report",
                      "Returns yearly expense summary grouped by month");
    csilk_app_get_ext(app,
                      "/api/reports/expense/category",
                      report_expense_category_handler,
                      nullptr,
                      nullptr,
                      "Expense by category",
                      "Returns expense totals grouped by category");
    csilk_app_get_ext(app,
                      "/api/reports/expense/tag",
                      report_expense_tag_handler,
                      nullptr,
                      nullptr,
                      "Expense by tag",
                      "Returns expense totals grouped by tag");
    csilk_app_get_ext(app,
                      "/api/reports/asset/trend",
                      report_asset_trend_handler,
                      nullptr,
                      nullptr,
                      "Asset value trend",
                      "Returns asset value trend over time (query param: period)");
    csilk_app_get_ext(app,
                      "/api/reports/asset/breakdown",
                      report_asset_breakdown_handler,
                      nullptr,
                      nullptr,
                      "Asset breakdown",
                      "Returns asset allocation breakdown by category");
    csilk_app_get_ext(app,
                      "/api/reports/transaction/performance",
                      report_transaction_performance_handler,
                      nullptr,
                      nullptr,
                      "Transaction performance",
                      "Returns investment transaction performance/PnL report");
    csilk_app_get_ext(app,
                      "/api/reports/holdings",
                      report_holdings_handler,
                      nullptr,
                      nullptr,
                      "Portfolio holdings",
                      "Returns current portfolio holdings for investment assets");
    csilk_app_get_ext(app,
                      "/api/reports/holdings/daily-pnl",
                      report_holdings_daily_pnl_handler,
                      nullptr,
                      nullptr,
                      "Holdings daily PnL history",
                      "Returns daily NAV-based PnL history calendar and per-holding breakdown");
    csilk_app_get_ext(app,
                      "/api/reports/asset/summary",
                      report_asset_summary_handler,
                      nullptr,
                      nullptr,
                      "Asset summary",
                      "Returns aggregated asset summary including net worth");
    csilk_app_get_ext(
        app,
        "/api/reports/multi-currency-summary",
        report_multi_currency_summary_handler,
        nullptr,
        nullptr,
        "Multi-currency summary",
        "Returns multi-currency asset breakdown and converted net worth in base currency");
    csilk_app_get_ext(app,
                      "/api/reports/currency-summary",
                      report_multi_currency_summary_handler,
                      nullptr,
                      nullptr,
                      "Currency summary alias",
                      "Alias for multi-currency summary");
    csilk_app_get_ext(app,
                      "/api/reports/fx-pnl",
                      report_fx_pnl_handler,
                      nullptr,
                      nullptr,
                      "FX Gain/Loss report",
                      "Returns foreign currency asset returns decomposed into price gain and FX "
                      "fluctuation gain");
    csilk_app_get_ext(
        app,
        "/api/summary",
        report_dashboard_summary_handler,
        nullptr,
        nullptr,
        "Dashboard summary",
        "Returns dashboard aggregate: net worth, monthly income/expense, recent transactions");
    csilk_app_get_ext(
        app,
        "/api/reports/position-overview",
        report_position_overview_handler,
        nullptr,
        nullptr,
        "Position overview",
        "Returns daily P&L, total P&L, HHI concentration, and asset category breakdown");
    csilk_app_get_ext(
        app,
        "/api/reports/portfolio/analytics",
        report_portfolio_analytics_handler,
        nullptr,
        nullptr,
        "Portfolio analytics",
        "Returns TWRR curve, XIRR, max drawdown, annualized volatility, Sharpe ratio, and benchmark overlay");
    csilk_app_get_ext(
        app,
        "/api/reports/portfolio/rebalance",
        report_portfolio_rebalance_handler,
        nullptr,
        nullptr,
        "Portfolio rebalance",
        "Returns current vs target asset allocation weights, drift, and rebalancing trade amounts");
    csilk_app_put_ext(
        app,
        "/api/reports/portfolio/target-allocations",
        report_target_allocations_put_handler,
        nullptr,
        nullptr,
        "Save target allocations",
        "Saves or clears target allocation weights by dimension (asset_class/currency/market)");
}
