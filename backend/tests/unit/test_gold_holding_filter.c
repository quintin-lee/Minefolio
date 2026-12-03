/**
 * @file test_gold_holding_filter.c
 * @brief 黄金持仓盈亏过滤测试：验证基金/股票/黄金被准确纳入，现金/负债被排除
 */

#include "application/portfolio/usecases.h"
#include "application/auth/usecases.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/**
 * @brief 黄金无独立 asset_type：通过 quote_source=commodity_cn/gold_cn 或
 *        symbol=AU99 / AUTD / 118. / SGE. 前缀识别；现金/负债类账户即便带行情标识也不得纳入。
 *        同时验证黄金标的的 NAV 历史可被盈亏计算读取（当日盈亏基准）。
 */
static void
test_gold_holding_pnl_filter(void)
{
    const char* test_db = "/tmp/test_mf_gold_holding_filter.db";
    unlink(test_db);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", test_db);
    snprintf(wal, sizeof(wal), "%s-wal", test_db);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", test_db);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_gold_filter_32b!!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    int64_t user_id = 0;
    assert(mf_auth_repo_create(pool, "gold_filter_u", "hash_gf_123", &user_id) == 0 && user_id > 0);
    char uid[32];
    snprintf(uid, sizeof(uid), "%lld", (long long)user_id);

    csilk_json_t* lr = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) "
        "VALUES (?, 'Gold Filter Ledger', 'CNY', 1) RETURNING id",
        (const char*[]){uid, NULL});
    assert(lr && csilk_json_array_size(lr) == 1);
    int64_t ledger_id = db_get_int(csilk_json_array_get(lr, 0), "id");
    csilk_json_free(lr);
    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    /* 四类分类：基金、上金所黄金(other_asset)、现金、贷款 */
    struct {
        const char* name;
        const char* asset_type;
    } cats[] = {
        {"Funds", "fund"},
        {"Gold", "other_asset"},
        {"Cash", "cash"},
        {"Loans", "loan"},
    };
    char cat_strs[4][32];
    for (int i = 0; i < 4; i++) {
        csilk_json_t* cr = csilk_db_query_param_json(
            pool,
            "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
            "VALUES (?, ?, 'asset', ?, 'CNY', ?) RETURNING id",
            (const char*[]){uid, cats[i].name, cats[i].asset_type, lid_str, NULL});
        assert(cr && csilk_json_array_size(cr) == 1);
        snprintf(cat_strs[i], sizeof(cat_strs[i]), "%lld",
                 (long long)db_get_int(csilk_json_array_get(cr, 0), "id"));
        csilk_json_free(cr);
    }

    /* 基金持仓（资产类型天然纳入） */
    csilk_json_t* ar = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, '测试基金', 'CNY', '110011', 'fund_cn', 10.0, 1.0, 10.0, 10.0) RETURNING id",
        (const char*[]){uid, lid_str, cat_strs[0], NULL});
    assert(ar && csilk_json_array_size(ar) == 1);
    csilk_json_free(ar);

    /* 黄金持仓：asset_type=other_asset，但 quote_source=commodity_cn + symbol=AU9999 应被纳入 */
    ar = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, '黄金9999', 'CNY', 'AU9999', 'commodity_cn', 5.0, 600.0, 3000.0, 3000.0) RETURNING id",
        (const char*[]){uid, lid_str, cat_strs[1], NULL});
    assert(ar && csilk_json_array_size(ar) == 1);
    csilk_json_free(ar);

    /* 仅凭 symbol 识别的黄金（quote_source 为空）也应被纳入 */
    ar = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, '黄金T+D', 'CNY', 'AUTD', '', 2.0, 550.0, 1100.0, 1100.0) RETURNING id",
        (const char*[]){uid, lid_str, cat_strs[1], NULL});
    assert(ar && csilk_json_array_size(ar) == 1);
    csilk_json_free(ar);

    /* 现金账户带黄金类 symbol 也不得被误纳入 */
    ar = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, '现金理财', 'CNY', 'AU9999', 'commodity_cn', 1.0, 1.0, 1.0, 1.0) RETURNING id",
        (const char*[]){uid, lid_str, cat_strs[2], NULL});
    assert(ar && csilk_json_array_size(ar) == 1);
    csilk_json_free(ar);

    /* 贷款账户带黄金类 symbol 也不得被误纳入 */
    ar = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, '黄金贷', 'CNY', 'AU9999', 'commodity_cn', 1.0, 1.0, 1.0, 1.0) RETURNING id",
        (const char*[]){uid, lid_str, cat_strs[3], NULL});
    assert(ar && csilk_json_array_size(ar) == 1);
    csilk_json_free(ar);

    /* 为黄金标的写入当日净值历史（含 prev_price），验证 NAV 过滤同样纳入黄金并计入当日盈亏 */
    time_t    now_t = time(NULL);
    struct tm tm_now;
    localtime_r(&now_t, &tm_now);
    char today_str[16];
    strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);
    csilk_json_t* ins = csilk_db_query_param_json(
        pool,
        "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, is_estimated, price_source) "
        "SELECT id, ?, 600.0, 590.0, 0, 'commodity_cn' FROM assets "
        "WHERE user_id=? AND name='黄金9999'",
        (const char*[]){today_str, uid, NULL});
    if (ins) {
        csilk_json_free(ins);
    }

    query_portfolio_cmd_t pcmd = {
        .user_id = user_id, .ledger_id = ledger_id, .base_currency = "CNY"};
    csilk_json_t*              h_resp = NULL;
    portfolio_usecase_result_t pres = {0};
    assert(portfolio_usecase_get_holdings(pool, &pcmd, &h_resp, &pres) == 0);

    /* 应恰好返回 3 个投资标的：基金 + 两只黄金；现金与贷款被排除 */
    const csilk_json_t* holdings = csilk_json_get(h_resp, "holdings");
    assert(holdings && csilk_json_array_size(holdings) == 3);

    int gold_by_source = 0, gold_by_symbol = 0, fund_cnt = 0;
    for (size_t i = 0; i < csilk_json_array_size(holdings); i++) {
        const csilk_json_t* h = csilk_json_array_get(holdings, i);
        const char*         name = csilk_json_get_string(h, "name");
        const char*         sym = csilk_json_get_string(h, "symbol");
        if (name && strcmp(name, "黄金9999") == 0) {
            gold_by_source = 1;
            assert(sym && strcmp(sym, "AU9999") == 0);
            /* 当日净值 600、前值 590、份额 5 -> 当日盈亏 = (600-590)*5 = 50 */
            assert(csilk_json_get_bool(h, "has_daily_pnl") == true);
            assert(fabs(db_get_num(h, "daily_pnl") - 50.0) < 1e-2);
        } else if (name && strcmp(name, "黄金T+D") == 0) {
            gold_by_symbol = 1;
            assert(sym && strcmp(sym, "AUTD") == 0);
        } else if (name && strcmp(name, "测试基金") == 0) {
            fund_cnt = 1;
        } else {
            assert(0 && "现金/负债账户不应出现在持仓盈亏列表中");
        }
    }
    assert(gold_by_source == 1 && gold_by_symbol == 1 && fund_cnt == 1);
    csilk_json_free(h_resp);

    csilk_db_pool_free(pool);
    unlink(test_db);
    unlink(shm);
    unlink(wal);
}

int
main(void)
{
    test_gold_holding_pnl_filter();
    printf("PASS: test_gold_holding_filter\n");
    return 0;
}
