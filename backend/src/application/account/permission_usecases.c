#include "application/account/usecases.h"
#include "application/notification/usecases.h"
#include "domain/account/rules.h"
#include "domain/account/entity.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ===== RBAC Permission use cases (Owner only) ===== */

static int
verify_owner_permission(csilk_db_pool_t*          pool,
                        int64_t                   ledger_id,
                        int64_t                   user_id,
                        account_usecase_result_t* out_res)
{
    char role[32] = {0};
    if (!ledger_get_user_role(pool, ledger_id, user_id, role, sizeof(role)) ||
        strcmp(role, "owner") != 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 仅账本所有者可管理权限");
        return -1;
    }
    return 0;
}

static int
verify_account_in_ledger(csilk_db_pool_t*          pool,
                         int64_t                   user_id,
                         int64_t                   ledger_id,
                         int64_t                   account_id,
                         account_usecase_result_t* out_res)
{
    csilk_json_t* ac = account_get(pool, user_id, account_id);
    int64_t       ac_lid = (ac && csilk_json_array_size(ac) > 0)
                               ? db_get_int(csilk_json_array_get(ac, 0), "ledger_id")
                               : 0;
    if (ac) {
        csilk_json_free(ac);
    }
    if (ac_lid <= 0 || ac_lid != ledger_id) {
        if (out_res) {
            out_res->code = 1003;
            snprintf(out_res->message, sizeof(out_res->message), "账户不存在或不属于该账本");
        }
        return -1;
    }
    return 0;
}

static int
verify_target_member_in_ledger(csilk_db_pool_t*          pool,
                               int64_t                   ledger_id,
                               int64_t                   target_user_id,
                               account_usecase_result_t* out_res)
{
    char role[32] = {0};
    if (target_user_id <= 0 ||
        !ledger_get_user_role(pool, ledger_id, target_user_id, role, sizeof(role))) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "目标用户非该账本成员");
        }
        return -1;
    }
    return 0;
}

int
account_permission_usecase_list_by_account(csilk_db_pool_t*                     pool,
                                           int64_t                   user_id,
                                           int64_t                   ledger_id,
                                           int64_t                   account_id,
                                           csilk_json_t**            out_list,
                                           account_usecase_result_t* out_res)
{
    if (!out_res || !out_list) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    csilk_db_pool_t* db_pool = pool;

    if (verify_owner_permission(db_pool, ledger_id, user_id, out_res) != 0 ||
        verify_account_in_ledger(db_pool, user_id, ledger_id, account_id, out_res) != 0) {
        return -1;
    }

    csilk_json_t* list = account_perm_list_by_account(db_pool, ledger_id, account_id);
    *out_list = list ? list : csilk_json_array();
    out_res->code = 0;
    return 0;
}

int
account_permission_usecase_list_by_user(csilk_db_pool_t*                     pool,
                                        int64_t                   user_id,
                                        int64_t                   ledger_id,
                                        int64_t                   target_user_id,
                                        csilk_json_t**            out_list,
                                        account_usecase_result_t* out_res)
{
    if (!out_res || !out_list) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    csilk_db_pool_t* db_pool = pool;

    if (verify_owner_permission(db_pool, ledger_id, user_id, out_res) != 0 ||
        verify_target_member_in_ledger(db_pool, ledger_id, target_user_id, out_res) != 0) {
        return -1;
    }

    csilk_json_t* list = account_perm_list_by_user(db_pool, ledger_id, target_user_id);
    *out_list = list ? list : csilk_json_array();
    out_res->code = 0;
    return 0;
}

static void
notify_account_permission_changed(
    csilk_db_pool_t* pool, int64_t actor_user_id, int64_t target_user_id, int64_t ledger_id)
{
    if (!pool || target_user_id <= 0 || target_user_id == actor_user_id) {
        return;
    }
    notification_emit_cmd_t ncmd = {
        .user_id = target_user_id,
        .ledger_id = ledger_id,
        .category = "ledger",
        .severity = "info",
        .title = "账户访问权限已更新",
        .content = "账本所有者调整了您在共享账本下的账户可见性或脱敏权限配置。",
        .action_url = "/assets",
    };
    notification_usecase_emit(pool, &ncmd, NULL);
}

int
account_permission_usecase_set(csilk_db_pool_t*                     pool,
                               int64_t                   user_id,
                               int64_t                   ledger_id,
                               int64_t                   account_id,
                               int64_t                   target_user_id,
                               const char*               permission_level,
                               int                       mask_balance,
                               int                       mask_account_no,
                               account_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    csilk_db_pool_t* db_pool = pool;

    if (verify_owner_permission(db_pool, ledger_id, user_id, out_res) != 0 ||
        verify_account_in_ledger(db_pool, user_id, ledger_id, account_id, out_res) != 0 ||
        verify_target_member_in_ledger(db_pool, ledger_id, target_user_id, out_res) != 0) {
        return -1;
    }

    mf_account_perm_level_t lvl = mf_account_rule_parse_perm_level(permission_level);
    if (lvl == MF_ACCOUNT_PERM_INHERIT) {
        /* 当设置为 inherit 时，直接删除显式覆盖规则 */
        account_perm_delete(db_pool, ledger_id, account_id, target_user_id);
        notify_account_permission_changed(db_pool, user_id, target_user_id, ledger_id);
        out_res->code = 0;
        snprintf(out_res->message, sizeof(out_res->message), "ok");
        return 0;
    }

    const char* norm_lvl = mf_account_rule_perm_level_to_string(lvl);
    if (account_perm_upsert(db_pool,
                            ledger_id,
                            account_id,
                            target_user_id,
                            norm_lvl,
                            mask_balance,
                            mask_account_no) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "保存权限失败");
        return -1;
    }

    notify_account_permission_changed(db_pool, user_id, target_user_id, ledger_id);
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
account_permission_usecase_batch_set(csilk_db_pool_t*                     pool,
                                     int64_t                   user_id,
                                     int64_t                   ledger_id,
                                     int64_t                   account_id,
                                     const csilk_json_t*       rules_arr,
                                     account_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    csilk_db_pool_t* db_pool = pool;

    if (verify_owner_permission(db_pool, ledger_id, user_id, out_res) != 0 ||
        verify_account_in_ledger(db_pool, user_id, ledger_id, account_id, out_res) != 0) {
        return -1;
    }

    if (!rules_arr || !csilk_json_is_array(rules_arr)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "permissions 必须为数组");
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(db_pool, "mf_acct_perm_batch_set", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "开启权限更新事务失败");
        return -1;
    }

    int64_t notified_uids[64] = {0};
    size_t  notified_cnt = 0;
    size_t  count = csilk_json_array_size(rules_arr);
    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* rule = csilk_json_array_get(rules_arr, i);
        int64_t             target_uid = db_get_int(rule, "user_id");
        const char*         perm = csilk_json_get_string(rule, "permission_level");
        int                 mask_bal = db_get_int(rule, "mask_balance");
        int                 mask_acc = db_get_int(rule, "mask_account_no");

        if (target_uid <= 0 ||
            verify_target_member_in_ledger(db_pool, ledger_id, target_uid, NULL) != 0) {
            continue;
        }

        mf_account_perm_level_t lvl = mf_account_rule_parse_perm_level(perm);
        int                     wrc = (lvl == MF_ACCOUNT_PERM_INHERIT)
                                          ? account_perm_delete(db_pool, ledger_id, account_id, target_uid)
                                          : account_perm_upsert(db_pool,
                                                                ledger_id,
                                                                account_id,
                                                                target_uid,
                                                                mf_account_rule_perm_level_to_string(lvl),
                                                                mask_bal,
                                                                mask_acc);
        if (wrc != 0) {
            db_tx_scope_rollback(db_pool, &scope);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "更新账户权限失败");
            return -1;
        }
        bool seen = false;
        for (size_t k = 0; k < notified_cnt; k++) {
            if (notified_uids[k] == target_uid) {
                seen = true;
                break;
            }
        }
        if (!seen && notified_cnt < 64) {
            notified_uids[notified_cnt++] = target_uid;
        }
    }
    if (db_tx_scope_commit(db_pool, &scope) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交账户权限事务失败");
        return -1;
    }
    for (size_t k = 0; k < notified_cnt; k++) {
        notify_account_permission_changed(db_pool, user_id, notified_uids[k], ledger_id);
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
account_permission_usecase_batch_set_for_user(csilk_db_pool_t*                     pool,
                                              int64_t                   user_id,
                                              int64_t                   ledger_id,
                                              int64_t                   target_user_id,
                                              const csilk_json_t*       rules_arr,
                                              account_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    csilk_db_pool_t* db_pool = pool;

    if (verify_owner_permission(db_pool, ledger_id, user_id, out_res) != 0 ||
        verify_target_member_in_ledger(db_pool, ledger_id, target_user_id, out_res) != 0) {
        return -1;
    }

    if (!rules_arr || !csilk_json_is_array(rules_arr)) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "permissions 必须为数组");
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(db_pool, "mf_acct_perm_batch_user", &scope) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "开启权限更新事务失败");
        return -1;
    }

    size_t count = csilk_json_array_size(rules_arr);
    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* rule = csilk_json_array_get(rules_arr, i);
        int64_t             aid = db_get_int(rule, "account_id");
        const char*         perm = csilk_json_get_string(rule, "permission_level");
        int                 mask_bal = db_get_int(rule, "mask_balance");
        int                 mask_acc = db_get_int(rule, "mask_account_no");

        if (aid <= 0 || verify_account_in_ledger(db_pool, user_id, ledger_id, aid, NULL) != 0) {
            continue;
        }

        mf_account_perm_level_t lvl = mf_account_rule_parse_perm_level(perm);
        int                     wrc = (lvl == MF_ACCOUNT_PERM_INHERIT)
                                          ? account_perm_delete(db_pool, ledger_id, aid, target_user_id)
                                          : account_perm_upsert(db_pool,
                                                                ledger_id,
                                                                aid,
                                                                target_user_id,
                                                                mf_account_rule_perm_level_to_string(lvl),
                                                                mask_bal,
                                                                mask_acc);
        if (wrc != 0) {
            db_tx_scope_rollback(db_pool, &scope);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "更新账户权限失败");
            return -1;
        }
    }
    if (db_tx_scope_commit(db_pool, &scope) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "提交账户权限事务失败");
        return -1;
    }

    if (count > 0) {
        notify_account_permission_changed(db_pool, user_id, target_user_id, ledger_id);
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
account_permission_usecase_delete(csilk_db_pool_t*                     pool,
                                  int64_t                   user_id,
                                  int64_t                   ledger_id,
                                  int64_t                   account_id,
                                  int64_t                   target_user_id,
                                  account_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    csilk_db_pool_t* db_pool = pool;

    if (verify_owner_permission(db_pool, ledger_id, user_id, out_res) != 0 ||
        verify_account_in_ledger(db_pool, user_id, ledger_id, account_id, out_res) != 0) {
        return -1;
    }

    if (account_perm_delete(db_pool, ledger_id, account_id, target_user_id) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "删除账户权限失败");
        return -1;
    }
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
