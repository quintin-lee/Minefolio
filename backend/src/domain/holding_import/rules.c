#include "domain/holding_import/rules.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static bool
has_ellipsis_suffix(const char* s, size_t len)
{
    if (len >= 3 && s[len - 3] == '.' && s[len - 2] == '.' && s[len - 1] == '.') {
        return true;
    }
    /* UTF-8 '…' = E2 80 A6 */
    if (len >= 3 && (unsigned char)s[len - 3] == 0xE2 && (unsigned char)s[len - 2] == 0x80 &&
        (unsigned char)s[len - 1] == 0xA6) {
        return true;
    }
    return false;
}

void
mf_holding_import_normalize_name(const char* in, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!in) {
        return;
    }

    const char* start = in;
    while (*start && isspace((unsigned char)*start)) {
        start++;
    }
    size_t len = strlen(start);
    while (len > 0 && isspace((unsigned char)start[len - 1])) {
        len--;
    }

    while (len > 0 && has_ellipsis_suffix(start, len)) {
        len -= 3;
        while (len > 0 && isspace((unsigned char)start[len - 1])) {
            len--;
        }
    }

    if (len >= out_cap) {
        len = out_cap - 1;
    }
    memcpy(out, start, len);
    out[len] = '\0';
}

static void
normalize_symbol(const char* in, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!in) {
        return;
    }
    size_t j = 0;
    for (size_t i = 0; in[i] != '\0' && j + 1 < out_cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (!isspace(c)) {
            out[j++] = (char)toupper(c);
        }
    }
    out[j] = '\0';
}

int
mf_holding_import_parse_decimal(const char* raw, decimal_t* out)
{
    if (!raw || !out) {
        return -1;
    }

    const char* p = raw;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '+') {
        p++;
    }
    /* Skip common currency prefixes (¥ UTF-8 C2 A5, ￥ UTF-8 EF BF A5, $, CNY/RMB/USD/HKD) */
    if ((unsigned char)p[0] == '$') {
        p++;
    } else if ((unsigned char)p[0] == 0xC2 && (unsigned char)p[1] == 0xA5) {
        p += 2;
    } else if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBF &&
               (unsigned char)p[2] == 0xA5) {
        p += 3;
    } else if ((strncasecmp(p, "CNY", 3) == 0 || strncasecmp(p, "RMB", 3) == 0 ||
                strncasecmp(p, "USD", 3) == 0 || strncasecmp(p, "HKD", 3) == 0) &&
               !isalpha((unsigned char)p[3])) {
        p += 3;
    }
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '+') {
        p++;
    }

    char   clean[64];
    size_t j = 0;
    bool   seen_digit = false;
    bool   seen_dot = false;
    for (size_t i = 0; p[i] != '\0' && j + 1 < sizeof(clean); i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == ',' || isspace(c)) {
            continue;
        }
        if (c == '%') {
            break;
        }
        if (c == '-' && j == 0) {
            clean[j++] = '-';
            continue;
        }
        if (c == '.' && !seen_dot) {
            seen_dot = true;
            clean[j++] = '.';
            continue;
        }
        if (isdigit(c)) {
            seen_digit = true;
            clean[j++] = (char)c;
            continue;
        }
        return -1;
    }
    clean[j] = '\0';

    if (!seen_digit) {
        return -1;
    }
    return (decimal_from_string(clean, out) == DECIMAL_OK) ? 0 : -1;
}

static int
count_populated_fields(const mf_holding_raw_item_t* item)
{
    int score = 0;
    if (item->raw_symbol[0]) {
        score += 2;
    }
    if (item->quantity_str[0]) {
        score += 2;
    }
    if (item->cost_basis_str[0]) {
        score += 2;
    }
    if (item->unit_cost_str[0]) {
        score += 1;
    }
    if (item->holding_pnl_str[0]) {
        score += 1;
    }
    if (item->current_price_str[0]) {
        score += 1;
    }
    return score;
}

size_t
mf_holding_import_dedup_items(mf_holding_raw_item_t* items, size_t count)
{
    if (!items || count == 0) {
        return 0;
    }

    decimal_t tol = decimal_from_parts(0, 1, 2); /* 0.01 */
    size_t    kept = 0;

    for (size_t i = 0; i < count; i++) {
        char norm_sym_i[32];
        char norm_name_i[128];
        normalize_symbol(items[i].raw_symbol, norm_sym_i, sizeof(norm_sym_i));
        mf_holding_import_normalize_name(items[i].raw_name, norm_name_i, sizeof(norm_name_i));

        decimal_t mv_i = decimal_zero();
        bool      has_mv_i =
            (mf_holding_import_parse_decimal(items[i].market_value_str, &mv_i) == 0);

        bool merged = false;
        for (size_t k = 0; k < kept; k++) {
            char norm_sym_k[32];
            char norm_name_k[128];
            normalize_symbol(items[k].raw_symbol, norm_sym_k, sizeof(norm_sym_k));
            mf_holding_import_normalize_name(items[k].raw_name, norm_name_k, sizeof(norm_name_k));

            bool sym_match = (norm_sym_i[0] && norm_sym_k[0] && strcmp(norm_sym_i, norm_sym_k) == 0);
            bool name_match =
                (norm_name_i[0] && norm_name_k[0] && strcmp(norm_name_i, norm_name_k) == 0);

            if (!sym_match && !name_match) {
                continue;
            }

            decimal_t mv_k = decimal_zero();
            bool      has_mv_k =
                (mf_holding_import_parse_decimal(items[k].market_value_str, &mv_k) == 0);

            bool mv_close = false;
            if (has_mv_i && has_mv_k) {
                decimal_t diff = decimal_zero();
                if (decimal_sub(mv_i, mv_k, &diff) == DECIMAL_OK &&
                    decimal_cmp(decimal_abs(diff), tol) <= 0) {
                    mv_close = true;
                }
            }

            if (!mv_close) {
                continue;
            }

            int pop_i = count_populated_fields(&items[i]);
            int pop_k = count_populated_fields(&items[k]);
            if (pop_i > pop_k || (pop_i == pop_k && items[i].confidence > items[k].confidence)) {
                items[k] = items[i];
            }
            items[k].merged_duplicate = true;
            merged = true;
            break;
        }

        if (!merged) {
            if (kept != i) {
                items[kept] = items[i];
            }
            kept++;
        }
    }

    return kept;
}

static char
extract_share_class(const char* name)
{
    if (!name || !name[0]) {
        return '\0';
    }
    size_t len = strlen(name);
    while (len > 0 && isspace((unsigned char)name[len - 1])) {
        len--;
    }
    /* Strip trailing ')' or UTF-8 '）' (EF BC 89) */
    if (len >= 1 && name[len - 1] == ')') {
        len--;
    } else if (len >= 3 && (unsigned char)name[len - 3] == 0xEF &&
               (unsigned char)name[len - 2] == 0xBC && (unsigned char)name[len - 1] == 0x89) {
        len -= 3;
    }
    /* Strip trailing UTF-8 '类' (E7 B1 BB) */
    if (len >= 3 && (unsigned char)name[len - 3] == 0xE7 &&
        (unsigned char)name[len - 2] == 0xB1 && (unsigned char)name[len - 1] == 0xBB) {
        len -= 3;
    }
    if (len == 0) {
        return '\0';
    }
    char c = (char)toupper((unsigned char)name[len - 1]);
    if (c == 'A' || c == 'B' || c == 'C' || c == 'D' || c == 'E' || c == 'H' || c == 'I') {
        /* Avoid matching plain English tickers or words: require previous byte to be non-ASCII or
         * '(' / '（' / digit / space */
        if (len == 1) {
            return c;
        }
        unsigned char prev = (unsigned char)name[len - 2];
        if (prev >= 0x80 || prev == '(' || isdigit(prev) || isspace(prev)) {
            return c;
        }
    }
    return '\0';
}

static bool
symbol_matches_loosely(const char* raw_sym, const char* cand_sym)
{
    if (!raw_sym[0] || !cand_sym[0]) {
        return false;
    }
    if (strcmp(raw_sym, cand_sym) == 0) {
        return true;
    }
    /* Match 600519 against SH600519 / 600519.SH */
    size_t rl = strlen(raw_sym);
    size_t cl = strlen(cand_sym);
    if (rl >= 5 && cl > rl) {
        if (strncmp(cand_sym, raw_sym, rl) == 0 && cand_sym[rl] == '.') {
            return true;
        }
        if (strcmp(cand_sym + (cl - rl), raw_sym) == 0 && cl - rl == 2 &&
            isalpha((unsigned char)cand_sym[0]) && isalpha((unsigned char)cand_sym[1])) {
            return true;
        }
    }
    return false;
}

int
mf_holding_import_score_candidate(const char* raw_name,
                                  const char* raw_symbol,
                                  const char* cand_name,
                                  const char* cand_symbol,
                                  const char* cand_source,
                                  bool*       out_needs_confirm)
{
    if (out_needs_confirm) {
        *out_needs_confirm = false;
    }

    char rsym[32], csym[32];
    char rname[128], cname[128];
    normalize_symbol(raw_symbol, rsym, sizeof(rsym));
    normalize_symbol(cand_symbol, csym, sizeof(csym));
    mf_holding_import_normalize_name(raw_name, rname, sizeof(rname));
    mf_holding_import_normalize_name(cand_name, cname, sizeof(cname));

    bool was_truncated = false;
    if (raw_name) {
        size_t raw_len = strlen(raw_name);
        while (raw_len > 0 && isspace((unsigned char)raw_name[raw_len - 1])) {
            raw_len--;
        }
        was_truncated = has_ellipsis_suffix(raw_name, raw_len);
    }

    int  score = 0;
    bool needs_confirm = false;

    if (symbol_matches_loosely(rsym, csym)) {
        score += 200;
    }

    size_t rlen = strlen(rname);
    size_t clen = strlen(cname);
    if (rlen > 0 && clen > 0) {
        if (strcmp(rname, cname) == 0) {
            score += 100;
        } else if (clen > rlen && strncmp(cname, rname, rlen) == 0) {
            score += 60;
            needs_confirm = true;
        } else if (strstr(cname, rname) != NULL || strstr(rname, cname) != NULL) {
            score += 30;
            needs_confirm = true;
        }
    }

    if (was_truncated) {
        needs_confirm = true;
    }

    char r_cls = extract_share_class(rname);
    char c_cls = extract_share_class(cname);
    if (r_cls != '\0' && c_cls != '\0') {
        if (r_cls == c_cls) {
            score += 40;
        } else {
            score -= 50;
        }
    } else if (r_cls == '\0' && c_cls != '\0') {
        needs_confirm = true;
        if (c_cls == 'A') {
            score += 5; /* Slight tie-break preference for Class A when unspecified */
        }
    }

    if (cand_source && strcmp(cand_source, "fund_cn") == 0) {
        score += 5;
    }

    if (out_needs_confirm) {
        *out_needs_confirm = needs_confirm;
    }
    return score;
}

int
mf_holding_import_derive_and_verify(const mf_holding_raw_item_t* raw,
                                    const char*                  latest_nav_str,
                                    bool                         is_investment,
                                    mf_holding_derived_t*        out)
{
    if (!raw || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->quantity = decimal_zero();
    out->cost_basis = decimal_zero();
    out->market_value = decimal_zero();
    out->latest_nav = decimal_zero();
    out->verify_error_pct = decimal_zero();
    out->verify_status = MF_HOLDING_VERIFY_UNVERIFIED;

    decimal_t mv = decimal_zero();
    bool      has_mv = (mf_holding_import_parse_decimal(raw->market_value_str, &mv) == 0);
    if (has_mv && !decimal_is_negative(mv)) {
        out->market_value = mv;
    }

    decimal_t nav = decimal_zero();
    bool      has_nav =
        (latest_nav_str && latest_nav_str[0] &&
         mf_holding_import_parse_decimal(latest_nav_str, &nav) == 0 && decimal_is_positive(nav));
    if (!has_nav && raw->current_price_str[0]) {
        if (mf_holding_import_parse_decimal(raw->current_price_str, &nav) == 0 &&
            decimal_is_positive(nav)) {
            has_nav = true;
        }
    }
    if (has_nav) {
        out->latest_nav = nav;
    }

    decimal_t qty = decimal_zero();
    bool      has_qty = (mf_holding_import_parse_decimal(raw->quantity_str, &qty) == 0 &&
                    decimal_is_positive(qty));

    if (has_qty) {
        out->quantity = qty;
    } else if (is_investment && decimal_is_positive(out->market_value) &&
               decimal_is_positive(out->latest_nav)) {
        if (decimal_div(out->market_value, out->latest_nav, 4, ROUND_HALF_UP, &out->quantity) ==
            DECIMAL_OK) {
            out->derived_quantity = true;
            has_qty = decimal_is_positive(out->quantity);
        }
    }

    decimal_t cost = decimal_zero();
    decimal_t unit_cost = decimal_zero();
    decimal_t pnl = decimal_zero();
    decimal_t pnl_pct = decimal_zero();
    decimal_t hundred = decimal_from_int(100);

    if (mf_holding_import_parse_decimal(raw->cost_basis_str, &cost) == 0) {
        out->cost_basis = cost;
    } else if (has_qty &&
               mf_holding_import_parse_decimal(raw->unit_cost_str, &unit_cost) == 0 &&
               !decimal_is_negative(unit_cost)) {
        decimal_t raw_cb = decimal_zero();
        if (decimal_mul(out->quantity, unit_cost, &raw_cb) == DECIMAL_OK &&
            decimal_round(raw_cb, 2, ROUND_HALF_UP, &out->cost_basis) == DECIMAL_OK) {
            out->derived_cost_basis = true;
        }
    } else if (decimal_is_positive(out->market_value) &&
               mf_holding_import_parse_decimal(raw->holding_pnl_str, &pnl) == 0) {
        if (decimal_sub(out->market_value, pnl, &out->cost_basis) == DECIMAL_OK) {
            out->derived_cost_basis = true;
        }
    } else if (decimal_is_positive(out->market_value) &&
               mf_holding_import_parse_decimal(raw->holding_pnl_pct_str, &pnl_pct) == 0) {
        decimal_t ratio = decimal_zero();
        decimal_t denom = decimal_zero();
        if (decimal_div(pnl_pct, hundred, 6, ROUND_HALF_UP, &ratio) == DECIMAL_OK &&
            decimal_add(decimal_one(), ratio, &denom) == DECIMAL_OK && decimal_is_positive(denom)) {
            if (decimal_div(out->market_value, denom, 2, ROUND_HALF_UP, &out->cost_basis) ==
                DECIMAL_OK) {
                out->derived_cost_basis = true;
            }
        }
    } else if (!is_investment && decimal_is_positive(out->market_value)) {
        out->cost_basis = out->market_value;
    }

    if (is_investment && decimal_is_positive(out->quantity) &&
        decimal_is_positive(out->latest_nav) && decimal_is_positive(out->market_value)) {
        decimal_t calc_mv = decimal_zero();
        decimal_t diff = decimal_zero();
        decimal_t num = decimal_zero();
        if (decimal_mul(out->quantity, out->latest_nav, &calc_mv) == DECIMAL_OK &&
            decimal_sub(calc_mv, out->market_value, &diff) == DECIMAL_OK &&
            decimal_mul(decimal_abs(diff), hundred, &num) == DECIMAL_OK &&
            decimal_div(num, out->market_value, 4, ROUND_HALF_UP, &out->verify_error_pct) ==
                DECIMAL_OK) {
            decimal_t thresh_ok = decimal_from_parts(1, 5, 1);   /* 1.5 */
            decimal_t thresh_warn = decimal_from_parts(5, 0, 0); /* 5.0 */
            if (decimal_cmp(out->verify_error_pct, thresh_ok) <= 0) {
                out->verify_status = MF_HOLDING_VERIFY_OK;
                out->default_selected = true;
            } else if (decimal_cmp(out->verify_error_pct, thresh_warn) <= 0) {
                out->verify_status = MF_HOLDING_VERIFY_WARN;
                out->default_selected = true;
            } else {
                out->verify_status = MF_HOLDING_VERIFY_MISMATCH;
                out->default_selected = false;
            }
        }
    } else if (!is_investment) {
        out->verify_status = MF_HOLDING_VERIFY_UNVERIFIED;
        out->default_selected = decimal_is_positive(out->market_value);
    } else {
        out->verify_status = MF_HOLDING_VERIFY_UNVERIFIED;
        out->default_selected =
            decimal_is_positive(out->quantity) || decimal_is_positive(out->market_value);
    }

    return 0;
}

static decimal_t
resolve_positive_fallback_price(const mf_holding_derived_t*  target,
                                const mf_holding_existing_t* existing)
{
    if (target && decimal_is_positive(target->latest_nav)) {
        return target->latest_nav;
    }
    if (existing && decimal_is_positive(existing->net_value)) {
        return existing->net_value;
    }
    if (existing && decimal_is_positive(existing->quantity) &&
        decimal_is_positive(existing->cost_basis)) {
        decimal_t unit = decimal_zero();
        if (decimal_div(existing->cost_basis, existing->quantity, 4, ROUND_HALF_UP, &unit) ==
                DECIMAL_OK &&
            decimal_is_positive(unit)) {
            return unit;
        }
    }
    return decimal_one();
}

void
mf_holding_import_compute_diff(const mf_holding_derived_t*  target,
                               const mf_holding_existing_t* existing,
                               bool                         is_investment,
                               mf_holding_diff_t*           out)
{
    if (!target || !out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->delta_quantity = decimal_zero();
    out->delta_cost_basis = decimal_zero();
    out->eff_tx_price = decimal_zero();
    out->eff_tx_amount = decimal_zero();

    if (!existing) {
        out->action =
            is_investment ? MF_HOLDING_ACT_CREATE_INVESTMENT : MF_HOLDING_ACT_CREATE_CASH;
        out->delta_quantity = is_investment ? target->quantity : decimal_zero();
        out->delta_cost_basis = is_investment ? target->cost_basis : target->market_value;
        if (is_investment && decimal_is_positive(target->quantity)) {
            if (decimal_is_positive(target->cost_basis)) {
                decimal_div(target->cost_basis,
                            target->quantity,
                            6,
                            ROUND_HALF_UP,
                            &out->eff_tx_price);
                out->eff_tx_amount = target->cost_basis;
            } else {
                out->eff_tx_price = resolve_positive_fallback_price(target, NULL);
                decimal_t amt = decimal_zero();
                if (decimal_mul(target->quantity, out->eff_tx_price, &amt) == DECIMAL_OK) {
                    decimal_round(amt, 2, ROUND_HALF_UP, &out->eff_tx_amount);
                }
                out->cost_fallback_warn = true;
            }
        }
        return;
    }

    decimal_t tol_money = decimal_from_parts(0, 1, 2); /* 0.01 */
    decimal_t tol_qty = decimal_from_parts(0, 1, 4);   /* 0.0001 */

    if (!is_investment) {
        decimal_t dv = decimal_zero();
        decimal_sub(target->market_value, existing->current_value, &dv);
        out->delta_cost_basis = dv;
        out->action = (decimal_cmp(decimal_abs(dv), tol_money) <= 0)
                          ? MF_HOLDING_ACT_UNCHANGED
                          : MF_HOLDING_ACT_UPDATE_VALUE;
        return;
    }

    decimal_sub(target->quantity, existing->quantity, &out->delta_quantity);
    decimal_sub(target->cost_basis, existing->cost_basis, &out->delta_cost_basis);

    if (decimal_cmp(out->delta_quantity, tol_qty) > 0) {
        out->action = MF_HOLDING_ACT_RECONCILE_BUY;
        if (decimal_is_positive(out->delta_cost_basis)) {
            decimal_div(out->delta_cost_basis,
                        out->delta_quantity,
                        6,
                        ROUND_HALF_UP,
                        &out->eff_tx_price);
            decimal_round(out->delta_cost_basis, 2, ROUND_HALF_UP, &out->eff_tx_amount);
        } else {
            out->eff_tx_price = resolve_positive_fallback_price(target, existing);
            decimal_t raw_amt = decimal_zero();
            if (decimal_mul(out->delta_quantity, out->eff_tx_price, &raw_amt) == DECIMAL_OK) {
                decimal_round(raw_amt, 2, ROUND_HALF_UP, &out->eff_tx_amount);
            }
            out->cost_fallback_warn = true;
        }
        return;
    }

    if (decimal_cmp(out->delta_quantity, decimal_neg(tol_qty)) < 0) {
        out->action = MF_HOLDING_ACT_RECONCILE_SELL;
        decimal_t sell_qty = decimal_abs(out->delta_quantity);
        out->eff_tx_price = resolve_positive_fallback_price(target, existing);
        decimal_t raw_amt = decimal_zero();
        if (decimal_mul(sell_qty, out->eff_tx_price, &raw_amt) == DECIMAL_OK) {
            decimal_round(raw_amt, 2, ROUND_HALF_UP, &out->eff_tx_amount);
        }
        return;
    }

    decimal_t d_nav = decimal_zero();
    decimal_sub(target->latest_nav, existing->net_value, &d_nav);
    bool cost_changed = (decimal_cmp(decimal_abs(out->delta_cost_basis), tol_money) > 0);
    bool nav_changed = (decimal_is_positive(target->latest_nav) &&
                        decimal_cmp(decimal_abs(d_nav), tol_qty) > 0);

    if (!cost_changed && !nav_changed) {
        out->action = MF_HOLDING_ACT_UNCHANGED;
        return;
    }

    out->action = MF_HOLDING_ACT_UPDATE_COST_OR_NAV_ONLY;
    if (existing->tx_count > 0 && cost_changed) {
        out->cost_drift_readonly_warn = true;
    }
}

const char*
mf_holding_verify_status_str(mf_holding_verify_status_t status)
{
    switch (status) {
        case MF_HOLDING_VERIFY_OK:
            return "ok";
        case MF_HOLDING_VERIFY_WARN:
            return "warn";
        case MF_HOLDING_VERIFY_MISMATCH:
            return "mismatch";
        default:
            return "unverified";
    }
}

const char*
mf_holding_action_str(mf_holding_action_t action)
{
    switch (action) {
        case MF_HOLDING_ACT_CREATE_INVESTMENT:
            return "create_investment";
        case MF_HOLDING_ACT_RECONCILE_BUY:
            return "reconcile_buy";
        case MF_HOLDING_ACT_RECONCILE_SELL:
            return "reconcile_sell";
        case MF_HOLDING_ACT_UPDATE_COST_OR_NAV_ONLY:
            return "update_cost_or_nav_only";
        case MF_HOLDING_ACT_CREATE_CASH:
            return "create_cash";
        case MF_HOLDING_ACT_UPDATE_VALUE:
            return "update_value";
        default:
            return "unchanged";
    }
}
