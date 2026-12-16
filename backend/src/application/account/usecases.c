#include "application/account/usecases.h"
#include "application/notification/usecases.h"
#include "domain/account/rules.h"
#include "domain/account/entity.h"
#include "domain/asset/entity.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t s_account_seed_mutex = PTHREAD_MUTEX_INITIALIZER;

#define ACCOUNT_SEED_CACHE_CAP 2048
typedef struct {
    const void* pool;
    int64_t     user_id;
    int64_t     ledger_id;
} account_seed_cache_entry_t;

static account_seed_cache_entry_t s_acct_seed_cache[ACCOUNT_SEED_CACHE_CAP];
static size_t                     s_acct_seed_cache_count = 0;
static size_t                     s_acct_seed_cache_next = 0;

static int
account_seed_cache_contains(const void* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        return 0;
    }
    for (size_t i = 0; i < s_acct_seed_cache_count; i++) {
        if (s_acct_seed_cache[i].pool == pool && s_acct_seed_cache[i].user_id == user_id &&
            s_acct_seed_cache[i].ledger_id == ledger_id) {
            return 1;
        }
    }
    return 0;
}

static void
account_seed_cache_add(const void* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 ||
        account_seed_cache_contains(pool, user_id, ledger_id)) {
        return;
    }
    size_t slot = s_acct_seed_cache_count < ACCOUNT_SEED_CACHE_CAP
                      ? s_acct_seed_cache_count++
                      : (s_acct_seed_cache_next++ % ACCOUNT_SEED_CACHE_CAP);
    s_acct_seed_cache[slot].pool = pool;
    s_acct_seed_cache[slot].user_id = user_id;
    s_acct_seed_cache[slot].ledger_id = ledger_id;
}

static void
account_seed_cache_evict(const void* pool, int64_t user_id, int64_t ledger_id)
{
    pthread_mutex_lock(&s_account_seed_mutex);
    for (size_t i = 0; i < s_acct_seed_cache_count;) {
        if (s_acct_seed_cache[i].pool == pool && s_acct_seed_cache[i].user_id == user_id &&
            (ledger_id <= 0 || s_acct_seed_cache[i].ledger_id == ledger_id)) {
            s_acct_seed_cache[i] = s_acct_seed_cache[--s_acct_seed_cache_count];
        } else {
            i++;
        }
    }
    pthread_mutex_unlock(&s_account_seed_mutex);
}

/* ===== Internal helpers ===== */

static double
account_sum_fx_total_from_rows(const csilk_json_t* asset_rows,
                               int64_t             account_id,
                               const char*         acct_currency)
{
    const char* target_code = (acct_currency && acct_currency[0]) ? acct_currency : "CNY";
    currency_t  target_cur = currency_from_str(target_code);
    money_t     sum_m = money_zero(target_cur);
    if (!asset_rows) {
        return 0.0;
    }
    size_t n = csilk_json_array_size(asset_rows);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* ar = csilk_json_array_get(asset_rows, i);
        if (db_get_int(ar, "account_id") != account_id) {
            continue;
        }
        const char* acur_s = csilk_json_get_string(ar, "currency");
        currency_t  acur = currency_from_str((acur_s && acur_s[0]) ? acur_s : "CNY");
        money_t     val_m = db_get_money(ar, "current_value", acur);
        money_t     conv_m = exchange_rate_convert_m(val_m, target_cur);
        const char* atype = csilk_json_get_string(ar, "asset_type");
        money_t     next_m;
        if (mf_asset_is_liability_type_str(atype)) {
            if (money_sub(sum_m, conv_m, &next_m) == DECIMAL_OK) {
                sum_m = next_m;
            }
        } else {
            if (money_add(sum_m, conv_m, &next_m) == DECIMAL_OK) {
                sum_m = next_m;
            }
        }
    }
    return round(money_to_double(sum_m) * 100.0) / 100.0;
}

static csilk_json_t*
format_account_row_fx(const csilk_json_t* row,
                      const char*         ledger_role,
                      const csilk_json_t* fx_asset_rows)
{
    if (!row) {
        return NULL;
    }
    int64_t       acct_id = db_get_int(row, "id");
    const char*   acct_cur = csilk_json_get_string(row, "currency");
    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_int(obj, "id", acct_id);
    csilk_json_add_int(obj, "user_id", db_get_int(row, "user_id"));
    csilk_json_add_int(obj, "ledger_id", db_get_int(row, "ledger_id"));
    csilk_json_add_string(obj, "name", csilk_json_get_string(row, "name"));
    csilk_json_add_string(obj, "institution", csilk_json_get_string(row, "institution"));
    csilk_json_add_string(obj, "currency", acct_cur);
    csilk_json_add_string(obj, "icon", csilk_json_get_string(row, "icon"));
    csilk_json_add_string(obj, "note", csilk_json_get_string(row, "note"));
    csilk_json_add_int(obj, "sort_order", db_get_int(row, "sort_order"));
    csilk_json_add_int(obj, "archived", db_get_int(row, "archived"));
    csilk_json_add_string(obj, "created_at", csilk_json_get_string(row, "created_at"));
    csilk_json_add_string(obj, "updated_at", csilk_json_get_string(row, "updated_at"));
    csilk_json_add_int(obj, "asset_count", db_get_int(row, "asset_count"));

    /* 1. 账号/卡号脱敏 */
    int         mask_acc = db_get_int(row, "mask_account_no");
    const char* raw_acc = csilk_json_get_string(row, "account_no");
    if (mask_acc != 0) {
        char masked_buf[128] = {0};
        mf_account_rule_mask_account_no(raw_acc, masked_buf, sizeof(masked_buf));
        csilk_json_add_string(obj, "account_no", masked_buf);
        csilk_json_add_bool(obj, "is_account_no_masked", true);
    } else {
        csilk_json_add_string(obj, "account_no", raw_acc);
        csilk_json_add_bool(obj, "is_account_no_masked", false);
    }

    /* 2. 金额脱敏与多币种/负债符号估值对齐 */
    int mask_bal = db_get_int(row, "mask_balance");
    if (mask_bal != 0) {
        csilk_json_add_number(obj, "total_value", 0.0);
        csilk_json_add_bool(obj, "is_balance_masked", true);
    } else {
        double tv = fx_asset_rows ? account_sum_fx_total_from_rows(fx_asset_rows, acct_id, acct_cur)
                                  : db_get_num(row, "total_value");
        csilk_json_add_number(obj, "total_value", tv);
        csilk_json_add_bool(obj, "is_balance_masked", false);
    }

    /* 3. 规范化生效权限级别 */
    const char*             perm_s = csilk_json_get_string(row, "permission_level");
    mf_account_perm_level_t configured = mf_account_rule_parse_perm_level(perm_s);
    mf_account_perm_level_t effective = mf_account_rule_effective_perm(configured, ledger_role);
    csilk_json_add_string(obj, "permission_level", mf_account_rule_perm_level_to_string(effective));

    return obj;
}

int
account_usecase_check_permission(
    void* pool, int64_t ledger_id, int64_t user_id, int64_t account_id, mf_account_action_t action)
{
    if (user_id <= 0) {
        return 1004;
    }
    if (ledger_id <= 0) {
        return (account_id > 0) ? 1004 : 0;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    char             role[32] = {0};
    if (!ledger_get_user_role(db_pool, ledger_id, user_id, role, sizeof(role))) {
        return 1004;
    }

    if (strcmp(role, "owner") == 0) {
        return 0;
    }

    if (account_id <= 0) {
        switch (action) {
        case MF_ACCOUNT_ACTION_READ:
            return 0;
        case MF_ACCOUNT_ACTION_WRITE_TX:
            return (strcmp(role, "editor") == 0) ? 0 : 1004;
        case MF_ACCOUNT_ACTION_MANAGE:
            return 1004;
        default:
            return 1004;
        }
    }

    csilk_json_t*           perm_res = account_perm_get(db_pool, ledger_id, account_id, user_id);
    mf_account_perm_level_t configured = MF_ACCOUNT_PERM_INHERIT;
    if (perm_res && csilk_json_array_size(perm_res) > 0) {
        const csilk_json_t* r = csilk_json_array_get(perm_res, 0);
        configured = mf_account_rule_parse_perm_level(csilk_json_get_string(r, "permission_level"));
    }
    if (perm_res) {
        csilk_json_free(perm_res);
    }

    mf_account_perm_level_t eff = mf_account_rule_effective_perm(configured, role);

    switch (action) {
    case MF_ACCOUNT_ACTION_READ:
        return mf_account_rule_can_read(eff) ? 0 : 1004;
    case MF_ACCOUNT_ACTION_WRITE_TX:
        return mf_account_rule_can_write_tx(eff) ? 0 : 1004;
    case MF_ACCOUNT_ACTION_MANAGE:
        return mf_account_rule_can_manage(eff) ? 0 : 1004;
    default:
        return 1004;
    }
}

int
account_usecase_create(void*                       pool,
                       const create_account_cmd_t* cmd,
                       account_usecase_result_t*   out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || !cmd->user_id) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少 user_id");
        return -1;
    }

    /* 领域规则校验 */
    const char* name = cmd->name;
    if (!mf_account_rule_validate_name(name)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "账户名称无效");
        return -1;
    }

    const char* institution = cmd->institution && cmd->institution[0] ? cmd->institution : "other";
    if (!mf_account_rule_is_valid_institution(institution)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "机构类型无效");
        return -1;
    }

    /* 账本缺省 → 默认账本 */
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    int64_t          ledger_id = cmd->ledger_id;
    if (ledger_id <= 0) {
        ledger_id = ledger_get_default(db_pool, cmd->user_id);
    }
    if (ledger_id <= 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "无可用账本");
        return -1;
    }

    char role[32] = {0};
    if (!ledger_get_user_role(db_pool, ledger_id, cmd->user_id, role, sizeof(role)) ||
        (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 无权在此账本创建账户");
        return -1;
    }

    char        idem_buf[128] = {0};
    const char* idem_key = NULL;
    if (mf_normalize_idempotency_key(cmd->idempotency_key, idem_buf, sizeof(idem_buf), &idem_key) !=
        0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "Idempotency-Key 过长");
        return -1;
    }
    if (idem_key) {
        int64_t existing_id =
            mf_db_find_id_by_idempotency_key(db_pool, MF_IDEM_TABLE_ACCOUNTS, cmd->user_id, idem_key);
        if (existing_id > 0) {
            out_res->code = 0;
            out_res->id = existing_id;
            snprintf(out_res->message, sizeof(out_res->message), "ok");
            return 0;
        }
    }

    if (account_exists_name(db_pool, cmd->user_id, ledger_id, name, 0) > 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "当前账本下已存在同名账户");
        return -1;
    }

    int64_t id = account_insert_key(db_pool,
                                    cmd->user_id,
                                    ledger_id,
                                    name,
                                    institution,
                                    cmd->account_no,
                                    cmd->currency,
                                    cmd->icon,
                                    cmd->note,
                                    cmd->sort_order,
                                    idem_key);
    if (id <= 0) {
        if (idem_key) {
            int64_t existing_id = mf_db_find_id_by_idempotency_key(
                db_pool, MF_IDEM_TABLE_ACCOUNTS, cmd->user_id, idem_key);
            if (existing_id > 0) {
                out_res->code = 0;
                out_res->id = existing_id;
                snprintf(out_res->message, sizeof(out_res->message), "ok");
                return 0;
            }
        }
        if (account_exists_name(db_pool, cmd->user_id, ledger_id, name, 0) > 0) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "当前账本下已存在同名账户");
        } else {
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "创建账户失败");
        }
        return -1;
    }

    out_res->code = 0;
    out_res->id = id;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
account_usecase_update(void*                       pool,
                       const update_account_cmd_t* cmd,
                       account_usecase_result_t*   out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || !cmd->user_id || cmd->id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少必要参数");
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;

    /* 归属校验与权限判定 */
    csilk_json_t* cur = account_get(db_pool, cmd->user_id, cmd->id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "账户不存在");
        return -1;
    }

    const csilk_json_t* cr = csilk_json_array_get(cur, 0);
    int64_t             ledger_id = db_get_int(cr, "ledger_id");
    int64_t             owner_user_id = db_get_int(cr, "user_id");
    int64_t             dup_uid = owner_user_id > 0 ? owner_user_id : cmd->user_id;
    int                 perm_chk = account_usecase_check_permission(
        db_pool, ledger_id, cmd->user_id, cmd->id, MF_ACCOUNT_ACTION_MANAGE);
    if (perm_chk != 0) {
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 账户管理权限不足");
        return -1;
    }

    const char* name = (cmd->name && cmd->name[0]) ? cmd->name : csilk_json_get_string(cr, "name");
    const char* institution = (cmd->institution && cmd->institution[0])
                                  ? cmd->institution
                                  : csilk_json_get_string(cr, "institution");
    const char* currency =
        (cmd->currency && cmd->currency[0]) ? cmd->currency : csilk_json_get_string(cr, "currency");

    if (name && !mf_account_rule_validate_name(name)) {
        csilk_json_free(cur);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "账户名称无效");
        return -1;
    }
    if (!mf_account_rule_is_valid_institution(institution)) {
        csilk_json_free(cur);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "机构类型无效");
        return -1;
    }

    if (name && name[0] && account_exists_name(db_pool, dup_uid, ledger_id, name, cmd->id) > 0) {
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "当前账本下已存在同名账户");
        return -1;
    }

    int ok = account_update(db_pool,
                            cmd->user_id,
                            cmd->id,
                            name,
                            institution,
                            cmd->account_no,
                            currency,
                            cmd->icon,
                            cmd->note,
                            cmd->sort_order,
                            cmd->has_sort_order,
                            cmd->has_archived,
                            cmd->archived);
    if (ok != 0) {
        int is_dup = (name && name[0] &&
                      account_exists_name(db_pool, dup_uid, ledger_id, name, cmd->id) > 0);
        csilk_json_free(cur);
        if (is_dup) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "当前账本下已存在同名账户");
        } else {
            out_res->code = 1003;
            snprintf(out_res->message, sizeof(out_res->message), "账户不存在");
        }
        return -1;
    }
    csilk_json_free(cur);

    out_res->code = 0;
    out_res->id = cmd->id;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
account_usecase_delete(void*                       pool,
                       const delete_account_cmd_t* cmd,
                       account_usecase_result_t*   out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (!cmd || !cmd->user_id || cmd->id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少必要参数");
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    csilk_json_t*    cur = account_get(db_pool, cmd->user_id, cmd->id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "账户不存在");
        return -1;
    }

    const csilk_json_t* cr = csilk_json_array_get(cur, 0);
    int64_t             ledger_id = db_get_int(cr, "ledger_id");
    if (cmd->ledger_id > 0 && ledger_id != cmd->ledger_id) {
        csilk_json_free(cur);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "账户不存在");
        return -1;
    }
    int perm_chk = account_usecase_check_permission(
        db_pool, ledger_id, cmd->user_id, cmd->id, MF_ACCOUNT_ACTION_MANAGE);
    csilk_json_free(cur);
    if (perm_chk != 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 账户管理权限不足");
        return -1;
    }

    int64_t asset_count = 0;
    if (account_count_assets(db_pool, cmd->user_id, cmd->id, &asset_count) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询账户资产失败");
        return -1;
    }

    int has_tx = 0;
    if (account_has_transactions(db_pool, cmd->user_id, cmd->id, &has_tx) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询账户交易失败");
        return -1;
    }

    if (!mf_account_rule_can_delete(asset_count > 0, has_tx)) {
        out_res->code = 1004;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "账户下存在资产或交易，无法删除；请改为归档");
        return -1;
    }

    int rc = account_delete(db_pool, cmd->user_id, cmd->id);
    if (rc != 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "删除失败");
        return -1;
    }

    account_seed_cache_evict(pool, cmd->user_id, ledger_id);
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
account_usecase_archive(
    void* pool, int64_t user_id, int64_t id, int archived, account_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    if (user_id <= 0 || id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少必要参数");
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    csilk_json_t*    cur = account_get(db_pool, user_id, id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "账户不存在");
        return -1;
    }

    const csilk_json_t* cr = csilk_json_array_get(cur, 0);
    int64_t             ledger_id = db_get_int(cr, "ledger_id");
    int                 perm_chk =
        account_usecase_check_permission(db_pool, ledger_id, user_id, id, MF_ACCOUNT_ACTION_MANAGE);
    if (perm_chk != 0) {
        csilk_json_free(cur);
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 账户管理权限不足");
        return -1;
    }

    const char* name = csilk_json_get_string(cr, "name");
    const char* institution = csilk_json_get_string(cr, "institution");
    const char* currency = csilk_json_get_string(cr, "currency");

    int ok = account_update(db_pool,
                            user_id,
                            id,
                            name,
                            institution,
                            csilk_json_get_string(cr, "account_no"),
                            currency,
                            csilk_json_get_string(cr, "icon"),
                            csilk_json_get_string(cr, "note"),
                            (int64_t)db_get_num(cr, "sort_order"),
                            0,
                            1,
                            archived);
    csilk_json_free(cur);

    if (ok != 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "归档失败");
        return -1;
    }

    out_res->code = 0;
    out_res->id = id;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
account_usecase_query_paged_since(void*          pool,
                                  int64_t        user_id,
                                  int64_t        ledger_id,
                                  int            include_archived,
                                  int64_t        page,
                                  int64_t        page_size,
                                  const char*    updated_since,
                                  csilk_json_t** out_list,
                                  int64_t*       out_total)
{
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    if (ledger_id <= 0) {
        ledger_id = ledger_get_default(db_pool, user_id);
    }

    char role[32] = {0};
    ledger_get_user_role(db_pool, ledger_id, user_id, role, sizeof(role));

    int64_t       total = 0;
    csilk_json_t* raw_rows = account_list_paged_since(db_pool,
                                                      user_id,
                                                      ledger_id,
                                                      include_archived != 0,
                                                      page,
                                                      page_size,
                                                      updated_since,
                                                      &total);
    if (!raw_rows) {
        *out_list = csilk_json_array();
        if (out_total) {
            *out_total = total;
        }
        return 0;
    }

    char lid_s[32];
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    csilk_json_t* fx_assets = csilk_db_query_param_json(
        db_pool,
        "SELECT a.account_id, CAST(a.current_value AS TEXT) AS current_value, a.currency, "
        "c.asset_type "
        "FROM assets a LEFT JOIN categories c ON a.category_id = c.id "
        "WHERE a.ledger_id = ?",
        (const char*[]){lid_s, NULL});

    csilk_json_t* formatted_arr = csilk_json_array();
    size_t        count = csilk_json_array_size(raw_rows);
    for (size_t i = 0; i < count; i++) {
        csilk_json_t* formatted =
            format_account_row_fx(csilk_json_array_get(raw_rows, i), role, fx_assets);
        if (formatted) {
            csilk_json_array_append(formatted_arr, formatted);
        }
    }
    if (fx_assets) {
        csilk_json_free(fx_assets);
    }
    csilk_json_free(raw_rows);

    *out_list = formatted_arr;
    if (out_total) {
        *out_total = total;
    }
    return 0;
}

int
account_usecase_query_paged(void*          pool,
                            int64_t        user_id,
                            int64_t        ledger_id,
                            int            include_archived,
                            int64_t        page,
                            int64_t        page_size,
                            csilk_json_t** out_list,
                            int64_t*       out_total)
{
    return account_usecase_query_paged_since(
        pool, user_id, ledger_id, include_archived, page, page_size, NULL, out_list, out_total);
}

int
account_usecase_query(void*          pool,
                      int64_t        user_id,
                      int64_t        ledger_id,
                      int            include_archived,
                      csilk_json_t** out_list,
                      int64_t*       out_total)
{
    return account_usecase_query_paged(
        pool, user_id, ledger_id, include_archived, 1, 500, out_list, out_total);
}

int
account_usecase_get(void*                     pool,
                    int64_t                   user_id,
                    int64_t                   ledger_id,
                    int64_t                   account_id,
                    csilk_json_t**            out_obj,
                    account_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    csilk_json_t*    cur = account_get(db_pool, user_id, account_id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "账户不存在");
        return -1;
    }

    const csilk_json_t* row = csilk_json_array_get(cur, 0);
    int64_t             acct_ledger_id = db_get_int(row, "ledger_id");
    if (ledger_id > 0 && acct_ledger_id > 0 && acct_ledger_id != ledger_id) {
        csilk_json_free(cur);
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "账户不存在");
        return -1;
    }
    int64_t role_lid = acct_ledger_id > 0 ? acct_ledger_id : ledger_id;
    char    role[32] = {0};
    ledger_get_user_role(db_pool, role_lid, user_id, role, sizeof(role));

    char aid_s[32];
    snprintf(aid_s, sizeof(aid_s), "%lld", (long long)account_id);
    csilk_json_t* fx_assets = csilk_db_query_param_json(
        db_pool,
        "SELECT a.account_id, CAST(a.current_value AS TEXT) AS current_value, a.currency, "
        "c.asset_type "
        "FROM assets a LEFT JOIN categories c ON a.category_id = c.id "
        "WHERE a.account_id = ?",
        (const char*[]){aid_s, NULL});
    csilk_json_t* formatted = format_account_row_fx(row, role, fx_assets);
    if (fx_assets) {
        csilk_json_free(fx_assets);
    }
    csilk_json_free(cur);

    if (out_obj) {
        *out_obj = formatted;
    } else if (formatted) {
        csilk_json_free(formatted);
    }
    out_res->code = 0;
    return 0;
}

void
account_usecase_seed_default(void* pool, int64_t user_id, int64_t ledger_id)
{
    if (user_id <= 0) {
        return;
    }
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    int64_t          lid = ledger_id;
    if (lid <= 0) {
        lid = ledger_get_default(db_pool, user_id);
    }
    if (lid <= 0) {
        return;
    }

    pthread_mutex_lock(&s_account_seed_mutex);
    int cached = account_seed_cache_contains(pool, user_id, lid);
    pthread_mutex_unlock(&s_account_seed_mutex);
    if (cached) {
        return;
    }

    int64_t def_id = account_create_default(db_pool, user_id, lid);
    if (def_id > 0) {
        pthread_mutex_lock(&s_account_seed_mutex);
        account_seed_cache_add(pool, user_id, lid);
        pthread_mutex_unlock(&s_account_seed_mutex);
    }
}
