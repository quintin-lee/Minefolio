#include "application/import_export/holding_import_usecases.h"
#include "application/account/dtos.h"
#include "application/account/usecases.h"
#include "application/asset/commands.h"
#include "application/asset/dtos.h"
#include "application/asset/usecases.h"
#include "application/transaction/commands.h"
#include "application/transaction/dtos.h"
#include "application/transaction/usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/financial/decimal.h"
#include "domain/asset/rules.h"
#include "domain/holding_import/rules.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static void
safe_copy(char* dst, size_t cap, const char* src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

static void
read_json_decimal_str(const csilk_json_t* obj, const char* key, char* out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    char        buf[64] = {0};
    const char* val = db_get_decimal_str(obj, key, buf, sizeof(buf));
    if (val && val[0]) {
        safe_copy(out, cap, val);
    }
}

static bool
is_valid_ymd(const char* s)
{
    if (!s || strlen(s) < 10) {
        return false;
    }
    return isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[1]) &&
           isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3]) && s[4] == '-' &&
           isdigit((unsigned char)s[5]) && isdigit((unsigned char)s[6]) && s[7] == '-' &&
           isdigit((unsigned char)s[8]) && isdigit((unsigned char)s[9]);
}

static void
resolve_snapshot_date(const char* raw_date, char out[16])
{
    if (is_valid_ymd(raw_date)) {
        snprintf(out, 16, "%.10s", raw_date);
        return;
    }
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(out, 16, "%Y-%m-%d", &tm_now);
}

static void
record_affected_asset(holding_import_commit_result_t* res, int64_t asset_id)
{
    if (!res || asset_id <= 0) {
        return;
    }
    for (size_t i = 0; i < res->asset_id_count; i++) {
        if (res->asset_ids[i] == asset_id) {
            return;
        }
    }
    if (res->asset_id_count < sizeof(res->asset_ids) / sizeof(res->asset_ids[0])) {
        res->asset_ids[res->asset_id_count++] = asset_id;
    }
}

static int
fail_commit(csilk_db_pool_t*                pool,
            db_tx_scope_t*                  scope,
            holding_import_commit_result_t* out_res,
            int                             code,
            size_t                          item_idx,
            const char*                     msg)
{
    if (scope) {
        db_tx_scope_rollback(pool, scope);
    }
    out_res->code = code;
    out_res->created = 0;
    out_res->reconciled = 0;
    out_res->updated_cash = 0;
    out_res->asset_id_count = 0;
    snprintf(out_res->message,
             sizeof(out_res->message),
             "第 %zu 项提交失败: %s",
             item_idx + 1,
             msg ? msg : "未知错误");
    return -1;
}

int
holding_import_usecase_commit(void*                           raw_pool,
                                int64_t                         user_id,
                                int64_t                         ledger_id,
                                const csilk_json_t*             body,
                                holding_import_commit_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    csilk_db_pool_t* pool = (csilk_db_pool_t*)raw_pool;
    if (!pool || user_id <= 0 || !body || !csilk_json_is_object(body)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "请求体格式无效");
        return -1;
    }

    const char* batch_id = csilk_json_get_string(body, "batch_id");
    if (!batch_id || !batch_id[0]) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少 batch_id");
        return -1;
    }

    const csilk_json_t* items = csilk_json_get(body, "items");
    if (!items || !csilk_json_is_array(items)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "items 必须为数组");
        return -1;
    }

    int64_t body_lid = db_get_int(body, "ledger_id");
    if (ledger_id > 0 && body_lid > 0 && body_lid != ledger_id) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 请求账本与当前账本上下文不匹配");
        return -1;
    }
    int64_t eff_ledger_id = (ledger_id > 0) ? ledger_id : body_lid;
    if (eff_ledger_id <= 0) {
        eff_ledger_id = ledger_get_default(pool, user_id);
    }
    if (eff_ledger_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "无效账本");
        return -1;
    }

    {
        char commit_role[32] = {0};
        if (!ledger_get_user_role(
                pool, eff_ledger_id, user_id, commit_role, sizeof(commit_role)) ||
            (strcmp(commit_role, "owner") != 0 && strcmp(commit_role, "editor") != 0)) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 无当前账本写入权限");
            return -1;
        }
    }

    int64_t account_id = db_get_int(body, "account_id");
    if (account_id > 0) {
        if (account_usecase_check_permission(
                pool, eff_ledger_id, user_id, account_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 目标账户无写入权限");
            return -1;
        }
        account_usecase_result_t ac_res;
        if (account_usecase_get(pool, user_id, eff_ledger_id, account_id, NULL, &ac_res) !=
            0) {
            out_res->code = ac_res.code ? ac_res.code : 1003;
            snprintf(out_res->message,
                     sizeof(out_res->message),
                     "%s",
                     ac_res.message[0] ? ac_res.message : "目标账户不存在");
            return -1;
        }
    }

    char snapshot_date[16];
    resolve_snapshot_date(csilk_json_get_string(body, "snapshot_date"), snapshot_date);

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_holding_import_commit", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "开启数据库事务失败");
        return -1;
    }

    size_t n = csilk_json_array_size(items);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* it = csilk_json_array_get(items, i);
        if (!it || !csilk_json_is_object(it)) {
            return fail_commit(pool, &scope, out_res, 1002, i, "条目格式无效");
        }

        bool selected = csilk_json_get(it, "selected") ? db_get_bool(it, "selected") : true;
        const char* action = csilk_json_get_string(it, "action");
        if (!selected || !action || !action[0] || strcmp(action, "unchanged") == 0 ||
            strcmp(action, "skip") == 0) {
            out_res->skipped++;
            continue;
        }

        int64_t     idx = csilk_json_get(it, "index") ? db_get_int(it, "index") : (int64_t)i;
        int64_t     matched_asset_id = db_get_int(it, "matched_asset_id");
        int64_t     category_id = db_get_int(it, "category_id");
        const char* name = csilk_json_get_string(it, "name");
        if (!name || !name[0]) {
            name = csilk_json_get_string(it, "raw_name");
        }
        const char* symbol = csilk_json_get_string(it, "symbol");
        const char* quote_source = csilk_json_get_string(it, "quote_source");
        const char* asset_type = csilk_json_get_string(it, "asset_type");
        const char* currency = csilk_json_get_string(it, "currency");
        if (!currency || !currency[0]) {
            currency = "CNY";
        }

        char t_qty_s[64], t_cost_s[64], t_mv_s[64], t_nav_s[64];
        read_json_decimal_str(it, "target_quantity", t_qty_s, sizeof(t_qty_s));
        read_json_decimal_str(it, "target_cost_basis", t_cost_s, sizeof(t_cost_s));
        read_json_decimal_str(it, "target_market_value", t_mv_s, sizeof(t_mv_s));
        read_json_decimal_str(it, "latest_nav", t_nav_s, sizeof(t_nav_s));

        mf_holding_derived_t target = {0};
        mf_holding_import_parse_decimal(t_qty_s, &target.quantity);
        mf_holding_import_parse_decimal(t_cost_s, &target.cost_basis);
        mf_holding_import_parse_decimal(t_mv_s, &target.market_value);
        mf_holding_import_parse_decimal(t_nav_s, &target.latest_nav);

        char idem_key[128];
        snprintf(idem_key, sizeof(idem_key), "holding_sync:%.80s:%lld", batch_id, (long long)idx);

        if (strcmp(action, "create_investment") == 0) {
            if (category_id <= 0 || !name || !name[0] || !decimal_is_positive(target.quantity)) {
                return fail_commit(
                    pool, &scope, out_res, 1002, i, "新建投资持仓缺少分类、名称或有效份额");
            }
            if (tx_find_id_by_idempotency_key(pool, user_id, idem_key) > 0) {
                out_res->skipped++;
                continue;
            }

            mf_holding_diff_t diff;
            mf_holding_import_compute_diff(&target, NULL, true, &diff);
            char eff_p[64], eff_a[64], qty_clean[64], nav_clean[64];
            decimal_to_string_fixed(diff.eff_tx_price, 6, eff_p, sizeof(eff_p));
            decimal_to_string_fixed(diff.eff_tx_amount, 2, eff_a, sizeof(eff_a));
            decimal_to_string_fixed(target.quantity, 4, qty_clean, sizeof(qty_clean));
            decimal_to_string_fixed(
                decimal_is_positive(target.latest_nav) ? target.latest_nav : diff.eff_tx_price,
                4,
                nav_clean,
                sizeof(nav_clean));

            create_asset_cmd_t acmd = {
                .user_id = user_id,
                .ledger_id = eff_ledger_id,
                .category_id = category_id,
                .account_id = account_id,
                .name = name,
                .currency = currency,
                .quantity_str = "0",
                .cost_basis_str = "0",
                .net_value_str = nav_clean,
                .symbol = symbol,
                .quote_source = quote_source,
            };
            asset_usecase_result_t ares;
            if (asset_usecase_create(pool, &acmd, &ares) != 0 || ares.id <= 0) {
                return fail_commit(
                    pool, &scope, out_res, ares.code ? ares.code : 1002, i, ares.message);
            }

            create_tx_cmd_t tcmd = {
                .user_id = user_id,
                .ledger_id = eff_ledger_id,
                .asset_id = ares.id,
                .linked_asset_id = 0,
                .category_id = 0,
                .type = "buy",
                .amount_str = eff_a,
                .price_str = eff_p,
                .quantity_str = qty_clean,
                .fee_str = "0",
                .currency = currency,
                .note = "[持仓导入] 截图期初建仓",
                .date = snapshot_date,
                .idempotency_key = idem_key,
                .is_opening = true,
            };
            tx_usecase_result_t tres;
            if (tx_usecase_create(pool, &tcmd, &tres) != 0) {
                return fail_commit(
                    pool, &scope, out_res, tres.code ? tres.code : 1002, i, tres.message);
            }

            if (decimal_is_positive(target.latest_nav) &&
                decimal_cmp(target.latest_nav, diff.eff_tx_price) != 0) {
                update_asset_cmd_t ucmd = {
                    .user_id = user_id,
                    .id = ares.id,
                    .has_net_value = true,
                    .net_value_str = nav_clean,
                };
                asset_usecase_result_t ures;
                if (asset_usecase_update(pool, &ucmd, &ures) != 0) {
                    return fail_commit(
                        pool, &scope, out_res, ures.code ? ures.code : 1004, i, ures.message);
                }
            }

            record_affected_asset(out_res, ares.id);
            out_res->created++;
        } else if (strcmp(action, "reconcile_buy") == 0 || strcmp(action, "reconcile_sell") == 0 ||
                   strcmp(action, "update_cost_or_nav_only") == 0) {
            if (matched_asset_id <= 0) {
                return fail_commit(pool, &scope, out_res, 1002, i, "校准持仓缺少 matched_asset_id");
            }
            if ((strcmp(action, "reconcile_buy") == 0 || strcmp(action, "reconcile_sell") == 0) &&
                tx_find_id_by_idempotency_key(pool, user_id, idem_key) > 0) {
                out_res->skipped++;
                continue;
            }

            csilk_json_t* live_rows = asset_get_raw(pool, user_id, matched_asset_id);
            if (!live_rows || csilk_json_array_size(live_rows) == 0) {
                if (live_rows) {
                    csilk_json_free(live_rows);
                }
                return fail_commit(pool, &scope, out_res, 1003, i, "匹配的目标资产不存在");
            }
            const csilk_json_t*   lr = csilk_json_array_get(live_rows, 0);
            int64_t               tgt_ledger_id = db_get_int(lr, "ledger_id");
            int64_t               tgt_acct_id = db_get_int(lr, "account_id");
            if (tgt_ledger_id != eff_ledger_id) {
                csilk_json_free(live_rows);
                return fail_commit(
                    pool, &scope, out_res, 1004, i, "Forbidden: 目标资产不属于当前账本");
            }
            if (account_id > 0 && tgt_acct_id != account_id) {
                csilk_json_free(live_rows);
                return fail_commit(
                    pool, &scope, out_res, 1004, i, "Forbidden: 目标资产不属于选定账户");
            }
            if (account_usecase_check_permission(
                    pool, eff_ledger_id, user_id, tgt_acct_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                csilk_json_free(live_rows);
                return fail_commit(
                    pool, &scope, out_res, 1004, i, "Forbidden: 目标资产所属账户无写入权限");
            }
            mf_holding_existing_t ex = {0};
            ex.asset_id = matched_asset_id;
            safe_copy(ex.name, sizeof(ex.name), csilk_json_get_string(lr, "name"));
            safe_copy(ex.symbol, sizeof(ex.symbol), csilk_json_get_string(lr, "symbol"));
            safe_copy(ex.asset_type, sizeof(ex.asset_type), csilk_json_get_string(lr, "asset_type"));
            ex.quantity = db_get_decimal(lr, "quantity");
            ex.cost_basis = db_get_decimal(lr, "cost_basis");
            ex.net_value = db_get_decimal(lr, "net_value");
            ex.current_value = db_get_decimal(lr, "current_value");
            ex.tx_count = asset_count_transactions(pool, user_id, matched_asset_id);
            csilk_json_free(live_rows);

            bool              is_inv = mf_asset_is_investment_type_str(ex.asset_type);
            mf_holding_diff_t diff;
            mf_holding_import_compute_diff(&target, &ex, is_inv, &diff);

            if (diff.action == MF_HOLDING_ACT_UNCHANGED) {
                out_res->skipped++;
                continue;
            }

            if (diff.action == MF_HOLDING_ACT_RECONCILE_BUY ||
                diff.action == MF_HOLDING_ACT_RECONCILE_SELL) {
                const char* tx_type =
                    (diff.action == MF_HOLDING_ACT_RECONCILE_BUY) ? "buy" : "sell";
                char q_abs[64], eff_p[64], eff_a[64];
                decimal_to_string_fixed(
                    decimal_abs(diff.delta_quantity), 4, q_abs, sizeof(q_abs));
                decimal_to_string_fixed(diff.eff_tx_price, 6, eff_p, sizeof(eff_p));
                decimal_to_string_fixed(diff.eff_tx_amount, 2, eff_a, sizeof(eff_a));

                create_tx_cmd_t tcmd = {
                    .user_id = user_id,
                    .ledger_id = eff_ledger_id,
                    .asset_id = matched_asset_id,
                    .linked_asset_id = 0,
                    .category_id = 0,
                    .type = tx_type,
                    .amount_str = eff_a,
                    .price_str = eff_p,
                    .quantity_str = q_abs,
                    .fee_str = "0",
                    .currency = currency,
                    .note = "[持仓校准] 截图同步",
                    .date = snapshot_date,
                    .idempotency_key = idem_key,
                    .is_opening = false,
                };
                tx_usecase_result_t tres;
                if (tx_usecase_create(pool, &tcmd, &tres) != 0) {
                    return fail_commit(
                        pool, &scope, out_res, tres.code ? tres.code : 1002, i, tres.message);
                }

                if (decimal_is_positive(target.latest_nav)) {
                    char nav_clean[64];
                    decimal_to_string_fixed(target.latest_nav, 4, nav_clean, sizeof(nav_clean));
                    update_asset_cmd_t ucmd = {
                        .user_id = user_id,
                        .id = matched_asset_id,
                        .has_net_value = true,
                        .net_value_str = nav_clean,
                    };
                    asset_usecase_result_t ures;
                    if (asset_usecase_update(pool, &ucmd, &ures) != 0) {
                        return fail_commit(
                            pool, &scope, out_res, ures.code ? ures.code : 1004, i, ures.message);
                    }
                }
                record_affected_asset(out_res, matched_asset_id);
                out_res->reconciled++;
            } else if (diff.action == MF_HOLDING_ACT_UPDATE_COST_OR_NAV_ONLY) {
                char qty_clean[64], cost_clean[64], nav_clean[64];
                decimal_to_string_fixed(target.quantity, 4, qty_clean, sizeof(qty_clean));
                decimal_to_string_fixed(target.cost_basis, 2, cost_clean, sizeof(cost_clean));
                decimal_to_string_fixed(target.latest_nav, 4, nav_clean, sizeof(nav_clean));

                update_asset_cmd_t ucmd = {
                    .user_id = user_id,
                    .id = matched_asset_id,
                };
                if (ex.tx_count == 0) {
                    ucmd.has_quantity = true;
                    ucmd.quantity_str = qty_clean;
                    ucmd.has_cost_basis = true;
                    ucmd.cost_basis_str = cost_clean;
                    if (decimal_is_positive(target.latest_nav)) {
                        ucmd.has_net_value = true;
                        ucmd.net_value_str = nav_clean;
                    }
                } else {
                    /* Option A invariant: preserve ledger_rebuild cost_basis when tx history exists */
                    if (!decimal_is_positive(target.latest_nav)) {
                        out_res->skipped++;
                        continue;
                    }
                    ucmd.has_net_value = true;
                    ucmd.net_value_str = nav_clean;
                }
                asset_usecase_result_t ures;
                if (asset_usecase_update(pool, &ucmd, &ures) != 0) {
                    return fail_commit(
                        pool, &scope, out_res, ures.code ? ures.code : 1004, i, ures.message);
                }
                record_affected_asset(out_res, matched_asset_id);
                out_res->reconciled++;
            }
        } else if (strcmp(action, "create_cash") == 0) {
            if (category_id <= 0 || !name || !name[0] || !t_mv_s[0]) {
                return fail_commit(pool, &scope, out_res, 1002, i, "新建现金/理财缺少分类、名称或金额");
            }
            int64_t       acct_cnt = 0;
            csilk_json_t* existing_arr =
                asset_list(pool, user_id, user_id, eff_ledger_id, 1, 500, NULL, account_id, &acct_cnt);
            bool already_created = false;
            if (existing_arr && csilk_json_is_array(existing_arr)) {
                size_t ecnt = csilk_json_array_size(existing_arr);
                for (size_t j = 0; j < ecnt; j++) {
                    const csilk_json_t* ea = csilk_json_array_get(existing_arr, j);
                    const char*         enote = csilk_json_get_string(ea, "note");
                    if (enote && strstr(enote, idem_key) != NULL) {
                        already_created = true;
                        break;
                    }
                }
                csilk_json_free(existing_arr);
            }
            if (already_created) {
                out_res->skipped++;
                continue;
            }
            char mv_clean[64];
            char cash_note[192];
            decimal_to_string_fixed(target.market_value, 2, mv_clean, sizeof(mv_clean));
            snprintf(cash_note, sizeof(cash_note), "[持仓导入] 截图建仓 (%s)", idem_key);
            create_asset_cmd_t acmd = {
                .user_id = user_id,
                .ledger_id = eff_ledger_id,
                .category_id = category_id,
                .account_id = account_id,
                .name = name,
                .current_value_str = mv_clean,
                .currency = currency,
                .note = cash_note,
                .idempotency_key = idem_key,
            };
            asset_usecase_result_t ares;
            if (asset_usecase_create(pool, &acmd, &ares) != 0 || ares.id <= 0) {
                return fail_commit(
                    pool, &scope, out_res, ares.code ? ares.code : 1002, i, ares.message);
            }
            record_affected_asset(out_res, ares.id);
            out_res->created++;
        } else if (strcmp(action, "update_value") == 0) {
            if (matched_asset_id <= 0 || !t_mv_s[0]) {
                return fail_commit(pool, &scope, out_res, 1002, i, "更新市值缺少资产 ID 或金额");
            }
            csilk_json_t* val_rows = asset_get_raw(pool, user_id, matched_asset_id);
            if (!val_rows || csilk_json_array_size(val_rows) == 0) {
                if (val_rows) {
                    csilk_json_free(val_rows);
                }
                return fail_commit(pool, &scope, out_res, 1003, i, "匹配的目标资产不存在");
            }
            const csilk_json_t* vr = csilk_json_array_get(val_rows, 0);
            int64_t             v_ledger_id = db_get_int(vr, "ledger_id");
            int64_t             v_acct_id = db_get_int(vr, "account_id");
            const char*         v_atype = csilk_json_get_string(vr, "asset_type");
            bool                v_is_inv = mf_asset_is_investment_type_str(v_atype);
            csilk_json_free(val_rows);
            if (v_ledger_id != eff_ledger_id) {
                return fail_commit(
                    pool, &scope, out_res, 1004, i, "Forbidden: 目标资产不属于当前账本");
            }
            if (account_id > 0 && v_acct_id != account_id) {
                return fail_commit(
                    pool, &scope, out_res, 1004, i, "Forbidden: 目标资产不属于选定账户");
            }
            if (account_usecase_check_permission(
                    pool, eff_ledger_id, user_id, v_acct_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
                return fail_commit(
                    pool, &scope, out_res, 1004, i, "Forbidden: 目标资产所属账户无写入权限");
            }
            if (v_is_inv) {
                return fail_commit(
                    pool, &scope, out_res, 1002, i, "投资持仓资产请使用份额/净值对账更新");
            }
            char mv_clean[64];
            decimal_to_string_fixed(target.market_value, 2, mv_clean, sizeof(mv_clean));
            update_asset_cmd_t ucmd = {
                .user_id = user_id,
                .id = matched_asset_id,
                .current_value_str = mv_clean,
            };
            asset_usecase_result_t ures;
            if (asset_usecase_update(pool, &ucmd, &ures) != 0) {
                return fail_commit(
                    pool, &scope, out_res, ures.code ? ures.code : 1004, i, ures.message);
            }
            record_affected_asset(out_res, matched_asset_id);
            out_res->updated_cash++;
        } else {
            return fail_commit(pool, &scope, out_res, 1002, i, "未知对账动作类型");
        }
        (void)asset_type;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交数据库事务失败");
        return -1;
    }

    for (size_t k = 0; k < out_res->asset_id_count; k++) {
        ledger_snapshot_invalidate_from(pool, user_id, out_res->asset_ids[k], snapshot_date);
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
