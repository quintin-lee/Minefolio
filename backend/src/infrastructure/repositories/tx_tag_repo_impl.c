#include "infrastructure/repositories/tx_tag_repo_impl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
mf_tx_tag_repo_bind(csilk_db_pool_t* pool,
                    int64_t          tx_id,
                    int64_t          tag_id,
                    int64_t          user_id,
                    int64_t          ledger_id)
{
    if (!pool || tx_id <= 0 || tag_id <= 0 || user_id <= 0) {
        return -1;
    }
    char tid[32], tgid[32], uid[32], lid[32];
    snprintf(tid, sizeof(tid), "%lld", (long long)tx_id);
    snprintf(tgid, sizeof(tgid), "%lld", (long long)tag_id);
    snprintf(uid, sizeof(uid), "%lld", (long long)user_id);
    snprintf(lid, sizeof(lid), "%lld", (long long)(ledger_id > 0 ? ledger_id : 1));

    csilk_json_t* res = csilk_db_query_param_json(
        pool,
        "INSERT INTO transaction_tags (transaction_id, tag_id, user_id, ledger_id) "
        "VALUES (?, ?, ?, ?) ON CONFLICT(transaction_id, tag_id) DO NOTHING",
        (const char*[]){tid, tgid, uid, lid, NULL});
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int
mf_tx_tag_repo_unbind(csilk_db_pool_t* pool, int64_t tx_id, int64_t tag_id)
{
    if (!pool || tx_id <= 0 || tag_id <= 0) {
        return -1;
    }
    char tid[32], tgid[32];
    snprintf(tid, sizeof(tid), "%lld", (long long)tx_id);
    snprintf(tgid, sizeof(tgid), "%lld", (long long)tag_id);

    csilk_json_t* res = csilk_db_query_param_json(
        pool,
        "DELETE FROM transaction_tags WHERE transaction_id = ? AND tag_id = ?",
        (const char*[]){tid, tgid, NULL});
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int
mf_tx_tag_repo_bind_from_csv(csilk_db_pool_t* pool,
                             int64_t          tx_id,
                             const char*      tag_ids_csv,
                             int64_t          user_id,
                             int64_t          ledger_id)
{
    if (!pool || tx_id <= 0 || !tag_ids_csv || !tag_ids_csv[0] || user_id <= 0) {
        return 0;
    }

    char buf[256];
    strncpy(buf, tag_ids_csv, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    int bound = 0;
    char* saveptr = NULL;
    char* tok = strtok_r(buf, ",", &saveptr);
    while (tok) {
        while (*tok == ' ') {
            tok++;
        }
        int64_t tag_id = atoll(tok);
        if (tag_id > 0) {
            if (mf_tx_tag_repo_bind(pool, tx_id, tag_id, user_id, ledger_id) == 0) {
                bound++;
            }
        }
        tok = strtok_r(NULL, ",", &saveptr);
    }
    return bound;
}

csilk_json_t*
mf_tx_tag_repo_list_by_tx(csilk_db_pool_t* pool, int64_t tx_id)
{
    if (!pool || tx_id <= 0) {
        return csilk_json_array();
    }
    char tid[32];
    snprintf(tid, sizeof(tid), "%lld", (long long)tx_id);

    csilk_json_t* rows = csilk_db_query_param_json(
        pool,
        "SELECT tt.tag_id, t.name, t.color FROM transaction_tags tt "
        "JOIN tags t ON t.id = tt.tag_id "
        "WHERE tt.transaction_id = ? ORDER BY t.name",
        (const char*[]){tid, NULL});
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return csilk_json_array();
    }
    return rows;
}
