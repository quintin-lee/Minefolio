#include "infrastructure/repositories/recurring_bill_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
copy_str(const char* src, char* dst, size_t cap)
{
    if (!dst || cap == 0) {
        return;
    }
    snprintf(dst, cap, "%s", src ? src : "");
}

static void
hydrate_occ_from_row(const csilk_json_t* row, mf_recurring_occurrence_t* out)
{
    memset(out, 0, sizeof(*out));
    out->id = db_get_int(row, "id");
    out->bill_id = db_get_int(row, "bill_id");
    out->user_id = db_get_int(row, "user_id");
    out->ledger_id = db_get_int(row, "ledger_id");
    out->period_no = (int)db_get_int(row, "period_no");
    copy_str(csilk_json_get_string(row, "period_date"),
             out->period_date,
             sizeof(out->period_date));
    const char* cur_str = csilk_json_get_string(row, "currency");
    currency_t  cur = currency_from_str((cur_str && cur_str[0]) ? cur_str : "CNY");
    out->principal_amount = db_get_money(row, "principal_amount", cur);
    out->interest_amount = db_get_money(row, "interest_amount", cur);
    out->fee_amount = db_get_money(row, "fee_amount", cur);
    out->total_amount = db_get_money(row, "total_amount", cur);
    out->actual_amount = db_get_money(row, "actual_amount", cur);
    copy_str(csilk_json_get_string(row, "status"), out->status, sizeof(out->status));
    out->expense_id = db_get_int(row, "expense_id");
    out->transfer_id = db_get_int(row, "transfer_id");
    copy_str(csilk_json_get_string(row, "idempotency_key"),
             out->idempotency_key,
             sizeof(out->idempotency_key));
    copy_str(csilk_json_get_string(row, "last_error"), out->last_error, sizeof(out->last_error));
    copy_str(csilk_json_get_string(row, "executed_at"), out->executed_at, sizeof(out->executed_at));
    copy_str(csilk_json_get_string(row, "created_at"), out->created_at, sizeof(out->created_at));
    copy_str(csilk_json_get_string(row, "updated_at"), out->updated_at, sizeof(out->updated_at));
}

int
mf_recurring_occ_insert_if_absent(void*                            pool,
                                  const mf_recurring_occurrence_t* occ,
                                  int64_t*                         out_id,
                                  bool*                            out_inserted)
{
    if (!pool || !occ || occ->bill_id <= 0 || !occ->period_date[0]) {
        return -1;
    }
    if (out_inserted) {
        *out_inserted = false;
    }

    char prin_s[64], int_s[64], fee_s[64], tot_s[64], act_s[64];
    money_to_string(occ->principal_amount, prin_s, sizeof(prin_s));
    money_to_string(occ->interest_amount, int_s, sizeof(int_s));
    money_to_string(occ->fee_amount, fee_s, sizeof(fee_s));
    money_to_string(occ->total_amount, tot_s, sizeof(tot_s));
    money_to_string(occ->actual_amount, act_s, sizeof(act_s));

    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "INSERT INTO recurring_bill_occurrences ("
        "bill_id, user_id, ledger_id, period_no, period_date, "
        "principal_amount, interest_amount, fee_amount, total_amount, actual_amount, "
        "status, idempotency_key, last_error) VALUES "
        "(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT (bill_id, period_date) DO NOTHING RETURNING id");
    mf_sql_bind_i64(&qb, occ->bill_id);
    mf_sql_bind_i64(&qb, occ->user_id);
    mf_sql_bind_i64(&qb, occ->ledger_id);
    mf_sql_bind_i64(&qb, occ->period_no);
    mf_sql_bind_str(&qb, occ->period_date);
    mf_sql_bind_str(&qb, prin_s);
    mf_sql_bind_str(&qb, int_s);
    mf_sql_bind_str(&qb, fee_s);
    mf_sql_bind_str(&qb, tot_s);
    mf_sql_bind_str(&qb, act_s);
    mf_sql_bind_str(&qb, occ->status[0] ? occ->status : "pending");
    mf_sql_bind_str(&qb, occ->idempotency_key);
    mf_sql_bind_str(&qb, occ->last_error);

    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!res) {
        return -1;
    }
    int64_t id = 0;
    if (csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
        if (out_inserted && id > 0) {
            *out_inserted = true;
        }
    }
    csilk_json_free(res);

    if (id <= 0) {
        char bid_s[32];
        snprintf(bid_s, sizeof(bid_s), "%lld", (long long)occ->bill_id);
        csilk_json_t* exist = csilk_db_query_param_json(
            (csilk_db_pool_t*)pool,
            "SELECT id FROM recurring_bill_occurrences WHERE bill_id = ? AND period_date = ? LIMIT 1",
            (const char*[]){bid_s, occ->period_date, NULL});
        if (!exist || csilk_json_array_size(exist) == 0) {
            if (exist) {
                csilk_json_free(exist);
            }
            return -1;
        }
        id = db_get_int(csilk_json_array_get(exist, 0), "id");
        csilk_json_free(exist);
    }
    if (out_id) {
        *out_id = id;
    }
    return 0;
}

int
mf_recurring_occ_get(void*                      pool,
                     int64_t                    user_id,
                     int64_t                    ledger_id,
                     int64_t                    occ_id,
                     mf_recurring_occurrence_t* out_occ)
{
    if (!pool || user_id <= 0 || occ_id <= 0 || !out_occ) {
        return -1;
    }
    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT o.id, o.bill_id, o.user_id, o.ledger_id, o.period_no, o.period_date, "
                  "CAST(o.principal_amount AS TEXT) AS principal_amount, "
                  "CAST(o.interest_amount AS TEXT) AS interest_amount, "
                  "CAST(o.fee_amount AS TEXT) AS fee_amount, "
                  "CAST(o.total_amount AS TEXT) AS total_amount, "
                  "CAST(o.actual_amount AS TEXT) AS actual_amount, "
                  "o.status, COALESCE(o.expense_id, 0) AS expense_id, "
                  "COALESCE(o.transfer_id, 0) AS transfer_id, "
                  "o.idempotency_key, o.last_error, COALESCE(CAST(o.executed_at AS TEXT), '') AS executed_at, "
                  "o.created_at, o.updated_at, b.currency "
                  "FROM recurring_bill_occurrences o "
                  "JOIN recurring_bills b ON b.id = o.bill_id "
                  "JOIN assets fa ON fa.id = b.funding_asset_id "
                  "WHERE o.id = ? AND ");
    mf_sql_bind_i64(&qb, occ_id);
    if (ledger_id > 0) {
        mf_sql_appendf(&qb, "%s", MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("b", "fa"));
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "b.user_id = ?");
        mf_sql_bind_i64(&qb, user_id);
    }
    mf_sql_append(&qb, " AND " MF_RBAC_ASSET_VISIBLE_SQL("fa") " LIMIT 1");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return -1;
    }
    hydrate_occ_from_row(csilk_json_array_get(rows, 0), out_occ);
    csilk_json_free(rows);
    return 0;
}

int
mf_recurring_occ_mark_posted(void*       pool,
                             int64_t     occ_id,
                             const char* status,
                             money_t     actual_amount,
                             int64_t     expense_id,
                             int64_t     transfer_id,
                             const char* executed_at)
{
    if (!pool || occ_id <= 0 || !status || !status[0]) {
        return -1;
    }
    char act_s[64];
    money_to_string(actual_amount, act_s, sizeof(act_s));
    char             sql[768];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE recurring_bill_occurrences SET "
                  "status = ?, actual_amount = ?, "
                  "expense_id = NULLIF(?, 0), transfer_id = NULLIF(?, 0), "
                  "last_error = '', ");
    mf_sql_bind_str(&qb, status);
    mf_sql_bind_str(&qb, act_s);
    mf_sql_bind_i64(&qb, expense_id);
    mf_sql_bind_i64(&qb, transfer_id);
    if (executed_at && executed_at[0]) {
        mf_sql_append(&qb, "executed_at = ?, ");
        mf_sql_bind_str(&qb, executed_at);
    } else {
        mf_sql_append(&qb, "executed_at = CURRENT_TIMESTAMP, ");
    }
    mf_sql_append(&qb,
                  "updated_at = CURRENT_TIMESTAMP "
                  "WHERE id = ? AND status = 'pending' RETURNING id");
    mf_sql_bind_i64(&qb, occ_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    bool ok = (res && csilk_json_array_size(res) > 0);
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_recurring_occ_mark_skipped(void* pool, int64_t occ_id, const char* executed_at)
{
    if (!pool || occ_id <= 0) {
        return -1;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE recurring_bill_occurrences SET status = 'skipped', last_error = '', ");
    if (executed_at && executed_at[0]) {
        mf_sql_append(&qb, "executed_at = ?, ");
        mf_sql_bind_str(&qb, executed_at);
    } else {
        mf_sql_append(&qb, "executed_at = CURRENT_TIMESTAMP, ");
    }
    mf_sql_append(&qb,
                  "updated_at = CURRENT_TIMESTAMP "
                  "WHERE id = ? AND status = 'pending' RETURNING id");
    mf_sql_bind_i64(&qb, occ_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    bool ok = (res && csilk_json_array_size(res) > 0);
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_recurring_occ_record_error(void* pool, int64_t occ_id, const char* last_error)
{
    if (!pool || occ_id <= 0) {
        return -1;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE recurring_bill_occurrences SET last_error = ?, "
                  "updated_at = CURRENT_TIMESTAMP WHERE id = ? RETURNING id");
    mf_sql_bind_str(&qb, last_error ? last_error : "");
    mf_sql_bind_i64(&qb, occ_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    bool ok = (res && csilk_json_array_size(res) > 0);
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

csilk_json_t*
recurring_repo_list_occurrences_paged(void*    pool,
                                      int64_t  user_id,
                                      int64_t  ledger_id,
                                      int64_t  bill_id,
                                      int64_t  page,
                                      int64_t  page_size,
                                      int64_t* out_total)
{
    if (!pool || user_id <= 0 || bill_id <= 0) {
        return NULL;
    }
    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }
    if (page_size > 200) {
        page_size = 200;
    }
    int64_t offset = (page - 1) * page_size;

    mf_sql_clause_t from_where;
    mf_sql_clause_init(&from_where);
    mf_sql_clause_append(&from_where,
                         " FROM recurring_bill_occurrences o "
                         "JOIN recurring_bills b ON b.id = o.bill_id "
                         "JOIN assets fa ON fa.id = b.funding_asset_id "
                         "WHERE o.bill_id = ? AND ");
    mf_sql_clause_bind_i64(&from_where, bill_id);
    if (ledger_id > 0) {
        mf_sql_clause_appendf(&from_where, "%s", MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("b", "fa"));
        mf_sql_clause_bind_i64(&from_where, ledger_id);
        mf_sql_clause_bind_i64(&from_where, user_id);
        mf_sql_clause_bind_i64(&from_where, user_id);
        mf_sql_clause_bind_i64(&from_where, user_id);
    } else {
        mf_sql_clause_append(&from_where, "b.user_id = ?");
        mf_sql_clause_bind_i64(&from_where, user_id);
    }
    mf_sql_clause_append(&from_where, " AND " MF_RBAC_ASSET_VISIBLE_SQL("fa"));
    mf_sql_clause_bind_i64(&from_where, user_id);
    mf_sql_clause_bind_i64(&from_where, user_id);
    if (!mf_sql_clause_ok(&from_where)) {
        return NULL;
    }

    if (out_total) {
        char             cnt_sql[1536];
        mf_sql_builder_t cnt_qb;
        mf_sql_init(&cnt_qb, cnt_sql, sizeof(cnt_sql));
        mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt");
        mf_sql_append_clause(&cnt_qb, &from_where);
        if (!mf_sql_ok(&cnt_qb)) {
            return NULL;
        }
        csilk_json_t* cres = csilk_db_query_param_json(
            (csilk_db_pool_t*)pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
        *out_total = (cres && csilk_json_array_size(cres) > 0)
                         ? db_get_int(csilk_json_array_get(cres, 0), "cnt")
                         : 0;
        if (cres) {
            csilk_json_free(cres);
        }
    }

    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT o.id, o.bill_id, o.period_no, o.period_date, "
                  "CAST(o.principal_amount AS TEXT) AS principal_amount, "
                  "CAST(o.interest_amount AS TEXT) AS interest_amount, "
                  "CAST(o.fee_amount AS TEXT) AS fee_amount, "
                  "CAST(o.total_amount AS TEXT) AS total_amount, "
                  "CAST(o.actual_amount AS TEXT) AS actual_amount, "
                  "o.status, COALESCE(o.expense_id, 0) AS expense_id, "
                  "COALESCE(o.transfer_id, 0) AS transfer_id, "
                  "b.currency, "
                  "o.last_error, COALESCE(CAST(o.executed_at AS TEXT), '') AS executed_at, o.created_at ");
    mf_sql_append_clause(&qb, &from_where);
    mf_sql_append(&qb, " ORDER BY o.period_no DESC, o.id DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&qb, page_size);
    mf_sql_bind_i64(&qb, offset);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
recurring_repo_list_pending_detailed(void* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT o.id, o.bill_id, o.period_no, o.period_date, "
                  "CAST(o.principal_amount AS TEXT) AS principal_amount, "
                  "CAST(o.interest_amount AS TEXT) AS interest_amount, "
                  "CAST(o.fee_amount AS TEXT) AS fee_amount, "
                  "CAST(o.total_amount AS TEXT) AS total_amount, "
                  "o.status, o.last_error, b.name AS bill_name, b.bill_type, b.currency, "
                  "b.funding_asset_id, COALESCE(b.liability_asset_id, 0) AS liability_asset_id, "
                  "fa.name AS funding_asset_name, "
                  "COALESCE(la.name, '') AS liability_asset_name "
                  "FROM recurring_bill_occurrences o "
                  "JOIN recurring_bills b ON b.id = o.bill_id "
                  "JOIN assets fa ON fa.id = b.funding_asset_id "
                  "LEFT JOIN assets la ON la.id = b.liability_asset_id "
                  "WHERE o.status = 'pending' AND b.status = 'active' AND ");
    if (ledger_id > 0) {
        mf_sql_appendf(&qb, "%s", MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("b", "fa"));
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "b.user_id = ?");
        mf_sql_bind_i64(&qb, user_id);
    }
    mf_sql_append(&qb,
                  " AND " MF_RBAC_ASSET_VISIBLE_SQL("fa")
                      " ORDER BY o.period_date ASC, o.id ASC LIMIT 100");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
recurring_repo_get_asset_balance_info(void*   pool,
                                      int64_t user_id,
                                      int64_t asset_id,
                                      char*   out_balance_str,
                                      size_t  bal_cap,
                                      char*   out_currency,
                                      size_t  cur_cap,
                                      char*   out_asset_type,
                                      size_t  type_cap,
                                      char*   out_name,
                                      size_t  name_cap,
                                      bool*   out_is_masked,
                                      bool*   out_is_archived)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }
    char aid_s[32], uid_s[32];
    snprintf(aid_s, sizeof(aid_s), "%lld", (long long)asset_id);
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)user_id);

    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT a.name, a.currency, "
                  "CAST(a.current_value AS TEXT) AS current_value, "
                  "COALESCE(c.asset_type, '') AS asset_type, "
                  "COALESCE(CAST(ac.archived AS INTEGER), 0) AS account_archived, ");
    mf_sql_appendf(&qb, "%s AS mask_balance ", MF_RBAC_MASK_BALANCE_COL("a"));
    mf_sql_append(&qb,
                  "FROM assets a "
                  "LEFT JOIN categories c ON c.id = a.category_id "
                  "LEFT JOIN accounts ac ON ac.id = a.account_id "
                  "WHERE a.id = ? AND " MF_RBAC_ASSET_VISIBLE_SQL("a") " LIMIT 1");
    mf_sql_bind_str(&qb, uid_s);
    mf_sql_bind_str(&qb, uid_s);
    mf_sql_bind_str(&qb, aid_s);
    mf_sql_bind_str(&qb, uid_s);
    mf_sql_bind_str(&qb, uid_s);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return -1;
    }
    const csilk_json_t* r = csilk_json_array_get(rows, 0);
    copy_str(csilk_json_get_string(r, "current_value"), out_balance_str, bal_cap);
    copy_str(csilk_json_get_string(r, "currency"), out_currency, cur_cap);
    copy_str(csilk_json_get_string(r, "asset_type"), out_asset_type, type_cap);
    copy_str(csilk_json_get_string(r, "name"), out_name, name_cap);
    if (out_is_masked) {
        *out_is_masked = (db_get_int(r, "mask_balance") != 0);
    }
    if (out_is_archived) {
        *out_is_archived = (db_get_int(r, "account_archived") != 0);
    }
    csilk_json_free(rows);
    return 0;
}
