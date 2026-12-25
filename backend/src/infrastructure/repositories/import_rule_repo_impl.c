#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- SQL statements inlined from repositories/import_rule_repo.c --- */

csilk_json_t*
mf_import_rule_list_paged(
    csilk_db_pool_t* pool, int64_t user_id, int64_t page, int64_t page_size, int64_t* out_total)
{
    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }
    if (page_size > 500) {
        page_size = 500;
    }
    int64_t offset = (page - 1) * page_size;

    if (out_total) {
        csilk_json_t* c_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COUNT(*) AS cnt FROM import_rules r WHERE r.user_id = ?",
            (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
        *out_total = (c_rows && csilk_json_array_size(c_rows) > 0)
                         ? db_get_int(csilk_json_array_get(c_rows, 0), "cnt")
                         : 0;
        if (c_rows) {
            csilk_json_free(c_rows);
        }
    }

    return csilk_db_query_param_json_typed(
        pool,
        "SELECT r.id, r.user_id, r.keyword, r.match_field, r.match_type, "
        "r.category_id, r.target_type, r.priority, r.is_active, r.created_at, "
        "c.name as category_name "
        "FROM import_rules r "
        "LEFT JOIN categories c ON r.category_id = c.id "
        "WHERE r.user_id = ? "
        "ORDER BY r.priority ASC, r.id ASC LIMIT ? OFFSET ?",
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                   db_param_i64(page_size),
                                   db_param_i64(offset),
                                   csilk_db_params_end()});
}

csilk_json_t*
mf_import_rule_list(csilk_db_pool_t* pool, int64_t user_id)
{
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT r.id, r.user_id, r.keyword, r.match_field, r.match_type, "
        "r.category_id, r.target_type, r.priority, r.is_active, r.created_at, "
        "c.name as category_name "
        "FROM import_rules r "
        "LEFT JOIN categories c ON r.category_id = c.id "
        "WHERE r.user_id = ? "
        "ORDER BY r.priority ASC, r.id ASC",
        (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
}

csilk_json_t*
mf_import_rule_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT r.id, r.user_id, r.keyword, r.match_field, r.match_type, "
        "r.category_id, r.target_type, r.priority, r.is_active, r.created_at, "
        "c.name as category_name "
        "FROM import_rules r "
        "LEFT JOIN categories c ON r.category_id = c.id "
        "WHERE r.user_id = ? AND r.id = ?",
        (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(id), csilk_db_params_end()});
}

int64_t
mf_import_rule_insert(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      const char*      keyword,
                      const char*      match_field,
                      const char*      match_type,
                      int64_t          category_id,
                      const char*      target_type,
                      int              priority,
                      int              is_active)
{
    const char*   mf = match_field ? match_field : "all";
    const char*   mt = match_type ? match_type : "contains";
    const char*   tt = target_type ? target_type : "expense";
    csilk_json_t* res;
    const bool             is_pg = db_is_postgres();
    const csilk_db_param_t active_param =
        is_pg ? db_param_text(is_active ? "1" : "0") : db_param_i64(is_active ? 1 : 0);
    if (category_id > 0) {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_i64(category_id),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "INSERT INTO import_rules (user_id, keyword, match_field, "
                    "match_type, category_id, target_type, priority, is_active) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?, CAST(? AS boolean)) RETURNING id"
                  : "INSERT INTO import_rules (user_id, keyword, match_field, "
                    "match_type, category_id, target_type, priority, is_active) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?, ?) RETURNING id",
            params);
    } else {
        /* params 为 NULL 终止数组, NULL 会被截断为参数结束而非 SQL NULL, 缺分类时内联 NULL 字面量 */
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "INSERT INTO import_rules (user_id, keyword, match_field, "
                    "match_type, category_id, target_type, priority, is_active) "
                    "VALUES (?, ?, ?, ?, NULL, ?, ?, CAST(? AS boolean)) RETURNING id"
                  : "INSERT INTO import_rules (user_id, keyword, match_field, "
                    "match_type, category_id, target_type, priority, is_active) "
                    "VALUES (?, ?, ?, ?, NULL, ?, ?, ?) RETURNING id",
            params);
    }
    int64_t new_id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        new_id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return new_id;
}

int
mf_import_rule_update(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      int64_t          id,
                      const char*      keyword,
                      const char*      match_field,
                      const char*      match_type,
                      int64_t          category_id,
                      const char*      target_type,
                      int              priority,
                      int              is_active)
{
    const char*   mf = match_field ? match_field : "all";
    const char*   mt = match_type ? match_type : "contains";
    const char*   tt = target_type ? target_type : "expense";
    csilk_json_t* res;
    const bool             is_pg = db_is_postgres();
    const csilk_db_param_t active_param =
        is_pg ? db_param_text(is_active ? "1" : "0") : db_param_i64(is_active ? 1 : 0);
    if (category_id > 0) {
        const csilk_db_param_t params[] = {db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_i64(category_id),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           db_param_i64(user_id),
                                           db_param_i64(id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = ?, target_type = ?, priority = ?, is_active = CAST(? AS boolean) "
                    "WHERE user_id = ? AND id = ? RETURNING id"
                  : "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = ?, target_type = ?, priority = ?, is_active = ? "
                    "WHERE user_id = ? AND id = ? RETURNING id",
            params);
    } else {
        /* 同 insert: NULL 会被截断为参数结束, 缺分类时内联 NULL 字面量 */
        const csilk_db_param_t params[] = {db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           db_param_i64(user_id),
                                           db_param_i64(id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = NULL, target_type = ?, priority = ?, is_active = CAST(? AS boolean) "
                    "WHERE user_id = ? AND id = ? RETURNING id"
                  : "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = NULL, target_type = ?, priority = ?, is_active = ? "
                    "WHERE user_id = ? AND id = ? RETURNING id",
            params);
    }
    int ok = res ? csilk_json_array_size(res) > 0 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int64_t
mf_import_rule_insert_v2(csilk_db_pool_t* pool,
                         int64_t          user_id,
                         const char*      keyword,
                         const char*      match_field,
                         const char*      match_type,
                         int64_t          category_id,
                         const char*      target_type,
                         int              priority,
                         int              is_active,
                         const char*      tag_ids,
                         int              mark_transfer,
                         const char*      amount_min,
                         const char*      amount_max,
                         const char*      rule_group)
{
    char        rg[64];
    const char* mf = match_field ? match_field : "all";
    const char* mt = match_type ? match_type : "contains";
    const char* tt = target_type ? target_type : "expense";
    const char* tids = (tag_ids && tag_ids[0]) ? tag_ids : "";
    const char* amin = (amount_min && amount_min[0]) ? amount_min : "";
    const char* amax = (amount_max && amount_max[0]) ? amount_max : "";
    snprintf(rg, sizeof(rg), "%s", (rule_group && rule_group[0]) ? rule_group : "");

    csilk_json_t* res;
    const bool             is_pg = db_is_postgres();
    const csilk_db_param_t active_param =
        is_pg ? db_param_text(is_active ? "1" : "0") : db_param_i64(is_active ? 1 : 0);
    if (category_id > 0) {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_i64(category_id),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           db_param_text(tids),
                                           db_param_i64(mark_transfer ? 1 : 0),
                                           db_param_text(amin),
                                           db_param_text(amax),
                                           db_param_text(rg),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "INSERT INTO import_rules (user_id, keyword, match_field, match_type, category_id, "
                    "target_type, priority, is_active, tag_ids, mark_transfer, amount_min, amount_max, "
                    "rule_group) VALUES (?, ?, ?, ?, ?, ?, ?, CAST(? AS boolean), ?, ?, ?, ?, ?) RETURNING id"
                  : "INSERT INTO import_rules (user_id, keyword, match_field, match_type, category_id, "
                    "target_type, priority, is_active, tag_ids, mark_transfer, amount_min, amount_max, "
                    "rule_group) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING id",
            params);
    } else {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           db_param_text(tids),
                                           db_param_i64(mark_transfer ? 1 : 0),
                                           db_param_text(amin),
                                           db_param_text(amax),
                                           db_param_text(rg),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "INSERT INTO import_rules (user_id, keyword, match_field, match_type, category_id, "
                    "target_type, priority, is_active, tag_ids, mark_transfer, amount_min, amount_max, "
                    "rule_group) VALUES (?, ?, ?, ?, NULL, ?, ?, CAST(? AS boolean), ?, ?, ?, ?, ?) RETURNING id"
                  : "INSERT INTO import_rules (user_id, keyword, match_field, match_type, category_id, "
                    "target_type, priority, is_active, tag_ids, mark_transfer, amount_min, amount_max, "
                    "rule_group) VALUES (?, ?, ?, ?, NULL, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING id",
            params);
    }
    int64_t new_id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        new_id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return new_id;
}

int
mf_import_rule_update_v2(csilk_db_pool_t* pool,
                         int64_t          user_id,
                         int64_t          id,
                         const char*      keyword,
                         const char*      match_field,
                         const char*      match_type,
                         int64_t          category_id,
                         const char*      target_type,
                         int              priority,
                         int              is_active,
                         const char*      tag_ids,
                         int              mark_transfer,
                         const char*      amount_min,
                         const char*      amount_max,
                         const char*      rule_group)
{
    char        rg[64];
    const char* mf = match_field ? match_field : "all";
    const char* mt = match_type ? match_type : "contains";
    const char* tt = target_type ? target_type : "expense";
    const char* tids = (tag_ids && tag_ids[0]) ? tag_ids : "";
    const char* amin = (amount_min && amount_min[0]) ? amount_min : "";
    const char* amax = (amount_max && amount_max[0]) ? amount_max : "";
    snprintf(rg, sizeof(rg), "%s", (rule_group && rule_group[0]) ? rule_group : "");

    csilk_json_t* res;
    const bool             is_pg = db_is_postgres();
    const csilk_db_param_t active_param =
        is_pg ? db_param_text(is_active ? "1" : "0") : db_param_i64(is_active ? 1 : 0);
    if (category_id > 0) {
        const csilk_db_param_t params[] = {db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_i64(category_id),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           db_param_text(tids),
                                           db_param_i64(mark_transfer ? 1 : 0),
                                           db_param_text(amin),
                                           db_param_text(amax),
                                           db_param_text(rg),
                                           db_param_i64(user_id),
                                           db_param_i64(id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = ?, target_type = ?, priority = ?, is_active = CAST(? AS boolean), "
                    "tag_ids = ?, mark_transfer = ?, amount_min = ?, amount_max = ?, rule_group = ? "
                    "WHERE user_id = ? AND id = ? RETURNING id"
                  : "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = ?, target_type = ?, priority = ?, is_active = ?, "
                    "tag_ids = ?, mark_transfer = ?, amount_min = ?, amount_max = ?, rule_group = ? "
                    "WHERE user_id = ? AND id = ? RETURNING id",
            params);
    } else {
        const csilk_db_param_t params[] = {db_param_text(keyword),
                                           db_param_text(mf),
                                           db_param_text(mt),
                                           db_param_text(tt),
                                           db_param_i64(priority),
                                           active_param,
                                           db_param_text(tids),
                                           db_param_i64(mark_transfer ? 1 : 0),
                                           db_param_text(amin),
                                           db_param_text(amax),
                                           db_param_text(rg),
                                           db_param_i64(user_id),
                                           db_param_i64(id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            is_pg ? "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = NULL, target_type = ?, priority = ?, is_active = CAST(? AS boolean), "
                    "tag_ids = ?, mark_transfer = ?, amount_min = ?, amount_max = ?, rule_group = ? "
                    "WHERE user_id = ? AND id = ? RETURNING id"
                  : "UPDATE import_rules SET keyword = ?, match_field = ?, match_type = ?, "
                    "category_id = NULL, target_type = ?, priority = ?, is_active = ?, "
                    "tag_ids = ?, mark_transfer = ?, amount_min = ?, amount_max = ?, rule_group = ? "
                    "WHERE user_id = ? AND id = ? RETURNING id",
            params);
    }
    int ok = res ? csilk_json_array_size(res) > 0 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int
mf_import_rule_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM import_rules WHERE user_id = ? AND id = ? RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(id), csilk_db_params_end()});
    int ok = res ? csilk_json_array_size(res) > 0 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

static int64_t
find_category_id_by_name(csilk_db_pool_t* pool, int64_t user_id, const char* name)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT id FROM categories WHERE user_id = ? AND name = ? LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(name), csilk_db_params_end()});
    int64_t cid = 0;
    if (res && csilk_json_array_size(res) > 0) {
        cid = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return cid;
}

void
mf_import_rule_seed_defaults(csilk_db_pool_t* pool, int64_t user_id)
{
    struct DefaultRule {
        const char* keyword;
        const char* category_name;
        const char* target_type;
        int         priority;
    } defaults[] = {
        /* 餐饮美食 */
        {"美团",       "餐饮美食", "expense", 10},
        {"饿了么",    "餐饮美食", "expense", 10},
        {"麦当劳",    "餐饮美食", "expense", 10},
        {"肯德基",    "餐饮美食", "expense", 10},
        {"星巴克",    "餐饮美食", "expense", 10},
        {"瑞幸",       "餐饮美食", "expense", 10},
        {"喜茶",       "餐饮美食", "expense", 10},
        {"奈雪",       "餐饮美食", "expense", 10},
        {"海底捞",    "餐饮美食", "expense", 10},
        {"餐厅",       "餐饮美食", "expense", 20},
        {"咖啡",       "餐饮美食", "expense", 20},
        {"快餐",       "餐饮美食", "expense", 20},

        /* 交通出行 */
        {"滴滴",       "交通出行", "expense", 10},
        {"高德打车", "交通出行", "expense", 10},
        {"花小猪",    "交通出行", "expense", 10},
        {"加油",       "交通出行", "expense", 10},
        {"中石化",    "交通出行", "expense", 10},
        {"中石油",    "交通出行", "expense", 10},
        {"ETC",          "交通出行", "expense", 10},
        {"停车",       "交通出行", "expense", 10},
        {"地铁",       "交通出行", "expense", 10},
        {"公交",       "交通出行", "expense", 10},
        {"中国铁路", "交通出行", "expense", 10},
        {"12306",        "交通出行", "expense", 10},

        /* 日用百货 / 购物消费 */
        {"盒马",       "日用百货", "expense", 10},
        {"山姆",       "日用百货", "expense", 10},
        {"永辉",       "日用百货", "expense", 10},
        {"超市",       "日用百货", "expense", 20},
        {"便利店",    "日用百货", "expense", 20},
        {"京东",       "日用百货", "expense", 20},
        {"淘宝",       "日用百货", "expense", 20},
        {"天猫",       "日用百货", "expense", 20},
        {"拼多多",    "日用百货", "expense", 20},

        /* 居住生活 */
        {"电费",       "居住物业", "expense", 10},
        {"水费",       "居住物业", "expense", 10},
        {"燃气",       "居住物业", "expense", 10},
        {"物业",       "居住物业", "expense", 10},
        {"房租",       "居住物业", "expense", 10},
        {"话费",       "通讯网络", "expense", 10},
        {"中国移动", "通讯网络", "expense", 10},
        {"中国联通", "通讯网络", "expense", 10},
        {"中国电信", "通讯网络", "expense", 10},

        /* 医疗保健 */
        {"医院",       "医疗保健", "expense", 10},
        {"药房",       "医疗保健", "expense", 10},
        {"大药房",    "医疗保健", "expense", 10},
        {"挂号",       "医疗保健", "expense", 10},
        {"诊所",       "医疗保健", "expense", 10},

        /* 收入类型 (分类名须与 category seed 一致: 职业收入/投资理财/其他收入) */
        {"工资",       "职业收入", "income",  10},
        {"代发工资", "职业收入", "income",  10},
        {"奖金",       "职业收入", "income",  10},
        {"年终奖",    "职业收入", "income",  10},
        {"报销",       "其他收入", "income",  10},
        {"分红",       "投资理财", "income",  10},
        {"结息",       "投资理财", "income",  10},
    };

    size_t count = sizeof(defaults) / sizeof(defaults[0]);
    for (size_t i = 0; i < count; i++) {
        int64_t cid = find_category_id_by_name(pool, user_id, defaults[i].category_name);
        mf_import_rule_insert(pool,
                              user_id,
                              defaults[i].keyword,
                              "all",
                              "contains",
                              cid,
                              defaults[i].target_type,
                              defaults[i].priority,
                              1);
    }
}

int
mf_import_rule_reset_defaults(csilk_db_pool_t* pool, int64_t user_id)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    csilk_db_exec_param_typed(
        pool,
        "DELETE FROM import_rules WHERE user_id = ?",
        (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    mf_import_rule_seed_defaults(pool, user_id);
    return 0;
}
