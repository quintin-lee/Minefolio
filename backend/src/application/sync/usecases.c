/**
 * @file usecases.c
 * @brief 离线增量同步与乐观锁应用层用例实现
 */

#include "application/sync/usecases.h"
#include "infrastructure/repositories/sync_repo_impl.h"

int
sync_usecase_normalize_ts(const char* raw, char* out, size_t cap)
{
    return mf_sync_normalize_ts(raw, out, cap);
}

int
sync_usecase_check_optimistic_lock(void*           pool,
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
    void* pool, int64_t user_id, int64_t ledger_id, const char* table_name, int64_t record_id)
{
    (void)mf_sync_record_tombstone(pool, user_id, ledger_id, table_name, record_id);
}

int
sync_usecase_list_tombstones(
    void* pool, int64_t user_id, int64_t ledger_id, const char* since_ts, csilk_json_t** out_resp)
{
    if (!out_resp) {
        return -1;
    }
    *out_resp = NULL;

    csilk_json_t* list = NULL;
    if (mf_sync_list_tombstones(pool, user_id, ledger_id, since_ts, 1000, &list) != 0) {
        return -1;
    }
    char now[32] = {0};
    mf_sync_utc_now(now, sizeof(now));

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "server_time", now);
    csilk_json_add_array(resp, "tombstones", list ? list : csilk_json_array());
    *out_resp = resp;
    return 0;
}
