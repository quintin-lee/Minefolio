#include "application/account/usecases.h"
#include "application/market/price_validation.h"
#include "application/market/usecases.h"
#include "application/portfolio/usecases.h"
#include "domain/market/entity.h"
#include "domain/market/repository.h"
#include "domain/market/rules.h"
#include "services/market/quote_engine.h"
#include "services/market/exchange_rate_service.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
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

/* 可清理的自动来源；必须与 market_repo_impl.c 的 MF_CORRECTABLE_PRICE_SOURCES 保持一致 */
static bool
mf_price_source_is_auto(const char* source)
{
    return source &&
           (strcmp(source, "history_backfill") == 0 || strcmp(source, "quote") == 0 ||
            strcmp(source, "quote_prev") == 0);
}

/* 内部：按 force_correct 策略回补单资产历史价格并重算 daily_pnl */
int
mf_price_validation_backfill_asset(csilk_db_pool_t*                          pool,
                                   int64_t                        user_id,
                                   int64_t                        asset_id,
                                   const mf_price_backfill_opts_t* opts,
                                   mf_price_backfill_result_t*     out,
                                   market_usecase_result_t*        out_res)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    const char* start_date = opts ? opts->start_date : NULL;
    const char* end_date = opts ? opts->end_date : NULL;
    int         days = opts ? opts->days : 0;
    bool        sync_fx = opts ? opts->sync_fx : false;
    bool        force_correct = opts ? opts->force_correct : false;
    char*       out_symbol = out ? out->symbol : NULL;
    char*       out_start = out ? out->start : NULL;
    char*       out_end = out ? out->end : NULL;
    int         stale_removed_total = 0;
    int         stale_preserved_total = 0;
    int         prev_realigned_total = 0;

    if (!pool || user_id <= 0 || asset_id <= 0) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        }
        return -1;
    }

    int64_t alid = 0, aaid = 0;
    asset_get_ledger_and_account(pool, asset_id, &alid, &aaid);
    if (aaid > 0 || alid > 0) {
        if (account_usecase_check_permission(
                pool, alid, user_id, aaid, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
            if (out_res) {
                out_res->code = 1004;
                snprintf(
                    out_res->message, sizeof(out_res->message), "Forbidden: 无权修改该资产行情数据");
            }
            return -1;
        }
    }

    csilk_json_t* asset_rows = asset_get_raw(pool, user_id, asset_id);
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

    if (force_correct && !sym[0]) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "资产未配置行情代码，无法校正历史价格");
        }
        return -1;
    }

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

        /* 强制校正：默认起点取最早已有价格记录，确保历史错误数据不被遗漏。
           受 1200 根 K 线抓取容量约束，仍向后留出安全边界。 */
        if (force_correct) {
            csilk_json_t* dates = mf_market_repo_price_history_range(
                pool, user_id, asset_id, "1970-01-01", eff_end);
            if (dates && csilk_json_array_size(dates) > 0) {
                const char* pd = csilk_json_get_string(csilk_json_array_get(dates, 0), "price_date");
                char        px_day[16] = {0};
                if (pd && mf_extract_ymd(pd, px_day) &&
                    (!earliest_tx[0] || strcmp(px_day, earliest_tx) < 0)) {
                    snprintf(earliest_tx, sizeof(earliest_tx), "%s", px_day);
                }
            }
            if (dates) {
                csilk_json_free(dates);
            }
        }

        char min_bound[16];
        shift_ymd(eff_end, force_correct ? -1190 : -1094, min_bound);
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
            exchange_rate_backfill_history(pool, asset_cur, fetch_start, eff_end);
        }

        if (cnt > 0) {
            db_tx_scope_t scope;
            if (db_tx_scope_begin(pool, "mf_market_backfill", &scope) != 0) {
                free(bars);
                if (out_res) {
                    out_res->code = 1004;
                    snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
                }
                return -1;
            }

            /* 涨跌幅基准使用行情源原始报价，且只跟随已写入的点推进。
               单次跳变先挂起，待下一根仍处于新量级才确认新基准：
               既避免一次合理跳变导致后续全部跳过，也避免持续错误量级被静默接受。 */
            char   prev_src_date[16] = {0};
            double prev_src_price = 0.0;
            bool   has_prev_src = false;
            bool   pending_jump = false;
            double pending_price = 0.0;

            /* 强制校正：记录本次实际写入的日期，用于识别并清理源端不存在的残留错误记录。 */
            char (*kept_dates)[16] = NULL;
            int   kept_count = 0;
            int   stale_removed = 0;
            int   stale_preserved = 0;
            int   prev_realigned = 0;
            if (force_correct) {
                kept_dates = calloc(1200, 16);
                if (!kept_dates) {
                    db_tx_scope_rollback(pool, &scope);
                    free(bars);
                    if (out_res) {
                        out_res->code = 500;
                        snprintf(out_res->message, sizeof(out_res->message), "内存不足");
                    }
                    return -1;
                }
            }

            for (int i = 0; i < cnt; i++) {
                if (bars[i].close_price <= 0.0 || strlen(bars[i].date) < 10) {
                    continue;
                }
                /* 校验：单日价格涨跌幅不能超过阈值，防止错误历史数据写入。
                   强制校正模式忽略该限制，始终以行情源数据覆盖。 */
                double cur_val = bars[i].close_price;
                bool   jump = false;
                if (!force_correct && has_prev_src &&
                    strcmp(bars[i].date, prev_src_date) >= 0 && prev_src_price > 0.0) {
                    double change = (cur_val - prev_src_price) / prev_src_price;
                    if (change < -MF_BACKFILL_PRICE_JUMP_MAX ||
                        change > MF_BACKFILL_PRICE_JUMP_MAX) {
                        if (pending_jump && pending_price > 0.0) {
                            double confirm = (cur_val - pending_price) / pending_price;
                            if (confirm >= -MF_BACKFILL_PRICE_JUMP_MAX &&
                                confirm <= MF_BACKFILL_PRICE_JUMP_MAX) {
                                /* 连续两根同量级：确认新基准并写入当前点 */
                                pending_jump = false;
                                pending_price = 0.0;
                            } else {
                                jump = true; /* 量级再次漂移，继续挂起 */
                                pending_price = cur_val;
                            }
                        } else {
                            /* 首根跳变：跳过且不推进基准 */
                            jump = true;
                            pending_jump = true;
                            pending_price = cur_val;
                        }
                    } else {
                        pending_jump = false; /* 价格回到原量级，异常点被跳过 */
                        pending_price = 0.0;
                    }
                }
                if (jump) {
                    continue;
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
                    bool      fx_ok = false;
                    if (exchange_rate_get_historical_or_latest_dec(
                            pool, bcur, bars[i].date, &d_bar) == 0 &&
                        exchange_rate_get_historical_or_latest_dec(
                            pool, asset_cur, bars[i].date, &d_ast) == 0 &&
                        decimal_is_positive(d_bar) && decimal_is_positive(d_ast) &&
                        decimal_div(d_bar, d_ast, 8, ROUND_HALF_UP, &factor) == DECIMAL_OK &&
                        decimal_mul(p_new.unit_price, factor, &prod) == DECIMAL_OK &&
                        decimal_round(prod, 8, ROUND_HALF_UP, &rounded) == DECIMAL_OK) {
                        p_new.unit_price = rounded;
                        fx_ok = true;
                        if (decimal_is_positive(p_prev.unit_price) &&
                            decimal_mul(p_prev.unit_price, factor, &prod) == DECIMAL_OK &&
                            decimal_round(prod, 8, ROUND_HALF_UP, &rounded) == DECIMAL_OK) {
                            p_prev.unit_price = rounded;
                        }
                    }
                    if (!fx_ok) {
                        CSILK_LOG_W("price_validation: skip bar %s for asset %lld (FX %s->%s "
                                    "unavailable)",
                                    bars[i].date,
                                    (long long)asset_id,
                                    currency_code(&bcur),
                                    currency_code(&asset_cur));
                        continue;
                    }
                }
                int write_rc = force_correct
                                   ? mf_market_repo_correct_price_history(pool,
                                                                          asset_id,
                                                                          bars[i].date,
                                                                          p_new,
                                                                          p_prev,
                                                                          asset_cur,
                                                                          "history_backfill")
                                   : mf_market_repo_record_price_history_ex(pool,
                                                                            asset_id,
                                                                            bars[i].date,
                                                                            p_new,
                                                                            p_prev,
                                                                            asset_cur,
                                                                            false,
                                                                            "history_backfill");
                if (write_rc == 0) {
                    bars_fetched++;
                    /* 只有成功写入的点才推进涨跌幅基准 */
                    snprintf(prev_src_date, sizeof(prev_src_date), "%.10s", bars[i].date);
                    prev_src_price = cur_val;
                    has_prev_src = true;
                    if (kept_dates && kept_count < 1200) {
                        snprintf(kept_dates[kept_count++], 16, "%.10s", bars[i].date);
                    }
                    if (!latest_bar_date[0] || strncmp(bars[i].date, latest_bar_date, 10) >= 0) {
                        snprintf(latest_bar_date, sizeof(latest_bar_date), "%.10s", bars[i].date);
                        latest_bar_price = p_new;
                    }
                }
            }

            if (force_correct && kept_count > 0) {
                /* 源端不存在的自动来源记录属于错误/脏数据，在校正区间内清除；
                   initial/manual/未知来源保留并计入 stale_preserved。
                   若本次没有任何成功写入，则不清理，避免误删全部已有记录。 */
                csilk_json_t* stored = mf_market_repo_price_history_range(
                    pool, user_id, asset_id, eff_start, eff_end);
                if (stored) {
                    size_t n = csilk_json_array_size(stored);
                    for (size_t k = 0; k < n; k++) {
                        const csilk_json_t* row = csilk_json_array_get(stored, k);
                        const char*         pd = csilk_json_get_string(row, "price_date");
                        if (!pd) {
                            continue;
                        }
                        char day[16] = {0};
                        mf_extract_ymd(pd, day);
                        bool keep = false;
                        for (int j = 0; j < kept_count; j++) {
                            if (strcmp(kept_dates[j], day) == 0) {
                                keep = true;
                                break;
                            }
                        }
                        if (keep) {
                            continue;
                        }
                        const char* psrc = csilk_json_get_string(row, "price_source");
                        if (mf_price_source_is_auto(psrc)) {
                            if (mf_market_repo_delete_price_history_at(
                                    pool, user_id, asset_id, pd) == 0) {
                                stale_removed++;
                            }
                        } else {
                            stale_preserved++;
                        }
                    }

                    /* 人工修订价可能不同于行情源，行情源的 prev_close 链不再适用；
                       将人工记录次日的 prev_price 重设为上一根实际存储价。 */
                    for (size_t k = 0; k + 1 < n; k++) {
                        const csilk_json_t* row = csilk_json_array_get(stored, k);
                        const char*         psrc = csilk_json_get_string(row, "price_source");
                        if (!psrc || strcmp(psrc, "manual") != 0) {
                            continue;
                        }
                        const csilk_json_t* next = csilk_json_array_get(stored, k + 1);
                        const char* next_psrc = csilk_json_get_string(next, "price_source");
                        if (next_psrc && strcmp(next_psrc, "manual") == 0) {
                            continue;
                        }
                        const char* next_pd = csilk_json_get_string(next, "price_date");
                        price_t     manual_px = db_get_price(row, "price", asset_cur);
                        if (next_pd && decimal_is_positive(manual_px.unit_price) &&
                            mf_market_repo_update_price_history_prev(
                                pool,
                                user_id,
                                asset_id,
                                next_pd,
                                manual_px) == 0) {
                            prev_realigned++;
                        }
                    }
                    csilk_json_free(stored);
                }
            }
            if (force_correct) {
                free(kept_dates);
                stale_removed_total = stale_removed;
                stale_preserved_total = stale_preserved;
                prev_realigned_total = prev_realigned;
            }

            if (db_tx_scope_commit(pool, &scope) != 0) {
                db_tx_scope_rollback(pool, &scope);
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

    /* 强制校正若覆盖的就是当前最新日期，也要同步资产净值，避免
       net_value/current_value 仍保留旧错误值。 */
    int latest_cmp = prev_latest_date[0] ? strcmp(latest_bar_date, prev_latest_date) : 1;
    if (latest_bar_date[0] && decimal_is_positive(latest_bar_price.unit_price) &&
        (latest_cmp > 0 || (force_correct && latest_cmp == 0) ||
         !decimal_is_positive(p_old.unit_price))) {
        db_tx_scope_t nv_scope;
        if (db_tx_scope_begin(pool, "mf_backfill_align_nv", &nv_scope) != 0) {
            if (out_res) {
                out_res->code = 500;
                snprintf(out_res->message, sizeof(out_res->message), "开启净值同步事务失败");
            }
            return -1;
        }
        bool nv_ok =
            (mf_market_repo_update_asset_quote(pool, user_id, asset_id, latest_bar_price) == 0);
        if (nv_ok && quantity_is_positive(asset_qty)) {
            money_t delta;
            mf_market_rule_calc_sync_delta(p_old, latest_bar_price, asset_qty, asset_cur, &delta);
            if (!money_is_zero(delta)) {
                nv_ok = (balance_apply_delta_m(pool,
                                               asset_id,
                                               user_id,
                                               delta,
                                               "asset_market_sync",
                                               asset_id,
                                               "Historical backfill NAV sync") == 0);
            }
        }
        if (nv_ok) {
            nv_ok = (ledger_snapshot_invalidate_from(pool, user_id, asset_id, latest_bar_date) == 0);
        }
        if (!nv_ok || db_tx_scope_commit(pool, &nv_scope) != 0) {
            db_tx_scope_rollback(pool, &nv_scope);
            if (out_res) {
                out_res->code = 500;
                snprintf(out_res->message, sizeof(out_res->message), "同步资产净值或失效快照失败");
            }
            return -1;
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

    if (out) {
        out->bars_fetched = bars_fetched;
        out->days_rebuilt = days_rebuilt;
        out->stale_removed = stale_removed_total;
        out->stale_preserved = stale_preserved_total;
        out->prev_realigned = prev_realigned_total;
    }
    return 0;
}

/* 强制校正已有历史价格数据：忽略涨跌幅异常限制，以行情源数据覆盖已有错误记录 */
int
market_usecase_correct_price_history(csilk_db_pool_t*                    pool,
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
    mf_price_backfill_opts_t   opts = {
           .start_date = start_date, .end_date = end_date, .sync_fx = true, .force_correct = true};
    mf_price_backfill_result_t result = {0};
    if (mf_price_validation_backfill_asset(pool, user_id, asset_id, &opts, &result, out_res) != 0) {
        return -1;
    }

    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_number(obj, "asset_id", (double)asset_id);
    csilk_json_add_string(obj, "symbol", result.symbol);
    csilk_json_add_string(obj, "start_date", result.start);
    csilk_json_add_string(obj, "end_date", result.end);
    csilk_json_add_number(obj, "bars_fetched", result.bars_fetched);
    csilk_json_add_number(obj, "days_rebuilt", result.days_rebuilt);
    csilk_json_add_number(obj, "stale_removed", result.stale_removed);
    csilk_json_add_number(obj, "stale_preserved", result.stale_preserved);
    csilk_json_add_number(obj, "prev_realigned", result.prev_realigned);
    *out_data = obj;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
