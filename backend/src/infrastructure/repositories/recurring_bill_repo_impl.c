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
append_bill_scope_visible(mf_sql_clause_t* cl, int64_t user_id, int64_t ledger_id)
{
    if (ledger_id > 0) {
        mf_sql_clause_appendf(cl, "%s", MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("b", "fa"));
        mf_sql_clause_bind_i64(cl, ledger_id);
        mf_sql_clause_bind_i64(cl, user_id);
        mf_sql_clause_bind_i64(cl, user_id);
        mf_sql_clause_bind_i64(cl, user_id);
    } else {
        mf_sql_clause_append(cl, "b.user_id = ?");
        mf_sql_clause_bind_i64(cl, user_id);
    }
    mf_sql_clause_append(cl, " AND " MF_RBAC_ASSET_VISIBLE_SQL("fa"));
    mf_sql_clause_bind_i64(cl, user_id);
    mf_sql_clause_bind_i64(cl, user_id);
}

static void
append_bill_select_cols(mf_sql_builder_t* qb)
{
    mf_sql_append(
        qb,
        "SELECT b.id, b.user_id, b.ledger_id, b.name, b.bill_type, "
        "b.funding_asset_id, COALESCE(b.liability_asset_id, 0) AS liability_asset_id, "
        "COALESCE(b.category_id, 0) AS category_id, b.tag_ids_json, b.currency, "
        "CAST(b.amount AS TEXT) AS amount, "
        "CAST(b.remaining_principal AS TEXT) AS remaining_principal, "
        "b.amortization_method, CAST(b.annual_rate_pct AS TEXT) AS annual_rate_pct, "
        "b.total_periods, b.completed_periods, b.frequency, b.day_of_period, b.statement_day, "
        "b.start_date, b.end_date, b.next_due_date, b.lead_days, "
        "CAST(b.auto_post AS INTEGER) AS auto_post, "
        "b.status, COALESCE(b.idempotency_key, '') AS idempotency_key, "
        "b.note, b.created_at, b.updated_at, "
        "fa.name AS funding_asset_name, "
        "COALESCE(la.name, '') AS liability_asset_name, "
        "COALESCE(c.name, '') AS category_name ");
}

static void
hydrate_bill_from_row(const csilk_json_t* row, mf_recurring_bill_t* out)
{
    memset(out, 0, sizeof(*out));
    out->id = db_get_int(row, "id");
    out->user_id = db_get_int(row, "user_id");
    out->ledger_id = db_get_int(row, "ledger_id");
    copy_str(csilk_json_get_string(row, "name"), out->name, sizeof(out->name));
    copy_str(csilk_json_get_string(row, "bill_type"), out->bill_type, sizeof(out->bill_type));
    out->funding_asset_id = db_get_int(row, "funding_asset_id");
    out->liability_asset_id = db_get_int(row, "liability_asset_id");
    out->category_id = db_get_int(row, "category_id");
    copy_str(
        csilk_json_get_string(row, "tag_ids_json"), out->tag_ids_json, sizeof(out->tag_ids_json));
    if (!out->tag_ids_json[0]) {
        copy_str("[]", out->tag_ids_json, sizeof(out->tag_ids_json));
    }
    const char* cur_str = csilk_json_get_string(row, "currency");
    out->currency = currency_from_str((cur_str && cur_str[0]) ? cur_str : "CNY");
    out->amount = db_get_money(row, "amount", out->currency);
    out->remaining_principal = db_get_money(row, "remaining_principal", out->currency);
    copy_str(csilk_json_get_string(row, "amortization_method"),
             out->amortization_method,
             sizeof(out->amortization_method));
    out->annual_rate_pct = db_get_decimal(row, "annual_rate_pct");
    out->total_periods = (int)db_get_int(row, "total_periods");
    out->completed_periods = (int)db_get_int(row, "completed_periods");
    copy_str(csilk_json_get_string(row, "frequency"), out->frequency, sizeof(out->frequency));
    out->day_of_period = (int)db_get_int(row, "day_of_period");
    out->statement_day = (int)db_get_int(row, "statement_day");
    copy_str(csilk_json_get_string(row, "start_date"), out->start_date, sizeof(out->start_date));
    copy_str(csilk_json_get_string(row, "end_date"), out->end_date, sizeof(out->end_date));
    copy_str(csilk_json_get_string(row, "next_due_date"),
             out->next_due_date,
             sizeof(out->next_due_date));
    out->lead_days = (int)db_get_int(row, "lead_days");
    out->auto_post = (db_get_int(row, "auto_post") != 0);
    copy_str(csilk_json_get_string(row, "status"), out->status, sizeof(out->status));
    copy_str(csilk_json_get_string(row, "idempotency_key"),
             out->idempotency_key,
             sizeof(out->idempotency_key));
    copy_str(csilk_json_get_string(row, "note"), out->note, sizeof(out->note));
    copy_str(csilk_json_get_string(row, "created_at"), out->created_at, sizeof(out->created_at));
    copy_str(csilk_json_get_string(row, "updated_at"), out->updated_at, sizeof(out->updated_at));
}

int
mf_recurring_repo_create(csilk_db_pool_t* pool, const mf_recurring_bill_t* b, int64_t* out_id)
{
    if (!pool || !b) {
        return -1;
    }
    char sql[2048];
    char amt_s[64], rem_s[64], rate_s[64];
    money_to_string(b->amount, amt_s, sizeof(amt_s));
    money_to_string(b->remaining_principal, rem_s, sizeof(rem_s));
    decimal_to_string_fixed(b->annual_rate_pct, 6, rate_s, sizeof(rate_s));

    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "INSERT INTO recurring_bills ("
        "user_id, ledger_id, name, bill_type, funding_asset_id, liability_asset_id, "
        "category_id, tag_ids_json, currency, amount, remaining_principal, amortization_method, "
        "annual_rate_pct, total_periods, completed_periods, frequency, day_of_period, "
        "statement_day, start_date, end_date, next_due_date, lead_days, auto_post, status, "
        "idempotency_key, note) VALUES ("
        "?, COALESCE(NULLIF(?, 0), (SELECT ledger_id FROM assets WHERE id = ?), 0), "
        "?, ?, ?, NULLIF(?, 0), NULLIF(?, 0), ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, "
        "?, NULLIF(?, ''), ?) RETURNING id");

    mf_sql_bind_i64(&qb, b->user_id);
    mf_sql_bind_i64(&qb, b->ledger_id);
    mf_sql_bind_i64(&qb, b->funding_asset_id);
    mf_sql_bind_str(&qb, b->name);
    mf_sql_bind_str(&qb, b->bill_type);
    mf_sql_bind_i64(&qb, b->funding_asset_id);
    mf_sql_bind_i64(&qb, b->liability_asset_id);
    mf_sql_bind_i64(&qb, b->category_id);
    mf_sql_bind_str(&qb, b->tag_ids_json[0] ? b->tag_ids_json : "[]");
    mf_sql_bind_str(&qb, currency_code(&b->currency));
    mf_sql_bind_str(&qb, amt_s);
    mf_sql_bind_str(&qb, rem_s);
    mf_sql_bind_str(&qb, b->amortization_method[0] ? b->amortization_method : "none");
    mf_sql_bind_str(&qb, rate_s);
    mf_sql_bind_i64(&qb, b->total_periods);
    mf_sql_bind_i64(&qb, b->completed_periods);
    mf_sql_bind_str(&qb, b->frequency);
    mf_sql_bind_i64(&qb, b->day_of_period);
    mf_sql_bind_i64(&qb, b->statement_day);
    mf_sql_bind_str(&qb, b->start_date);
    mf_sql_bind_str(&qb, b->end_date);
    mf_sql_bind_str(&qb, b->next_due_date);
    mf_sql_bind_i64(&qb, b->lead_days);
    mf_sql_bind_str(&qb, b->auto_post ? "1" : "0");
    mf_sql_bind_str(&qb, b->status[0] ? b->status : "active");
    mf_sql_bind_str(&qb, b->idempotency_key);
    mf_sql_bind_str(&qb, b->note);

    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int64_t       id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    if (id <= 0) {
        return -1;
    }
    if (out_id) {
        *out_id = id;
    }
    return 0;
}

int
mf_recurring_repo_find_by_idempotency(csilk_db_pool_t* pool,
                                      int64_t          user_id,
                                      const char*      idempotency_key,
                                      int64_t*         out_id)
{
    if (!pool || user_id <= 0 || !idempotency_key || !idempotency_key[0] || !out_id) {
        return -1;
    }
    *out_id = 0;
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT id FROM recurring_bills WHERE user_id = ? AND idempotency_key = ? LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(idempotency_key), csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    if (csilk_json_array_size(res) > 0) {
        *out_id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    csilk_json_free(res);
    return (*out_id > 0) ? 0 : 1;
}

csilk_json_t*
recurring_repo_get_detailed(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return NULL;
    }
    mf_sql_clause_t cl;
    mf_sql_clause_init(&cl);
    mf_sql_clause_append(&cl,
                         " FROM recurring_bills b "
                         "JOIN assets fa ON fa.id = b.funding_asset_id "
                         "LEFT JOIN assets la ON la.id = b.liability_asset_id "
                         "LEFT JOIN categories c ON c.id = b.category_id "
                         "WHERE ");
    append_bill_scope_visible(&cl, user_id, ledger_id);
    mf_sql_clause_append(&cl, " AND b.id = ?");
    mf_sql_clause_bind_i64(&cl, id);
    if (!mf_sql_clause_ok(&cl)) {
        return NULL;
    }

    char             sql[2560];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    append_bill_select_cols(&qb);
    mf_sql_append_clause(&qb, &cl);
    mf_sql_append(&qb, " LIMIT 1");
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    csilk_json_t* rows = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return NULL;
    }
    csilk_json_t* item = csilk_json_copy(csilk_json_array_get(rows, 0));
    csilk_json_free(rows);
    return item;
}

int
mf_recurring_repo_get(csilk_db_pool_t*     pool,
                      int64_t              user_id,
                      int64_t              ledger_id,
                      int64_t              id,
                      mf_recurring_bill_t* out_bill)
{
    if (!out_bill) {
        return -1;
    }
    csilk_json_t* row = recurring_repo_get_detailed(pool, user_id, ledger_id, id);
    if (!row) {
        return -1;
    }
    hydrate_bill_from_row(row, out_bill);
    csilk_json_free(row);
    return 0;
}

csilk_json_t*
recurring_repo_list_paged(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t          ledger_id,
                          const char*      bill_type,
                          const char*      status,
                          int64_t          page,
                          int64_t          page_size,
                          int64_t*         out_total)
{
    if (!pool || user_id <= 0) {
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
                         " FROM recurring_bills b "
                         "JOIN assets fa ON fa.id = b.funding_asset_id "
                         "LEFT JOIN assets la ON la.id = b.liability_asset_id "
                         "LEFT JOIN categories c ON c.id = b.category_id "
                         "WHERE ");
    append_bill_scope_visible(&from_where, user_id, ledger_id);
    if (bill_type && bill_type[0]) {
        mf_sql_clause_append(&from_where, " AND b.bill_type = ?");
        mf_sql_clause_bind_str(&from_where, bill_type);
    }
    if (status && status[0]) {
        mf_sql_clause_append(&from_where, " AND b.status = ?");
        mf_sql_clause_bind_str(&from_where, status);
    }
    if (!mf_sql_clause_ok(&from_where)) {
        return NULL;
    }

    if (out_total) {
        char             cnt_sql[2048];
        mf_sql_builder_t cnt_qb;
        mf_sql_init(&cnt_qb, cnt_sql, sizeof(cnt_sql));
        mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt");
        mf_sql_append_clause(&cnt_qb, &from_where);
        if (!mf_sql_ok(&cnt_qb)) {
            return NULL;
        }
        csilk_json_t* cres =
            csilk_db_query_param_json(pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
        *out_total = (cres && csilk_json_array_size(cres) > 0)
                         ? db_get_int(csilk_json_array_get(cres, 0), "cnt")
                         : 0;
        if (cres) {
            csilk_json_free(cres);
        }
    }

    char             sql[2560];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    append_bill_select_cols(&qb);
    mf_sql_append_clause(&qb, &from_where);
    mf_sql_append(&qb, " ORDER BY b.next_due_date ASC, b.id DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&qb, page_size);
    mf_sql_bind_i64(&qb, offset);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
mf_recurring_repo_update(csilk_db_pool_t* pool, const mf_recurring_bill_t* b)
{
    if (!pool || !b || b->id <= 0) {
        return -1;
    }
    char sql[2560];
    char amt_s[64], rem_s[64], rate_s[64];
    money_to_string(b->amount, amt_s, sizeof(amt_s));
    money_to_string(b->remaining_principal, rem_s, sizeof(rem_s));
    decimal_to_string_fixed(b->annual_rate_pct, 6, rate_s, sizeof(rate_s));

    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE recurring_bills SET "
                  "name = ?, bill_type = ?, funding_asset_id = ?, "
                  "liability_asset_id = NULLIF(?, 0), category_id = NULLIF(?, 0), "
                  "tag_ids_json = ?, currency = ?, amount = ?, remaining_principal = ?, "
                  "amortization_method = ?, annual_rate_pct = ?, total_periods = ?, "
                  "completed_periods = ?, frequency = ?, day_of_period = ?, statement_day = ?, "
                  "start_date = ?, end_date = ?, next_due_date = ?, lead_days = ?, "
                  "auto_post = ?, status = ?, note = ?, updated_at = CURRENT_TIMESTAMP WHERE ");
    mf_sql_bind_str(&qb, b->name);
    mf_sql_bind_str(&qb, b->bill_type);
    mf_sql_bind_i64(&qb, b->funding_asset_id);
    mf_sql_bind_i64(&qb, b->liability_asset_id);
    mf_sql_bind_i64(&qb, b->category_id);
    mf_sql_bind_str(&qb, b->tag_ids_json[0] ? b->tag_ids_json : "[]");
    mf_sql_bind_str(&qb, currency_code(&b->currency));
    mf_sql_bind_str(&qb, amt_s);
    mf_sql_bind_str(&qb, rem_s);
    mf_sql_bind_str(&qb, b->amortization_method[0] ? b->amortization_method : "none");
    mf_sql_bind_str(&qb, rate_s);
    mf_sql_bind_i64(&qb, b->total_periods);
    mf_sql_bind_i64(&qb, b->completed_periods);
    mf_sql_bind_str(&qb, b->frequency);
    mf_sql_bind_i64(&qb, b->day_of_period);
    mf_sql_bind_i64(&qb, b->statement_day);
    mf_sql_bind_str(&qb, b->start_date);
    mf_sql_bind_str(&qb, b->end_date);
    mf_sql_bind_str(&qb, b->next_due_date);
    mf_sql_bind_i64(&qb, b->lead_days);
    mf_sql_bind_str(&qb, b->auto_post ? "1" : "0");
    mf_sql_bind_str(&qb, b->status);
    mf_sql_bind_str(&qb, b->note);

    if (b->ledger_id > 0) {
        mf_sql_append(
            &qb,
            "id = ? AND COALESCE(NULLIF(recurring_bills.ledger_id, 0), "
            "(SELECT ledger_id FROM assets WHERE id = recurring_bills.funding_asset_id)) = ? "
            "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("recurring_bills",
                                                       "funding_asset_id") " RETURNING id");
        mf_sql_bind_i64(&qb, b->id);
        mf_sql_bind_i64(&qb, b->ledger_id);
        mf_sql_bind_i64(&qb, b->user_id);
        mf_sql_bind_i64(&qb, b->user_id);
        mf_sql_bind_i64(&qb, b->user_id);
    } else {
        mf_sql_append(&qb, "id = ? AND user_id = ? RETURNING id");
        mf_sql_bind_i64(&qb, b->id);
        mf_sql_bind_i64(&qb, b->user_id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    bool          ok = (res && csilk_json_array_size(res) > 0);
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_recurring_repo_update_progress(csilk_db_pool_t* pool, const mf_recurring_bill_t* b)
{
    if (!pool || !b || b->id <= 0) {
        return -1;
    }
    char rem_s[64];
    money_to_string(b->remaining_principal, rem_s, sizeof(rem_s));
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE recurring_bills SET remaining_principal = ?, completed_periods = ?, "
                  "next_due_date = ?, status = ?, updated_at = CURRENT_TIMESTAMP "
                  "WHERE id = ? RETURNING id");
    mf_sql_bind_str(&qb, rem_s);
    mf_sql_bind_i64(&qb, b->completed_periods);
    mf_sql_bind_str(&qb, b->next_due_date);
    mf_sql_bind_str(&qb, b->status);
    mf_sql_bind_i64(&qb, b->id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    bool          ok = (res && csilk_json_array_size(res) > 0);
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_recurring_repo_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "DELETE FROM recurring_bills WHERE ");
    if (ledger_id > 0) {
        mf_sql_append(
            &qb,
            "id = ? AND COALESCE(NULLIF(recurring_bills.ledger_id, 0), "
            "(SELECT ledger_id FROM assets WHERE id = recurring_bills.funding_asset_id)) = ? "
            "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("recurring_bills",
                                                       "funding_asset_id") " RETURNING id");
        mf_sql_bind_i64(&qb, id);
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "id = ? AND user_id = ? RETURNING id");
        mf_sql_bind_i64(&qb, id);
        mf_sql_bind_i64(&qb, user_id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    bool          ok = (res && csilk_json_array_size(res) > 0);
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

static int
hydrate_bill_array(csilk_json_t* rows, mf_recurring_bill_t** out_list, size_t* out_count)
{
    if (!rows) {
        *out_list = NULL;
        *out_count = 0;
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n == 0) {
        csilk_json_free(rows);
        *out_list = NULL;
        *out_count = 0;
        return 0;
    }
    mf_recurring_bill_t* list = (mf_recurring_bill_t*)calloc(n, sizeof(mf_recurring_bill_t));
    if (!list) {
        csilk_json_free(rows);
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        hydrate_bill_from_row(csilk_json_array_get(rows, i), &list[i]);
    }
    csilk_json_free(rows);
    *out_list = list;
    *out_count = n;
    return 0;
}

int
mf_recurring_repo_list_due(csilk_db_pool_t*      pool,
                           const char*           cutoff_ymd,
                           mf_recurring_bill_t** out_list,
                           size_t*               out_count)
{
    if (!pool || !cutoff_ymd || !out_list || !out_count) {
        return -1;
    }
    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    append_bill_select_cols(&qb);
    mf_sql_append(&qb,
                  "FROM recurring_bills b "
                  "JOIN assets fa ON fa.id = b.funding_asset_id "
                  "LEFT JOIN assets la ON la.id = b.liability_asset_id "
                  "LEFT JOIN categories c ON c.id = b.category_id "
                  "WHERE b.status = 'active' AND b.next_due_date <= ? "
                  "ORDER BY b.next_due_date ASC, b.id ASC");
    mf_sql_bind_str(&qb, cutoff_ymd);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* rows = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    return hydrate_bill_array(rows, out_list, out_count);
}

int
mf_recurring_repo_list_active_ledger(csilk_db_pool_t*      pool,
                                     int64_t               user_id,
                                     int64_t               ledger_id,
                                     mf_recurring_bill_t** out_list,
                                     size_t*               out_count)
{
    if (!pool || user_id <= 0 || !out_list || !out_count) {
        return -1;
    }
    mf_sql_clause_t cl;
    mf_sql_clause_init(&cl);
    mf_sql_clause_append(&cl,
                         " FROM recurring_bills b "
                         "JOIN assets fa ON fa.id = b.funding_asset_id "
                         "LEFT JOIN assets la ON la.id = b.liability_asset_id "
                         "LEFT JOIN categories c ON c.id = b.category_id "
                         "WHERE ");
    append_bill_scope_visible(&cl, user_id, ledger_id);
    mf_sql_clause_append(&cl, " AND b.status = 'active'");
    if (!mf_sql_clause_ok(&cl)) {
        return -1;
    }
    char             sql[2560];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    append_bill_select_cols(&qb);
    mf_sql_append_clause(&qb, &cl);
    mf_sql_append(&qb, " ORDER BY b.next_due_date ASC, b.id ASC");
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* rows = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    return hydrate_bill_array(rows, out_list, out_count);
}

void
mf_recurring_repo_free_bills(mf_recurring_bill_t* list)
{
    free(list);
}
