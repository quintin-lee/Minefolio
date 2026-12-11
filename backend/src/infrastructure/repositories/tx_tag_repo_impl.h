#pragma once

#include "csilk/csilk.h"
#include "common/db.h"
#include <stdint.h>

int mf_tx_tag_repo_bind(csilk_db_pool_t* pool,
                        int64_t          tx_id,
                        int64_t          tag_id,
                        int64_t          user_id,
                        int64_t          ledger_id);

int mf_tx_tag_repo_unbind(csilk_db_pool_t* pool, int64_t tx_id, int64_t tag_id);

int mf_tx_tag_repo_bind_from_csv(csilk_db_pool_t* pool,
                                 int64_t          tx_id,
                                 const char*      tag_ids_csv,
                                 int64_t          user_id,
                                 int64_t          ledger_id);

csilk_json_t* mf_tx_tag_repo_list_by_tx(csilk_db_pool_t* pool, int64_t tx_id);
