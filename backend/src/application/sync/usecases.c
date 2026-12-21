/**
 * @file usecases.c
 * @brief 离线增量同步与乐观锁应用层用例实现
 */
#include "common/pool_fwd.h"

#include "application/sync/usecases.h"
#include "infrastructure/repositories/sync_repo_impl.h"
#include <stdatomic.h>
#include <string.h>
#include <time.h>

static _Atomic int64_t s_last_prune_ts = 0;

int
sync_usecase_normalize_ts(const char* raw, char* out, size_t cap)
{
    return mf_sync_normalize_ts(raw, out, cap);
}

int
sync_usecase_check_optimistic_lock(csilk_db_pool_t*           pool,
                                   mf_idem_table_t table,
                                   int64_t         record_id,
                                   int64_t         user_id,
                                   int64_t         ledger_id,
                                   const char*     if_match,
                                   csilk_json_t**  out_conflict_data)
{
    if (out_conflict_data) {
        *out_conflict_data = NULL;
    }
    if (!if_match || !if_match[0]) {
        return 0;
    }

    csilk_json_t* remote = NULL;
    char          server_ts[32] = {0};
    int           rc = mf_sync_check_expected_updated_at(
        pool, table, record_id, user_id, ledger_id, if_match, &remote, server_ts, sizeof(server_ts));
    if (rc == 1) {
        if (out_conflict_data) {
            csilk_json_t* data = csilk_json_object();
            csilk_json_add_object(data, "remote_payload", remote ? remote : csilk_json_null());
            csilk_json_add_string(data, "server_updated_at", server_ts);
            *out_conflict_data = data;
        } else if (remote) {
            csilk_json_free(remote);
        }
        return 1;
    }
    if (remote) {
        csilk_json_free(remote);
    }
    return rc;
}

void
sync_usecase_record_tombstone(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* table_name, int64_t record_id)
{
    (void)mf_sync_record_tombstone(pool, user_id, ledger_id, table_name, record_id);
}

int
sync_usecase_list_tombstones(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_ts, csilk_json_t** out_resp)
{
    if (!out_resp) {
        return -1;
    }
    *out_resp = NULL;

    csilk_json_t* list = NULL;
    bool          has_more = false;
    if (mf_sync_list_tombstones(pool, user_id, ledger_id, since_ts, 1000, &list, &has_more) != 0) {
        return -1;
    }
    char now[32] = {0};
    mf_sync_utc_now(now, sizeof(now));

    int  days = mf_sync_tombstone_retention_days();
    char cutoff[32] = {0};
    mf_sync_utc_offset(-(int64_t)days * 86400, cutoff, sizeof(cutoff));

    char since_norm[32] = {0};
    bool since_ok =
        since_ts && since_ts[0] && mf_sync_normalize_ts(since_ts, since_norm, sizeof(since_norm)) == 0;
    bool truncated = has_more || (since_ok && strcmp(since_norm, cutoff) < 0);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "server_time", now);
    csilk_json_add_array(resp, "tombstones", list ? list : csilk_json_array());
    csilk_json_add_bool(resp, "truncated", truncated);
    csilk_json_add_string(resp, "retention_cutoff", cutoff);
    *out_resp = resp;
    return 0;
}

int
sync_usecase_prune_tombstones(csilk_db_pool_t* pool)
{
    if (!pool) {
        return -1;
    }
    int64_t now = (int64_t)time(NULL);
    int64_t prev = atomic_load_explicit(&s_last_prune_ts, memory_order_acquire);
    if (prev > 0 && (now - prev) < 3600) {
        return 0;
    }
    if (!atomic_compare_exchange_strong_explicit(
            &s_last_prune_ts, &prev, now, memory_order_acq_rel, memory_order_acquire)) {
        return 0;
    }
    return mf_sync_prune_tombstones(pool, 0);
}
