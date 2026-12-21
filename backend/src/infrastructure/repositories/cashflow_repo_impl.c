#include "infrastructure/repositories/cashflow_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
append_cashflow_scope_visible(mf_sql_clause_t* cl,
                              const char*      alias,
                              int64_t          user_id,
                              int64_t          ledger_id)
{
    if (ledger_id > 0) {
        mf_sql_clause_appendf(cl, "%s", MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("s", "ta"));
        mf_sql_clause_bind_i64(cl, ledger_id);
        mf_sql_clause_bind_i64(cl, user_id);
        mf_sql_clause_bind_i64(cl, user_id);
        mf_sql_clause_bind_i64(cl, user_id);
    } else {
        mf_sql_clause_appendf(cl, "%s.user_id = ?", alias);
        mf_sql_clause_bind_i64(cl, user_id);
    }
    mf_sql_clause_append(
        cl, " AND " MF_RBAC_ASSET_VISIBLE_SQL("sa") " AND " MF_RBAC_ASSET_VISIBLE_SQL("ta"));
    mf_sql_clause_bind_i64(cl, user_id);
    mf_sql_clause_bind_i64(cl, user_id);
    mf_sql_clause_bind_i64(cl, user_id);
    mf_sql_clause_bind_i64(cl, user_id);
}

static csilk_json_t*
query_cashflow_schedules_ext(csilk_db_pool_t* pool,
                             int64_t          user_id,
                             int64_t          ledger_id,
                             int64_t          id,
                             bool             only_active,
                             bool             paged,
                             int64_t          page,
                             int64_t          page_size,
                             int64_t*         out_total)
{
    if (paged) {
        if (page < 1) {
            page = 1;
        }
        if (page_size < 1) {
            page_size = 20;
        }
        if (page_size > 500) {
            page_size = 500;
        }
    }

    int64_t row_offset = paged ? (page - 1) * page_size : 0;

    mf_sql_clause_t from_where;
    mf_sql_clause_init(&from_where);
    mf_sql_clause_append(&from_where,
                         " FROM cashflow_schedules s "
                         "JOIN assets sa ON sa.id = s.source_asset_id "
                         "JOIN assets ta ON ta.id = s.target_asset_id "
                         "WHERE ");
    append_cashflow_scope_visible(&from_where, "s", user_id, ledger_id);
    if (only_active) {
        mf_sql_clause_append(&from_where, " AND s.status = 'active'");
    }
    if (id > 0) {
        mf_sql_clause_append(&from_where, " AND s.id = ?");
        mf_sql_clause_bind_i64(&from_where, id);
    }
    if (!mf_sql_clause_ok(&from_where)) {
        return NULL;
    }

    if (paged && out_total) {
        char             cnt_buf[2048];
        mf_sql_builder_t cnt_qb;
        mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
        mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt");
        mf_sql_append_clause(&cnt_qb, &from_where);
        if (!mf_sql_ok(&cnt_qb)) {
            return NULL;
        }
        csilk_json_t* c_rows =
            csilk_db_query_param_json(pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
        *out_total = (c_rows && csilk_json_array_size(c_rows) > 0)
                         ? db_get_int(csilk_json_array_get(c_rows, 0), "cnt")
                         : 0;
        if (c_rows) {
            csilk_json_free(c_rows);
        }
    }

    char             sql[2560];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "SELECT s.id, s.user_id, COALESCE(NULLIF(s.ledger_id, 0), ta.ledger_id) AS ledger_id, "
        "       s.source_asset_id, s.target_asset_id, s.name, "
        "       s.flow_type, s.frequency, s.start_date, s.end_date, s.expected_amount, "
        "       s.status, s.note, CAST(s.created_at AS TEXT) AS created_at, "
        "       CAST(s.updated_at AS TEXT) AS updated_at, "
        "       sa.name AS source_asset_name, sa.symbol AS source_symbol, "
        "       ta.name AS target_asset_name, ta.currency AS target_currency");
    mf_sql_append_clause(&qb, &from_where);
    if (id <= 0) {
        if (paged) {
            mf_sql_append(&qb, " ORDER BY s.id DESC LIMIT ? OFFSET ?");
            mf_sql_bind_i64(&qb, page_size);
            mf_sql_bind_i64(&qb, row_offset);
        } else {
            mf_sql_append(&qb, " ORDER BY s.id DESC");
        }
    }
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }

    return csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

static csilk_json_t*
query_cashflow_schedules(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id, bool only_active)
{
    return query_cashflow_schedules_ext(
        pool, user_id, ledger_id, id, only_active, false, 1, 500, NULL);
}

static const char* SQL_SCHEDULE_CREATE =
    "INSERT INTO cashflow_schedules (user_id, ledger_id, source_asset_id, target_asset_id, name, "
    "                                flow_type, frequency, start_date, end_date, "
    "                                expected_amount, status, note) "
    "VALUES (?, COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
    "        (SELECT ledger_id FROM assets WHERE id = ?)), ?, ?, ?, ?, ?, ?, ?, ?, 'active', ?) "
    "RETURNING id";

/* --- Helper: parse a schedule row into mf_cashflow_schedule_t --- */
static void
parse_schedule_row(csilk_json_t* row, int64_t user_id, mf_cashflow_schedule_t* out)
{
    out->id = (int64_t)db_get_int(row, "id");
    int64_t row_uid = (int64_t)db_get_int(row, "user_id");
    out->user_id = row_uid > 0 ? row_uid : user_id;
    out->ledger_id = (int64_t)db_get_int(row, "ledger_id");
    out->source_asset_id = (int64_t)db_get_int(row, "source_asset_id");
    out->target_asset_id = (int64_t)db_get_int(row, "target_asset_id");
    const char* s = csilk_json_get_string(row, "name");
    if (s) {
        snprintf(out->name, sizeof(out->name), "%s", s);
    }
    s = csilk_json_get_string(row, "flow_type");
    if (s) {
        snprintf(out->flow_type, sizeof(out->flow_type), "%s", s);
    }
    s = csilk_json_get_string(row, "frequency");
    if (s) {
        snprintf(out->frequency, sizeof(out->frequency), "%s", s);
    }
    s = csilk_json_get_string(row, "start_date");
    if (s) {
        snprintf(out->start_date, sizeof(out->start_date), "%s", s);
    }
    s = csilk_json_get_string(row, "end_date");
    if (s) {
        snprintf(out->end_date, sizeof(out->end_date), "%s", s);
    }
    s = csilk_json_get_string(row, "note");
    if (s) {
        snprintf(out->note, sizeof(out->note), "%s", s);
    }
    s = csilk_json_get_string(row, "status");
    if (s) {
        snprintf(out->status, sizeof(out->status), "%s", s);
    }
    const char* cur = csilk_json_get_string(row, "target_currency");
    currency_t  c = currency_from_str(cur ? cur : "CNY");
    out->expected_amount = db_get_money(row, "expected_amount", c);
}

/* --- Helper: convert schedule list to mf_cashflow_schedule_t array --- */
static int
convert_schedule_list(csilk_json_t*            json,
                      int64_t                  user_id,
                      mf_cashflow_schedule_t** out_list,
                      size_t*                  out_count)
{
    size_t n = csilk_json_array_size(json);
    if (n == 0) {
        csilk_json_free(json);
        return 0;
    }
    mf_cashflow_schedule_t* arr =
        (mf_cashflow_schedule_t*)calloc(n, sizeof(mf_cashflow_schedule_t));
    if (!arr) {
        csilk_json_free(json);
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* row = csilk_json_array_get(json, i);
        parse_schedule_row(row, user_id, &arr[i]);
    }
    csilk_json_free(json);
    *out_list = arr;
    *out_count = n;
    return 0;
}

int
mf_cashflow_repo_list(csilk_db_pool_t*         pool,
                      int64_t                  user_id,
                      int64_t                  ledger_id,
                      mf_cashflow_schedule_t** out_list,
                      size_t*                  out_count)
{
    if (!pool || !out_list || !out_count) {
        return -1;
    }
    *out_list = NULL;
    *out_count = 0;
    csilk_json_t* json = query_cashflow_schedules(pool, user_id, ledger_id, 0, false);
    if (!json) {
        return -1;
    }
    return convert_schedule_list(json, user_id, out_list, out_count);
}

void
mf_cashflow_repo_free_list(mf_cashflow_schedule_t* list, size_t count)
{
    (void)count;
    if (list) {
        free(list);
    }
}

int
mf_cashflow_repo_get(csilk_db_pool_t*        pool,
                     int64_t                 user_id,
                     int64_t                 ledger_id,
                     int64_t                 id,
                     mf_cashflow_schedule_t* out_schedule)
{
    if (!pool || !out_schedule || id <= 0) {
        return -1;
    }
    memset(out_schedule, 0, sizeof(*out_schedule));
    csilk_json_t* res = query_cashflow_schedules(pool, user_id, ledger_id, id, false);
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    parse_schedule_row(csilk_json_array_get(res, 0), user_id, out_schedule);
    csilk_json_free(res);
    return 0;
}

int
mf_cashflow_repo_create(csilk_db_pool_t* pool, const mf_cashflow_schedule_t* s, int64_t* out_id)
{
    if (!pool || !s) {
        return -1;
    }
    char lid[32], eamt[64];
    if (s->ledger_id > 0) {
        snprintf(lid, sizeof(lid), "%lld", (long long)s->ledger_id);
    } else {
        lid[0] = '\0';
    }
    money_to_string(s->expected_amount, eamt, sizeof(eamt));
    const csilk_db_param_t params[] = {db_param_i64(s->user_id),
                                       db_param_text(lid),
                                       db_param_i64(s->target_asset_id),
                                       db_param_i64(s->source_asset_id),
                                       db_param_i64(s->target_asset_id),
                                       db_param_text(s->name[0] ? s->name : ""),
                                       db_param_text(s->flow_type[0] ? s->flow_type : "dividend"),
                                       db_param_text(s->frequency[0] ? s->frequency : "monthly"),
                                       db_param_text(s->start_date[0] ? s->start_date : ""),
                                       db_param_text(s->end_date[0] ? s->end_date : ""),
                                       db_param_text(eamt),
                                       db_param_text(s->note[0] ? s->note : ""),
                                       csilk_db_params_end()};
    csilk_json_t*          res = csilk_db_query_param_json_typed(pool, SQL_SCHEDULE_CREATE, params);
    int64_t                id = -1;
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
mf_cashflow_repo_update(csilk_db_pool_t* pool, const mf_cashflow_schedule_t* s)
{
    if (!pool || !s || s->id <= 0) {
        return -1;
    }
    char lid[32];
    if (s->ledger_id > 0) {
        snprintf(lid, sizeof(lid), "%lld", (long long)s->ledger_id);
    } else {
        lid[0] = '\0';
    }

    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE cashflow_schedules "
                  "SET source_asset_id = ?, target_asset_id = ?, name = ?, flow_type = ?, "
                  "    frequency = ?, start_date = ?, end_date = ?, expected_amount = ?, "
                  "    note = ?, ledger_id = COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
                  "    (SELECT ledger_id FROM assets WHERE id = ?)), "
                  "    updated_at = CURRENT_TIMESTAMP WHERE ");
    mf_sql_bind_i64(&qb, s->source_asset_id);
    mf_sql_bind_i64(&qb, s->target_asset_id);
    mf_sql_bind_str(&qb, s->name[0] ? s->name : "");
    mf_sql_bind_str(&qb, s->flow_type[0] ? s->flow_type : "dividend");
    mf_sql_bind_str(&qb, s->frequency[0] ? s->frequency : "monthly");
    mf_sql_bind_str(&qb, s->start_date[0] ? s->start_date : "");
    mf_sql_bind_str(&qb, s->end_date[0] ? s->end_date : "");
    char eamt_str[64];
    money_to_string(s->expected_amount, eamt_str, sizeof(eamt_str));
    mf_sql_bind_str(&qb, eamt_str);
    mf_sql_bind_str(&qb, s->note[0] ? s->note : "");
    mf_sql_bind_str(&qb, lid);
    mf_sql_bind_i64(&qb, s->target_asset_id);

    if (s->ledger_id > 0) {
        mf_sql_append(
            &qb,
            "id = ? AND COALESCE(NULLIF(cashflow_schedules.ledger_id, 0), "
            "(SELECT ledger_id FROM assets WHERE id = cashflow_schedules.target_asset_id)) = ? "
            "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("cashflow_schedules",
                                                       "target_asset_id") " RETURNING id");
        mf_sql_bind_i64(&qb, s->id);
        mf_sql_bind_i64(&qb, s->ledger_id);
        mf_sql_bind_i64(&qb, s->user_id);
        mf_sql_bind_i64(&qb, s->user_id);
        mf_sql_bind_i64(&qb, s->user_id);
    } else {
        mf_sql_append(&qb, "user_id = ? AND id = ? RETURNING id");
        mf_sql_bind_i64(&qb, s->user_id);
        mf_sql_bind_i64(&qb, s->id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_cashflow_repo_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    if (!pool || id <= 0) {
        return -1;
    }
    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "DELETE FROM cashflow_schedules WHERE ");
    if (ledger_id > 0) {
        mf_sql_append(
            &qb,
            "id = ? AND COALESCE(NULLIF(cashflow_schedules.ledger_id, 0), "
            "(SELECT ledger_id FROM assets WHERE id = cashflow_schedules.target_asset_id)) = ? "
            "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("cashflow_schedules",
                                                       "target_asset_id") " RETURNING id");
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

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_cashflow_repo_list_active(csilk_db_pool_t*         pool,
                             int64_t                  user_id,
                             int64_t                  ledger_id,
                             mf_cashflow_schedule_t** out_list,
                             size_t*                  out_count)
{
    if (!pool || !out_list || !out_count) {
        return -1;
    }
    *out_list = NULL;
    *out_count = 0;
    csilk_json_t* json = query_cashflow_schedules(pool, user_id, ledger_id, 0, true);
    if (!json) {
        return -1;
    }
    return convert_schedule_list(json, user_id, out_list, out_count);
}

int
mf_cashflow_repo_get_actual_events(csilk_db_pool_t*      pool,
                                   int64_t               user_id,
                                   int64_t               ledger_id,
                                   const char*           year_month,
                                   mf_cashflow_event_t** out_events,
                                   size_t*               out_count)
{
    if (!pool || !out_events || !out_count) {
        return -1;
    }
    *out_events = NULL;
    *out_count = 0;
    char ym_prefix[32];
    snprintf(ym_prefix, sizeof(ym_prefix), "%s%%", year_month ? year_month : "");

    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT t.id, t.user_id, t.asset_id, t.amount, t.transaction_type, "
                  "CAST(t.transaction_date AS TEXT) AS transaction_date, t.note, "
                  "       a.name AS asset_name, a.currency AS asset_currency "
                  "FROM transactions t "
                  "JOIN assets a ON a.id = t.asset_id WHERE ");
    if (ledger_id > 0) {
        mf_sql_append(&qb, MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("t", "a"));
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "t.user_id = ?");
        mf_sql_bind_i64(&qb, user_id);
    }
    mf_sql_append(
        &qb,
        " AND t.transaction_type IN ('income', 'deposit', 'dividend', 'interest') "
        "AND CAST(t.transaction_date AS TEXT) LIKE ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " ORDER BY t.transaction_date ASC, t.id ASC");
    mf_sql_bind_str(&qb, ym_prefix);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* actual_txs = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!actual_txs) {
        return 0;
    }
    size_t count = csilk_json_array_size(actual_txs);
    if (count == 0) {
        csilk_json_free(actual_txs);
        return 0;
    }
    mf_cashflow_event_t* evs = (mf_cashflow_event_t*)calloc(count, sizeof(mf_cashflow_event_t));
    if (!evs) {
        csilk_json_free(actual_txs);
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        csilk_json_t* tx = csilk_json_array_get(actual_txs, i);
        evs[i].id = (int64_t)db_get_int(tx, "id");
        const char* tx_date = csilk_json_get_string(tx, "transaction_date");
        if (tx_date && strlen(tx_date) >= 10) {
            strncpy(evs[i].date, tx_date, 10);
        }
        const char* note = csilk_json_get_string(tx, "note");
        const char* asset_name = csilk_json_get_string(tx, "asset_name");
        snprintf(evs[i].name,
                 sizeof(evs[i].name),
                 "%s",
                 (note && note[0]) ? note : (asset_name ? asset_name : "收入"));
        snprintf(evs[i].flow_type, sizeof(evs[i].flow_type), "actual");
        const char* cur = csilk_json_get_string(tx, "asset_currency");
        evs[i].currency = currency_from_str(cur ? cur : "CNY");
        evs[i].amount = db_get_money(tx, "amount", evs[i].currency);
        evs[i].is_actual = true;
        snprintf(evs[i].status, sizeof(evs[i].status), "confirmed");
    }
    csilk_json_free(actual_txs);
    *out_events = evs;
    *out_count = count;
    return 0;
}

void
mf_cashflow_repo_free_events(mf_cashflow_event_t* events, size_t count)
{
    (void)count;
    if (events) {
        free(events);
    }
}

csilk_json_t*
cashflow_repo_list_detailed_paged(csilk_db_pool_t* pool,
                                  int64_t          user_id,
                                  int64_t          ledger_id,
                                  int64_t          page,
                                  int64_t          page_size,
                                  int64_t*         out_total)
{
    if (!pool || user_id <= 0) {
        if (out_total) {
            *out_total = 0;
        }
        return NULL;
    }
    return query_cashflow_schedules_ext(
        pool, user_id, ledger_id, 0, false, true, page, page_size, out_total);
}

csilk_json_t*
cashflow_repo_list_detailed(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    return query_cashflow_schedules(pool, user_id, ledger_id, 0, false);
}

csilk_json_t*
cashflow_repo_get_detailed(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return NULL;
    }
    return query_cashflow_schedules(pool, user_id, ledger_id, id, false);
}
