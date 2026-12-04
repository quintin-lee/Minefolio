#include "application/asset/usecases.h"
#include "application/market/price_validation.h"
#include "application/market/usecases.h"
#include "application/portfolio/usecases.h"
#include "application/transaction/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "csilk/csilk.h"

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    csilk_db_pool_t* pool;
    int64_t          uid;
    int64_t          lid;
    int64_t          cid;
    int64_t          aid;
} fixture_t;

static void
fixture_init(fixture_t* f, const char* db_path, const char* symbol)
{
    char shm[256], wal[256];
    unlink(db_path);
    snprintf(shm, sizeof(shm), "%s-shm", db_path);
    snprintf(wal, sizeof(wal), "%s-wal", db_path);
    unlink(shm);
    unlink(wal);

    setenv("MINEFOLIO_MARKET_MOCK", "1", 1);
    setenv("MINEFOLIO_MARKET_MOCK_CURRENCY", "CNY", 1);
    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", db_path);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_price_correct_32b!!");

    f->pool = NULL;
    assert(db_init(&f->pool) == 0 && f->pool != NULL);
    assert(db_run_migrations(f->pool) == 0);

    assert(mf_auth_repo_create(f->pool, "price_correct_user", "hash_pc_123", &f->uid) == 0);
    assert(f->uid > 0);

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)f->uid);
    csilk_json_t* lr = csilk_db_query_param_json(
        f->pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) "
        "VALUES (?, 'Correct Ledger', 'CNY', 1) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(lr && csilk_json_array_size(lr) == 1);
    f->lid = db_get_int(csilk_json_array_get(lr, 0), "id");
    csilk_json_free(lr);

    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)f->lid);
    csilk_json_t* cr = csilk_db_query_param_json(
        f->pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Funds', 'asset', 'fund', 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    assert(cr && csilk_json_array_size(cr) == 1);
    f->cid = db_get_int(csilk_json_array_get(cr, 0), "id");
    csilk_json_free(cr);

    char cid_str[32];
    snprintf(cid_str, sizeof(cid_str), "%lld", (long long)f->cid);
    csilk_json_t* ar = csilk_db_query_param_json(
        f->pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, 'Correct Fund', 'CNY', ?, 'fund_cn', 0.0, 10.0, 0.0, 0.0) "
        "RETURNING id",
        (const char*[]){uid_str, lid_str, cid_str, symbol, NULL});
    assert(ar && csilk_json_array_size(ar) == 1);
    f->aid = db_get_int(csilk_json_array_get(ar, 0), "id");
    csilk_json_free(ar);
}

static void
fixture_buy(fixture_t* f)
{
    create_tx_cmd_t cmd = {.user_id = f->uid,
                           .ledger_id = f->lid,
                           .asset_id = f->aid,
                           .type = "buy",
                           .amount_str = "1000.00",
                           .price_str = "10.0",
                           .quantity_str = "100.0",
                           .fee_str = "0.00",
                           .currency = "CNY",
                           .date = "2026-03-01"};
    tx_usecase_result_t res = {0};
    assert(tx_usecase_create(f->pool, &cmd, &res) == 0 && res.created_id > 0);
}

static void
seed_price(fixture_t* f, const char* date, const char* price, const char* source)
{
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)f->aid);
    assert(csilk_db_exec_param(
               f->pool,
               "INSERT INTO asset_price_history "
               "(asset_id, price_date, price, currency, prev_price, is_estimated, price_source) "
               "VALUES (?, ?, ?, 'CNY', 0, 0, ?) "
               "ON CONFLICT(asset_id, price_date) DO UPDATE SET price = EXCLUDED.price, "
               "price_source = EXCLUDED.price_source",
               (const char*[]){aid_str, date, price, source, NULL}) == 0);
}

static bool
read_price(fixture_t* f, const char* date, double* out, char* source, size_t src_cap)
{
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)f->aid);
    csilk_json_t* rows = csilk_db_query_param_json(
        f->pool,
        "SELECT CAST(price AS TEXT) AS price, COALESCE(price_source, '') AS price_source "
        "FROM asset_price_history WHERE asset_id = ? AND CAST(price_date AS TEXT) = ?",
        (const char*[]){aid_str, date, NULL});
    bool found = rows && csilk_json_array_size(rows) > 0;
    if (found) {
        const csilk_json_t* row = csilk_json_array_get(rows, 0);
        *out = db_get_num(row, "price");
        const char* src = csilk_json_get_string(row, "price_source");
        snprintf(source, src_cap, "%s", src ? src : "");
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return found;
}

static bool
read_prev_price(fixture_t* f, const char* date, double* out)
{
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)f->aid);
    csilk_json_t* rows = csilk_db_query_param_json(
        f->pool,
        "SELECT CAST(prev_price AS TEXT) AS prev_price FROM asset_price_history "
        "WHERE asset_id = ? AND CAST(price_date AS TEXT) = ?",
        (const char*[]){aid_str, date, NULL});
    bool found = rows && csilk_json_array_size(rows) > 0;
    if (found) {
        *out = db_get_num(csilk_json_array_get(rows, 0), "prev_price");
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return found;
}

static double
asset_net_value(fixture_t* f)
{
    csilk_json_t* rows = asset_get_raw(f->pool, f->uid, f->aid);
    assert(rows && csilk_json_array_size(rows) == 1);
    double v = db_get_num(csilk_json_array_get(rows, 0), "net_value");
    csilk_json_free(rows);
    return v;
}

static void
fixture_free(fixture_t* f, const char* db_path)
{
    char shm[256], wal[256];
    csilk_db_pool_free(f->pool);
    snprintf(shm, sizeof(shm), "%s-shm", db_path);
    snprintf(wal, sizeof(wal), "%s-wal", db_path);
    unlink(db_path);
    unlink(shm);
    unlink(wal);
    unsetenv("MINEFOLIO_MARKET_MOCK_HISTORY");
    unsetenv("MINEFOLIO_MARKET_MOCK_CURRENCY");
    unsetenv("MINEFOLIO_MARKET_MOCK");
}

/* 强制校正应覆盖错误记录（含被涨跌幅规则拦下的跳变点），同步最新净值，并重算 daily_pnl */
static void
test_force_correct_overwrites_and_rebuilds(void)
{
    const char* db = "/tmp/test_mf_price_correct_main.db";
    fixture_t   f;
    fixture_init(&f, db, "CORR");
    fixture_buy(&f);

    seed_price(&f, "2026-03-01", "10", "initial");
    seed_price(&f, "2026-03-02", "10", "history_backfill");
    seed_price(&f, "2026-03-03", "10", "history_backfill");
    seed_price(&f, "2026-03-04", "10", "history_backfill");

    /* 02 日相对 01 日 +100%，普通回补会被涨跌幅规则跳过 */
    setenv("MINEFOLIO_MARKET_MOCK_HISTORY",
           "2026-03-01:10,2026-03-02:20,2026-03-03:21,2026-03-04:21.5",
           1);

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    assert(market_usecase_correct_price_history(
               f.pool, f.uid, f.aid, "2026-03-01", "2026-03-04", &data, &res) == 0);
    assert(res.code == 0);
    assert(data != NULL);
    assert(db_get_int(data, "bars_fetched") == 4);
    assert(db_get_int(data, "days_rebuilt") == 4);
    assert(db_get_int(data, "stale_removed") == 0);
    assert(db_get_int(data, "stale_preserved") == 0);

    double px = 0.0;
    char   src[32] = {0};
    assert(read_price(&f, "2026-03-02", &px, src, sizeof(src)) && fabs(px - 20.0) < 1e-6);
    assert(strcmp(src, "history_backfill") == 0);
    assert(read_price(&f, "2026-03-04", &px, src, sizeof(src)) && fabs(px - 21.5) < 1e-6);

    /* 最新日期被校正后，资产净值必须同步为最新行情价 */
    assert(fabs(asset_net_value(&f) - 21.5) < 1e-6);

    /* daily_pnl 必须使用校正后的净值：03-02 由 10 -> 20，100 股盈利 1000 */
    query_daily_pnl_cmd_t dcmd = {.user_id = f.uid,
                                  .ledger_id = f.lid,
                                  .asset_id = f.aid,
                                  .month = "2026-03",
                                  .base_currency = "CNY"};
    csilk_json_t*              dresp = NULL;
    portfolio_usecase_result_t pres = {0};
    assert(portfolio_usecase_get_daily_pnl_history(f.pool, &dcmd, &dresp, &pres) == 0);
    const csilk_json_t* days = csilk_json_get(dresp, "days");
    assert(days && csilk_json_array_size(days) == 4);
    bool hit = false;
    for (size_t i = 0; i < csilk_json_array_size(days); i++) {
        const csilk_json_t* d = csilk_json_array_get(days, i);
        if (strcmp(csilk_json_get_string(d, "date"), "2026-03-02") == 0) {
            hit = true;
            const csilk_json_t* item = csilk_json_array_get(csilk_json_get(d, "items"), 0);
            assert(fabs(db_get_num(item, "net_value") - 20.0) < 1e-6);
            assert(fabs(db_get_num(item, "daily_pnl") - 1000.0) < 1e-2);
        }
    }
    assert(hit);

    csilk_json_free(dresp);
    csilk_json_free(data);
    fixture_free(&f, db);
    printf("PASS: test_force_correct_overwrites_and_rebuilds\n");
}

/* 残留脏数据（源端无对应 K 线）应被清除，人工修订（price_source='manual'）应保留 */
static void
test_force_correct_removes_stale_and_keeps_manual(void)
{
    const char* db = "/tmp/test_mf_price_correct_stale.db";
    fixture_t   f;
    fixture_init(&f, db, "CORR2");
    fixture_buy(&f);

    seed_price(&f, "2026-03-01", "77", "manual");
    seed_price(&f, "2026-03-02", "10", "history_backfill");
    seed_price(&f, "2026-03-03", "999", "history_backfill"); /* 自动来源，源端无此日期 */
    seed_price(&f, "2026-03-04", "10", "history_backfill");
    seed_price(&f, "2026-03-05", "13", "initial"); /* 用户录入，必须保留 */

    setenv("MINEFOLIO_MARKET_MOCK_HISTORY",
           "2026-03-01:10,2026-03-02:11,2026-03-04:12",
           1);

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    assert(market_usecase_correct_price_history(
               f.pool, f.uid, f.aid, "2026-03-01", "2026-03-05", &data, &res) == 0);
    assert(res.code == 0);
    assert(db_get_int(data, "stale_removed") == 1);
    assert(db_get_int(data, "stale_preserved") == 1);
    assert(db_get_int(data, "prev_realigned") == 1);

    double px = 0.0;
    char   src[32] = {0};
    assert(read_price(&f, "2026-03-01", &px, src, sizeof(src)) && fabs(px - 77.0) < 1e-6);
    assert(strcmp(src, "manual") == 0);
    assert(read_price(&f, "2026-03-02", &px, src, sizeof(src)) && fabs(px - 11.0) < 1e-6);
    assert(read_price(&f, "2026-03-04", &px, src, sizeof(src)) && fabs(px - 12.0) < 1e-6);
    assert(!read_price(&f, "2026-03-03", &px, src, sizeof(src)));
    assert(read_price(&f, "2026-03-05", &px, src, sizeof(src)) && fabs(px - 13.0) < 1e-6);
    assert(strcmp(src, "initial") == 0);

    /* 人工价 77 不同于行情源 10，次日 prev_price 必须重设为 77 */
    double prev = 0.0;
    assert(read_prev_price(&f, "2026-03-02", &prev) && fabs(prev - 77.0) < 1e-6);

    /* 被清理日期对应的 daily_pnl 行也应消失 */
    query_daily_pnl_cmd_t dcmd = {.user_id = f.uid,
                                  .ledger_id = f.lid,
                                  .asset_id = f.aid,
                                  .month = "2026-03",
                                  .base_currency = "CNY"};
    csilk_json_t*              dresp = NULL;
    portfolio_usecase_result_t pres = {0};
    assert(portfolio_usecase_get_daily_pnl_history(f.pool, &dcmd, &dresp, &pres) == 0);
    const csilk_json_t* days = csilk_json_get(dresp, "days");
    for (size_t i = 0; i < csilk_json_array_size(days); i++) {
        assert(strcmp(csilk_json_get_string(csilk_json_array_get(days, i), "date"),
                      "2026-03-03") != 0);
    }
    csilk_json_free(dresp);

    csilk_json_free(data);
    fixture_free(&f, db);
    printf("PASS: test_force_correct_removes_stale_and_keeps_manual\n");
}

/* 资产未配置行情代码时必须显式报错，而不是静默返回成功 */
static void
test_correct_without_symbol_fails(void)
{
    const char* db = "/tmp/test_mf_price_correct_nosym.db";
    fixture_t   f;
    fixture_init(&f, db, "");
    fixture_buy(&f);
    setenv("MINEFOLIO_MARKET_MOCK_HISTORY", "2026-03-01:10", 1);

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    assert(market_usecase_correct_price_history(
               f.pool, f.uid, f.aid, NULL, NULL, &data, &res) != 0);
    assert(res.code == 1002);
    assert(strstr(res.message, "行情代码") != NULL);

    fixture_free(&f, db);
    printf("PASS: test_correct_without_symbol_fails\n");
}

/* 普通回补跳过异常跳变点后，不应把后续所有点都当成跳变连续跳过 */
static void
test_normal_backfill_no_cascade_skip(void)
{
    const char* db = "/tmp/test_mf_price_correct_cascade.db";
    fixture_t   f;
    fixture_init(&f, db, "CORR3");
    fixture_buy(&f);

    setenv("MINEFOLIO_MARKET_MOCK_HISTORY", "2026-03-01:10,2026-03-02:20,2026-03-03:20.5", 1);

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    assert(market_usecase_backfill_asset_history(
               f.pool, f.uid, f.aid, "2026-03-01", "2026-03-03", 0, false, &data, &res) == 0);
    assert(res.code == 0);
    /* 03-02(+100%) 被跳过，03-03(+2.5% 相对 20) 必须写入 */
    assert(db_get_int(data, "bars_fetched") == 2);

    double px = 0.0;
    char   src[32] = {0};
    assert(read_price(&f, "2026-03-03", &px, src, sizeof(src)) && fabs(px - 20.5) < 1e-6);

    csilk_json_free(data);
    fixture_free(&f, db);
    printf("PASS: test_normal_backfill_no_cascade_skip\n");
}

/* 单次跳变不可信：孤立尖峰跳过；连续两根同量级才确认新基准 */
static void
test_jump_confirmation(void)
{
    const char* db = "/tmp/test_mf_price_jump_isolated.db";
    fixture_t   f;
    fixture_init(&f, db, "JUMP1");
    fixture_buy(&f);
    setenv("MINEFOLIO_MARKET_MOCK_HISTORY", "2026-03-01:10,2026-03-02:1000,2026-03-03:10.5", 1);

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    assert(market_usecase_backfill_asset_history(
               f.pool, f.uid, f.aid, "2026-03-01", "2026-03-03", 0, false, &data, &res) == 0);
    assert(db_get_int(data, "bars_fetched") == 2);
    double px = 0.0;
    char   src[32] = {0};
    assert(!read_price(&f, "2026-03-02", &px, src, sizeof(src)));
    assert(read_price(&f, "2026-03-03", &px, src, sizeof(src)) && fabs(px - 10.5) < 1e-6);
    csilk_json_free(data);
    fixture_free(&f, db);

    /* 持续新量级：第二根确认后写入，不再无限跳过 */
    db = "/tmp/test_mf_price_jump_persistent.db";
    fixture_init(&f, db, "JUMP2");
    fixture_buy(&f);
    setenv("MINEFOLIO_MARKET_MOCK_HISTORY", "2026-03-01:10,2026-03-02:1000,2026-03-03:1001", 1);

    data = NULL;
    memset(&res, 0, sizeof(res));
    assert(market_usecase_backfill_asset_history(
               f.pool, f.uid, f.aid, "2026-03-01", "2026-03-03", 0, false, &data, &res) == 0);
    assert(db_get_int(data, "bars_fetched") == 2);
    assert(read_price(&f, "2026-03-03", &px, src, sizeof(src)) && fabs(px - 1001.0) < 1e-6);

    csilk_json_free(data);
    fixture_free(&f, db);
    printf("PASS: test_jump_confirmation\n");
}

/* 跨币种回补：涨跌幅基准与源报价同币种，不会把后续正常价误判为跳变 */
static void
test_force_correct_cross_currency(void)
{
    const char* db = "/tmp/test_mf_price_correct_fx.db";
    fixture_t   f;
    fixture_init(&f, db, "CORRFX");
    fixture_buy(&f);

    char aid_str[32], uid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)f.aid);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)f.uid);
    assert(csilk_db_exec_param(f.pool,
                               "UPDATE assets SET currency = 'USD' WHERE id = ? AND user_id = ?",
                               (const char*[]){aid_str, uid_str, NULL}) == 0);
    assert(exchange_rate_set("USD", 5.0) == 0);

    /* 源报价 CNY：100 -> 200(+100%) -> 201。跨币种时涨跌幅基准必须仍按源原始价比较：
       旧实现用折算后的 USD 价与源原始价比较，会把 201 也误判为跳变并全部跳过。 */
    setenv("MINEFOLIO_MARKET_MOCK_HISTORY", "2026-03-01:100,2026-03-02:200,2026-03-03:201", 1);

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    assert(market_usecase_backfill_asset_history(
               f.pool, f.uid, f.aid, "2026-03-01", "2026-03-03", 0, false, &data, &res) == 0);
    assert(res.code == 0);
    assert(db_get_int(data, "bars_fetched") == 2);

    double px = 0.0;
    char   src[32] = {0};
    assert(read_price(&f, "2026-03-01", &px, src, sizeof(src)));
    assert(read_price(&f, "2026-03-03", &px, src, sizeof(src)));

    csilk_json_free(data);
    fixture_free(&f, db);
    printf("PASS: test_force_correct_cross_currency\n");
}

int
main(void)
{
    test_force_correct_overwrites_and_rebuilds();
    test_force_correct_removes_stale_and_keeps_manual();
    test_correct_without_symbol_fails();
    test_normal_backfill_no_cascade_skip();
    test_jump_confirmation();
    test_force_correct_cross_currency();
    return 0;
}
