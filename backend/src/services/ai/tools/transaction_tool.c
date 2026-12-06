#include "services/ai/tools/transaction_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/account/usecases.h"
#include "application/transaction/usecases.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "transaction_tool_internal.h"

static char*
exec_confirm_proposed_transaction(const ai_tool_t*         tool,
                                  const ai_tool_context_t* ctx,
                                  const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_transaction", args);
    if (verr) {
        return verr;
    }

    const char* tx_type = args ? csilk_json_get_string(args, "transaction_type") : NULL;
    char        amount_buf[64] = {0};
    char        qty_buf[64] = {0};
    char        price_buf[64] = {0};
    char        fee_buf[64] = {0};
    const char* amount_str =
        args ? db_get_decimal_str(args, "amount", amount_buf, sizeof(amount_buf)) : NULL;
    int64_t     asset_id = args ? db_get_int(args, "asset_id") : 0;
    int64_t     linked_id = args ? db_get_int(args, "linked_asset_id") : 0;
    const char* quantity_str =
        args ? db_get_decimal_str(args, "quantity", qty_buf, sizeof(qty_buf)) : NULL;
    const char* price_str =
        args ? db_get_decimal_str(args, "price", price_buf, sizeof(price_buf)) : NULL;
    const char* fee_str = args ? db_get_decimal_str(args, "fee", fee_buf, sizeof(fee_buf)) : NULL;
    const char* date = args ? csilk_json_get_string(args, "date") : NULL;
    const char* note = args ? csilk_json_get_string(args, "note") : "";

    char date_buf[32];
    if (!date || !date[0]) {
        ai_tool_today_str(date_buf, sizeof(date_buf));
        date = date_buf;
    }

    int64_t arg_lid = args ? db_get_int(args, "ledger_id") : 0;
    int64_t meta_lid = (ctx && ctx->metadata) ? db_get_int(ctx->metadata, "ledger_id") : 0;
    bool    meta_explicit =
        (ctx && ctx->metadata) ? csilk_json_get_bool(ctx->metadata, "ledger_id_explicit") : false;
    int64_t explicit_lid = arg_lid > 0 ? arg_lid : (meta_explicit ? meta_lid : 0);

    int64_t acct_lid = 0, acct_id = 0;
    if (asset_get_ledger_and_account(ctx->pool, asset_id, &acct_lid, &acct_id) != 0) {
        return ai_tool_json_error("asset not found", 1003);
    }
    if (explicit_lid > 0 && acct_lid > 0 && explicit_lid != acct_lid) {
        return ai_tool_json_error("Forbidden: 账本与资产所属账本不一致", 1004);
    }

    int64_t ledger_id = acct_lid > 0 ? acct_lid : (arg_lid > 0 ? arg_lid : meta_lid);
    if (ledger_id <= 0) {
        ledger_id = ledger_get_default((csilk_db_pool_t*)ctx->pool, ctx->user_id);
    }

    char eff_cur[16] = "CNY";
    asset_get_currency_for_user(ctx->pool, ctx->user_id, asset_id, eff_cur, sizeof(eff_cur));

    create_tx_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = ledger_id,
        .asset_id = asset_id,
        .linked_asset_id = linked_id,
        .category_id = 0,
        .type = tx_type,
        .amount_str = amount_str,
        .price_str = price_str,
        .quantity_str = quantity_str,
        .fee_str = fee_str,
        .currency = eff_cur,
        .note = (note && note[0]) ? note : "AI 交易确认",
        .date = date,
        .source_type = NULL,
    };
    tx_usecase_result_t tres = {0};
    if (tx_usecase_create(ctx->pool, &cmd, &tres) != 0 || tres.code != 0) {
        return ai_tool_json_error(tres.message[0] ? tres.message : "创建交易失败",
                                  tres.code ? tres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)tres.created_id);
    csilk_json_add_string(res, "message", "交易已入库，资产持仓与关联资金余额已同步更新");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_update_transaction(const ai_tool_t*         tool,
                                const ai_tool_context_t* ctx,
                                const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t tx_id = args ? db_get_int(args, "tx_id") : 0;
    if (tx_id <= 0 && args) {
        tx_id = db_get_int(args, "id");
    }
    if (tx_id <= 0) {
        return ai_tool_json_error("missing tx_id", 1002);
    }

    csilk_json_t* old_rows = tx_get_old((csilk_db_pool_t*)ctx->pool, ctx->user_id, tx_id);
    if (!old_rows || csilk_json_array_size(old_rows) == 0) {
        if (old_rows) {
            csilk_json_free(old_rows);
        }
        return ai_tool_json_error("交易记录不存在或无权限", 1003);
    }
    const csilk_json_t* cur = csilk_json_array_get(old_rows, 0);

    int64_t     cur_lid = db_get_int(cur, "ledger_id");
    int64_t     cur_aid_chk = db_get_int(cur, "asset_id");
    char*       gerr = ai_tool_guard_asset_access(ctx, args, cur_lid, cur_aid_chk);
    if (gerr) {
        csilk_json_free(old_rows);
        return gerr;
    }
    const char* cur_type = csilk_json_get_string(cur, "transaction_type");
    if (!cur_type || !cur_type[0]) {
        cur_type = csilk_json_get_string(cur, "type");
    }
    if (!cur_type) {
        cur_type = "";
    }
    if (strcmp(cur_type, "transfer_in") == 0 || strcmp(cur_type, "transfer_out") == 0) {
        csilk_json_free(old_rows);
        return ai_tool_json_error("转账记录不支持局部编辑，请删除后重新创建", 1002);
    }

    int64_t     cur_asset_id = db_get_int(cur, "asset_id");
    int64_t     cur_linked_id = db_get_int(cur, "linked_asset_id");
    double      cur_amt = db_get_num(cur, "amount");
    double      cur_qty = db_get_num(cur, "quantity");
    double      cur_price = db_get_num(cur, "price_per_unit");
    double      cur_fee = db_get_num(cur, "fee");
    const char* cur_cur =
        csilk_json_get_string(cur, "currency") ? csilk_json_get_string(cur, "currency") : "CNY";
    const char* cur_date = csilk_json_get_string(cur, "transaction_date")
                               ? csilk_json_get_string(cur, "transaction_date")
                               : "";
    const char* cur_note =
        csilk_json_get_string(cur, "note") ? csilk_json_get_string(cur, "note") : "";

    const char* in_type = args ? csilk_json_get_string(args, "transaction_type") : NULL;
    const char* new_type = (in_type && in_type[0]) ? in_type : cur_type;
    double new_amt = (args && csilk_json_get(args, "amount") && db_get_num(args, "amount") > 0.0)
                         ? db_get_num(args, "amount")
                         : cur_amt;
    double new_qty =
        (args && csilk_json_get(args, "quantity")) ? db_get_num(args, "quantity") : cur_qty;
    double new_price =
        (args && csilk_json_get(args, "price")) ? db_get_num(args, "price") : cur_price;
    double      new_fee = (args && csilk_json_get(args, "fee")) ? db_get_num(args, "fee") : cur_fee;
    const char* in_date = args ? csilk_json_get_string(args, "date") : NULL;
    const char* new_date = (in_date && in_date[0]) ? in_date : cur_date;
    const char* in_note = args ? csilk_json_get_string(args, "note") : NULL;
    const char* new_note =
        (args && csilk_json_get(args, "note")) ? (in_note ? in_note : "") : cur_note;

    int64_t       tot_a = 0;
    csilk_json_t* assets =
        mf_ai_repo_asset_list_ledger(ctx->pool, ctx->user_id, cur_lid, 1, 200, NULL, &tot_a);
    int64_t       new_asset_id = cur_asset_id;
    char          cur_asset_name[128] = {0}, new_asset_name[128] = {0};
    match_asset_strict(
        assets, cur_asset_id, NULL, &new_asset_id, cur_asset_name, sizeof(cur_asset_name));
    snprintf(new_asset_name, sizeof(new_asset_name), "%s", cur_asset_name);

    int64_t     in_aid = args ? db_get_int(args, "asset_id") : 0;
    const char* in_aname = args ? csilk_json_get_string(args, "asset_name") : NULL;
    if (in_aid > 0 || (in_aname && in_aname[0])) {
        if (!match_asset_strict(
                assets, in_aid, in_aname, &new_asset_id, new_asset_name, sizeof(new_asset_name))) {
            if (assets) {
                csilk_json_free(assets);
            }
            csilk_json_free(old_rows);
            return ai_tool_json_error("未匹配到目标资产", 1003);
        }
    }
    if (assets) {
        csilk_json_free(assets);
    }

    csilk_json_t* diff = csilk_json_array();
    ai_tool_diff_add(diff, "transaction_type", "交易类型", cur_type, new_type, false);
    ai_tool_diff_add_num(diff, "amount", "交易金额", cur_amt, new_amt, "¥", 2, true);
    ai_tool_diff_add(diff, "asset_name", "目标资产", cur_asset_name, new_asset_name, false);
    ai_tool_diff_add_num(diff, "quantity", "份额", cur_qty, new_qty, "", 4, false);
    ai_tool_diff_add_num(diff, "price", "单价", cur_price, new_price, "¥", 4, true);
    ai_tool_diff_add_num(diff, "fee", "手续费", cur_fee, new_fee, "¥", 2, true);
    ai_tool_diff_add(diff, "date", "交易日期", cur_date, new_date, false);
    ai_tool_diff_add(diff, "note", "备注", cur_note, new_note, false);

    if (csilk_json_array_size(diff) == 0) {
        csilk_json_free(diff);
        csilk_json_free(old_rows);
        return ai_tool_json_error("未检测到交易字段变更", 1002);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "tx_id", (double)tx_id);
    csilk_json_add_number(proposed_args, "ledger_id", (double)cur_lid);
    csilk_json_add_string(proposed_args, "transaction_type", new_type);
    csilk_json_add_number(proposed_args, "amount", new_amt);
    csilk_json_add_number(proposed_args, "asset_id", (double)new_asset_id);
    csilk_json_add_number(proposed_args, "linked_asset_id", (double)cur_linked_id);
    csilk_json_add_number(proposed_args, "quantity", new_qty);
    csilk_json_add_number(proposed_args, "price", new_price);
    csilk_json_add_number(proposed_args, "fee", new_fee);
    csilk_json_add_string(proposed_args, "currency", cur_cur);
    csilk_json_add_string(proposed_args, "date", new_date);
    csilk_json_add_string(proposed_args, "note", new_note);

    char summary[192];
    snprintf(summary,
             sizeof(summary),
             "交易 #%lld · %s %s ¥%.2f",
             (long long)tx_id,
             cur_asset_name[0] ? cur_asset_name : "资产",
             cur_type,
             cur_amt);
    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "update");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "diff", diff);

    csilk_json_free(old_rows);

    ai_risk_level_t risk = (new_amt >= 50000.0) ? AI_RISK_CRITICAL : AI_RISK_HIGH;
    char*           out = ai_tool_propose_finalize(ctx,
                                         "update_transaction",
                                         "confirm_proposed_update_transaction",
                                         risk,
                                         proposed_args,
                                         extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_update_transaction(const ai_tool_t*         tool,
                                         const ai_tool_context_t* ctx,
                                         const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_update_transaction", args);
    if (verr) {
        return verr;
    }

    int64_t aid = db_get_int(args, "asset_id");
    int64_t lid = db_get_int(args, "ledger_id");
    int64_t tx_id_chk = db_get_int(args, "tx_id");
    {
        csilk_json_t* old_rows = tx_get_old((csilk_db_pool_t*)ctx->pool, ctx->user_id, tx_id_chk);
        if (!old_rows || csilk_json_array_size(old_rows) == 0) {
            if (old_rows) csilk_json_free(old_rows);
            return ai_tool_json_error("交易记录不存在或无权限", 1003);
        }
        const csilk_json_t* cur = csilk_json_array_get(old_rows, 0);
        char* gerr = ai_tool_guard_asset_access(
            ctx, args, lid > 0 ? lid : db_get_int(cur, "ledger_id"), db_get_int(cur, "asset_id"));
        csilk_json_free(old_rows);
        if (gerr) {
            return gerr;
        }
    }
    char            amount_buf[64] = {0};
    char            price_buf[64] = {0};
    char            qty_buf[64] = {0};
    char            fee_buf[64] = {0};
    update_tx_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = lid,
        .tx_id = db_get_int(args, "tx_id"),
        .asset_id = aid,
        .has_asset_id = (aid > 0),
        .linked_asset_id = db_get_int(args, "linked_asset_id"),
        .has_linked_asset_id = true,
        .category_id = 0,
        .type = csilk_json_get_string(args, "transaction_type"),
        .amount_str =
            args ? db_get_decimal_str(args, "amount", amount_buf, sizeof(amount_buf)) : NULL,
        .price_str = args ? db_get_decimal_str(args, "price", price_buf, sizeof(price_buf)) : NULL,
        .quantity_str =
            args ? db_get_decimal_str(args, "quantity", qty_buf, sizeof(qty_buf)) : NULL,
        .fee_str = args ? db_get_decimal_str(args, "fee", fee_buf, sizeof(fee_buf)) : NULL,
        .currency = csilk_json_get_string(args, "currency"),
        .note = csilk_json_get_string(args, "note"),
        .date = csilk_json_get_string(args, "date"),
    };
    tx_usecase_result_t tres = {0};
    if (tx_usecase_update(ctx->pool, &cmd, &tres) != 0 || tres.code != 0) {
        return ai_tool_json_error(tres.message[0] ? tres.message : "更新交易失败",
                                  tres.code ? tres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)cmd.tx_id);
    csilk_json_add_string(res, "message", "交易已更新，持仓与关联资金余额已重新回放");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_delete_transaction(const ai_tool_t*         tool,
                                const ai_tool_context_t* ctx,
                                const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t tx_id = args ? db_get_int(args, "tx_id") : 0;
    if (tx_id <= 0 && args) {
        tx_id = db_get_int(args, "id");
    }
    if (tx_id <= 0) {
        return ai_tool_json_error("missing tx_id", 1002);
    }

    csilk_json_t* old_rows = tx_get_old((csilk_db_pool_t*)ctx->pool, ctx->user_id, tx_id);
    if (!old_rows || csilk_json_array_size(old_rows) == 0) {
        if (old_rows) {
            csilk_json_free(old_rows);
        }
        return ai_tool_json_error("交易记录不存在或无权限", 1003);
    }
    const csilk_json_t* cur = csilk_json_array_get(old_rows, 0);
    int64_t             cur_lid = db_get_int(cur, "ledger_id");
    int64_t             cur_aid = db_get_int(cur, "asset_id");
    char*               gerr = ai_tool_guard_asset_access(ctx, args, cur_lid, cur_aid);
    if (gerr) {
        csilk_json_free(old_rows);
        return gerr;
    }
    const char*         cur_type = csilk_json_get_string(cur, "transaction_type");
    if (!cur_type || !cur_type[0]) {
        cur_type = csilk_json_get_string(cur, "type");
    }
    if (!cur_type) {
        cur_type = "—";
    }
    double      cur_amt = db_get_num(cur, "amount");
    const char* cur_date = csilk_json_get_string(cur, "transaction_date")
                               ? csilk_json_get_string(cur, "transaction_date")
                               : "—";
    const char* cur_note =
        csilk_json_get_string(cur, "note") ? csilk_json_get_string(cur, "note") : "";

    char          aname[128] = {0};
    int64_t       tot_a = 0;
    csilk_json_t* assets =
        mf_ai_repo_asset_list_ledger(ctx->pool, ctx->user_id, cur_lid, 1, 200, NULL, &tot_a);
    match_asset_strict(assets, cur_aid, NULL, NULL, aname, sizeof(aname));
    if (assets) {
        csilk_json_free(assets);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "tx_id", (double)tx_id);

    char amt_buf[64], summary[256];
    snprintf(amt_buf, sizeof(amt_buf), "¥%.2f", cur_amt);
    snprintf(summary,
             sizeof(summary),
             "删除交易 #%lld · %s %s %s",
             (long long)tx_id,
             aname[0] ? aname : "资产",
             cur_type,
             amt_buf);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "交易类型", cur_type, false);
    ai_tool_detail_add(details, "金额", amt_buf, true);
    ai_tool_detail_add(details, "资产", aname[0] ? aname : "—", false);
    ai_tool_detail_add(details, "日期", cur_date, false);
    if (cur_note[0]) {
        ai_tool_detail_add(details, "备注", cur_note, false);
    }

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "delete");
    csilk_json_add_string(extra, "risk_level", "high");
    csilk_json_add_string(
        extra, "danger_warning", "删除将同步回滚资产持仓/余额、关联手续费及历史快照，且不可撤销");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "target_details", details);

    csilk_json_free(old_rows);

    char* out = ai_tool_propose_finalize(ctx,
                                         "delete_transaction",
                                         "confirm_proposed_delete_transaction",
                                         AI_RISK_HIGH,
                                         proposed_args,
                                         extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_delete_transaction(const ai_tool_t*         tool,
                                         const ai_tool_context_t* ctx,
                                         const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_delete_transaction", args);
    if (verr) {
        return verr;
    }

    int64_t target_tx_id = db_get_int(args, "tx_id");
    {
        csilk_json_t* old_rows =
            tx_get_old((csilk_db_pool_t*)ctx->pool, ctx->user_id, target_tx_id);
        if (!old_rows || csilk_json_array_size(old_rows) == 0) {
            if (old_rows) csilk_json_free(old_rows);
            return ai_tool_json_error("交易记录不存在或无权限", 1003);
        }
        const csilk_json_t* cur = csilk_json_array_get(old_rows, 0);
        char*               gerr =
            ai_tool_guard_asset_access(ctx, args, db_get_int(cur, "ledger_id"), db_get_int(cur, "asset_id"));
        csilk_json_free(old_rows);
        if (gerr) {
            return gerr;
        }
    }
    delete_tx_cmd_t cmd = {
        .user_id = ctx->user_id,
        .tx_id = target_tx_id,
    };
    tx_usecase_result_t tres = {0};
    if (tx_usecase_delete(ctx->pool, &cmd, &tres) != 0 || tres.code != 0) {
        return ai_tool_json_error(tres.message[0] ? tres.message : "删除交易失败",
                                  tres.code ? tres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)cmd.tx_id);
    csilk_json_add_string(res, "message", "交易已删除，持仓、关联转账/手续费与余额已同步回滚");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_transaction_tool_specs[] = {
    {
     .name = "get_transactions",
     .description = "查询当前用户的交易明细流水，支持按交易类型、日期与分页筛选",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_transactions,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM(
                    "transaction_type",
                    "string",
                    "交易类型：income, expense, transfer_in, transfer_out, buy, sell, dividend"),
                AI_TOOL_PARAM("page", "integer", "当前页码，默认 1"),
                AI_TOOL_PARAM("page_size", "integer", "每页条数，默认 20"),
            }, },
    {
     .name = "get_expense_trend",
     .description = "查询过去若干月的月度收支走势、储蓄结余与月均消费基准",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_expense_trend,
     .param_count = 1,
     .params =
            {
                AI_TOOL_PARAM("months", "integer", "查询过去 N 个月的收支走势，默认 6"),
            }, },
    {
     .name = "propose_transaction",
     .description =
            "拟录入投资或资产交易（买入/卖出/分红/利息/费用），自动匹配标的资产与关联资金"
            "账户并生成防篡改确认草案；成功后须输出 ```action 卡片（action_type: "
            "transaction）由用户确认后入库", .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_transaction,
     .param_count = 11,
     .params =
            {
                AI_TOOL_PARAM_ENUM("transaction_type",
                                   "交易类型：buy, sell, dividend, interest, fee, income, expense",
                                   true,
                                   "buy",
                                   "sell",
                                   "dividend",
                                   "interest",
                                   "fee",
                                   "income",
                                   "expense"),
                AI_TOOL_PARAM_REQ("amount", "number", "交易总金额（必须大于 0）"),
                AI_TOOL_PARAM("asset_id", "integer", "目标资产 ID（与 asset_name 二选一）"),
                AI_TOOL_PARAM("asset_name", "string", "目标资产名称（如 沪深300ETF、招商银行）"),
                AI_TOOL_PARAM("linked_asset_id", "integer", "可选关联扣款/收款资金账户 ID"),
                AI_TOOL_PARAM("linked_asset_name", "string", "可选关联扣款/收款资金账户名称"),
                AI_TOOL_PARAM("quantity", "number", "成交份额/股数（买卖投资标的时建议填写）"),
                AI_TOOL_PARAM("price",
                              "number",
                              "成交单价（不填时若填了 quantity 将自动按 amount/quantity 计算）"),
                AI_TOOL_PARAM("fee", "number", "手续费金额，默认 0"),
                AI_TOOL_PARAM("date", "string", "交易日期 YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS，默认今天"),
                AI_TOOL_PARAM("note", "string", "交易备注"),
            }, },
    {
     .name = "confirm_proposed_transaction",
     .description = "用户确认执行投资/资产交易，校验确认令牌后原子入库并更新持仓与余额",
     .action_type = "transaction",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_transaction,
     .param_count = 10,
     .params =
            {
                AI_TOOL_PARAM_REQ("transaction_type", "string", "交易类型"),
                AI_TOOL_PARAM_REQ("amount", "number", "交易金额"),
                AI_TOOL_PARAM_REQ("asset_id", "integer", "目标资产 ID"),
                AI_TOOL_PARAM("linked_asset_id", "integer", "关联资金账户 ID"),
                AI_TOOL_PARAM("quantity", "number", "份额"),
                AI_TOOL_PARAM("price", "number", "单价"),
                AI_TOOL_PARAM("fee", "number", "手续费"),
                AI_TOOL_PARAM("date", "string", "交易日期"),
                AI_TOOL_PARAM("note", "string", "备注"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
    {
     .name = "propose_update_transaction",
     .description = "拟修改指定投资或资产交易（非转账），生成字段 Diff 确认卡片（action_type: "
                       "update_transaction）", .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_update_transaction,
     .param_count = 10,
     .params =
            {
                AI_TOOL_PARAM_REQ("tx_id", "integer", "待修改交易 ID"),
                AI_TOOL_PARAM("transaction_type", "string", "新交易类型"),
                AI_TOOL_PARAM("amount", "number", "新金额"),
                AI_TOOL_PARAM("asset_id", "integer", "新目标资产 ID"),
                AI_TOOL_PARAM("asset_name", "string", "新目标资产名称"),
                AI_TOOL_PARAM("quantity", "number", "新成交份额"),
                AI_TOOL_PARAM("price", "number", "新单价"),
                AI_TOOL_PARAM("fee", "number", "新手续费"),
                AI_TOOL_PARAM("date", "string", "新日期 YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS"),
                AI_TOOL_PARAM("note", "string", "新备注"),
            }, },
    {
     .name = "confirm_proposed_update_transaction",
     .description = "用户确认更新交易并重算持仓与余额",
     .action_type = "update_transaction",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_update_transaction,
     .param_count = 13,
     .params =
            {
                AI_TOOL_PARAM_REQ("tx_id", "integer", "交易 ID"),
                AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
                AI_TOOL_PARAM_REQ("transaction_type", "string", "交易类型"),
                AI_TOOL_PARAM_REQ("amount", "number", "交易金额"),
                AI_TOOL_PARAM_REQ("asset_id", "integer", "资产 ID"),
                AI_TOOL_PARAM("linked_asset_id", "integer", "关联账户 ID"),
                AI_TOOL_PARAM("quantity", "number", "份额"),
                AI_TOOL_PARAM("price", "number", "单价"),
                AI_TOOL_PARAM("fee", "number", "手续费"),
                AI_TOOL_PARAM("currency", "string", "币种"),
                AI_TOOL_PARAM("date", "string", "日期"),
                AI_TOOL_PARAM("note", "string", "备注"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
    {
     .name = "propose_delete_transaction",
     .description = "拟删除指定交易（含关联转账/"
                       "手续费联动回滚），生成高危确认卡片（action_type: delete_transaction）",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_delete_transaction,
     .param_count = 1,
     .params =
            {
                AI_TOOL_PARAM_REQ("tx_id", "integer", "待删除交易 ID"),
            }, },
    {
     .name = "confirm_proposed_delete_transaction",
     .description = "用户确认删除交易并回滚持仓与余额",
     .action_type = "delete_transaction",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_delete_transaction,
     .param_count = 2,
     .params =
            {
                AI_TOOL_PARAM_REQ("tx_id", "integer", "交易 ID"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
};

void
ai_tool_transaction_register_all(void)
{
    ai_tool_register_specs(s_transaction_tool_specs,
                           sizeof(s_transaction_tool_specs) / sizeof(s_transaction_tool_specs[0]));
}
