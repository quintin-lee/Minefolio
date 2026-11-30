#pragma once

#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include "csilk/csilk.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define IM_INSTANCE_COLS                                                                           \
    "id, mf_user_id, platform, adapter, ilink_bot_id, ilink_user_id, im_user_id, status, "         \
    "CASE WHEN status IN ('pending_login','qr_ready','scanned','need_verifycode') "                \
    "THEN qr_content ELSE NULL END AS qr_content, "                                                \
    "CASE WHEN status IN ('pending_login','qr_ready','scanned','need_verifycode') "                \
    "THEN qr_expires_at ELSE NULL END AS qr_expires_at, "                                          \
    "login_epoch, verify_attempts, capability, enabled, last_error, last_seen_at, "                \
    "last_inbound_at, "                                                                            \
    "created_at, updated_at"

void mf_im_id_str(int64_t id, char* out, size_t cap);
csilk_json_t*
mf_im_instance_query(csilk_db_pool_t* pool, const char* where, const char* const* params);
csilk_json_t*
    mf_im_instance_one(csilk_db_pool_t* pool, const char* where, const char* const* params);
int mf_im_valid_digits(const char* code, size_t min_len, size_t max_len);
