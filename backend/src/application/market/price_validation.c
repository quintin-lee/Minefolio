#include "application/market/price_validation.h"
#include "application/market/usecases.h"
#include "application/portfolio/usecases.h"
#include "domain/market/entity.h"
#include "domain/market/repository.h"
#include "domain/market/rules.h"
#include "services/market/quote_engine.h"
#include "services/market/exchange_rate_service.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "common/balance.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
get_today_str(char* out, size_t cap)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(out, cap, "%Y-%m-%d", &tm_now);
}

static void
shift_ymd(const char* ymd, int delta_days, char out[16])
{
    if (!out) {
        return;
    }
    out[0] = '\0';
    if (!ymd || strlen(ymd) < 10) {
        return;
    }
    struct tm t = {0};
    t.tm_year = atoi(ymd) - 1900;
    t.tm_mon = atoi(ymd + 5) - 1;
    t.tm_mday = atoi(ymd + 8) + delta_days;
    t.tm_isdst = -1;
    mktime(&t);
    strftime(out, 16, "%Y-%m-%d", &t);
}

/* 内部：按 force_correct 策略回补单资产历史价格并重算 daily_pnl */
int
mf_price_validation_backfill_asset(void*                    pool,
                                   int64_t                  user_id,
                                   int64_t                  asset_id,
                                   const char*              start_date,
                                   const char*              end_date,
                                   int                      days,
                                   bool                     sync_fx,
                                   bool                     force_correct,
                                   int*                     out_bars_fetched,
                                   int*                     out_days_rebuilt,
                                   char                     out_symbol[64],
                                   char                     out_start[16],
                                   char                     out_end[16],
                                   market_usecase_result_t* out_res)
{
    if (out_bars_fetched) {
        *out_bars_fetched = 0;
    }
    if (out_days_rebuilt) {
        *out_days_rebuilt = 0;
    }
    if (!pool || user_id <= 0 || asset_id <= 0) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        }
        return -1;
    }

    csilk_json_t* asset_rows = asset_get_raw((csilk_db_pool_t*)pool, user_id, asset_id);
    if (!asset_rows || csilk_json_array_size(asset_rows) == 0) {
        if (asset_rows) {
            csilk_json_free(asset_rows);
        }
        if (out_res) {
            out_res->code = 1003;
            snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        }
        return -1;
    }

    const csilk_json_t* arow = csilk_json_array_get(asset_rows, 0);
    const char*         sym_p = csilk_json_get_string(arow, "symbol");
    const char*         src_p = csilk_json_get_string(arow, "quote_source");
    const char*         cur_p = csilk_json_get_string(arow, "currency");
    const char*         cre_p = csilk_json_get_string(arow, "created_at");
    currency_t          asset_cur = currency_from_str((cur_p && cur_p[0]) ? cur_p : "CNY");
    price_t             p_old = db_get_price(arow, "net_value", asset_cur);
    quantity_t          asset_qty = db_get_quantity(arow, "quantity");

    char sym[64] = {0};
    char qsrc[32] = {0};
    char created_ymd[16] = {0};
    if (sym_p) {
        snprintf(sym, sizeof(sym), "%s", sym_p);
    }
    if (src_p) {
        snprintf(qsrc, sizeof(qsrc), "%s", src_p);
    }
    mf_extract_ymd(cre_p, created_ymd);
    csilk_json_free(asset_rows);

    char eff_end[16] = {0};
    if (end_date && mf_extract_ymd(end_date, eff_end)) {
        /* use explicit end_date */
    } else {
        char today[32];
        get_today_str(today, sizeof(today));
        snprintf(eff_end, sizeof(eff_end), "%.10s", today);
    }

    char eff_start[16] = {0};
    if (start_date && mf_extract_ymd(start_date, eff_start)) {
        /* use explicit start_date */
    } else if (days > 0) {
        int clamped = days < 7 ? 7 : (days > 1095 ? 1095 : days);
        shift_ymd(eff_end, -(clamped - 1), eff_start);
    } else {
        char          earliest_tx[16] = {0};
        csilk_json_t* trades = portfolio_repo_get_asset_all_trades(pool, user_id, asset_id);
        if (trades && csilk_json_array_size(trades) > 0) {
            const char* td =
                csilk_json_get_string(csilk_json_array_get(trades, 0), "transaction_date");
            mf_extract_ymd(td, earliest_tx);
        }
        if (trades) {
            csilk_json_free(trades);
        }

        char min_bound[16];
        shift_ymd(eff_end, -1094, min_bound);
        if (earliest_tx[0]) {
            snprintf(eff_start,
                     sizeof(eff_start),
                     "%s",
                     strcmp(earliest_tx, min_bound) < 0 ? min_bound : earliest_tx);
        } else if (created_ymd[0]) {
            snprintf(eff_start,
                     sizeof(eff_start),
                     "%s",
                     strcmp(created_ymd, min_bound) < 0 ? min_bound : created_ymd);
        } else {
            shift_ymd(eff_end, -364, eff_start);
        }
    }

    if (strcmp(eff_start, eff_end) > 0) {
        snprintf(eff_start, sizeof(eff_start), "%s", eff_end);
    }

    char fetch_start[16];
    shift_ymd(eff_start, -14, fetch_start);

    if (out_symbol) {
        snprintf(out_symbol, 64, "%s", sym);
    }
    if (out_start) {
        snprintf(out_start, 16, "%s", eff_start);
    }
    if (out_end) {
        snprintf(out_end, 16, "%s", eff_end);
    }

    int  bars_fetched = 0;
    char prev_latest_date[16] = {0};
    portfolio_repo_get_asset_latest_price_date(pool, asset_id, prev_latest_date);
    char    latest_bar_date[16] = {0};
    price_t latest_bar_price = price_zero(asset_cur);
    if (sym[0] != '\0') {
        market_history_bar_t* bars = calloc(1200, sizeof(market_history_bar_t));
        if (!bars) {
            if (out_res) {
                out_res->code = 500;
                snprintf(out_res->message, sizeof(out_res->message), "内存不足");
            }
            return -1;
        }
        int cnt = 0;
        quote_engine_fetch_history(sym, qsrc, fetch_start, eff_end, bars, 1200, &cnt);

        if (sync_fx && !currency_equals(asset_cur, CURRENCY_CNY)) {
            exchange_rate_backfill_history((csilk_db_pool_t*)pool, asset_cur, fetch_start, eff_end);
        }

        if (cnt > 0) {
            db_tx_scope_t scope;
            if (db_tx_scope_begin((csilk_db_pool_t*)pool, "mf_market_backfill", &scope) != 0) {
                free(bars);
                if (out_res) {
                    out_res->code = 1004;
                    snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
                }
                return -1;
            }

            /* 追踪前一条已写入的有效价格，用于单日涨跌幅异常校验 */
            char    prev_bar_date[16] = {0};
            price_t prev_bar_price = price_zero(asset_cur);
            bool    has_prev_bar = false;

            for (int i = 0; i < cnt; i++) {
                if (bars[i].close_price <= 0.0 || strlen(bars[i].date) < 10) {
                    continue;
                }
                /* 校验：单日价格涨跌幅不能超过阈值，防止错误历史数据写入 */
                double cur_val = bars[i].close_price;
                if (has_prev_bar && strcmp(bars[i].date, prev_bar_date) >= 0) {
                    double prev_val = price_to_double(prev_bar_price);
                    if (prev_val > 0.0) {
                        double change = (cur_val - prev_val) / prev_val;
                        if (change < -MF_BACKFILL_PRICE_JUMP_MAX ||
                            change > MF_BACKFILL_PRICE_JUMP_MAX) {
                            if (!force_correct) {
                                continue; /* 普通回补：跳过异常跳变的价格点 */
                            }
                            /* 强制校正模式：不跳过，以行情源数据为准覆盖已有错误记录 */
                        }
                    }
                }
                currency_t bcur = currency_from_str(
                    bars[i].currency[0] ? bars[i].currency : currency_code(&asset_cur));
                price_t p_new = price_zero(asset_cur);
                price_t p_prev = price_zero(asset_cur);
                price_from_double(bars[i].close_price, 8, asset_cur, &p_new);
                if (bars[i].prev_close > 0.0) {
                    price_from_double(bars[i].prev_close, 8, asset_cur, &p_prev);
                }
                if (!currency_equals(bcur, asset_cur)) {
                    decimal_t d_bar = decimal_zero();
                    decimal_t d_ast = decimal_zero();
                    decimal_t factor, prod, rounded;
                    if (exchange_rate_get_historical_or_latest_dec(
                            (csilk_db_pool_t*)pool, bcur, bars[i].date, &d_bar) == 0 &&
                        exchange_rate_get_historical_or_latest_dec(
                            (csilk_db_pool_t*)pool, asset_cur, bars[i].date, &d_ast) == 0 &&
                        decimal_is_positive(d_bar) && decimal_is_positive(d_ast) &&
                        decimal_div(d_bar, d_ast, 8, ROUND_HALF_UP, &factor) == DECIMAL_OK) {
                        if (decimal_mul(p_new.unit_price, factor, &prod) == DECIMAL_OK &&
                            decimal_round(prod, 8, ROUND_HALF_UP, &rounded) == DECIMAL_OK) {
                            p_new.unit_price = rounded;
                        }
                        if (decimal_is_positive(p_prev.unit_price) &&
                            decimal_mul(p_prev.unit_price, factor, &prod) == DECIMAL_OK &&
                            decimal_round(prod, 8, ROUND_HALF_UP, &rounded) == DECIMAL_OK) {
                            p_prev.unit_price = rounded;
                        }
                    }
                }
                if (mf_market_repo_record_price_history_ex(pool,
                                                           asset_id,
                                                           bars[i].date,
                                                           p_new,
                                                           p_prev,
                                                           asset_cur,
                                                           false,
                                                           "history_backfill") == 0) {
                    bars_fetched++;
                    if (!latest_bar_date[0] || strncmp(bars[i].date, latest_bar_date, 10) >= 0) {
                        snprintf(latest_bar_date, sizeof(latest_bar_date), "%.10s", bars[i].date);
                        latest_bar_price = p_new;
                    }
                    /* 更新前一条有效价格，用于后续涨跌幅异常校验 */
                    snprintf(prev_bar_date, sizeof(prev_bar_date), "%.10s", bars[i].date);
                    prev_bar_price = p_new;
                    has_prev_bar = true;
                }
            }

            if (db_tx_scope_commit((csilk_db_pool_t*)pool, &scope) != 0) {
                db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
                free(bars);
                if (out_res) {
                    out_res->code = 1004;
                    snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
                }
                return -1;
            }
        }
        free(bars);
    }

    if (latest_bar_date[0] && decimal_is_positive(latest_bar_price.unit_price) &&
        (prev_latest_date[0] == '\0' || strcmp(latest_bar_date, prev_latest_date) > 0 ||
         !decimal_is_positive(p_old.unit_price))) {
        db_tx_scope_t nv_scope;
        if (db_tx_scope_begin((csilk_db_pool_t*)pool, "mf_backfill_align_nv", &nv_scope) == 0) {
            if (mf_market_repo_update_asset_quote(pool, user_id, asset_id, latest_bar_price) == 0 &&
                quantity_is_positive(asset_qty)) {
                money_t delta;
                mf_market_rule_calc_sync_delta(
                    p_old, latest_bar_price, asset_qty, asset_cur, &delta);
                if (!money_is_zero(delta)) {
                    balance_apply_delta_m((csilk_db_pool_t*)pool,
                                          asset_id,
                                          user_id,
                                          delta,
                                          "asset_market_sync",
                                          asset_id,
                                          "Historical backfill NAV sync");
                }
            }
            if (db_tx_scope_commit((csilk_db_pool_t*)pool, &nv_scope) != 0) {
                db_tx_scope_rollback((csilk_db_pool_t*)pool, &nv_scope);
            }
        }
    }

    int days_rebuilt = 0;
    if (portfolio_usecase_rebuild_asset_daily_pnl(
            pool, user_id, asset_id, eff_start, &days_rebuilt) != 0) {
        if (out_res) {
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "重算历史每日盈亏失败");
        }
        return -1;
    }

    if (out_bars_fetched) {
        *out_bars_fetched = bars_fetched;
    }
    if (out_days_rebuilt) {
        *out_days_rebuilt = days_rebuilt;
    }
    return 0;
}

/* 强制校正已有历史价格数据：忽略涨跌幅异常限制，以行情源数据覆盖已有错误记录 */
int
market_usecase_correct_price_history(void*                    pool,
                                     int64_t                  user_id,
                                     int64_t                  asset_id,
                                     const char*              start_date,
                                     const char*              end_date,
                                     csilk_json_t**           out_data,
                                     market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    /* days = 0 表示使用 start_date/end_date 范围；force_correct = true 强制覆盖已有错误数据 */
    int  bars_fetched = 0;
    int  days_rebuilt = 0;
    char sym[64] = {0};
    char eff_start[16] = {0};
    char eff_end[16] = {0};
    if (mf_price_validation_backfill_asset(pool,
                                           user_id,
                                           asset_id,
                                           start_date,
                                           end_date,
                                           0,
                                           true,
                                           true,
                                           &bars_fetched,
                                           &days_rebuilt,
                                           sym,
                                           eff_start,
                                           eff_end,
                                           out_res) != 0) {
        return -1;
    }

    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_number(obj, "asset_id", (double)asset_id);
    csilk_json_add_string(obj, "symbol", sym);
    csilk_json_add_string(obj, "start_date", eff_start);
    csilk_json_add_string(obj, "end_date", eff_end);
    csilk_json_add_number(obj, "bars_fetched", bars_fetched);
    csilk_json_add_number(obj, "days_rebuilt", days_rebuilt);
    *out_data = obj;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
