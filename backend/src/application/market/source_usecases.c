#include "application/market/source_usecases.h"
#include "domain/market/repository.h"
#include "services/market/quote_driver.h"
#include "common/db.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

int
market_source_usecase_list_drivers(mf_market_driver_info_t* out_drivers, int max_drivers)
{
    if (!out_drivers || max_drivers <= 0) {
        return 0;
    }
    quote_driver_t* drivers[QUOTE_DRIVER_MAX_REGISTERED];
    int             n = quote_driver_list(drivers, QUOTE_DRIVER_MAX_REGISTERED);
    if (n > max_drivers) {
        n = max_drivers;
    }
    for (int i = 0; i < n; i++) {
        memset(&out_drivers[i], 0, sizeof(out_drivers[i]));
        if (drivers[i]->name) {
            snprintf(out_drivers[i].name, sizeof(out_drivers[i].name), "%s", drivers[i]->name);
        }
        if (drivers[i]->source_type) {
            snprintf(out_drivers[i].source_type,
                     sizeof(out_drivers[i].source_type),
                     "%s",
                     drivers[i]->source_type);
        }
        if (drivers[i]->description) {
            snprintf(out_drivers[i].description,
                     sizeof(out_drivers[i].description),
                     "%s",
                     drivers[i]->description);
        }
    }
    return n;
}

int
market_source_usecase_list_prefs(csilk_db_pool_t*         pool,
                                 int64_t                  user_id,
                                 mf_market_source_pref_t* out_prefs,
                                 int                      max_prefs)
{
    if (user_id <= 0 || !out_prefs || max_prefs <= 0) {
        return 0;
    }
    return mf_market_repo_list_source_prefs(pool, user_id, out_prefs, max_prefs);
}

int
market_source_usecase_upsert_pref(csilk_db_pool_t* pool, const market_source_pref_cmd_t* cmd)
{
    if (!pool || !cmd || cmd->user_id <= 0 || !cmd->source_type[0] || !cmd->driver_name[0]) {
        return -1;
    }

    mf_market_source_pref_t pref;
    memset(&pref, 0, sizeof(pref));
    pref.user_id = cmd->user_id;
    strncpy(pref.source_type, cmd->source_type, sizeof(pref.source_type) - 1);
    strncpy(pref.driver_name, cmd->driver_name, sizeof(pref.driver_name) - 1);
    pref.priority = cmd->priority;
    pref.enabled = cmd->enabled != 0;
    strncpy(pref.config_json,
            cmd->config_json[0] ? cmd->config_json : "{}",
            sizeof(pref.config_json) - 1);

    return mf_market_repo_upsert_source_pref(pool, &pref);
}

int
market_source_usecase_delete_pref(csilk_db_pool_t* pool, int64_t user_id, int64_t pref_id)
{
    if (user_id <= 0 || pref_id <= 0) {
        return -1;
    }
    return mf_market_repo_delete_source_pref(pool, user_id, pref_id);
}

int
market_source_usecase_record_health(csilk_db_pool_t* pool,
                                    const char*      driver_name,
                                    int              success,
                                    int              latency_ms,
                                    const char*      error_msg)
{
    if (!pool || !driver_name || !driver_name[0]) {
        return -1;
    }

    time_t    now = time(NULL);
    struct tm tm_now;
    gmtime_r(&now, &tm_now);
    char today[16];
    strftime(today, sizeof(today), "%Y-%m-%d", &tm_now);

    return mf_market_repo_record_health(pool,
                                        driver_name,
                                        today,
                                        1,
                                        success ? 1 : 0,
                                        latency_ms > 0 ? latency_ms : 0,
                                        error_msg ? error_msg : "");
}

int
market_source_usecase_list_health(csilk_db_pool_t*           pool,
                                  const char*                driver_name,
                                  const char*                start_date,
                                  const char*                end_date,
                                  mf_market_source_health_t* out_rows,
                                  int                        max_rows)
{
    if (!pool || !out_rows || max_rows <= 0) {
        return 0;
    }
    return mf_market_repo_list_health(pool, driver_name, start_date, end_date, out_rows, max_rows);
}
