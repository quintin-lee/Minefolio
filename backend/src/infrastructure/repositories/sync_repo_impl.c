/**
 * @file sync_repo_impl.c
 * @brief 离线增量同步与乐观锁并发检查仓储实现
 */

#include "infrastructure/repositories/sync_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "domain/account/rules.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "common/sql_builder.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool
is_digit_span(const char* s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

int
mf_sync_normalize_ts(const char* raw, char* out, size_t cap)
{
    if (!raw || !out || cap < 20) {
        return -1;
    }
    const char* p = raw;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    if ((p[0] == 'W' || p[0] == 'w') && p[1] == '/') {
        p += 2;
    }
    while (*p == '"' || isspace((unsigned char)*p)) {
        p++;
    }
    /* 格式至少需要 YYYY-MM-DD HH:MM:SS (19 字符) */
    if (strlen(p) < 19) {
        return -1;
    }
    if (!is_digit_span(p, 4) || p[4] != '-' || !is_digit_span(p + 5, 2) || p[7] != '-' ||
        !(p[10] == ' ' || p[10] == 'T' || p[10] == 't') || !is_digit_span(p + 11, 2) ||
        p[13] != ':' || !is_digit_span(p + 14, 2) || p[16] != ':' || !is_digit_span(p + 17, 2)) {
        return -1;
    }

    int yr = (p[0] - '0') * 1000 + (p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0');
    int mo = (p[5] - '0') * 10 + (p[6] - '0');
    int dy = (p[8] - '0') * 10 + (p[9] - '0');
    int hr = (p[11] - '0') * 10 + (p[12] - '0');
    int mn = (p[14] - '0') * 10 + (p[15] - '0');
    int sc = (p[17] - '0') * 10 + (p[18] - '0');
    if (yr < 1970 || mo < 1 || mo > 12 || dy < 1 || dy > 31 || hr > 23 || mn > 59 || sc > 59) {
        return -1;
    }

    /* 检查尾部（仅允许可选小数秒、可选 Z/+00:00/-00:00、闭合引号及空白） */
    const char* tail = p + 19;
    if (*tail == '.') {
        tail++;
        if (!isdigit((unsigned char)*tail)) {
            return -1;
        }
        while (isdigit((unsigned char)*tail)) {
            tail++;
        }
    }
    if (*tail == 'Z' || *tail == 'z') {
        tail++;
    } else if ((*tail == '+' || *tail == '-') && strlen(tail) >= 3 &&
               is_digit_span(tail + 1, 2)) {
        /* 仅支持 +00:00 / +0000 或无偏置；若携带非零时区偏置拒绝以免误比 */
        if (tail[1] != '0' || tail[2] != '0') {
            return -1;
        }
        tail += 3;
        if (*tail == ':') {
            tail++;
        }
        if (is_digit_span(tail, 2)) {
            if (tail[0] != '0' || tail[1] != '0') {
                return -1;
            }
            tail += 2;
        }
    }
    while (*tail == '"' || isspace((unsigned char)*tail)) {
        tail++;
    }
    if (*tail != '\0') {
        return -1;
    }

    snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d", yr, mo, dy, hr, mn, sc);
    return 0;
}

void
mf_sync_utc_offset(int64_t delta_sec, char* out, size_t cap)
{
    if (!out || cap < 20) {
        return;
    }
    time_t    target = time(NULL) + (time_t)delta_sec;
    struct tm tm_utc;
    gmtime_r(&target, &tm_utc);
    snprintf(out,
             cap,
             "%04d-%02d-%02d %02d:%02d:%02d",
             tm_utc.tm_year + 1900,
             tm_utc.tm_mon + 1,
             tm_utc.tm_mday,
             tm_utc.tm_hour,
             tm_utc.tm_min,
             tm_utc.tm_sec);
}

void
mf_sync_utc_now(char* out, size_t cap)
{
    mf_sync_utc_offset(0, out, cap);
}

int
mf_sync_tombstone_retention_days(void)
{
    const char* env_v = getenv("MINEFOLIO_SYNC_TOMBSTONE_RETENTION_DAYS");
    int         days = (env_v && env_v[0]) ? atoi(env_v) : 90;
    if (days <= 0) {
        days = 90;
    } else if (days > 3650) {
        days = 3650;
    }
    return days;
}

void
mf_sync_append_updated_since_builder(mf_sql_builder_t* qb, const char* expr, const char* since)
{
    char norm[32] = {0};
    if (!qb || !expr || mf_sync_normalize_ts(since, norm, sizeof(norm)) != 0) {
        return;
    }
    mf_sql_appendf(qb,
                   db_is_postgres() ? " AND %s >= CAST(? AS TIMESTAMP)" : " AND %s >= ?",
                   expr);
    mf_sql_bind_str_copy(qb, norm);
}

void
mf_sync_append_updated_since_clause(mf_sql_clause_t* clause, const char* expr, const char* since)
{
    char norm[32] = {0};
    if (!clause || !expr || mf_sync_normalize_ts(since, norm, sizeof(norm)) != 0) {
        return;
    }
    mf_sql_clause_appendf(clause,
                          db_is_postgres() ? " AND %s >= CAST(? AS TIMESTAMP)" : " AND %s >= ?",
                          expr);
    mf_sql_clause_bind_str_copy(clause, norm);
}

static const char*
sync_table_name(mf_idem_table_t table)
{
    switch (table) {
    case MF_IDEM_TABLE_ACCOUNTS:
        return "accounts";
    case MF_IDEM_TABLE_ASSETS:
        return "assets";
    case MF_IDEM_TABLE_CATEGORIES:
        return "categories";
    case MF_IDEM_TABLE_TAGS:
        return "tags";
    case MF_IDEM_TABLE_TRANSACTIONS:
        return "transactions";
    case MF_IDEM_TABLE_DAILY_EXPENSES:
        return "daily_expenses";
    default:
        return NULL;
    }
}

static int64_t
lookup_asset_account_id(csilk_db_pool_t* pool, int64_t asset_id)
{
    if (!pool || asset_id <= 0) {
        return 0;
    }
    csilk_json_t* rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT COALESCE(account_id, 0) AS account_id FROM assets WHERE id=? LIMIT 1",
        (const csilk_db_param_t[]){db_param_i64(asset_id), csilk_db_params_end()});
    int64_t acct_id = 0;
    if (rows && csilk_json_array_size(rows) > 0) {
        acct_id = db_get_int(csilk_json_array_get(rows, 0), "account_id");
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return acct_id;
}

static bool
check_sync_account_rbac(csilk_db_pool_t* pool,
                        mf_idem_table_t  table,
                        int64_t          record_id,
                        int64_t          user_id,
                        int64_t          ledger_id,
                        const csilk_json_t* row,
                        int*             out_mask_balance,
                        int*             out_mask_account_no)
{
    *out_mask_balance = 0;
    *out_mask_account_no = 0;

    if (table == MF_IDEM_TABLE_TAGS || table == MF_IDEM_TABLE_CATEGORIES) {
        return true;
    }

    int64_t row_lid = db_get_int(row, "ledger_id");
    int64_t eff_lid = ledger_id > 0 ? ledger_id : row_lid;
    if (eff_lid <= 0) {
        return true;
    }

    char role[32] = {0};
    if (!ledger_get_user_role(pool, eff_lid, user_id, role, sizeof(role))) {
        return false;
    }
    if (strcmp(role, "owner") == 0) {
        return true;
    }
    if (strcmp(role, "editor") != 0) {
        return false;
    }

    int64_t acct_ids[2] = {0, 0};
    size_t  acct_cnt = 0;
    if (table == MF_IDEM_TABLE_ACCOUNTS) {
        acct_ids[acct_cnt++] = record_id;
    } else if (table == MF_IDEM_TABLE_ASSETS) {
        int64_t aid = db_get_int(row, "account_id");
        if (aid > 0) {
            acct_ids[acct_cnt++] = aid;
        }
    } else if (table == MF_IDEM_TABLE_TRANSACTIONS || table == MF_IDEM_TABLE_DAILY_EXPENSES) {
        int64_t asset_id = db_get_int(row, "asset_id");
        int64_t a1 = lookup_asset_account_id(pool, asset_id);
        if (a1 > 0) {
            acct_ids[acct_cnt++] = a1;
        }
        if (table == MF_IDEM_TABLE_TRANSACTIONS) {
            int64_t linked_id = db_get_int(row, "linked_asset_id");
            int64_t a2 = lookup_asset_account_id(pool, linked_id);
            if (a2 > 0 && a2 != a1) {
                acct_ids[acct_cnt++] = a2;
            }
        }
    }

    for (size_t i = 0; i < acct_cnt; i++) {
        csilk_json_t*           perm_res = account_perm_get(pool, eff_lid, acct_ids[i], user_id);
        mf_account_perm_level_t configured = MF_ACCOUNT_PERM_INHERIT;
        int                     mb = 0;
        int                     ma = 0;
        if (perm_res && csilk_json_array_size(perm_res) > 0) {
            const csilk_json_t* pr = csilk_json_array_get(perm_res, 0);
            configured =
                mf_account_rule_parse_perm_level(csilk_json_get_string(pr, "permission_level"));
            mb = db_get_int(pr, "mask_balance") != 0 ? 1 : 0;
            ma = db_get_int(pr, "mask_account_no") != 0 ? 1 : 0;
        }
        if (perm_res) {
            csilk_json_free(perm_res);
        }

        mf_account_perm_level_t eff = mf_account_rule_effective_perm(configured, role);
        bool                    allowed = (table == MF_IDEM_TABLE_ACCOUNTS)
                                              ? mf_account_rule_can_manage(eff)
                                              : mf_account_rule_can_write_tx(eff);
        if (!allowed) {
            return false;
        }
        if (mb) {
            *out_mask_balance = 1;
        }
        if (ma) {
            *out_mask_account_no = 1;
        }
    }
    return true;
}

static void
redact_sync_remote_payload(csilk_json_t* payload, int mask_balance, int mask_account_no)
{
    if (!payload) {
        return;
    }
    if (mask_balance) {
        static const char* const bal_fields[] = {
            "current_value",
            "quantity",
            "cost_basis",
            "net_value",
            "unit_cost",
            "unit_price",
            "price_per_unit",
            "amount",
            "fee",
            "total_amount",
            "realized_pnl",
            NULL,
        };
        for (int i = 0; bal_fields[i] != NULL; i++) {
            if (csilk_json_get(payload, bal_fields[i]) != NULL) {
                csilk_json_replace_object(payload, bal_fields[i], csilk_json_null());
            }
        }
    }
    if (mask_account_no && csilk_json_get(payload, "account_no") != NULL) {
        csilk_json_replace_object(payload, "account_no", csilk_json_string_new("****"));
    }
}

int
mf_sync_check_expected_updated_at(csilk_db_pool_t*           pool,
                                  mf_idem_table_t table,
                                  int64_t         record_id,
                                  int64_t         user_id,
                                  int64_t         ledger_id,
                                  const char*     expected_ts,
                                  csilk_json_t**  out_remote_payload,
                                  char*           out_server_ts,
                                  size_t          server_ts_cap)
{
    if (out_remote_payload) {
        *out_remote_payload = NULL;
    }
    if (out_server_ts && server_ts_cap > 0) {
        out_server_ts[0] = '\0';
    }
    if (!pool || record_id <= 0 || user_id <= 0 || !expected_ts || !expected_ts[0]) {
        return 0;
    }

    char expected_norm[32] = {0};
    if (mf_sync_normalize_ts(expected_ts, expected_norm, sizeof(expected_norm)) != 0) {
        return 0;
    }

    const char* tname = sync_table_name(table);
    if (!tname) {
        return -1;
    }

    char             sql_buf[768];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql_buf, sizeof(sql_buf));
    if (table == MF_IDEM_TABLE_TAGS) {
        mf_sql_appendf(&qb, "SELECT * FROM %s WHERE id=? AND user_id=? LIMIT 1", tname);
        mf_sql_bind_i64(&qb, record_id);
        mf_sql_bind_i64(&qb, user_id);
    } else if (ledger_id > 0) {
        mf_sql_appendf(&qb,
                       "SELECT * FROM %s WHERE id=? AND "
                       "(ledger_id=? OR ((ledger_id IS NULL OR ledger_id = 0) AND user_id=?)) "
                       "LIMIT 1",
                       tname);
        mf_sql_bind_i64(&qb, record_id);
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_appendf(&qb,
                       "SELECT * FROM %s WHERE id=? AND user_id=? AND "
                       "(ledger_id IS NULL OR ledger_id = 0) LIMIT 1",
                       tname);
        mf_sql_bind_i64(&qb, record_id);
        mf_sql_bind_i64(&qb, user_id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* rows =
        csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows || !csilk_json_is_array(rows) || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 0;
    }

    csilk_json_t* row = csilk_json_array_get(rows, 0);
    int           mask_balance = 0;
    int           mask_account_no = 0;
    if (!check_sync_account_rbac(pool,
                                 table,
                                 record_id,
                                 user_id,
                                 ledger_id,
                                 row,
                                 &mask_balance,
                                 &mask_account_no)) {
        csilk_json_free(rows);
        return 0;
    }

    const char* raw_server_ts = csilk_json_get_string(row, "updated_at");
    if (!raw_server_ts || !raw_server_ts[0]) {
        raw_server_ts = csilk_json_get_string(row, "created_at");
    }

    char server_norm[32] = {0};
    if (mf_sync_normalize_ts(raw_server_ts, server_norm, sizeof(server_norm)) != 0) {
        csilk_json_free(rows);
        return 0;
    }

    if (strcmp(expected_norm, server_norm) == 0) {
        csilk_json_free(rows);
        return 0;
    }

    if (out_server_ts && server_ts_cap > 0) {
        snprintf(out_server_ts, server_ts_cap, "%s", server_norm);
    }
    if (out_remote_payload) {
        csilk_json_t* copy = csilk_json_copy(row);
        if (copy) {
            redact_sync_remote_payload(copy, mask_balance, mask_account_no);
            *out_remote_payload = copy;
        }
    }
    csilk_json_free(rows);
    return 1;
}

int
mf_sync_record_tombstone(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* table_name, int64_t record_id)
{
    if (!pool || user_id <= 0 || !table_name || !table_name[0] || record_id <= 0) {
        return -1;
    }
    char             sql_buf[256];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql_buf, sizeof(sql_buf));
    mf_sql_append(&qb,
                  "INSERT INTO sync_tombstones (user_id, ledger_id, table_name, record_id) "
                  "VALUES (?, ?, ?, ?)");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, ledger_id > 0 ? ledger_id : 0);
    mf_sql_bind_str(&qb, table_name);
    mf_sql_bind_i64(&qb, record_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    return csilk_db_exec_param(pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
mf_sync_list_tombstones(csilk_db_pool_t*          pool,
                        int64_t        user_id,
                        int64_t        ledger_id,
                        const char*    since_ts,
                        int64_t        limit,
                        csilk_json_t** out_list,
                        bool*          out_has_more)
{
    if (out_has_more) {
        *out_has_more = false;
    }
    if (!out_list) {
        return -1;
    }
    *out_list = NULL;
    if (!pool || user_id <= 0) {
        return -1;
    }

    char since_norm[32] = {0};
    if (mf_sync_normalize_ts(since_ts, since_norm, sizeof(since_norm)) != 0) {
        snprintf(since_norm, sizeof(since_norm), "1970-01-01 00:00:00");
    }
    if (limit <= 0 || limit > 2000) {
        limit = 1000;
    }

    char             sql_buf[640];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql_buf, sizeof(sql_buf));
    mf_sql_append(
        &qb,
        "SELECT st.table_name, st.record_id, st.deleted_at FROM sync_tombstones st WHERE ");
    mf_sql_append(&qb, db_is_postgres() ? "st.deleted_at >= CAST(? AS TIMESTAMP)" : "st.deleted_at >= ?");
    mf_sql_bind_str(&qb, since_norm);
    if (ledger_id > 0) {
        mf_sql_append(&qb,
                      " AND ((st.ledger_id = ? AND EXISTS (SELECT 1 FROM ledger_members lm WHERE "
                      "lm.ledger_id = st.ledger_id AND lm.user_id = ?)) "
                      "OR (st.ledger_id = 0 AND st.user_id = ?))");
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, " AND st.user_id = ?");
        mf_sql_bind_i64(&qb, user_id);
    }
    mf_sql_append(&qb, " ORDER BY st.deleted_at ASC, st.id ASC LIMIT ?");
    mf_sql_bind_i64(&qb, limit + 1);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* rows =
        csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows) {
        *out_list = csilk_json_array();
        return 0;
    }

    csilk_json_t* arr = csilk_json_array();
    size_t        n = csilk_json_array_size(rows);
    size_t        emit_n = n;
    if (n > (size_t)limit) {
        emit_n = (size_t)limit;
        if (out_has_more) {
            *out_has_more = true;
        }
    }
    for (size_t i = 0; i < emit_n; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        const char*   tname = csilk_json_get_string(r, "table_name");
        int64_t       rec_id = db_get_int(r, "record_id");
        const char*   del_at = csilk_json_get_string(r, "deleted_at");
        csilk_json_t* obj = csilk_json_object();
        csilk_json_add_string(obj, "table_name", tname ? tname : "");
        csilk_json_add_int(obj, "record_id", rec_id);
        csilk_json_add_string(obj, "deleted_at", del_at ? del_at : "");
        csilk_json_add_item(arr, obj);
    }
    csilk_json_free(rows);
    *out_list = arr;
    return 0;
}

int
mf_sync_prune_tombstones(csilk_db_pool_t* pool, int retention_days)
{
    if (!pool) {
        return -1;
    }
    int days = (retention_days > 0) ? retention_days : mf_sync_tombstone_retention_days();
    if (days > 3650) {
        days = 3650;
    }
    char cutoff[32] = {0};
    mf_sync_utc_offset(-(int64_t)days * 86400, cutoff, sizeof(cutoff));

    char             sql_buf[192];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql_buf, sizeof(sql_buf));
    mf_sql_append(&qb,
                  db_is_postgres() ? "DELETE FROM sync_tombstones WHERE deleted_at < CAST(? AS TIMESTAMP)"
                                   : "DELETE FROM sync_tombstones WHERE deleted_at < ?");
    mf_sql_bind_str(&qb, cutoff);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    return csilk_db_exec_param(pool, mf_sql_str(&qb), mf_sql_params(&qb));
}
