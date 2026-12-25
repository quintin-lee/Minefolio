/** @file dca_repo_impl.c @brief DCA plan repository SQL implementation */

#include "infrastructure/repositories/dca_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
append_dca_read_scope(
    mf_sql_clause_t* cl, const char* alias, int64_t user_id, int64_t ledger_id, bool unmasked_only)
{
    if (ledger_id > 0) {
        mf_sql_clause_append(cl, MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("p", "ta"));
        mf_sql_clause_bind_i64(cl, ledger_id);
        mf_sql_clause_bind_i64(cl, user_id);
        mf_sql_clause_bind_i64(cl, user_id);
        mf_sql_clause_bind_i64(cl, user_id);
    } else {
        mf_sql_clause_appendf(cl, "%s.user_id = ?", alias);
        mf_sql_clause_bind_i64(cl, user_id);
    }
    if (unmasked_only) {
        mf_sql_clause_append(
            cl, " AND " MF_RBAC_ASSET_UNMASKED_SQL("ta") " AND " MF_RBAC_ASSET_UNMASKED_SQL("fa"));
    } else {
        mf_sql_clause_append(
            cl, " AND " MF_RBAC_ASSET_VISIBLE_SQL("ta") " AND " MF_RBAC_ASSET_VISIBLE_SQL("fa"));
    }
    mf_sql_clause_bind_i64(cl, user_id);
    mf_sql_clause_bind_i64(cl, user_id);
    mf_sql_clause_bind_i64(cl, user_id);
    mf_sql_clause_bind_i64(cl, user_id);
}

static csilk_json_t*
format_dca_plan_rows(csilk_json_t* raw_rows)
{
    if (!raw_rows || !csilk_json_is_array(raw_rows)) {
        return raw_rows;
    }
    size_t        n = csilk_json_array_size(raw_rows);
    csilk_json_t* out = csilk_json_array();
    if (!out) {
        return raw_rows;
    }
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(raw_rows, i);
        if (!r || !csilk_json_is_object(r)) {
            continue;
        }
        bool          masked = db_get_int(r, "mask_bal_ta") != 0;
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_int(item, "id", db_get_int(r, "id"));
        csilk_json_add_int(item, "user_id", db_get_int(r, "user_id"));
        csilk_json_add_int(item, "ledger_id", db_get_int(r, "ledger_id"));
        csilk_json_add_int(item, "target_asset_id", db_get_int(r, "target_asset_id"));
        csilk_json_add_int(item, "funding_asset_id", db_get_int(r, "funding_asset_id"));
        csilk_json_add_string(item, "name", csilk_json_get_string(r, "name"));
        csilk_json_add_string(item, "frequency", csilk_json_get_string(r, "frequency"));
        csilk_json_add_int(item, "day_of_period", db_get_int(r, "day_of_period"));
        csilk_json_add_number(item, "amount", db_get_num(r, "amount"));
        csilk_json_add_number(item, "target_profit_rate", db_get_num(r, "target_profit_rate"));
        csilk_json_add_number(item, "target_total_amount", db_get_num(r, "target_total_amount"));
        csilk_json_add_int(item, "target_total_periods", db_get_int(r, "target_total_periods"));
        csilk_json_add_string(item, "status", csilk_json_get_string(r, "status"));
        csilk_json_add_string(item, "note", csilk_json_get_string(r, "note"));
        csilk_json_add_string(item, "created_at", csilk_json_get_string(r, "created_at"));
        csilk_json_add_string(item, "updated_at", csilk_json_get_string(r, "updated_at"));
        csilk_json_add_string(
            item, "target_asset_name", csilk_json_get_string(r, "target_asset_name"));
        csilk_json_add_string(item, "target_symbol", csilk_json_get_string(r, "target_symbol"));
        csilk_json_add_number(item, "target_net_value", db_get_num(r, "target_net_value"));
        csilk_json_add_number(
            item, "target_quantity", masked ? 0.0 : db_get_num(r, "target_quantity"));
        csilk_json_add_number(
            item, "target_cost_basis", masked ? 0.0 : db_get_num(r, "target_cost_basis"));
        csilk_json_add_number(
            item, "target_current_value", masked ? 0.0 : db_get_num(r, "target_current_value"));
        csilk_json_add_bool(item, "is_balance_masked", masked);
        csilk_json_add_string(
            item, "target_quote_source", csilk_json_get_string(r, "target_quote_source"));
        csilk_json_add_string(item, "target_currency", csilk_json_get_string(r, "target_currency"));
        csilk_json_add_string(
            item, "funding_asset_name", csilk_json_get_string(r, "funding_asset_name"));
        csilk_json_add_string(
            item, "funding_currency", csilk_json_get_string(r, "funding_currency"));
        csilk_json_add_int(item, "executed_periods", db_get_int(r, "executed_periods"));
        csilk_json_add_number(
            item, "total_invested_amount", db_get_num(r, "total_invested_amount"));
        csilk_json_array_append(out, item);
    }
    csilk_json_free(raw_rows);
    return out;
}

csilk_json_t*
mf_dca_repo_plan_list(csilk_db_pool_t* db_pool,
                      int64_t          user_id,
                      int64_t          ledger_id,
                      int64_t          page,
                      int64_t          page_size,
                      const char*      status,
                      int64_t*         out_total)
{
    if (out_total) {
        *out_total = 0;
    }
    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }

    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    append_dca_read_scope(&where, "p", user_id, ledger_id, false);
    if (status && status[0]) {
        mf_sql_clause_append(&where, " AND p.status = ?");
        mf_sql_clause_bind_str(&where, status);
    }
    if (!mf_sql_clause_ok(&where)) {
        return csilk_json_array();
    }

    char             cnt_buf[2048];
    mf_sql_builder_t cnt_qb;
    mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
    mf_sql_append(&cnt_qb,
                  "SELECT COUNT(*) AS cnt FROM dca_plans p "
                  "JOIN assets ta ON ta.id = p.target_asset_id "
                  "JOIN assets fa ON fa.id = p.funding_asset_id");
    mf_sql_append_clause(&cnt_qb, &where);
    if (!mf_sql_ok(&cnt_qb)) {
        return csilk_json_array();
    }

    csilk_json_t* cnt_res =
        csilk_db_query_param_json(db_pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
    int64_t total = 0;
    if (cnt_res && csilk_json_array_size(cnt_res) > 0) {
        total = db_get_int(csilk_json_array_get(cnt_res, 0), "cnt");
    }
    if (cnt_res) {
        csilk_json_free(cnt_res);
    }
    if (out_total) {
        *out_total = total;
    }
    if (total == 0) {
        return csilk_json_array();
    }

    char             sql[4096];
    mf_sql_builder_t list_qb;
    mf_sql_init(&list_qb, sql, sizeof(sql));
    mf_sql_append(
        &list_qb,
        "SELECT p.id, p.user_id, COALESCE(NULLIF(p.ledger_id, 0), ta.ledger_id) AS ledger_id, "
        "       p.target_asset_id, p.funding_asset_id, p.name, "
        "       p.frequency, p.day_of_period, p.amount, p.target_profit_rate, "
        "       p.target_total_amount, p.target_total_periods, p.status, p.note, "
        "       CAST(p.created_at AS TEXT) AS created_at, CAST(p.updated_at AS TEXT) AS "
        "updated_at, "
        "       ta.name AS target_asset_name, ta.symbol AS target_symbol, "
        "       ta.net_value AS target_net_value, ta.quantity AS target_quantity, "
        "       ta.cost_basis AS target_cost_basis, ta.current_value AS target_current_value, "
        "       ta.quote_source AS target_quote_source, ta.currency AS target_currency, "
        "       fa.name AS funding_asset_name, fa.currency AS "
        "funding_currency, " MF_RBAC_MASK_BALANCE_COL(
            "ta") " AS mask_bal_ta, "
                  "       (SELECT COUNT(*) FROM dca_executions e WHERE e.plan_id = p.id AND "
                  "e.status = 'confirmed') AS executed_periods, "
                  "       (SELECT COALESCE(SUM(actual_amount), 0) FROM dca_executions e WHERE "
                  "e.plan_id = p.id AND e.status = 'confirmed') AS total_invested_amount "
                  "FROM dca_plans p "
                  "JOIN assets ta ON ta.id = p.target_asset_id "
                  "JOIN assets fa ON fa.id = p.funding_asset_id");
    mf_sql_bind_i64(&list_qb, user_id);
    mf_sql_bind_i64(&list_qb, user_id);
    mf_sql_append_clause(&list_qb, &where);
    mf_sql_append(&list_qb, " ORDER BY p.id DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&list_qb, page_size);
    mf_sql_bind_i64(&list_qb, (page - 1) * page_size);
    if (!mf_sql_ok(&list_qb)) {
        return csilk_json_array();
    }

    csilk_json_t* list =
        csilk_db_query_param_json(db_pool, mf_sql_str(&list_qb), mf_sql_params(&list_qb));
    return list ? format_dca_plan_rows(list) : csilk_json_array();
}

csilk_json_t*
mf_dca_repo_plan_summary(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    append_dca_read_scope(&where, "p", user_id, ledger_id, true);

    char             sql[2560];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT "
                  "  COUNT(*) AS total_plans, "
                  "  COUNT(CASE WHEN p.status = 'active' THEN 1 END) AS active_count, "
                  "  COALESCE(SUM(exec_sub.invested), 0) AS total_invested, "
                  "  COALESCE(SUM(ta.current_value), 0) AS total_current_value "
                  "FROM dca_plans p "
                  "JOIN assets ta ON ta.id = p.target_asset_id "
                  "JOIN assets fa ON fa.id = p.funding_asset_id "
                  "LEFT JOIN ( "
                  "  SELECT plan_id, SUM(actual_amount) AS invested "
                  "  FROM dca_executions "
                  "  WHERE status = 'confirmed' "
                  "  GROUP BY plan_id "
                  ") exec_sub ON exec_sub.plan_id = p.id");
    mf_sql_append_clause(&qb, &where);

    csilk_json_t* arr =
        mf_sql_ok(&qb) ? csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb))
                       : NULL;
    if (!arr || csilk_json_array_size(arr) == 0) {
        if (arr) {
            csilk_json_free(arr);
        }
        csilk_json_t* def = csilk_json_object();
        csilk_json_add_number(def, "total_plans", 0);
        csilk_json_add_number(def, "active_count", 0);
        csilk_json_add_number(def, "total_invested", 0.0);
        csilk_json_add_number(def, "total_current_value", 0.0);
        csilk_json_add_number(def, "total_pnl", 0.0);
        csilk_json_add_number(def, "total_pnl_pct", 0.0);
        return def;
    }
    csilk_json_t* row = csilk_json_array_get(arr, 0);
    double        total_invested = db_get_num(row, "total_invested");
    double        total_current_value = db_get_num(row, "total_current_value");
    double        total_pnl = total_current_value - total_invested;
    double        total_pnl_pct = total_invested > 0 ? (total_pnl / total_invested) * 100.0 : 0.0;

    csilk_json_t* sum = csilk_json_object();
    csilk_json_add_number(sum, "total_plans", (double)db_get_int(row, "total_plans"));
    csilk_json_add_number(sum, "active_count", (double)db_get_int(row, "active_count"));
    csilk_json_add_number(sum, "total_invested", total_invested);
    csilk_json_add_number(sum, "total_current_value", total_current_value);
    csilk_json_add_number(sum, "total_pnl", total_pnl);
    csilk_json_add_number(sum, "total_pnl_pct", total_pnl_pct);
    csilk_json_free(arr);
    return sum;
}

csilk_json_t*
mf_dca_repo_plan_get(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    append_dca_read_scope(&where, "p", user_id, ledger_id, false);
    mf_sql_clause_append(&where, " AND p.id = ?");
    mf_sql_clause_bind_i64(&where, id);

    char             sql[4096];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "SELECT p.id, p.user_id, COALESCE(NULLIF(p.ledger_id, 0), ta.ledger_id) AS ledger_id, "
        "       p.target_asset_id, p.funding_asset_id, p.name, "
        "       p.frequency, p.day_of_period, p.amount, p.target_profit_rate, "
        "       p.target_total_amount, p.target_total_periods, p.status, p.note, "
        "       CAST(p.created_at AS TEXT) AS created_at, CAST(p.updated_at AS TEXT) AS "
        "updated_at, "
        "       ta.name AS target_asset_name, ta.symbol AS target_symbol, "
        "       ta.net_value AS target_net_value, ta.quantity AS target_quantity, "
        "       ta.cost_basis AS target_cost_basis, ta.current_value AS target_current_value, "
        "       ta.quote_source AS target_quote_source, ta.currency AS target_currency, "
        "       fa.name AS funding_asset_name, fa.currency AS "
        "funding_currency, " MF_RBAC_MASK_BALANCE_COL(
            "ta") " AS mask_bal_ta, "
                  "       (SELECT COUNT(*) FROM dca_executions e WHERE e.plan_id = p.id AND "
                  "e.status = 'confirmed') AS executed_periods, "
                  "       (SELECT COALESCE(SUM(actual_amount), 0) FROM dca_executions e WHERE "
                  "e.plan_id = p.id AND e.status = 'confirmed') AS total_invested_amount "
                  "FROM dca_plans p "
                  "JOIN assets ta ON ta.id = p.target_asset_id "
                  "JOIN assets fa ON fa.id = p.funding_asset_id");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_append_clause(&qb, &where);

    csilk_json_t* arr =
        mf_sql_ok(&qb) ? csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb))
                       : NULL;
    if (!arr || csilk_json_array_size(arr) == 0) {
        if (arr) {
            csilk_json_free(arr);
        }
        return NULL;
    }
    return format_dca_plan_rows(arr);
}

int64_t
mf_dca_repo_plan_create(csilk_db_pool_t* db_pool, int64_t user_id, const mf_dca_plan_t* plan)
{
    char lid[32], amt[64], pr[64], tta[64];
    if (plan->ledger_id > 0) {
        snprintf(lid, sizeof(lid), "%lld", (long long)plan->ledger_id);
    } else {
        lid[0] = '\0';
    }
    snprintf(amt, sizeof(amt), "%.4f", plan->amount);
    snprintf(pr, sizeof(pr), "%.4f", plan->target_profit_rate);
    snprintf(tta, sizeof(tta), "%.4f", plan->target_total_amount);
    const char* amt_val = plan->amount_str[0] ? plan->amount_str : amt;
    const char* pr_val = plan->target_profit_rate_str[0] ? plan->target_profit_rate_str : pr;
    const char* tta_val = plan->target_total_amount_str[0] ? plan->target_total_amount_str : tta;
    const char* sql =
        "INSERT INTO dca_plans (user_id, ledger_id, target_asset_id, funding_asset_id, name, "
        "frequency, day_of_period, amount, target_profit_rate, "
        "target_total_amount, target_total_periods, note) "
        "VALUES (?, COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
        "(SELECT ledger_id FROM assets WHERE id = ?)), ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING id";
    const csilk_db_param_t params[] = {
        db_param_i64(user_id),
        db_param_text(lid),
        db_param_i64(plan->target_asset_id),
        db_param_i64(plan->target_asset_id),
        db_param_i64(plan->funding_asset_id),
        db_param_text(plan->name[0] ? plan->name : ""),
        db_param_text(plan->frequency[0] ? plan->frequency : "monthly"),
        db_param_i64(plan->day_of_period),
        db_param_text(amt_val),
        db_param_text(pr_val),
        db_param_text(tta_val),
        db_param_i64(plan->target_total_periods),
        db_param_text(plan->note[0] ? plan->note : ""),
        csilk_db_params_end()};
    csilk_json_t* res = csilk_db_query_param_json_typed(db_pool, sql, params);
    int64_t       new_id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        new_id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return new_id;
}

int
mf_dca_repo_plan_update(csilk_db_pool_t*     db_pool,
                        int64_t              user_id,
                        int64_t              ledger_id,
                        int64_t              id,
                        const mf_dca_plan_t* plan)
{
    char set_lid[32];
    if (plan->ledger_id > 0) {
        snprintf(set_lid, sizeof(set_lid), "%lld", (long long)plan->ledger_id);
    } else if (ledger_id > 0) {
        snprintf(set_lid, sizeof(set_lid), "%lld", (long long)ledger_id);
    } else {
        set_lid[0] = '\0';
    }

    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE dca_plans SET target_asset_id=?, funding_asset_id=?, name=?, "
                  "frequency=?, day_of_period=?, amount=?, target_profit_rate=?, "
                  "target_total_amount=?, target_total_periods=?, note=?, "
                  "ledger_id=COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
                  "(SELECT ledger_id FROM assets WHERE id = ?)), "
                  "updated_at=CURRENT_TIMESTAMP WHERE ");
    mf_sql_bind_i64(&qb, plan->target_asset_id);
    mf_sql_bind_i64(&qb, plan->funding_asset_id);
    mf_sql_bind_str(&qb, plan->name[0] ? plan->name : "");
    mf_sql_bind_str(&qb, plan->frequency[0] ? plan->frequency : "monthly");
    mf_sql_bind_i64(&qb, plan->day_of_period);
    char amt_buf[64], pr_buf[64], tta_buf[64];
    snprintf(amt_buf, sizeof(amt_buf), "%.4f", plan->amount);
    snprintf(pr_buf, sizeof(pr_buf), "%.4f", plan->target_profit_rate);
    snprintf(tta_buf, sizeof(tta_buf), "%.4f", plan->target_total_amount);
    mf_sql_bind_str(&qb, plan->amount_str[0] ? plan->amount_str : amt_buf);
    mf_sql_bind_str(&qb, plan->target_profit_rate_str[0] ? plan->target_profit_rate_str : pr_buf);
    mf_sql_bind_str(&qb,
                    plan->target_total_amount_str[0] ? plan->target_total_amount_str : tta_buf);
    mf_sql_bind_i64(&qb, plan->target_total_periods);
    mf_sql_bind_str(&qb, plan->note[0] ? plan->note : "");
    mf_sql_bind_str(&qb, set_lid);
    mf_sql_bind_i64(&qb, plan->target_asset_id);

    if (ledger_id > 0) {
        mf_sql_append(&qb,
                      "id=? AND COALESCE(NULLIF(dca_plans.ledger_id, 0), "
                      "(SELECT ledger_id FROM assets WHERE id = dca_plans.target_asset_id)) = ? "
                      "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
                          "dca_plans", "target_asset_id") " RETURNING id");
        mf_sql_bind_i64(&qb, id);
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "user_id=? AND id=? RETURNING id");
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_dca_repo_plan_set_status(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id, const char* status)
{
    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "UPDATE dca_plans SET status = ?, updated_at = CURRENT_TIMESTAMP WHERE ");
    mf_sql_bind_str(&qb, status ? status : "active");
    if (ledger_id > 0) {
        mf_sql_append(&qb,
                      "id = ? AND COALESCE(NULLIF(dca_plans.ledger_id, 0), "
                      "(SELECT ledger_id FROM assets WHERE id = dca_plans.target_asset_id)) = ? "
                      "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
                          "dca_plans", "target_asset_id") " RETURNING id");
        mf_sql_bind_i64(&qb, id);
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "user_id = ? AND id = ? RETURNING id");
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_dca_repo_plan_delete(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "DELETE FROM dca_plans WHERE ");
    if (ledger_id > 0) {
        mf_sql_append(&qb,
                      "id = ? AND COALESCE(NULLIF(dca_plans.ledger_id, 0), "
                      "(SELECT ledger_id FROM assets WHERE id = dca_plans.target_asset_id)) = ? "
                      "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
                          "dca_plans", "target_asset_id") " RETURNING id");
        mf_sql_bind_i64(&qb, id);
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "user_id = ? AND id = ? RETURNING id");
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

csilk_json_t*
mf_dca_repo_plan_list_all_active(csilk_db_pool_t* db_pool)
{
    const char* sql = "SELECT id, user_id, COALESCE(ledger_id, 0) AS ledger_id, "
                      "       target_asset_id, funding_asset_id, name, "
                      "       frequency, day_of_period, amount, target_profit_rate, "
                      "       target_total_amount, target_total_periods, status "
                      "FROM dca_plans "
                      "WHERE status = 'active'";
    return csilk_db_query_json(db_pool, sql);
}

int64_t
mf_dca_repo_execution_create(csilk_db_pool_t* db_pool,
                             int64_t          plan_id,
                             int64_t          user_id,
                             const char*      period_date,
                             double           planned_amount)
{
    char pamt[64];
    snprintf(pamt, sizeof(pamt), "%.4f", planned_amount);
    /* 幂等：dca_executions(plan_id, period_date) 有 UNIQUE 索引，重复触发(含进程重启后)
       直接命中已有记录则复用其 id，避免调度器对已生成记录反复 INSERT 失败。 */
    csilk_json_t* existing = csilk_db_query_param_json_typed(
        db_pool,
        "SELECT id FROM dca_executions WHERE plan_id = ? AND period_date = ? LIMIT 1",
        (const csilk_db_param_t[]){db_param_i64(plan_id),
                                   db_param_text(period_date ? period_date : ""),
                                   csilk_db_params_end()});
    if (existing && csilk_json_array_size(existing) > 0) {
        int64_t prev_id = db_get_int(csilk_json_array_get(existing, 0), "id");
        csilk_json_free(existing);
        return prev_id;
    }
    if (existing) {
        csilk_json_free(existing);
    }
    const char* sql =
        "INSERT INTO dca_executions (plan_id, user_id, period_date, planned_amount, status) "
        "VALUES (?, ?, ?, ?, 'pending') RETURNING id";
    const csilk_db_param_t params[] = {db_param_i64(plan_id),
                                       db_param_i64(user_id),
                                       db_param_text(period_date ? period_date : ""),
                                       db_param_text(pamt),
                                       csilk_db_params_end()};
    csilk_json_t*          res = csilk_db_query_param_json_typed(db_pool, sql, params);
    int64_t                new_id = -1;
    if (res && csilk_json_array_size(res) > 0) {
        new_id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return new_id;
}

csilk_json_t*
mf_dca_repo_execution_list_by_plan(csilk_db_pool_t* db_pool,
                                   int64_t          user_id,
                                   int64_t          ledger_id,
                                   int64_t          plan_id)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    append_dca_read_scope(&where, "e", user_id, ledger_id, false);
    mf_sql_clause_append(&where, " AND e.plan_id = ? ORDER BY e.period_date DESC, e.id DESC");
    mf_sql_clause_bind_i64(&where, plan_id);

    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT e.id, e.plan_id, e.user_id, e.period_date, e.planned_amount, "
                  "       e.actual_amount, e.executed_price, e.executed_quantity, "
                  "       e.transaction_id, e.status, "
                  "       CAST(e.created_at AS TEXT) AS created_at "
                  "FROM dca_executions e "
                  "JOIN dca_plans p ON p.id = e.plan_id "
                  "JOIN assets ta ON ta.id = p.target_asset_id "
                  "JOIN assets fa ON fa.id = p.funding_asset_id");
    mf_sql_append_clause(&qb, &where);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
mf_dca_repo_execution_list_pending(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    append_dca_read_scope(&where, "e", user_id, ledger_id, false);
    mf_sql_clause_append(&where, " AND e.status = 'pending' ORDER BY e.period_date ASC");

    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT e.id, e.plan_id, e.user_id, e.period_date, e.planned_amount, "
                  "       e.actual_amount, e.executed_price, e.executed_quantity, "
                  "       e.transaction_id, e.status, "
                  "       CAST(e.created_at AS TEXT) AS created_at "
                  "FROM dca_executions e "
                  "JOIN dca_plans p ON p.id = e.plan_id "
                  "JOIN assets ta ON ta.id = p.target_asset_id "
                  "JOIN assets fa ON fa.id = p.funding_asset_id");
    mf_sql_append_clause(&qb, &where);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
mf_dca_repo_execution_get(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    append_dca_read_scope(&where, "e", user_id, ledger_id, false);
    mf_sql_clause_append(&where, " AND e.id = ?");
    mf_sql_clause_bind_i64(&where, id);

    char             sql[2560];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "SELECT e.id, e.plan_id, e.user_id, COALESCE(NULLIF(p.ledger_id, 0), ta.ledger_id) AS "
        "ledger_id, e.period_date, e.planned_amount, "
        "       e.actual_amount, e.executed_price, e.executed_quantity, "
        "       e.transaction_id, e.status, CAST(e.created_at AS TEXT) AS created_at, "
        "       p.target_asset_id, p.funding_asset_id, p.name AS plan_name, "
        "       ta.name AS target_asset_name, ta.symbol AS target_symbol, "
        "       ta.net_value AS target_net_value, "
        "       fa.name AS funding_asset_name "
        "FROM dca_executions e "
        "JOIN dca_plans p ON p.id = e.plan_id "
        "JOIN assets ta ON ta.id = p.target_asset_id "
        "JOIN assets fa ON fa.id = p.funding_asset_id");
    mf_sql_append_clause(&qb, &where);

    csilk_json_t* arr =
        mf_sql_ok(&qb) ? csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb))
                       : NULL;
    if (!arr || csilk_json_array_size(arr) == 0) {
        if (arr) {
            csilk_json_free(arr);
        }
        return NULL;
    }
    return arr;
}

int
mf_dca_repo_execution_update_confirmed_str(csilk_db_pool_t* db_pool,
                                           int64_t          id,
                                           const char*      actual_amount_str,
                                           const char*      executed_price_str,
                                           const char*      executed_quantity_str,
                                           int64_t          transaction_id)
{
    const char* amt = (actual_amount_str && actual_amount_str[0]) ? actual_amount_str : "0";
    const char* ep = (executed_price_str && executed_price_str[0]) ? executed_price_str : "0";
    const char* eq =
        (executed_quantity_str && executed_quantity_str[0]) ? executed_quantity_str : "0";
    const char*            sql = "UPDATE dca_executions SET actual_amount=?, executed_price=?, "
                                 "executed_quantity=?, transaction_id=?, status='confirmed', "
                                 "updated_at=CURRENT_TIMESTAMP WHERE id=? AND status='pending' "
                                 "RETURNING id";
    const csilk_db_param_t params[] = {db_param_text(amt),
                                       db_param_text(ep),
                                       db_param_text(eq),
                                       db_param_i64(transaction_id),
                                       db_param_i64(id),
                                       csilk_db_params_end()};
    csilk_json_t*          res = csilk_db_query_param_json_typed(db_pool, sql, params);
    int                    ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_dca_repo_execution_update_confirmed(csilk_db_pool_t* db_pool,
                                       int64_t          id,
                                       double           actual_amount,
                                       double           executed_price,
                                       double           executed_quantity,
                                       int64_t          transaction_id)
{
    char amt[64], ep[64], eq[64];
    snprintf(amt, sizeof(amt), "%.4f", actual_amount);
    snprintf(ep, sizeof(ep), "%.8f", executed_price);
    snprintf(eq, sizeof(eq), "%.8f", executed_quantity);
    return mf_dca_repo_execution_update_confirmed_str(db_pool, id, amt, ep, eq, transaction_id);
}

int
mf_dca_repo_execution_update_status(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id, const char* status)
{
    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE dca_executions SET status = ?, updated_at = CURRENT_TIMESTAMP WHERE ");
    mf_sql_bind_str(&qb, status ? status : "pending");
    if (ledger_id > 0) {
        mf_sql_append(&qb,
                      "id = ? AND status = 'pending' AND EXISTS (SELECT 1 FROM dca_plans p "
                      "JOIN assets ta ON ta.id = p.target_asset_id "
                      "WHERE p.id = dca_executions.plan_id "
                      "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
                          "p", "target_asset_id") " AND COALESCE(NULLIF(p.ledger_id, 0), "
                                                  "ta.ledger_id) = ?) RETURNING id");
        mf_sql_bind_i64(&qb, id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, ledger_id);
    } else {
        mf_sql_append(&qb, "user_id = ? AND id = ? AND status = 'pending' RETURNING id");
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}
