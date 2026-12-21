/**
 * @file file_repo_impl.c
 * @brief 文件上传与导入仓储实现 (Infrastructure File Repository)
 *
 * 包装 services/file_parser.c 和 repositories/import_rule_repo.c 中的现有函数。
 */

#include "infrastructure/repositories/file_repo_impl.h"
#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "common/db.h"
#include <string.h>

csilk_json_t*
mf_file_repo_get_import_rules(csilk_db_pool_t* db_pool, int64_t user_id)
{
    csilk_db_pool_t* pool = db_pool;
    return mf_import_rule_list(pool, user_id);
}

int64_t
mf_file_repo_find_asset_by_name(csilk_db_pool_t* db_pool, int64_t user_id, const char* name)
{
    csilk_db_pool_t*       pool = db_pool;
    const csilk_db_param_t params[] = {
        db_param_i64(user_id), db_param_text(name), csilk_db_params_end()};
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool, "SELECT id FROM assets WHERE user_id=? AND name=?", params);
    int64_t id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return id;
}

int64_t
mf_file_repo_find_category_by_name(csilk_db_pool_t* db_pool, int64_t user_id, const char* name)
{
    csilk_db_pool_t*       pool = db_pool;
    const csilk_db_param_t params[] = {
        db_param_i64(user_id), db_param_text(name), csilk_db_params_end()};
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool, "SELECT id FROM categories WHERE user_id=? AND name=?", params);
    int64_t id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return id;
}
