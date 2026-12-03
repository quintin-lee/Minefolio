#include "domain/holding_import/rules.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void
test_alipay_derivation(void)
{
    mf_holding_raw_item_t raw = {0};
    snprintf(raw.raw_name, sizeof(raw.raw_name), "易方达蓝筹精选混合");
    snprintf(raw.asset_type_hint, sizeof(raw.asset_type_hint), "fund");
    snprintf(raw.market_value_str, sizeof(raw.market_value_str), "¥12,580.45");
    snprintf(raw.holding_pnl_str, sizeof(raw.holding_pnl_str), "+1,580.45");

    mf_holding_derived_t out;
    assert(mf_holding_import_derive_and_verify(&raw, "2.0000", true, &out) == 0);
    assert(out.derived_quantity == true);
    assert(out.derived_cost_basis == true);

    char qty_s[64], cost_s[64];
    decimal_to_string_fixed(out.quantity, 4, qty_s, sizeof(qty_s));
    decimal_to_string_fixed(out.cost_basis, 2, cost_s, sizeof(cost_s));
    assert(strcmp(qty_s, "6290.2250") == 0);
    assert(strcmp(cost_s, "11000.00") == 0);
    assert(out.verify_status == MF_HOLDING_VERIFY_OK);
    assert(out.default_selected == true);
}

static void
test_verification_thresholds(void)
{
    mf_holding_raw_item_t raw = {0};
    snprintf(raw.raw_name, sizeof(raw.raw_name), "贵州茅台");
    snprintf(raw.raw_symbol, sizeof(raw.raw_symbol), "600519");
    snprintf(raw.quantity_str, sizeof(raw.quantity_str), "100");
    snprintf(raw.unit_cost_str, sizeof(raw.unit_cost_str), "1500.00");

    /* Exact / <= 1.5% -> OK */
    snprintf(raw.market_value_str, sizeof(raw.market_value_str), "155000.00");
    mf_holding_derived_t out;
    assert(mf_holding_import_derive_and_verify(&raw, "1550.00", true, &out) == 0);
    assert(out.derived_quantity == false);
    assert(out.derived_cost_basis == true);
    assert(out.verify_status == MF_HOLDING_VERIFY_OK);
    assert(out.default_selected == true);

    /* ~3% difference -> WARN */
    snprintf(raw.market_value_str, sizeof(raw.market_value_str), "155000.00");
    assert(mf_holding_import_derive_and_verify(&raw, "1596.50", true, &out) == 0);
    assert(out.verify_status == MF_HOLDING_VERIFY_WARN);
    assert(out.default_selected == true);

    /* 10% difference -> MISMATCH & unchecked by default */
    assert(mf_holding_import_derive_and_verify(&raw, "1705.00", true, &out) == 0);
    assert(out.verify_status == MF_HOLDING_VERIFY_MISMATCH);
    assert(out.default_selected == false);
}

static void
test_candidate_scoring_and_share_class(void)
{
    bool needs_confirm_a = false;
    bool needs_confirm_c = false;
    int  score_a = mf_holding_import_score_candidate(
        "广发纳斯达克100ETF联接(QDII)C", "", "广发纳斯达克100ETF联接(QDII)A", "270042", "fund_cn", &needs_confirm_a);
    int score_c = mf_holding_import_score_candidate(
        "广发纳斯达克100ETF联接(QDII)C", "", "广发纳斯达克100ETF联接(QDII)C", "006479", "fund_cn", &needs_confirm_c);
    assert(score_c > score_a);

    bool trunc_confirm = false;
    int  score_trunc = mf_holding_import_score_candidate(
        "易方达蓝筹精选...", "", "易方达蓝筹精选混合", "005827", "fund_cn", &trunc_confirm);
    assert(score_trunc >= 60);
    assert(trunc_confirm == true);

    bool sym_confirm = false;
    int  score_sym = mf_holding_import_score_candidate(
        "贵州茅台", "600519", "贵州茅台", "600519.SH", "tencent", &sym_confirm);
    assert(score_sym >= 300);
}

static void
test_multi_screenshot_dedup(void)
{
    mf_holding_raw_item_t items[3];
    memset(items, 0, sizeof(items));

    snprintf(items[0].raw_name, sizeof(items[0].raw_name), "招商中证白酒指数(LOF)A");
    snprintf(items[0].market_value_str, sizeof(items[0].market_value_str), "5000.00");
    items[0].confidence = 0.88;
    items[0].source_image_index = 0;

    /* Overlapping item on image 1 with richer symbol & quantity */
    snprintf(items[1].raw_name, sizeof(items[1].raw_name), "招商中证白酒指数(LOF)A");
    snprintf(items[1].raw_symbol, sizeof(items[1].raw_symbol), "161725");
    snprintf(items[1].quantity_str, sizeof(items[1].quantity_str), "4000");
    snprintf(items[1].market_value_str, sizeof(items[1].market_value_str), "5000.00");
    items[1].confidence = 0.95;
    items[1].source_image_index = 1;

    /* Distinct item */
    snprintf(items[2].raw_name, sizeof(items[2].raw_name), "余额宝");
    snprintf(items[2].market_value_str, sizeof(items[2].market_value_str), "12000.00");
    items[2].confidence = 0.99;
    items[2].source_image_index = 1;

    size_t kept = mf_holding_import_dedup_items(items, 3);
    assert(kept == 2);
    assert(items[0].merged_duplicate == true);
    assert(strcmp(items[0].raw_symbol, "161725") == 0);
    assert(strcmp(items[1].raw_name, "余额宝") == 0);
    assert(items[1].merged_duplicate == false);
}

static void
test_diff_actions_and_edge_cases(void)
{
    mf_holding_derived_t target = {0};
    decimal_from_string("1500.0000", &target.quantity);
    decimal_from_string("1500.00", &target.cost_basis);
    decimal_from_string("1800.00", &target.market_value);
    decimal_from_string("1.2000", &target.latest_nav);

    mf_holding_diff_t diff;
    /* 1. Create investment */
    mf_holding_import_compute_diff(&target, NULL, true, &diff);
    assert(diff.action == MF_HOLDING_ACT_CREATE_INVESTMENT);
    assert(decimal_is_positive(diff.eff_tx_price));

    /* 2. Reconcile buy with delta_cost <= 0 (dividend reinvestment) -> fallback price */
    mf_holding_existing_t existing = {0};
    existing.asset_id = 10;
    decimal_from_string("1000.0000", &existing.quantity);
    decimal_from_string("1600.00", &existing.cost_basis); /* higher than target 1500 */
    decimal_from_string("1.1000", &existing.net_value);
    existing.tx_count = 2;

    mf_holding_import_compute_diff(&target, &existing, true, &diff);
    assert(diff.action == MF_HOLDING_ACT_RECONCILE_BUY);
    assert(diff.cost_fallback_warn == true);
    assert(decimal_cmp(diff.eff_tx_price, target.latest_nav) == 0);
    assert(decimal_is_positive(diff.eff_tx_amount));

    /* 3. Reconcile sell */
    decimal_from_string("800.0000", &target.quantity);
    mf_holding_import_compute_diff(&target, &existing, true, &diff);
    assert(diff.action == MF_HOLDING_ACT_RECONCILE_SELL);
    assert(decimal_is_positive(diff.eff_tx_price));

    /* 4. Unchanged */
    decimal_from_string("1000.0000", &target.quantity);
    decimal_from_string("1600.00", &target.cost_basis);
    decimal_from_string("1.1000", &target.latest_nav);
    mf_holding_import_compute_diff(&target, &existing, true, &diff);
    assert(diff.action == MF_HOLDING_ACT_UNCHANGED);

    /* 5. Cost drift with existing transactions -> readonly warn */
    decimal_from_string("1700.00", &target.cost_basis);
    mf_holding_import_compute_diff(&target, &existing, true, &diff);
    assert(diff.action == MF_HOLDING_ACT_UPDATE_COST_OR_NAV_ONLY);
    assert(diff.cost_drift_readonly_warn == true);

    /* 6. Cash create & update */
    mf_holding_import_compute_diff(&target, NULL, false, &diff);
    assert(diff.action == MF_HOLDING_ACT_CREATE_CASH);

    decimal_from_string("1000.00", &existing.current_value);
    mf_holding_import_compute_diff(&target, &existing, false, &diff);
    assert(diff.action == MF_HOLDING_ACT_UPDATE_VALUE);
}

int
main(void)
{
    test_alipay_derivation();
    test_verification_thresholds();
    test_candidate_scoring_and_share_class();
    test_multi_screenshot_dedup();
    test_diff_actions_and_edge_cases();
    printf("test_domain_holding_import: ALL PASSED\n");
    return 0;
}
