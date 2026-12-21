#pragma once
#include "common/pool_fwd.h"

#include "domain/market/entity.h"
#include <stdint.h>

typedef struct {
    int64_t user_id;
    char    source_type[32];
    char    driver_name[32];
    int     priority;
    int     enabled;
    char    config_json[512];
} market_source_pref_cmd_t;

typedef struct {
    char name[32];
    char source_type[32];
    char description[128];
} mf_market_driver_info_t;

int market_source_usecase_list_drivers(mf_market_driver_info_t* out_drivers, int max_drivers);

int market_source_usecase_list_prefs(csilk_db_pool_t*         pool,
                                     int64_t                  user_id,
                                     mf_market_source_pref_t* out_prefs,
                                     int                      max_prefs);

int market_source_usecase_upsert_pref(csilk_db_pool_t* pool, const market_source_pref_cmd_t* cmd);

int market_source_usecase_delete_pref(csilk_db_pool_t* pool, int64_t user_id, int64_t pref_id);

int market_source_usecase_record_health(csilk_db_pool_t* pool,
                                        const char*      driver_name,
                                        int              success,
                                        int              latency_ms,
                                        const char*      error_msg);

int market_source_usecase_list_health(csilk_db_pool_t*           pool,
                                      const char*                driver_name,
                                      const char*                start_date,
                                      const char*                end_date,
                                      mf_market_source_health_t* out_rows,
                                      int                        max_rows);
