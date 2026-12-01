#include "domain/portfolio/portfolio.h"
#include "domain/portfolio/entity.h"
#include "domain/portfolio/rules.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static inline money_t m_make(double d, currency_t cur) {
    money_t m;
    money_from_double(d, cur, &m);
    return m;
}

static inline rate_t r_make(double factor, currency_t from, currency_t to) {
    rate_t r;
    rate_from_double(factor, 4, from, to, &r);
    return r;
}

/* 1. 历史兼容测试：交易事件重放与盈亏推导 */
static void test_portfolio_trade_events_and_pnl(void) {
    currency_t cny = currency_from_str("CNY");

    mf_holding_item_t item = {0};
    item.asset_id = 100;
    snprintf(item.name, sizeof(item.name), "招商中证白酒");
    snprintf(item.asset_type, sizeof(item.asset_type), "fund");
    item.currency = cny;

    quantity_from_double(600.0, 4, &item.quantity);
    price_from_double(2.50, 4, cny, &item.net_value);
    money_from_double(1200.0, cny, &item.cost_basis);

    mf_portfolio_trade_event_t events[3] = {0};

    /* 1. Buy 1000 @ 2.0 = 2000 */
    events[0].asset_id = 100;
    snprintf(events[0].type, sizeof(events[0].type), "buy");
    quantity_from_double(1000.0, 4, &events[0].quantity);
    price_from_double(2.0, 4, cny, &events[0].price);
    money_from_double(2000.0, cny, &events[0].amount);

    /* 2. Sell 400 @ 3.0 = 1200 (realized = 1200 - 400*2 = 400) */
    events[1].asset_id = 100;
    snprintf(events[1].type, sizeof(events[1].type), "sell");
    quantity_from_double(400.0, 4, &events[1].quantity);
    price_from_double(3.0, 4, cny, &events[1].price);
    money_from_double(1200.0, cny, &events[1].amount);

    /* 3. Dividend income 100 */
    events[2].asset_id = 100;
    snprintf(events[2].type, sizeof(events[2].type), "income");
    quantity_from_double(0.0, 4, &events[2].quantity);
    money_from_double(100.0, cny, &events[2].amount);

    int rc = mf_portfolio_rule_apply_trade_events(&item, 1, events, 3);
    assert(rc == 0);

    /* 市场价值 = 600 * 2.50 = 1500 */
    assert(money_to_double(item.market_value) == 1500.0);
    /* 浮动盈亏 = 1500 - 1200 = 300 */
    assert(money_to_double(item.floating_pnl) == 300.0);
    assert(item.floating_pct == 25.0);
    /* 已实现盈亏 = 400 + 100 = 500 */
    assert(money_to_double(item.realized_pnl) == 500.0);

    printf("PASS: test_portfolio_trade_events_and_pnl\n");
}

/* 1b. 关键回归测试：连续分批卖出时成本池必须递减，禁止已实现盈亏爆炸性失真 */
static void test_portfolio_trade_events_partial_sells_cost_pool_decrement(void) {
    currency_t cny = currency_from_str("CNY");

    mf_holding_item_t item = {0};
    item.asset_id = 101;
    snprintf(item.name, sizeof(item.name), "测试分批卖出标的");
    item.currency = cny;
    quantity_from_double(0.0, 4, &item.quantity);
    price_from_double(12.0, 4, cny, &item.net_value);
    money_from_double(0.0, cny, &item.cost_basis);

    mf_portfolio_trade_event_t events[3] = {0};

    /* 1. Buy 100 @ 10 = 1000 */
    events[0].asset_id = 101;
    snprintf(events[0].type, sizeof(events[0].type), "buy");
    quantity_from_double(100.0, 4, &events[0].quantity);
    price_from_double(10.0, 4, cny, &events[0].price);
    money_from_double(1000.0, cny, &events[0].amount);

    /* 2. Sell 50 @ 12 = 600 (realized = 600 - 500 = +100) */
    events[1].asset_id = 101;
    snprintf(events[1].type, sizeof(events[1].type), "sell");
    quantity_from_double(50.0, 4, &events[1].quantity);
    price_from_double(12.0, 4, cny, &events[1].price);
    money_from_double(600.0, cny, &events[1].amount);

    /* 3. Sell 50 @ 12 = 600 (realized = 600 - 500 = +100) */
    events[2].asset_id = 101;
    snprintf(events[2].type, sizeof(events[2].type), "sell");
    quantity_from_double(50.0, 4, &events[2].quantity);
    price_from_double(12.0, 4, cny, &events[2].price);
    money_from_double(600.0, cny, &events[2].amount);

    int rc = mf_portfolio_rule_apply_trade_events(&item, 1, events, 3);
    assert(rc == 0);

    /* 两次卖出各盈利 100，累计已实现盈亏必须为 +200，绝不能因为成本池未递减而变成 -300 */
    assert(fabs(money_to_double(item.realized_pnl) - 200.0) < 1e-4);

    printf("PASS: test_portfolio_trade_events_partial_sells_cost_pool_decrement\n");
}

/* 1c. 关键回归测试：交易佣金/手续费必须正确计入已实现盈亏 */
static void test_portfolio_trade_events_with_fees(void) {
    currency_t cny = currency_from_str("CNY");

    mf_holding_item_t item = {0};
    item.asset_id = 102;
    snprintf(item.name, sizeof(item.name), "测试手续费标的");
    item.currency = cny;
    quantity_from_double(0.0, 4, &item.quantity);
    price_from_double(12.0, 4, cny, &item.net_value);
    money_from_double(0.0, cny, &item.cost_basis);

    mf_portfolio_trade_event_t events[2] = {0};

    /* Buy 100 @ 10 = 1000, fee = 10 (total cost = 1010) */
    events[0].asset_id = 102;
    snprintf(events[0].type, sizeof(events[0].type), "buy");
    quantity_from_double(100.0, 4, &events[0].quantity);
    price_from_double(10.0, 4, cny, &events[0].price);
    money_from_double(1000.0, cny, &events[0].amount);
    money_from_double(10.0, cny, &events[0].fee);

    /* Sell 100 @ 12 = 1200, fee = 10 (net proceeds = 1190) */
    events[1].asset_id = 102;
    snprintf(events[1].type, sizeof(events[1].type), "sell");
    quantity_from_double(100.0, 4, &events[1].quantity);
    price_from_double(12.0, 4, cny, &events[1].price);
    money_from_double(1200.0, cny, &events[1].amount);
    money_from_double(10.0, cny, &events[1].fee);

    int rc = mf_portfolio_rule_apply_trade_events(&item, 1, events, 2);
    assert(rc == 0);

    /* 手续费计入盈亏口径：净收入 1190 - 成本 1010 = +180 */
    assert(fabs(money_to_double(item.realized_pnl) - 180.0) < 1e-4);

    printf("PASS: test_portfolio_trade_events_with_fees\n");
}

/* 1d. 关键回归测试：持仓分析与绩效分析对分红派息的已实现盈亏口径完全一致 */
static void test_holdings_pnl_includes_fees_and_dividends(void) {
    currency_t cny = currency_from_str("CNY");

    // 买入 100 股 @ 10 元 fee 5 -> 成本基础 1005 元
    // 卖出 100 股 @ 12 元 fee 8 -> 净变现 1192 元 -> 价差已实现盈亏 187 元
    // 加一笔分红 50 元 -> 187 + 50 = 237 元
    mf_holding_item_t item = {0};
    item.asset_id = 103;
    snprintf(item.name, sizeof(item.name), "测试分红与手续费标的");
    item.currency = cny;
    quantity_from_double(0.0, 4, &item.quantity);
    price_from_double(12.0, 4, cny, &item.net_value);
    money_from_double(0.0, cny, &item.cost_basis);

    mf_portfolio_trade_event_t events[3] = {0};

    /* 1. Buy 100 @ 10 = 1000, fee = 5 */
    events[0].asset_id = 103;
    snprintf(events[0].type, sizeof(events[0].type), "buy");
    quantity_from_double(100.0, 4, &events[0].quantity);
    price_from_double(10.0, 4, cny, &events[0].price);
    money_from_double(1000.0, cny, &events[0].amount);
    money_from_double(5.0, cny, &events[0].fee);

    /* 2. Sell 100 @ 12 = 1200, fee = 8 */
    events[1].asset_id = 103;
    snprintf(events[1].type, sizeof(events[1].type), "sell");
    quantity_from_double(100.0, 4, &events[1].quantity);
    price_from_double(12.0, 4, cny, &events[1].price);
    money_from_double(1200.0, cny, &events[1].amount);
    money_from_double(8.0, cny, &events[1].fee);

    /* 3. Dividend 50 */
    events[2].asset_id = 103;
    snprintf(events[2].type, sizeof(events[2].type), "dividend");
    money_from_double(50.0, cny, &events[2].amount);

    int rc = mf_portfolio_rule_apply_trade_events(&item, 1, events, 3);
    assert(rc == 0);

    /* 已实现盈亏应为 (1200 - 8) - (1000 + 5) + 50 = 237 */
    assert(fabs(money_to_double(item.realized_pnl) - 237.0) < 1e-4);

    printf("PASS: test_holdings_pnl_includes_fees_and_dividends\n");
}



/* 2. 历史兼容测试：同币种 Summary 汇总 */
static void test_portfolio_summary_aggregation(void) {
    currency_t cny = currency_from_str("CNY");

    mf_holding_item_t items[2] = {0};
    items[0].asset_id = 1;
    money_from_double(1500.0, cny, &items[0].market_value);
    money_from_double(1200.0, cny, &items[0].cost_basis);
    money_from_double(300.0, cny, &items[0].floating_pnl);
    money_from_double(500.0, cny, &items[0].realized_pnl);

    items[1].asset_id = 2;
    money_from_double(2500.0, cny, &items[1].market_value);
    money_from_double(2000.0, cny, &items[1].cost_basis);
    money_from_double(500.0, cny, &items[1].floating_pnl);
    money_from_double(100.0, cny, &items[1].realized_pnl);

    mf_portfolio_summary_t sum = {0};
    int rc = mf_portfolio_rule_aggregate_summary(items, 2, cny, NULL, &sum);
    assert(rc == 0);

    assert(money_to_double(sum.total_market_value) == 4000.0);
    assert(money_to_double(sum.total_cost_basis) == 3200.0);
    assert(money_to_double(sum.total_floating_pnl) == 800.0);
    assert(money_to_double(sum.total_realized_pnl) == 600.0);
    assert(sum.floating_pct == 25.0);

    printf("PASS: test_portfolio_summary_aggregation\n");
}

/* 2b. 关键回归测试：多币种持仓聚合汇总（通过显式汇率表折算为基准币种，杜绝 money_add 置零） */
static void test_portfolio_summary_multi_currency_aggregation(void) {
    currency_t cny = currency_from_str("CNY");
    currency_t usd = currency_from_str("USD");

    mf_fx_rate_table_t fx_table;
    mf_fx_rate_table_init(&fx_table);
    // 1 USD = 7.0 CNY
    assert(mf_fx_rate_table_add(&fx_table, usd, cny, r_make(7.0, usd, cny)) == 0);

    mf_holding_item_t items[2] = {0};
    // Item 0: CNY 标的
    items[0].asset_id = 1;
    items[0].currency = cny;
    money_from_double(1000.0, cny, &items[0].market_value);
    money_from_double(800.0, cny, &items[0].cost_basis);
    money_from_double(200.0, cny, &items[0].floating_pnl);
    money_from_double(100.0, cny, &items[0].realized_pnl);

    // Item 1: USD 标的
    items[1].asset_id = 2;
    items[1].currency = usd;
    money_from_double(100.0, usd, &items[1].market_value);
    money_from_double(80.0, usd, &items[1].cost_basis);
    money_from_double(20.0, usd, &items[1].floating_pnl);
    money_from_double(10.0, usd, &items[1].realized_pnl);

    mf_portfolio_summary_t sum = {0};
    int rc = mf_portfolio_rule_aggregate_summary(items, 2, cny, &fx_table, &sum);
    assert(rc == 0);

    // 市值 = 1000 + 100 * 7 = 1700 CNY
    assert(fabs(money_to_double(sum.total_market_value) - 1700.0) < 1e-2);
    // 成本 = 800 + 80 * 7 = 1360 CNY
    assert(fabs(money_to_double(sum.total_cost_basis) - 1360.0) < 1e-2);
    // 浮动盈亏 = 200 + 20 * 7 = 340 CNY
    assert(fabs(money_to_double(sum.total_floating_pnl) - 340.0) < 1e-2);
    // 已实现盈亏 = 100 + 10 * 7 = 170 CNY
    assert(fabs(money_to_double(sum.total_realized_pnl) - 170.0) < 1e-2);
    // 浮动盈亏率 = 340 / 1360 = 25%
    assert(fabs(sum.floating_pct - 25.0) < 1e-2);

    mf_fx_rate_table_free(&fx_table);
    printf("PASS: test_portfolio_summary_multi_currency_aggregation\n");
}

/* 2c. 组合权重多币种折算比例验证 */
static void test_portfolio_multi_currency_holding_weight(void) {
    currency_t cny = currency_from_str("CNY");
    currency_t usd = currency_from_str("USD");

    mf_fx_rate_table_t fx_table;
    mf_fx_rate_table_init(&fx_table);
    // 1 USD = 7.0 CNY
    assert(mf_fx_rate_table_add(&fx_table, usd, cny, r_make(7.0, usd, cny)) == 0);

    // 资产 A: 100 USD (折合 700 CNY)
    // 资产 B: 700 CNY
    // 总市值: 1400 CNY, 各自权重应当为 50% (0.5)
    money_t mkt_usd, mkt_cny;
    money_from_double(100.0, usd, &mkt_usd);
    money_from_double(700.0, cny, &mkt_cny);

    money_t usd_base;
    assert(mf_fx_convert_money(mkt_usd, cny, &fx_table, &usd_base) == 0);
    assert(fabs(money_to_double(usd_base) - 700.0) < 1e-2);

    money_t total_base;
    assert(money_add(usd_base, mkt_cny, &total_base) == DECIMAL_OK);
    assert(fabs(money_to_double(total_base) - 1400.0) < 1e-2);

    decimal_t weight_dec;
    assert(decimal_div(usd_base.amount, total_base.amount, 4, ROUND_HALF_UP, &weight_dec) == DECIMAL_OK);
    double weight = decimal_to_double(weight_dec);
    assert(fabs(weight - 0.5) < 1e-4);

    mf_fx_rate_table_free(&fx_table);
    printf("PASS: test_portfolio_multi_currency_holding_weight\n");
}


/* 3. 跨币种显式汇率折算与集中度风险度量 */
void test_portfolio_multi_currency_aggregation_and_risk() {
    currency_t usd = CURRENCY_USD;
    currency_t cny = CURRENCY_CNY;

    mf_fx_rate_table_t fx_table;
    mf_fx_rate_table_init(&fx_table);
    // 1 USD = 7.2 CNY
    assert(mf_fx_rate_table_add(&fx_table, usd, cny, r_make(7.2, usd, cny)) == 0);

    mf_position_t positions[2];
    memset(positions, 0, sizeof(positions));

    // Position 1: AAPL (USD)
    positions[0].asset_id = 1;
    positions[0].currency = usd;
    positions[0].cost_basis.total_cost = m_make(1000.0, usd);
    positions[0].valuation.market_value = m_make(1500.0, usd);
    positions[0].pnl.unrealized_pnl = m_make(500.0, usd);
    positions[0].pnl.realized_pnl = money_zero(usd);

    // Position 2: Moutai (CNY)
    positions[1].asset_id = 2;
    positions[1].currency = cny;
    positions[1].cost_basis.total_cost = m_make(1000.0, cny);
    positions[1].valuation.market_value = m_make(1440.0, cny);
    positions[1].pnl.unrealized_pnl = m_make(440.0, cny);
    positions[1].pnl.realized_pnl = m_make(100.0, cny);

    mf_portfolio_t pf;
    assert(mf_portfolio_aggregate(positions, 2, cny, &fx_table, &pf) == 0);

    // Total market value = 1500 * 7.2 + 1440 = 10800 + 1440 = 12240 CNY
    assert(fabs(money_to_double(pf.total_market_value) - 12240.0) < 1e-2);
    // Total cost basis = 1000 * 7.2 + 1000 = 7200 + 1000 = 8200 CNY
    assert(fabs(money_to_double(pf.total_cost_basis) - 8200.0) < 1e-2);
    // Total unrealized pnl = 500 * 7.2 + 440 = 3600 + 440 = 4040 CNY
    assert(fabs(money_to_double(pf.total_unrealized_pnl) - 4040.0) < 1e-2);
    // Total realized pnl = 100 CNY
    assert(fabs(money_to_double(pf.total_realized_pnl) - 100.0) < 1e-2);
    // Total pnl = 4040 + 100 = 4140 CNY
    assert(fabs(money_to_double(pf.total_pnl) - 4140.0) < 1e-2);

    // Allocation weights
    assert(fabs(pf.items[0].weight - (10800.0 / 12240.0)) < 1e-4);
    assert(fabs(pf.items[1].weight - (1440.0 / 12240.0)) < 1e-4);

    // Risk metrics: concentration
    assert(pf.max_holding_asset_id == 1);
    assert(fabs(pf.max_holding_weight - (10800.0 / 12240.0)) < 1e-4);

    double expected_hhi = pow(10800.0 / 12240.0, 2) + pow(1440.0 / 12240.0, 2);
    assert(fabs(pf.herfindahl_index - expected_hhi) < 1e-4);

    mf_portfolio_free(&pf);
    mf_fx_rate_table_free(&fx_table);
    printf("PASS: test_portfolio_multi_currency_aggregation_and_risk\n");
}

/* 4. 缺失汇率拒绝隐式折算 */
void test_portfolio_missing_fx_rate_fails() {
    currency_t usd = CURRENCY_USD;
    currency_t cny = CURRENCY_CNY;
    currency_t eur = CURRENCY_EUR;

    mf_fx_rate_table_t fx_table;
    mf_fx_rate_table_init(&fx_table);
    // Table only has USD -> CNY, missing EUR -> CNY
    assert(mf_fx_rate_table_add(&fx_table, usd, cny, r_make(7.2, usd, cny)) == 0);

    mf_position_t positions[2];
    memset(positions, 0, sizeof(positions));
    positions[0].asset_id = 1;
    positions[0].currency = usd;
    positions[0].valuation.market_value = m_make(100.0, usd);

    positions[1].asset_id = 2;
    positions[1].currency = eur;
    positions[1].valuation.market_value = m_make(100.0, eur);

    mf_portfolio_t pf;
    // Missing EUR -> CNY rate must cause aggregate to fail with -1 (strict safety)
    assert(mf_portfolio_aggregate(positions, 2, cny, &fx_table, &pf) == -1);

    mf_fx_rate_table_free(&fx_table);
    printf("PASS: test_portfolio_missing_fx_rate_fails\n");
}

/* 1e. R1 回归：买入 fee 入成本、卖出 fee 扣净收入，与写路径/performance 口径一致 */
static void test_portfolio_r1_fee_vector(void) {
    currency_t cny = currency_from_str("CNY");

    mf_holding_item_t item = {0};
    item.asset_id = 104;
    snprintf(item.name, sizeof(item.name), "测试R1费用向量");
    item.currency = cny;
    quantity_from_double(0.0, 4, &item.quantity);
    price_from_double(4.0, 4, cny, &item.net_value);
    money_from_double(0.0, cny, &item.cost_basis);

    mf_portfolio_trade_event_t events[3] = {0};

    /* Buy 1000 @ 2 = 2000, fee 10 */
    events[0].asset_id = 104;
    snprintf(events[0].type, sizeof(events[0].type), "buy");
    quantity_from_double(1000.0, 4, &events[0].quantity);
    price_from_double(2.0, 4, cny, &events[0].price);
    money_from_double(2000.0, cny, &events[0].amount);
    money_from_double(10.0, cny, &events[0].fee);

    /* Buy 500 @ 3 = 1500, fee 5 */
    events[1].asset_id = 104;
    snprintf(events[1].type, sizeof(events[1].type), "buy");
    quantity_from_double(500.0, 4, &events[1].quantity);
    price_from_double(3.0, 4, cny, &events[1].price);
    money_from_double(1500.0, cny, &events[1].amount);
    money_from_double(5.0, cny, &events[1].fee);

    /* Sell 300 @ 4 = 1200, fee 8 */
    events[2].asset_id = 104;
    snprintf(events[2].type, sizeof(events[2].type), "sell");
    quantity_from_double(300.0, 4, &events[2].quantity);
    price_from_double(4.0, 4, cny, &events[2].price);
    money_from_double(1200.0, cny, &events[2].amount);
    money_from_double(8.0, cny, &events[2].fee);

    int rc = mf_portfolio_rule_apply_trade_events(&item, 1, events, 3);
    assert(rc == 0);

    /* 成本池 3515，卖出 300/1500 = 0.2 → 扣减 703，净收入 1192 → realized = 489 */
    assert(fabs(money_to_double(item.realized_pnl) - 489.0) < 1e-4);

    printf("PASS: test_portfolio_r1_fee_vector\n");
}

/* 5. 多笔外币持仓聚合不应累积逐笔折算尾差，且 money_add 溢出返回 -1 */
static void test_portfolio_summary_no_per_item_fx_drift(void) {
    currency_t cny = currency_from_str("CNY");
    currency_t usd = currency_from_str("USD");

    mf_fx_rate_table_t fx_table;
    mf_fx_rate_table_init(&fx_table);
    assert(mf_fx_rate_table_add(&fx_table, usd, cny, r_make(7.15, usd, cny)) == 0);

    mf_holding_item_t items[10] = {0};
    for (int i = 0; i < 10; i++) {
        items[i].asset_id = 1000 + i;
        items[i].currency = usd;
        /* 每笔 0.01 USD * 7.15 = 0.0715 CNY；逐笔折算会变成 10 * 0.07 = 0.70，
         * 先按原币种累加为 0.10 USD 再一次折算得 0.715 -> 0.72 CNY */
        money_from_double(0.01, usd, &items[i].market_value);
        money_from_double(0.01, usd, &items[i].cost_basis);
        money_from_double(0.0, usd, &items[i].floating_pnl);
        money_from_double(0.0, usd, &items[i].realized_pnl);
    }

    mf_portfolio_summary_t sum = {0};
    assert(mf_portfolio_rule_aggregate_summary(items, 10, cny, &fx_table, &sum) == 0);
    assert(fabs(money_to_double(sum.total_market_value) - 0.72) < 1e-6);
    assert(fabs(money_to_double(sum.total_cost_basis) - 0.72) < 1e-6);

    /* Overflow check: two huge numbers must cause mf_portfolio_rule_aggregate_summary to return -1 */
    mf_holding_item_t oflow[2] = {0};
    oflow[0].asset_id = 1;
    oflow[0].currency = cny;
    assert(money_from_string("1701411834604692317316873037158841057.00", cny, &oflow[0].market_value) == DECIMAL_OK);
    oflow[1].asset_id = 2;
    oflow[1].currency = cny;
    assert(money_from_string("1701411834604692317316873037158841057.00", cny, &oflow[1].market_value) == DECIMAL_OK);
    assert(mf_portfolio_rule_aggregate_summary(oflow, 2, cny, NULL, &sum) == -1);

    mf_fx_rate_table_free(&fx_table);
    printf("PASS: test_portfolio_summary_no_per_item_fx_drift\n");
}

/* 6. 若资产缺失 cost_basis (<= 0) 且交易流水重放份额一致，持仓规则自动补全总成本 */
static void test_portfolio_trade_replay_heals_stale_cost_basis(void) {
    currency_t cny = currency_from_str("CNY");

    mf_holding_item_t item = {0};
    item.asset_id = 300;
    snprintf(item.name, sizeof(item.name), "500K份股票");
    snprintf(item.asset_type, sizeof(item.asset_type), "stock");
    item.currency = cny;
    quantity_from_double(500000.0, 4, &item.quantity);
    price_from_double(1.2, 4, cny, &item.net_value);
    item.cost_basis = money_zero(cny);

    mf_portfolio_trade_event_t ev = {0};
    ev.asset_id = 300;
    snprintf(ev.type, sizeof(ev.type), "buy");
    quantity_from_double(500000.0, 4, &ev.quantity);
    price_from_double(1.2, 4, cny, &ev.price);
    money_from_double(600000.0, cny, &ev.amount);

    assert(mf_portfolio_rule_apply_trade_events(&item, 1, &ev, 1) == 0);
    assert(fabs(money_to_double(item.cost_basis) - 600000.0) < 1e-4);
    assert(fabs(money_to_double(item.floating_pnl) - 0.0) < 1e-4);
    assert(fabs(item.floating_pct - 0.0) < 1e-4);

    printf("PASS: test_portfolio_trade_replay_heals_stale_cost_basis\n");
}

/* 7. 当日盈亏纯领域计算：纯净值变动、盘中买入/卖出/分红修正、新开仓与多币种/部分更新聚合 */
static void test_portfolio_daily_pnl_rules(void) {
    currency_t cny = currency_from_str("CNY");
    currency_t usd = currency_from_str("USD");

    /* 7a. 纯净值变动：(1.55 - 1.50) * 1000 = +50.00 (+3.3333%) */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 1;
        item.currency = cny;
        quantity_from_double(1000.0, 4, &item.quantity);
        price_from_double(1.55, 4, cny, &item.net_value);
        price_from_double(1.50, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-30");

        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, NULL, 0, "2026-11-30") == 0);
        assert(item.has_daily_pnl);
        assert(item.nav_updated_today);
        assert(fabs(money_to_double(item.daily_pnl) - 50.0) < 1e-4);
        assert(fabs(item.daily_pnl_pct - 3.3333) < 0.01);
    }

    /* 7b. 当日加仓（按今日净值买入 500 份 @ 1.55 = 775）：仅昨日 1000 份享受涨跌，当日盈亏仍为 +50.00 */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 2;
        item.currency = cny;
        quantity_from_double(1500.0, 4, &item.quantity);
        price_from_double(1.55, 4, cny, &item.net_value);
        price_from_double(1.50, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-30");

        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 2;
        snprintf(ev.type, sizeof(ev.type), "buy");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-11-30");
        quantity_from_double(500.0, 4, &ev.quantity);
        price_from_double(1.55, 4, cny, &ev.price);
        money_from_double(775.0, cny, &ev.amount);

        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, &ev, 1, "2026-11-30") == 0);
        assert(item.has_daily_pnl);
        assert(fabs(money_to_double(item.daily_pnl) - 50.0) < 1e-4);
    }

    /* 7c. 当日新开仓股票（prev_qty=0，盘中买入 100 @ 10.0，收盘 10.5 -> +50.00, +5.00%） */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 3;
        item.currency = cny;
        quantity_from_double(100.0, 4, &item.quantity);
        price_from_double(10.5, 4, cny, &item.net_value);
        price_from_double(10.0, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-30");

        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 3;
        snprintf(ev.type, sizeof(ev.type), "buy");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-11-30");
        quantity_from_double(100.0, 4, &ev.quantity);
        price_from_double(10.0, 4, cny, &ev.price);
        money_from_double(1000.0, cny, &ev.amount);

        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, &ev, 1, "2026-11-30") == 0);
        assert(item.has_daily_pnl);
        assert(fabs(money_to_double(item.daily_pnl) - 50.0) < 1e-4);
        assert(fabs(item.daily_pnl_pct - 5.0) < 0.01);
    }

    /* 7d. 当日部分卖出 + 分红 */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 4;
        item.currency = cny;
        quantity_from_double(600.0, 4, &item.quantity);
        price_from_double(2.2, 4, cny, &item.net_value);
        price_from_double(2.0, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-30");

        mf_portfolio_trade_event_t evs[2] = {0};
        evs[0].asset_id = 4;
        snprintf(evs[0].type, sizeof(evs[0].type), "sell");
        snprintf(evs[0].tx_date, sizeof(evs[0].tx_date), "2026-11-30");
        quantity_from_double(400.0, 4, &evs[0].quantity);
        money_from_double(840.0, cny, &evs[0].amount); /* 卖出 400 @ 2.1 */
        evs[1].asset_id = 4;
        snprintf(evs[1].type, sizeof(evs[1].type), "dividend");
        snprintf(evs[1].tx_date, sizeof(evs[1].tx_date), "2026-11-30");
        money_from_double(30.0, cny, &evs[1].amount);

        /* prev_qty=1000, prev_mv=2000, curr_mv=1320, +840 +30 = +190 */
        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, evs, 2, "2026-11-30") == 0);
        assert(fabs(money_to_double(item.daily_pnl) - 190.0) < 1e-4);
    }

    /* 7e. 组合汇总：多币种折算 + 今日仅部分更新时不混算旧日 + 周末回退最近净值日 */
    {
        mf_holding_item_t items[2] = {0};
        items[0].asset_id = 10;
        items[0].currency = cny;
        quantity_from_double(100.0, 4, &items[0].quantity);
        price_from_double(2.1, 4, cny, &items[0].net_value);
        price_from_double(2.0, 4, cny, &items[0].prev_net_value);
        snprintf(items[0].nav_date, sizeof(items[0].nav_date), "2026-11-30");
        items[0].is_estimated = true;

        items[1].asset_id = 11;
        items[1].currency = usd;
        quantity_from_double(10.0, 4, &items[1].quantity);
        price_from_double(11.0, 4, usd, &items[1].net_value);
        price_from_double(10.0, 4, usd, &items[1].prev_net_value);
        snprintf(items[1].nav_date, sizeof(items[1].nav_date), "2026-11-27"); /* 未更新到今日 */

        assert(mf_portfolio_rule_calc_daily_pnl(items, 2, NULL, 0, "2026-11-30") == 0);
        mf_fx_rate_table_t fx;
        mf_fx_rate_table_init(&fx);
        mf_fx_rate_table_add(&fx, usd, cny, r_make(7.0, usd, cny));

        mf_portfolio_summary_t sum = {0};
        assert(mf_portfolio_rule_aggregate_summary(items, 2, cny, &fx, &sum) == 0);
        /* items[0] 今日估算(+10), items[1] 未更新到今日 -> 只聚items[0]=10 */
        assert(sum.active_holding_count == 2);
        assert(sum.updated_today_count == 0);
        assert(sum.estimated_today_count == 1);
        assert(fabs(money_to_double(sum.total_daily_pnl) - 10.0) < 1e-4);

        /* 周末情景（today=2026-11-29 无人更新）：回退聚最新净值日 2026-11-27? 此处 max=2026-11-30 */
        snprintf(items[0].nav_date, sizeof(items[0].nav_date), "2026-11-27");
        assert(mf_portfolio_rule_calc_daily_pnl(items, 2, NULL, 0, "2026-11-29") == 0);
        assert(mf_portfolio_rule_aggregate_summary(items, 2, cny, &fx, &sum) == 0);
        /* 两者均为 2026-11-27: +10 CNY + 10 USD * 7 = +80 CNY */
        assert(sum.updated_today_count == 0 && sum.estimated_today_count == 0);
        assert(strcmp(sum.latest_nav_date, "2026-11-27") == 0);
        assert(fabs(money_to_double(sum.total_daily_pnl) - 80.0) < 1e-4);
        mf_fx_rate_table_free(&fx);
    }

    /* 7f. nav_date 滞后于 today 时盘中成交回退（且乱序 buy/sell 不因中间夹断至 0 而算错） */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 20;
        item.currency = cny;
        quantity_from_double(150.0, 4, &item.quantity);
        price_from_double(10.0, 4, cny, &item.net_value);
        price_from_double(9.5, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-30");

        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 20;
        snprintf(ev.type, sizeof(ev.type), "buy");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-12-01");
        quantity_from_double(50.0, 4, &ev.quantity);
        money_from_double(540.0, cny, &ev.amount);

        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, &ev, 1, "2026-12-01") == 0);
        assert(item.has_daily_pnl);
        assert(!item.nav_updated_today);
        assert(fabs(money_to_double(item.daily_pnl) - 50.0) < 1e-4);

        /* 乱序测试：当前已清仓 qty=0，nav_date 之后先 buy 50 再 sell 80 -> nav_date 收盘应为 30 份 */
        mf_holding_item_t item2 = {0};
        item2.asset_id = 21;
        item2.currency = cny;
        item2.quantity = quantity_zero();
        price_from_double(10.0, 4, cny, &item2.net_value);
        price_from_double(9.5, 4, cny, &item2.prev_net_value);
        snprintf(item2.nav_date, sizeof(item2.nav_date), "2026-11-30");

        mf_portfolio_trade_event_t evs2[2] = {0};
        evs2[0].asset_id = 21;
        snprintf(evs2[0].type, sizeof(evs2[0].type), "buy");
        snprintf(evs2[0].tx_date, sizeof(evs2[0].tx_date), "2026-12-01");
        quantity_from_double(50.0, 4, &evs2[0].quantity);

        evs2[1].asset_id = 21;
        snprintf(evs2[1].type, sizeof(evs2[1].type), "sell");
        snprintf(evs2[1].tx_date, sizeof(evs2[1].tx_date), "2026-12-01");
        quantity_from_double(80.0, 4, &evs2[1].quantity);

        assert(mf_portfolio_rule_calc_daily_pnl(&item2, 1, evs2, 2, "2026-12-01") == 0);
        assert(item2.has_daily_pnl);
        assert(fabs(money_to_double(item2.daily_pnl) - 15.0) < 1e-4);
    }

    /* 7g. 缺日行情重放优先使用 bar_prev，避免将多日累计涨跌算作单日盈亏 */
    {
        quantity_t open_qty;
        quantity_from_double(100.0, 4, &open_qty);

        mf_portfolio_price_point_t pts[2] = {0};
        snprintf(pts[0].price_date, sizeof(pts[0].price_date), "2026-11-20");
        price_from_double(10.0, 4, cny, &pts[0].price);

        snprintf(pts[1].price_date, sizeof(pts[1].price_date), "2026-11-30");
        price_from_double(12.0, 4, cny, &pts[1].price);
        price_from_double(11.8, 4, cny, &pts[1].prev_price);

        mf_portfolio_daily_pnl_row_t* rows = NULL;
        size_t                        row_cnt = 0;
        assert(mf_portfolio_rule_replay_daily_pnl(
                   1, cny, open_qty, NULL, 0, pts, 2, NULL, NULL, &rows, &row_cnt) == 0);
        assert(row_cnt == 1);
        assert(strcmp(rows[0].pnl_date, "2026-11-30") == 0);
        assert(fabs(money_to_double(rows[0].daily_pnl) - 20.0) < 1e-4);
        free(rows);
    }

    /* 7h. 今日清仓标的（qty=0 但 nav_updated_today）计入汇总且不漏入未更新的昨日标的 */
    {
        mf_holding_item_t items[2] = {0};
        items[0].asset_id = 30;
        items[0].currency = cny;
        items[0].quantity = quantity_zero();
        price_from_double(10.6, 4, cny, &items[0].net_value);
        price_from_double(10.0, 4, cny, &items[0].prev_net_value);
        snprintf(items[0].nav_date, sizeof(items[0].nav_date), "2026-12-01");

        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 30;
        snprintf(ev.type, sizeof(ev.type), "sell");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-12-01");
        quantity_from_double(100.0, 4, &ev.quantity);
        money_from_double(1050.0, cny, &ev.amount);

        items[1].asset_id = 31;
        items[1].currency = cny;
        quantity_from_double(10.0, 4, &items[1].quantity);
        price_from_double(19.9, 4, cny, &items[1].net_value);
        price_from_double(10.0, 4, cny, &items[1].prev_net_value);
        snprintf(items[1].nav_date, sizeof(items[1].nav_date), "2026-11-30");

        assert(mf_portfolio_rule_calc_daily_pnl(items, 2, &ev, 1, "2026-12-01") == 0);
        mf_portfolio_summary_t sum = {0};
        assert(mf_portfolio_rule_aggregate_summary(items, 2, cny, NULL, &sum) == 0);
        assert(sum.active_holding_count == 1);
        assert(sum.updated_today_count == 0);
        assert(strcmp(sum.latest_nav_date, "2026-12-01") == 0);
        assert(fabs(money_to_double(sum.total_daily_pnl) - 50.0) < 1e-4);
    }

    /* 7i. 期初补录 (is_opening=true) 保留累计成本浮盈，但建仓当日不计历史价差 */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 40;
        item.currency = cny;
        quantity_from_double(10.0, 4, &item.quantity);
        price_from_double(1485.75, 4, cny, &item.net_value);
        price_from_double(1460.21, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-20");

        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 40;
        snprintf(ev.type, sizeof(ev.type), "buy");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-11-20");
        quantity_from_double(10.0, 4, &ev.quantity);
        money_from_double(1000.0, cny, &ev.amount);
        price_from_double(100.0, 4, cny, &ev.price);
        money_from_double(5.0, cny, &ev.fee);
        ev.is_opening = true;

        assert(mf_portfolio_rule_apply_trade_events(&item, 1, &ev, 1) == 0);
        assert(fabs(money_to_double(item.cost_basis) - 1005.0) < 1e-4);
        assert(fabs(money_to_double(item.floating_pnl) - 13852.50) < 1e-2);

        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, &ev, 1, "2026-11-20") == 0);
        assert(item.has_daily_pnl == true);
        assert(item.is_opening_day == true);
        assert(fabs(money_to_double(item.daily_pnl) - 0.0) < 1e-4);
        assert(fabs(item.daily_pnl_pct - 0.0) < 1e-4);
        assert(fabs(money_to_double(item.prev_market_value) - 0.0) < 1e-4);
        assert(fabs(money_to_double(item.market_value) - 14857.50) < 1e-2);
    }

    /* 7j. 同日既有昨日老仓又有当日补录期初仓位：仅对昨日持仓计市场涨跌 */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 41;
        item.currency = cny;
        quantity_from_double(15.0, 4, &item.quantity);
        price_from_double(1485.75, 4, cny, &item.net_value);
        price_from_double(1460.21, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-20");

        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 41;
        snprintf(ev.type, sizeof(ev.type), "buy");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-11-20");
        quantity_from_double(5.0, 4, &ev.quantity);
        money_from_double(500.0, cny, &ev.amount);
        ev.is_opening = true;

        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, &ev, 1, "2026-11-20") == 0);
        assert(item.has_daily_pnl == true);
        assert(item.is_opening_day == true);
        assert(fabs(money_to_double(item.daily_pnl) - 255.40) < 1e-2);
        assert(fabs(money_to_double(item.prev_market_value) - 14602.10) < 1e-2);
    }

    /* 7k. 多日重放：Day 1 期初补录 -> 0；Day 2 -> 全量持仓正常计提，is_opening_day=false */
    {
        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 42;
        snprintf(ev.type, sizeof(ev.type), "buy");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-11-20");
        quantity_from_double(10.0, 4, &ev.quantity);
        money_from_double(1000.0, cny, &ev.amount);
        ev.is_opening = true;

        mf_portfolio_price_point_t prices[2] = {0};
        snprintf(prices[0].price_date, sizeof(prices[0].price_date), "2026-11-20");
        price_from_double(1485.75, 4, cny, &prices[0].price);
        price_from_double(1460.21, 4, cny, &prices[0].prev_price);
        snprintf(prices[1].price_date, sizeof(prices[1].price_date), "2026-11-21");
        price_from_double(1500.00, 4, cny, &prices[1].price);
        price_from_double(1485.75, 4, cny, &prices[1].prev_price);

        mf_portfolio_daily_pnl_row_t* rows = NULL;
        size_t                        cnt = 0;
        assert(mf_portfolio_rule_replay_daily_pnl(
                   42, cny, quantity_zero(), &ev, 1, prices, 2, NULL, NULL, &rows, &cnt) == 0);
        assert(cnt == 2);
        assert(rows[0].is_opening_day == true);
        assert(fabs(money_to_double(rows[0].daily_pnl) - 0.0) < 1e-4);
        assert(rows[1].is_opening_day == false);
        assert(fabs(money_to_double(rows[1].daily_pnl) - 142.50) < 1e-2);
        free(rows);
    }

    /* 7l. 常规首日盘中买入 (is_opening=false) 仍保留盘中盈亏与 is_opening_day=true */
    {
        mf_holding_item_t item = {0};
        item.asset_id = 43;
        item.currency = cny;
        quantity_from_double(10.0, 4, &item.quantity);
        price_from_double(105.0, 4, cny, &item.net_value);
        price_from_double(99.0, 4, cny, &item.prev_net_value);
        snprintf(item.nav_date, sizeof(item.nav_date), "2026-11-20");

        mf_portfolio_trade_event_t ev = {0};
        ev.asset_id = 43;
        snprintf(ev.type, sizeof(ev.type), "buy");
        snprintf(ev.tx_date, sizeof(ev.tx_date), "2026-11-20");
        quantity_from_double(10.0, 4, &ev.quantity);
        money_from_double(1000.0, cny, &ev.amount);
        ev.is_opening = false;

        assert(mf_portfolio_rule_calc_daily_pnl(&item, 1, &ev, 1, "2026-11-20") == 0);
        assert(item.has_daily_pnl == true);
        assert(item.is_opening_day == true);
        assert(fabs(money_to_double(item.daily_pnl) - 50.0) < 1e-2);
        assert(fabs(item.daily_pnl_pct - 5.0) < 1e-2);
    }

    printf("PASS: test_portfolio_daily_pnl_rules\n");
}

int main() {
    test_portfolio_trade_events_and_pnl();
    test_portfolio_trade_events_partial_sells_cost_pool_decrement();
    test_portfolio_trade_events_with_fees();
    test_holdings_pnl_includes_fees_and_dividends();
    test_portfolio_r1_fee_vector();
    test_portfolio_summary_aggregation();
    test_portfolio_summary_multi_currency_aggregation();
    test_portfolio_multi_currency_holding_weight();
    test_portfolio_multi_currency_aggregation_and_risk();
    test_portfolio_missing_fx_rate_fails();
    test_portfolio_summary_no_per_item_fx_drift();
    test_portfolio_trade_replay_heals_stale_cost_basis();
    test_portfolio_daily_pnl_rules();
    printf("All domain portfolio tests passed successfully!\n");
    return 0;
}

