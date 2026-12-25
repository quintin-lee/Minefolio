#include "domain/market/repository.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
format_utc_iso_now(char out[24])
{
    time_t    now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);
    strftime(out, 24, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
}

/* ── Market Source Preferences ── */

int
mf_market_repo_list_source_prefs(csilk_db_pool_t*         pool,
                                 int64_t                  user_id,
                                 mf_market_source_pref_t* out_prefs,
                                 int                      max_prefs)
{
    if (!pool || user_id <= 0 || !out_prefs || max_prefs <= 0) {
        return 0;
    }

    csilk_json_t* rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT id, user_id, source_type, driver_name, priority, enabled, config_json, "
        "created_at, updated_at FROM market_source_prefs WHERE user_id = ? "
        "ORDER BY source_type, priority ASC",
        (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 0;
    }

    int    count = 0;
    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n && count < max_prefs; i++) {
        csilk_json_t*            r = csilk_json_array_get(rows, i);
        mf_market_source_pref_t* p = &out_prefs[count];
        memset(p, 0, sizeof(*p));
        p->id = db_get_int(r, "id");
        p->user_id = db_get_int(r, "user_id");
        const char* st = csilk_json_get_string(r, "source_type");
        if (st) {
            strncpy(p->source_type, st, sizeof(p->source_type) - 1);
        }
        const char* dn = csilk_json_get_string(r, "driver_name");
        if (dn) {
            strncpy(p->driver_name, dn, sizeof(p->driver_name) - 1);
        }
        p->priority = db_get_int(r, "priority");
        p->enabled = db_get_bool(r, "enabled");
        const char* cfg = csilk_json_get_string(r, "config_json");
        strncpy(p->config_json, (cfg && cfg[0]) ? cfg : "{}", sizeof(p->config_json) - 1);
        const char* ca = csilk_json_get_string(r, "created_at");
        if (ca) {
            strncpy(p->created_at, ca, sizeof(p->created_at) - 1);
        }
        const char* ua = csilk_json_get_string(r, "updated_at");
        if (ua) {
            strncpy(p->updated_at, ua, sizeof(p->updated_at) - 1);
        }
        count++;
    }

    csilk_json_free(rows);
    return count;
}

int
mf_market_repo_upsert_source_pref(csilk_db_pool_t* pool, const mf_market_source_pref_t* pref)
{
    if (!pool || !pref || pref->user_id <= 0 || !pref->source_type[0] || !pref->driver_name[0]) {
        return -1;
    }

    const char* cfg = pref->config_json[0] ? pref->config_json : "{}";

    char now_iso[24];
    format_utc_iso_now(now_iso);

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO market_source_prefs (user_id, source_type, driver_name, priority, enabled, "
        "config_json) VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(user_id, source_type, driver_name) DO UPDATE SET "
        "priority = excluded.priority, enabled = excluded.enabled, "
        "config_json = excluded.config_json, "
        "updated_at = ?",
        (const csilk_db_param_t[]){db_param_i64(pref->user_id),
                                   db_param_text(pref->source_type),
                                   db_param_text(pref->driver_name),
                                   db_param_i64(pref->priority),
                                   db_param_i64(pref->enabled ? 1 : 0),
                                   db_param_text(cfg),
                                   db_param_text(now_iso),
                                   csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_market_repo_delete_source_pref(csilk_db_pool_t* pool, int64_t user_id, int64_t pref_id)
{
    if (!pool || user_id <= 0 || pref_id <= 0) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM market_source_prefs WHERE id = ? AND user_id = ?",
        (const csilk_db_param_t[]){
            db_param_i64(pref_id), db_param_i64(user_id), csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}

/* ── Market Source Health ── */

int
mf_market_repo_record_health(csilk_db_pool_t* pool,
                             const char*      driver_name,
                             const char*      stat_date,
                             int              total_delta,
                             int              success_delta,
                             int              latency_ms,
                             const char*      error_msg)
{
    if (!pool || !driver_name || !driver_name[0] || !stat_date || !stat_date[0]) {
        return -1;
    }

    const char* err = (error_msg && error_msg[0]) ? error_msg : "";
    char        now_iso[24];
    format_utc_iso_now(now_iso);

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO market_source_health (driver_name, stat_date, total_calls, success_calls, "
        "avg_latency_ms, last_error) VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(driver_name, stat_date) DO UPDATE SET "
        "total_calls = total_calls + excluded.total_calls, "
        "success_calls = success_calls + excluded.success_calls, "
        "avg_latency_ms = CASE WHEN excluded.avg_latency_ms > 0 THEN "
        "(avg_latency_ms * total_calls + excluded.avg_latency_ms * excluded.total_calls) / "
        "NULLIF(total_calls + excluded.total_calls, 0) ELSE avg_latency_ms END, "
        "last_error = CASE WHEN excluded.last_error != '' THEN excluded.last_error "
        "ELSE last_error END, "
        "updated_at = ?",
        (const csilk_db_param_t[]){db_param_text(driver_name),
                                   db_param_text(stat_date),
                                   db_param_i64(total_delta),
                                   db_param_i64(success_delta),
                                   db_param_i64(latency_ms),
                                   db_param_text(err),
                                   db_param_text(now_iso),
                                   csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}

int
mf_market_repo_list_health(csilk_db_pool_t*           pool,
                           const char*                driver_name,
                           const char*                start_date,
                           const char*                end_date,
                           mf_market_source_health_t* out_rows,
                           int                        max_rows)
{
    if (!pool || !out_rows || max_rows <= 0) {
        return 0;
    }

    const char* s_date = (start_date && start_date[0]) ? start_date : "1970-01-01";
    const char* e_date = (end_date && end_date[0]) ? end_date : "2999-12-31";

    csilk_json_t* rows = NULL;
    if (driver_name && driver_name[0]) {
        rows = csilk_db_query_param_json(
            pool,
            "SELECT id, driver_name, stat_date, total_calls, success_calls, avg_latency_ms, "
            "last_error, updated_at FROM market_source_health "
            "WHERE driver_name = ? AND stat_date >= ? AND stat_date <= ? "
            "ORDER BY stat_date DESC",
            (const char*[]){driver_name, s_date, e_date, NULL});
    } else {
        rows = csilk_db_query_param_json(
            pool,
            "SELECT id, driver_name, stat_date, total_calls, success_calls, avg_latency_ms, "
            "last_error, updated_at FROM market_source_health "
            "WHERE stat_date >= ? AND stat_date <= ? "
            "ORDER BY driver_name, stat_date DESC",
            (const char*[]){s_date, e_date, NULL});
    }

    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 0;
    }

    int    count = 0;
    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n && count < max_rows; i++) {
        csilk_json_t*              r = csilk_json_array_get(rows, i);
        mf_market_source_health_t* h = &out_rows[count];
        memset(h, 0, sizeof(*h));
        h->id = db_get_int(r, "id");
        const char* dn = csilk_json_get_string(r, "driver_name");
        if (dn) {
            strncpy(h->driver_name, dn, sizeof(h->driver_name) - 1);
        }
        const char* sd = csilk_json_get_string(r, "stat_date");
        if (sd) {
            strncpy(h->stat_date, sd, sizeof(h->stat_date) - 1);
        }
        h->total_calls = db_get_int(r, "total_calls");
        h->success_calls = db_get_int(r, "success_calls");
        h->avg_latency_ms = db_get_int(r, "avg_latency_ms");
        const char* le = csilk_json_get_string(r, "last_error");
        if (le) {
            strncpy(h->last_error, le, sizeof(h->last_error) - 1);
        }
        const char* ua = csilk_json_get_string(r, "updated_at");
        if (ua) {
            strncpy(h->updated_at, ua, sizeof(h->updated_at) - 1);
        }
        count++;
    }

    csilk_json_free(rows);
    return count;
}
