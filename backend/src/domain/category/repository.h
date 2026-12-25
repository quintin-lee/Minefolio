#pragma once
#include "common/pool_fwd.h"

#include <stdint.h>
#include <stddef.h>
#include "domain/category/entity.h"

int mf_category_repo_list(csilk_db_pool_t*           db_pool,
                          int64_t         user_id,
                          int64_t         ledger_id,
                          const char*     type,
                          mf_category_t** out_list,
                          size_t*         out_count);
int mf_category_repo_children(csilk_db_pool_t*           db_pool,
                              int64_t         user_id,
                              int64_t         ledger_id,
                              int64_t         parent_id,
                              mf_category_t** out_list,
                              size_t*         out_count);
int mf_category_repo_count_children(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t parent_id, int64_t* out_count);
int mf_category_repo_create(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, const mf_category_t* cat, int64_t* out_id);
int mf_category_repo_create_key(csilk_db_pool_t*                db_pool,
                                int64_t              user_id,
                                int64_t              ledger_id,
                                const mf_category_t* cat,
                                const char*          idempotency_key,
                                int64_t*             out_id);
int mf_category_repo_update(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id, const mf_category_t* cat);
int     mf_category_repo_delete(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id);
int64_t mf_category_repo_find_or_create(csilk_db_pool_t*       db_pool,
                                        int64_t     user_id,
                                        int64_t     ledger_id,
                                        const char* name,
                                        int64_t     parent_id,
                                        const char* type,
                                        const char* asset_type,
                                        const char* icon,
                                        int         sort_order);

typedef struct {
    const char* name;
    const char* asset_type;
    const char* icon;
    int         sort_order;
} mf_category_child_seed_t;

int mf_category_repo_insert_children_batch(csilk_db_pool_t*                           db_pool,
                                           int64_t                         user_id,
                                           int64_t                         ledger_id,
                                           int64_t                         parent_id,
                                           const char*                     type,
                                           const mf_category_child_seed_t* items,
                                           size_t                          count);
int mf_category_repo_exists(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id);
int mf_category_repo_exists_for_user(csilk_db_pool_t* db_pool, int64_t user_id, int64_t id);
int mf_category_repo_exists_sibling(csilk_db_pool_t*       db_pool,
                                    int64_t     user_id,
                                    int64_t     ledger_id,
                                    int64_t     parent_id,
                                    const char* type,
                                    const char* name,
                                    int64_t     exclude_id);
int mf_category_repo_get_parent_id(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id, int64_t* out_parent_id);
int  mf_category_repo_find_by_name(csilk_db_pool_t*       db_pool,
                                   int64_t     user_id,
                                   int64_t     ledger_id,
                                   const char* name,
                                   int64_t*    out_id,
                                   char*       out_name,
                                   size_t      out_name_size);
int  mf_category_repo_find_first_by_type(csilk_db_pool_t*       db_pool,
                                         int64_t     user_id,
                                         int64_t     ledger_id,
                                         const char* type,
                                         int64_t*    out_id,
                                         char*       out_name,
                                         size_t      out_name_size);
int  mf_category_repo_is_seeded(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id);
void mf_category_repo_mark_seeded(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id);
void mf_category_repo_free_list(mf_category_t* list, size_t count);
