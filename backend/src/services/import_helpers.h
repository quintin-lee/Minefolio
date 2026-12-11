#pragma once

#include "core/financial/decimal.h"
#include "csilk/csilk.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @file import_helpers.h
 * @brief 账单导入公共辅助模块（定点解析、资产/分类查找、智能规则匹配与幂等键计算）
 */

int mf_import_parse_positive_decimal(const char* s, decimal_t* out_dec);

int mf_import_apply_smart_rules(csilk_json_t* rules_arr,
                                const char*   desc,
                                const char*   counterparty,
                                const char*   note,
                                int64_t*      io_category_id,
                                char*         io_target_type,
                                size_t        target_type_cap);

typedef struct {
    int64_t category_id;
    int64_t matched_rule_id;
    char    target_type[16];
    char    tag_ids[256];
    int     mark_transfer;
} mf_smart_rule_match_v2_t;

int mf_import_apply_smart_rules_v2(csilk_json_t*              rules_arr,
                                   const char*                desc,
                                   const char*                counterparty,
                                   const char*                note,
                                   const decimal_t*           amount,
                                   mf_smart_rule_match_v2_t*  out_match);

void mf_import_append_error(char* buf, size_t cap, const char* fmt, ...);

int mf_import_resolve_asset_by_name(csilk_db_pool_t* pool,
                                    int64_t          user_id,
                                    int64_t          ledger_id,
                                    const char*      name,
                                    int64_t*         out_asset_id,
                                    int64_t*         out_account_id);

int mf_import_resolve_asset_by_id(csilk_db_pool_t* pool,
                                  int64_t          user_id,
                                  int64_t          ledger_id,
                                  int64_t          asset_id,
                                  int64_t*         out_asset_id,
                                  int64_t*         out_account_id);

int mf_import_resolve_asset_by_symbol(csilk_db_pool_t* pool,
                                      int64_t          user_id,
                                      int64_t          ledger_id,
                                      const char*      symbol,
                                      int64_t*         out_asset_id,
                                      int64_t*         out_account_id);

int64_t mf_import_resolve_category_by_name(csilk_db_pool_t* pool,
                                           int64_t          user_id,
                                           int64_t          ledger_id,
                                           const char*      name);

bool mf_import_category_belongs_to_ledger(csilk_db_pool_t* pool,
                                          int64_t          user_id,
                                          int64_t          ledger_id,
                                          int64_t          cat_id);

int mf_import_compute_key(const char* source,
                          const char* external_id,
                          const char* canonical_fields,
                          char*       out_key,
                          size_t      out_cap);

char* mf_import_serialize_result(int         imported,
                                 int         skipped_duplicates,
                                 int         errors,
                                 int         matched_rules_count,
                                 const char* errors_detail);
