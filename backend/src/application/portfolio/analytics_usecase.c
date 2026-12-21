#include "application/portfolio/usecases.h"
#include "application/portfolio/analytics_usecase_internal.h"
#include "application/portfolio/internal.h"
#include "core/financial/analytics.h"
#include "domain/portfolio/repository.h"
#include "domain/portfolio/rules.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "services/market/quote_engine.h"
#include "common/db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static csilk_json_t*
build_available_benchmarks_json(void)
{
    static const struct {
        const char* symbol;
        const char* name;
    } k_avail[] = {
        {"sh000300", "沪深300"},
        {"^GSPC", "标普 500"},
        {"^IXIC", "纳斯达克"},
        {"hkHSI", "恒生指数"},
    };
    csilk_json_t* arr = csilk_json_array();
    for (size_t i = 0; i < sizeof(k_avail) / sizeof(k_avail[0]); i++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "symbol", k_avail[i].symbol);
        csilk_json_add_string(item, "name", k_avail[i].name);
        csilk_json_array_append(arr, item);
    }
    return arr;
}

static void
populate_empty_analytics_response(csilk_json_t* resp,
                                  const char*   period,
                                  const char*   base_cur_code,
                                  const char*   start_date,
                                  const char*   end_date,
                                  const char*   bench_sym)
{
    csilk_json_add_string(resp, "period", period);
    csilk_json_add_string(resp, "base_currency", base_cur_code);
    csilk_json_add_string(resp, "start_date", start_date);
    csilk_json_add_string(resp, "end_date", end_date);
    csilk_json_add_bool(resp, "has_data", false);

    csilk_json_t* metrics = csilk_json_object();
    csilk_json_add_number(metrics, "twrr_pct", 0.0);
    csilk_json_add_number(metrics, "twrr_annualized_pct", 0.0);
    csilk_json_add_bool(metrics, "annualized_valid", false);
    csilk_json_add_number(metrics, "xirr_pct", 0.0);
    csilk_json_add_bool(metrics, "xirr_valid", false);
    csilk_json_add_number(metrics, "max_drawdown_pct", 0.0);
    csilk_json_add_string(metrics, "max_drawdown_peak_date", "");
    csilk_json_add_string(metrics, "max_drawdown_trough_date", "");
    csilk_json_add_number(metrics, "annualized_volatility_pct", 0.0);
    csilk_json_add_number(metrics, "sharpe_ratio", 0.0);
    csilk_json_add_int(metrics, "trading_days", 0);
    csilk_json_add_number(metrics, "start_market_value", 0.0);
    csilk_json_add_number(metrics, "end_market_value", 0.0);
    csilk_json_add_number(metrics, "net_inflow", 0.0);
    csilk_json_add_object(resp, "metrics", metrics);

    csilk_json_t* bench = csilk_json_object();
    csilk_json_add_string(bench, "symbol", bench_sym);
    csilk_json_add_string(bench, "name", quote_engine_lookup_index_name(bench_sym));
    csilk_json_add_bool(bench, "has_data", false);
    csilk_json_add_number(bench, "cumulative_pct", 0.0);
    csilk_json_add_number(bench, "excess_pct", 0.0);
    csilk_json_add_object(resp, "benchmark", bench);

    csilk_json_add_array(resp, "series", csilk_json_array());
    csilk_json_add_array(resp, "available_benchmarks", build_available_benchmarks_json());
}

int
portfolio_usecase_get_analytics(csilk_db_pool_t*                                  pool,
                                const query_portfolio_analytics_cmd_t* cmd,
                                csilk_json_t**                         out_json,
                                portfolio_usecase_result_t*            out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || !out_json || !out_res) {
        if (out_res) {
            out_res->code = 400;
            snprintf(out_res->message, sizeof(out_res->message), "无效的查询参数");
        }
        return -1;
    }

    *out_json      = NULL;
    out_res->code  = 0;
    out_res->message[0] = '\0';

    const char* period = (cmd->period && cmd->period[0]) ? cmd->period : "90d";
    const char* base_cur_str =
        (cmd->base_currency && cmd->base_currency[0]) ? cmd->base_currency : "CNY";
    currency_t base_cur = analytics_parse_cur_or_cny(base_cur_str);
    const char* bench_sym =
        (cmd->benchmark_symbol && cmd->benchmark_symbol[0]) ? cmd->benchmark_symbol : "sh000300";
    bool   want_bench = (strcmp(bench_sym, "none") != 0 && bench_sym[0] != '\0');
    double rf_annual  = (cmd->risk_free_annual > 0.0) ? cmd->risk_free_annual : 0.02;

    char end_date[16] = {0};
    if (cmd->as_of_date && cmd->as_of_date[0]) {
        analytics_copy_ymd10(cmd->as_of_date, end_date);
    }
    if (!end_date[0]) {
        analytics_resolve_today_ymd(end_date);
    }

    /* 1. 加载当前持仓与全部交易流水 */
    mf_holding_item_t* holdings = NULL;
    size_t             h_count  = 0;
    mf_portfolio_repo_get_holdings(pool, cmd->user_id, cmd->ledger_id, &holdings, &h_count);

    analytics_asset_state_t* assets   = NULL;
    size_t                   n_assets = 0;
    size_t                   cap_assets = 0;

    for (size_t i = 0; i < h_count; i++) {
        analytics_asset_state_t* st =
            analytics_find_or_add_asset(&assets, &n_assets, &cap_assets, holdings[i].asset_id);
        if (!st) {
            continue;
        }
        st->has_holding   = true;
        st->currency      = holdings[i].currency;
        st->holding_qty   = holdings[i].quantity;
        st->holding_price = price_to_double(holdings[i].net_value);
        analytics_copy_ymd10(holdings[i].nav_date, st->holding_nav_date);
    }

    csilk_json_t* tx_rows =
        portfolio_repo_get_performance_transactions(pool, cmd->user_id, cmd->ledger_id);
    size_t              raw_tx_n = (tx_rows && csilk_json_is_array(tx_rows)) ? csilk_json_array_size(tx_rows) : 0;
    analytics_tx_rec_t* txs      = raw_tx_n > 0 ? (analytics_tx_rec_t*)calloc(raw_tx_n, sizeof(*txs)) : NULL;
    size_t              n_txs    = 0;
    char                earliest_tx_date[16] = {0};

    for (size_t i = 0; i < raw_tx_n && txs; i++) {
        csilk_json_t* r   = csilk_json_array_get(tx_rows, i);
        int64_t       aid = db_get_int(r, "asset_id");
        const char*   tp  = csilk_json_get_string(r, "transaction_type");
        char          d10[16];
        analytics_copy_ymd10(csilk_json_get_string(r, "transaction_date"), d10);
        if (aid <= 0 || !d10[0] || !analytics_is_supported_tx_type(tp) || strcmp(d10, end_date) > 0) {
            continue;
        }
        const char* cstr = csilk_json_get_string(r, "currency");
        currency_t  tcur = analytics_parse_cur_or_cny(cstr);

        analytics_tx_rec_t* rec = &txs[n_txs++];
        rec->asset_id           = aid;
        snprintf(rec->date, sizeof(rec->date), "%s", d10);
        snprintf(rec->type, sizeof(rec->type), "%s", tp);
        rec->currency = tcur;
        rec->quantity = db_get_quantity(r, "quantity");
        rec->amount   = db_get_money(r, "amount", tcur);
        rec->price    = db_get_price(r, "price_per_unit", tcur);
        rec->fee      = db_get_money(r, "fee", tcur);

        analytics_asset_state_t* st = analytics_find_or_add_asset(&assets, &n_assets, &cap_assets, aid);
        if (st && !st->has_holding) {
            st->currency = tcur;
        }
        if (!earliest_tx_date[0] || strcmp(d10, earliest_tx_date) < 0) {
            snprintf(earliest_tx_date, sizeof(earliest_tx_date), "%s", d10);
        }
    }
    if (tx_rows) {
        csilk_json_free(tx_rows);
    }
    if (n_txs > 1) {
        qsort(txs, n_txs, sizeof(*txs), analytics_cmp_tx_rec);
    }

    char earliest_px_date[16] = {0};
    for (size_t i = 0; i < n_assets; i++) {
        analytics_load_asset_price_series(pool, &assets[i]);
        if (assets[i].n_prices > 0) {
            if (!earliest_px_date[0] || strcmp(assets[i].prices[0].date, earliest_px_date) < 0) {
                snprintf(earliest_px_date, sizeof(earliest_px_date), "%s", assets[i].prices[0].date);
            }
        }
    }

    /* 若完全无持仓且无历史交易，直接返回空态 */
    if (n_assets == 0 || (n_txs == 0 && h_count == 0)) {
        csilk_json_t* resp = csilk_json_object();
        populate_empty_analytics_response(resp,
                                          period,
                                          currency_code(&base_cur),
                                          end_date,
                                          end_date,
                                          want_bench ? bench_sym : "");
        *out_json = resp;
        mf_portfolio_repo_free_holdings(holdings, h_count);
        for (size_t i = 0; i < n_assets; i++) {
            free(assets[i].prices);
        }
        free(assets);
        free(txs);
        return 0;
    }

    /* 2. 计算期初开仓隐含股数（仅当持仓净值存在但无对应历史流水时） */
    for (size_t i = 0; i < n_assets; i++) {
        if (!assets[i].has_holding) {
            continue;
        }
        analytics_asset_state_t probe = assets[i];
        probe.current_qty             = decimal_zero();
        for (size_t t = 0; t < n_txs; t++) {
            if (txs[t].asset_id == probe.asset_id) {
                analytics_apply_tx_to_asset(&probe, &txs[t], true);
            }
        }
        decimal_t diff = decimal_zero();
        if (decimal_sub(assets[i].holding_qty.units, probe.current_qty, &diff) == DECIMAL_OK &&
            decimal_is_positive(diff)) {
            assets[i].current_qty = diff;
        }
        if (assets[i].n_prices == 0 && assets[i].holding_price > 0.0) {
            assets[i].last_price = assets[i].holding_price;
        }
    }

    /* 3. 计算统计区间 [start_date, end_date] */
    char window_start[16] = {0};
    if (strcmp(period, "30d") == 0) {
        mf_analytics_date_add_days(end_date, -29, window_start, sizeof(window_start));
    } else if (strcmp(period, "365d") == 0) {
        mf_analytics_date_add_days(end_date, -364, window_start, sizeof(window_start));
    } else if (strcmp(period, "ytd") == 0) {
        snprintf(window_start, sizeof(window_start), "%.4s-01-01", end_date);
    } else if (strcmp(period, "all") == 0) {
        if (earliest_tx_date[0]) {
            snprintf(window_start, sizeof(window_start), "%s", earliest_tx_date);
        } else if (earliest_px_date[0]) {
            snprintf(window_start, sizeof(window_start), "%s", earliest_px_date);
        } else {
            mf_analytics_date_add_days(end_date, -89, window_start, sizeof(window_start));
        }
    } else {
        mf_analytics_date_add_days(end_date, -89, window_start, sizeof(window_start));
    }

    /* 若在 window_start 之后才开始首次建仓且无隐含期初仓位，从首次活跃日起算以保证基准同起点对齐 */
    bool has_implicit_opening = false;
    for (size_t i = 0; i < n_assets; i++) {
        if (decimal_is_positive(assets[i].current_qty)) {
            has_implicit_opening = true;
            break;
        }
    }
    if (!has_implicit_opening && earliest_tx_date[0] &&
        strcmp(earliest_tx_date, window_start) > 0 && strcmp(earliest_tx_date, end_date) <= 0) {
        snprintf(window_start, sizeof(window_start), "%s", earliest_tx_date);
    }

    int span_days = 0;
    if (mf_analytics_date_diff_days(window_start, end_date, &span_days) != 0 || span_days < 0) {
        span_days = 0;
        snprintf(window_start, sizeof(window_start), "%s", end_date);
    }
    if (span_days > 1825) {
        span_days = 1825;
        mf_analytics_date_add_days(end_date, -1825, window_start, sizeof(window_start));
    }

    size_t n_days     = (size_t)span_days + 1;
    char   grid0[16]  = {0};
    mf_analytics_date_add_days(window_start, -1, grid0, sizeof(grid0));
    size_t n_grid = n_days + 1;

    /* 4. 将窗口之前的历史交易与净值快进到 grid0 末 */
    size_t tx_idx = 0;
    while (tx_idx < n_txs && strcmp(txs[tx_idx].date, grid0) <= 0) {
        for (size_t a = 0; a < n_assets; a++) {
            if (assets[a].asset_id == txs[tx_idx].asset_id) {
                bool has_px = analytics_advance_asset_prices_to_date(&assets[a], txs[tx_idx].date);
                analytics_apply_tx_to_asset(&assets[a], &txs[tx_idx], has_px);
                break;
            }
        }
        tx_idx++;
    }

    analytics_fx_cache_t fx_cache;
    analytics_fx_cache_init(&fx_cache, pool, n_grid);

    decimal_t prev_mv_dec = decimal_zero();
    for (size_t a = 0; a < n_assets; a++) {
        analytics_advance_asset_prices_to_date(&assets[a], grid0);
        if (decimal_is_positive(assets[a].current_qty) && assets[a].last_price > 0.0) {
            decimal_t px_dec = decimal_zero();
            decimal_from_double(assets[a].last_price, 6, &px_dec);
            decimal_t mv_orig = decimal_zero();
            if (decimal_mul(assets[a].current_qty, px_dec, &mv_orig) == DECIMAL_OK) {
                decimal_t mv_b = analytics_fx_cache_convert_to_base(
                    &fx_cache, mv_orig, assets[a].currency, base_cur, 0, grid0);
                decimal_add(prev_mv_dec, mv_b, &prev_mv_dec);
            }
        }
    }

    double                    start_mv_d  = decimal_to_double(prev_mv_dec);
    mf_analytics_day_input_t* day_inputs  = (mf_analytics_day_input_t*)calloc(n_days, sizeof(*day_inputs));
    mf_analytics_nav_point_t* nav_points  = (mf_analytics_nav_point_t*)calloc(n_days, sizeof(*nav_points));
    size_t                    max_cfs     = n_txs + 2;
    mf_analytics_cashflow_t*  xirr_cfs    = (mf_analytics_cashflow_t*)calloc(max_cfs, sizeof(*xirr_cfs));
    size_t                    n_xirr_cfs  = 0;

    if (!day_inputs || !nav_points || !xirr_cfs) {
        free(day_inputs);
        free(nav_points);
        free(xirr_cfs);
        analytics_fx_cache_free(&fx_cache);
        mf_portfolio_repo_free_holdings(holdings, h_count);
        for (size_t i = 0; i < n_assets; i++) {
            free(assets[i].prices);
        }
        free(assets);
        free(txs);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "内存分配失败");
        return -1;
    }

    if (start_mv_d > 1e-6) {
        snprintf(xirr_cfs[n_xirr_cfs].date, sizeof(xirr_cfs[0].date), "%s", grid0);
        xirr_cfs[n_xirr_cfs].amount = -start_mv_d;
        n_xirr_cfs++;
    }

    decimal_t total_net_inflow_dec = decimal_zero();

    /* 5. 按日重放 [window_start .. end_date] 组合市值与外部现金流 */
    for (size_t d = 0; d < n_days; d++) {
        char cur_date[16] = {0};
        mf_analytics_date_add_days(window_start, (int)d, cur_date, sizeof(cur_date));

        bool asset_has_px_today[256];
        for (size_t a = 0; a < n_assets; a++) {
            bool hp = analytics_advance_asset_prices_to_date(&assets[a], cur_date);
            if (a < 256) {
                asset_has_px_today[a] = hp;
            }
        }

        decimal_t day_cf_dec = decimal_zero();
        while (tx_idx < n_txs && strcmp(txs[tx_idx].date, cur_date) == 0) {
            for (size_t a = 0; a < n_assets; a++) {
                if (assets[a].asset_id == txs[tx_idx].asset_id) {
                    bool hp = (a < 256) ? asset_has_px_today[a] : false;
                    decimal_t cf_tx_orig = analytics_apply_tx_to_asset(&assets[a], &txs[tx_idx], hp);
                    if (!decimal_is_zero(cf_tx_orig)) {
                        decimal_t cf_tx_base = analytics_fx_cache_convert_to_base(
                            &fx_cache, cf_tx_orig, txs[tx_idx].currency, base_cur, d + 1, cur_date);
                        decimal_add(day_cf_dec, cf_tx_base, &day_cf_dec);

                        if (n_xirr_cfs < max_cfs - 1) {
                            snprintf(xirr_cfs[n_xirr_cfs].date,
                                     sizeof(xirr_cfs[0].date),
                                     "%s",
                                     cur_date);
                            xirr_cfs[n_xirr_cfs].amount = -decimal_to_double(cf_tx_base);
                            n_xirr_cfs++;
                        }
                    }
                    break;
                }
            }
            tx_idx++;
        }

        decimal_t end_mv_dec = decimal_zero();
        for (size_t a = 0; a < n_assets; a++) {
            if (decimal_is_positive(assets[a].current_qty) && assets[a].last_price > 0.0) {
                decimal_t px_dec  = decimal_zero();
                decimal_from_double(assets[a].last_price, 6, &px_dec);
                decimal_t mv_orig = decimal_zero();
                if (decimal_mul(assets[a].current_qty, px_dec, &mv_orig) == DECIMAL_OK) {
                    decimal_t mv_b = analytics_fx_cache_convert_to_base(
                        &fx_cache, mv_orig, assets[a].currency, base_cur, d + 1, cur_date);
                    decimal_add(end_mv_dec, mv_b, &end_mv_dec);
                }
            }
        }

        decimal_add(total_net_inflow_dec, day_cf_dec, &total_net_inflow_dec);

        snprintf(day_inputs[d].date, sizeof(day_inputs[d].date), "%s", cur_date);
        day_inputs[d].start_nav       = decimal_to_double(prev_mv_dec);
        day_inputs[d].end_nav         = decimal_to_double(end_mv_dec);
        day_inputs[d].net_external_cf = decimal_to_double(day_cf_dec);

        prev_mv_dec = end_mv_dec;
    }

    double end_mv_d = decimal_to_double(prev_mv_dec);
    if (end_mv_d > 1e-6 && n_xirr_cfs < max_cfs) {
        snprintf(xirr_cfs[n_xirr_cfs].date, sizeof(xirr_cfs[0].date), "%s", end_date);
        xirr_cfs[n_xirr_cfs].amount = end_mv_d;
        n_xirr_cfs++;
    }

    /* 6. 计算 TWRR 曲线、回撤、波动率、夏普与 XIRR */
    mf_analytics_risk_summary_t summary;
    mf_analytics_calc_twrr_and_risk(day_inputs, n_days, rf_annual, nav_points, &summary);

    double xirr_pct   = 0.0;
    bool   xirr_valid = false;
    mf_analytics_calc_xirr(xirr_cfs, n_xirr_cfs, &xirr_pct, &xirr_valid);

    /* 7. 对齐基准市场指数（如 沪深300 / 标普500） */
    mf_analytics_benchmark_point_t* bench_pts =
        (mf_analytics_benchmark_point_t*)calloc(n_days, sizeof(*bench_pts));
    double bench_cum_pct  = 0.0;
    double excess_pct     = 0.0;
    bool   bench_has_data = false;

    if (want_bench && bench_pts) {
        quote_engine_ensure_index_history(
            pool, bench_sym, window_start, end_date, cmd->allow_backfill);
        csilk_json_t* bar_rows =
            mf_market_repo_get_index_history(pool, bench_sym, "1970-01-01", end_date);
        size_t nb = (bar_rows && csilk_json_is_array(bar_rows)) ? csilk_json_array_size(bar_rows) : 0;
        if (nb > 0) {
            mf_analytics_benchmark_bar_t* bars =
                (mf_analytics_benchmark_bar_t*)calloc(nb, sizeof(*bars));
            size_t valid_b = 0;
            if (bars) {
                for (size_t i = 0; i < nb; i++) {
                    csilk_json_t* r = csilk_json_array_get(bar_rows, i);
                    char          bd[16];
                    analytics_copy_ymd10(csilk_json_get_string(r, "price_date"), bd);
                    double cp = db_get_num(r, "close_price");
                    if (bd[0] && cp > 0.0) {
                        snprintf(bars[valid_b].date, sizeof(bars[0].date), "%s", bd);
                        bars[valid_b].close_price = cp;
                        valid_b++;
                    }
                }
                if (valid_b > 1) {
                    qsort(bars, valid_b, sizeof(*bars), analytics_cmp_bench_bar);
                }
                if (valid_b > 0) {
                    mf_analytics_align_benchmark(nav_points,
                                                 n_days,
                                                 bars,
                                                 valid_b,
                                                 bench_pts,
                                                 &bench_cum_pct,
                                                 &excess_pct,
                                                 &bench_has_data);
                }
                free(bars);
            }
        }
        if (bar_rows) {
            csilk_json_free(bar_rows);
        }
    }

    /* 8. 组装 JSON 响应 */
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "period", period);
    csilk_json_add_string(resp, "base_currency", currency_code(&base_cur));
    csilk_json_add_string(resp, "start_date", window_start);
    csilk_json_add_string(resp, "end_date", end_date);
    csilk_json_add_bool(resp, "has_data", summary.trading_days > 0 || n_xirr_cfs > 0);

    csilk_json_t* metrics = csilk_json_object();
    csilk_json_add_number(metrics, "twrr_pct", mf_round_to_decimals(summary.twrr_pct, 2));
    csilk_json_add_number(
        metrics, "twrr_annualized_pct", mf_round_to_decimals(summary.twrr_annualized_pct, 2));
    csilk_json_add_bool(metrics, "annualized_valid", summary.annualized_valid);
    csilk_json_add_number(metrics, "xirr_pct", mf_round_to_decimals(xirr_pct, 2));
    csilk_json_add_bool(metrics, "xirr_valid", xirr_valid);
    csilk_json_add_number(
        metrics, "max_drawdown_pct", mf_round_to_decimals(summary.max_drawdown_pct, 2));
    csilk_json_add_string(metrics, "max_drawdown_peak_date", summary.max_drawdown_peak_date);
    csilk_json_add_string(metrics, "max_drawdown_trough_date", summary.max_drawdown_trough_date);
    csilk_json_add_number(metrics,
                          "annualized_volatility_pct",
                          mf_round_to_decimals(summary.annualized_volatility_pct, 2));
    csilk_json_add_number(metrics, "sharpe_ratio", mf_round_to_decimals(summary.sharpe_ratio, 2));
    csilk_json_add_int(metrics, "trading_days", summary.trading_days);
    csilk_json_add_number(metrics, "start_market_value", mf_round_to_decimals(start_mv_d, 2));
    csilk_json_add_number(metrics, "end_market_value", mf_round_to_decimals(end_mv_d, 2));
    csilk_json_add_number(
        metrics, "net_inflow", mf_round_to_decimals(decimal_to_double(total_net_inflow_dec), 2));
    csilk_json_add_object(resp, "metrics", metrics);

    csilk_json_t* bench = csilk_json_object();
    csilk_json_add_string(bench, "symbol", want_bench ? bench_sym : "");
    csilk_json_add_string(
        bench, "name", want_bench ? quote_engine_lookup_index_name(bench_sym) : "");
    csilk_json_add_bool(bench, "has_data", bench_has_data);
    csilk_json_add_number(bench, "cumulative_pct", mf_round_to_decimals(bench_cum_pct, 2));
    csilk_json_add_number(bench, "excess_pct", mf_round_to_decimals(excess_pct, 2));
    csilk_json_add_object(resp, "benchmark", bench);

    csilk_json_t* series = csilk_json_array();
    for (size_t i = 0; i < n_days; i++) {
        csilk_json_t* pt = csilk_json_object();
        csilk_json_add_string(pt, "date", nav_points[i].date);
        csilk_json_add_number(pt, "nav_index", mf_round_to_decimals(nav_points[i].nav_index, 4));
        csilk_json_add_number(
            pt, "cumulative_pct", mf_round_to_decimals(nav_points[i].cumulative_pct, 2));
        csilk_json_add_number(
            pt, "daily_return_pct", mf_round_to_decimals(nav_points[i].daily_return_pct, 2));
        csilk_json_add_number(
            pt, "drawdown_pct", mf_round_to_decimals(nav_points[i].drawdown_pct, 2));
        csilk_json_add_number(
            pt, "market_value", mf_round_to_decimals(nav_points[i].market_value, 2));
        if (bench_has_data && bench_pts) {
            csilk_json_add_number(
                pt, "benchmark_nav_index", mf_round_to_decimals(bench_pts[i].nav_index, 4));
            csilk_json_add_number(
                pt, "benchmark_pct", mf_round_to_decimals(bench_pts[i].cumulative_pct, 2));
            csilk_json_add_number(
                pt, "excess_pct", mf_round_to_decimals(bench_pts[i].excess_pct, 2));
        } else {
            csilk_json_add_number(pt, "benchmark_nav_index", 0.0);
            csilk_json_add_number(pt, "benchmark_pct", 0.0);
            csilk_json_add_number(pt, "excess_pct", 0.0);
        }
        csilk_json_array_append(series, pt);
    }
    csilk_json_add_array(resp, "series", series);
    csilk_json_add_array(resp, "available_benchmarks", build_available_benchmarks_json());

    *out_json = resp;

    free(bench_pts);
    free(day_inputs);
    free(nav_points);
    free(xirr_cfs);
    analytics_fx_cache_free(&fx_cache);
    mf_portfolio_repo_free_holdings(holdings, h_count);
    for (size_t i = 0; i < n_assets; i++) {
        free(assets[i].prices);
    }
    free(assets);
    free(txs);
    return 0;
}
