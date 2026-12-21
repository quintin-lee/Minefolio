#pragma once
#include "common/pool_fwd.h"

/**
 * @file import_rule_usecases.h
 * @brief 导入分类规则应用层用例接口
 */

#include "csilk/csilk.h"
#include <stdint.h>

csilk_json_t* import_rule_usecase_list(csilk_db_pool_t* pool, int64_t user_id);

csilk_json_t* import_rule_usecase_list_paged(
    csilk_db_pool_t* pool, int64_t user_id, int64_t page, int64_t page_size, int64_t* out_total);

csilk_json_t* import_rule_usecase_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id);

int64_t import_rule_usecase_create(csilk_db_pool_t*       pool,
                                   int64_t     user_id,
                                   const char* keyword,
                                   const char* match_field,
                                   const char* match_type,
                                   int64_t     category_id,
                                   const char* target_type,
                                   int         priority,
                                   int         is_active);

int64_t import_rule_usecase_create_v2(csilk_db_pool_t*       pool,
                                      int64_t     user_id,
                                      const char* keyword,
                                      const char* match_field,
                                      const char* match_type,
                                      int64_t     category_id,
                                      const char* target_type,
                                      int         priority,
                                      int         is_active,
                                      const char* tag_ids,
                                      int         mark_transfer,
                                      const char* amount_min,
                                      const char* amount_max,
                                      const char* rule_group);

int import_rule_usecase_update(csilk_db_pool_t*       pool,
                               int64_t     user_id,
                               int64_t     id,
                               const char* keyword,
                               const char* match_field,
                               const char* match_type,
                               int64_t     category_id,
                               const char* target_type,
                               int         priority,
                               int         is_active);

int import_rule_usecase_update_v2(csilk_db_pool_t*       pool,
                                  int64_t     user_id,
                                  int64_t     id,
                                  const char* keyword,
                                  const char* match_field,
                                  const char* match_type,
                                  int64_t     category_id,
                                  const char* target_type,
                                  int         priority,
                                  int         is_active,
                                  const char* tag_ids,
                                  int         mark_transfer,
                                  const char* amount_min,
                                  const char* amount_max,
                                  const char* rule_group);

int import_rule_usecase_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id);

csilk_json_t* import_rule_usecase_reset_defaults(csilk_db_pool_t* pool, int64_t user_id);
