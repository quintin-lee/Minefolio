#include "services/ai/tools/batch_tool.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "services/ai/policy/confirmation.h"
#include "application/account/usecases.h"
#include "application/transfer/usecases.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "core/ledger/ledger_engine.h"
#include "common/balance.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "batch_tool_internal.h"

void
ai_tool_batch_register_all(void)
{
    ai_tool_register_specs(s_batch_tool_specs,
                           sizeof(s_batch_tool_specs) / sizeof(s_batch_tool_specs[0]));
}

int
ai_batch_actions_execute_in_ledger(csilk_db_pool_t*    pool,
                                   int64_t             user_id,
                                   int64_t             session_id,
                                   int64_t             explicit_ledger_id,
                                   const csilk_json_t* actions,
                                   const char*         draft_token,
                                   csilk_json_t**      out_data,
                                   int*                out_code,
                                   char*               err_buf,
                                   size_t              err_len)
{
    if (out_data) {
        *out_data = NULL;
    }
    if (out_code) {
        *out_code = 1002;
    }
    if (err_buf && err_len > 0) {
        err_buf[0] = '\0';
    }

    if (!pool || user_id <= 0 || !actions || !csilk_json_is_array(actions) || !draft_token ||
        !draft_token[0]) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "缺少参数或用户未授权");
        }
        return -1;
    }

    size_t cnt = csilk_json_array_size(actions);
    if (cnt == 0 || cnt > 20) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "动作列表数量必须在 1~20 之间");
        }
        return -1;
    }

    /* 1. 验证并原子消费 draft_token (Anti-replay + HMAC + session_id verification) */
    ai_confirmation_status_t st =
        ai_confirmation_verify_and_consume_batch(user_id, session_id, actions, draft_token);
    if (st != AI_CONFIRM_OK) {
        if (st == AI_CONFIRM_ERR_REPLAY || st == AI_CONFIRM_ERR_SESSION_MISMATCH) {
            if (out_code) {
                *out_code = 1004;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "%s", ai_confirmation_strerror(st));
            }
        } else if (st == AI_CONFIRM_ERR_EXPIRED) {
            if (out_code) {
                *out_code = 1002;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "确认令牌已过期");
            }
        } else if (st == AI_CONFIRM_ERR_USER_MISMATCH) {
            if (out_code) {
                *out_code = 1004;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "用户身份不匹配");
            }
        } else if (st == AI_CONFIRM_ERR_ARGS_MISMATCH) {
            if (out_code) {
                *out_code = 1002;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "提交参数与拟执行草案不匹配，禁止执行");
            }
        } else {
            if (out_code) {
                *out_code = 1002;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "确认令牌校验失败: %s", ai_confirmation_strerror(st));
            }
        }
        return -1;
    }

    /* 2. 开启原子事务保存点 */
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_confirm_batch", &scope) != 0) {
        if (out_code) {
            *out_code = 500;
        }
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "数据库事务开启失败");
        }
        return -1;
    }

    char today_buf[32];
    get_today_date(today_buf, sizeof(today_buf));

    csilk_json_t* results_arr = csilk_json_array();
    for (size_t i = 0; i < cnt; i++) {
        const csilk_json_t* it = csilk_json_array_get(actions, i);
        const char*         action_type = csilk_json_get_string(it, "action_type");
        if (!action_type || !action_type[0]) {
            action_type = csilk_json_get_string(it, "type");
        }
        if (!action_type || !action_type[0]) {
            db_tx_scope_rollback(pool, &scope);
            csilk_json_free(results_arr);
            if (out_code) {
                *out_code = 1002;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "动作 #%zu 缺少 action_type", i + 1);
            }
            return -1;
        }

        double amount = db_get_num(it, "amount");
        if (amount <= 0.0) {
            db_tx_scope_rollback(pool, &scope);
            csilk_json_free(results_arr);
            if (out_code) {
                *out_code = 1002;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "动作 #%zu 金额必须大于 0", i + 1);
            }
            return -1;
        }

        const char* note = csilk_json_get_string(it, "note");
        const char* dt = csilk_json_get_string(it, "date");
        if (!dt || !dt[0]) {
            dt = today_buf;
        }

        if (strcmp(action_type, "daily_expense") == 0) {
            const char* type = csilk_json_get_string(it, "type");
            if (!type || !type[0] || strcmp(type, "daily_expense") == 0) {
                type = "expense";
            }
            int64_t category_id = (int64_t)db_get_num(it, "category_id");
            int64_t asset_id = (int64_t)db_get_num(it, "asset_id");
            if (asset_id <= 0) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = 1002;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf, err_len, "动作 #%zu 缺少有效 asset_id", i + 1);
                }
                return -1;
            }

            int64_t acct_lid = 0, acct_id = 0;
            if (asset_get_ledger_and_account(pool, asset_id, &acct_lid, &acct_id) != 0) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = 1003;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf, err_len, "动作 #%zu 资产不存在", i + 1);
                }
                return -1;
            }

            int64_t arg_lid = (int64_t)db_get_num(it, "ledger_id");
            if (explicit_ledger_id > 0 && ((acct_lid > 0 && acct_lid != explicit_ledger_id) ||
                                           (arg_lid > 0 && arg_lid != explicit_ledger_id))) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = 1004;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf, err_len, "动作 #%zu 账本与请求账本不一致", i + 1);
                }
                return -1;
            }
            if (arg_lid > 0 && acct_lid > 0 && arg_lid != acct_lid) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = 1004;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf, err_len, "动作 #%zu 账本与资产所属账本不一致", i + 1);
                }
                return -1;
            }
            int64_t ledger_id = (explicit_ledger_id > 0) ? explicit_ledger_id
                                                         : ((acct_lid > 0) ? acct_lid : arg_lid);
            int64_t chk_lid = ledger_id;
            if (chk_lid <= 0) {
                chk_lid = ledger_get_default(pool, user_id);
            }
            if (acct_id > 0 || chk_lid > 0) {
                int perm_chk = account_usecase_check_permission(
                    pool, chk_lid, user_id, acct_id, MF_ACCOUNT_ACTION_WRITE_TX);
                if (perm_chk != 0) {
                    db_tx_scope_rollback(pool, &scope);
                    csilk_json_free(results_arr);
                    if (out_code) {
                        *out_code = 1004;
                    }
                    if (err_buf && err_len > 0) {
                        snprintf(err_buf, err_len, "动作 #%zu 关联账户无记账权限", i + 1);
                    }
                    return -1;
                }
            }

            const char* item_cur = csilk_json_get_string(it, "currency");
            char        eff_cur[16] = "CNY";
            if (asset_get_currency_for_user(pool, user_id, asset_id, eff_cur, sizeof(eff_cur)) !=
                0) {
                if (item_cur && item_cur[0]) {
                    snprintf(eff_cur, sizeof(eff_cur), "%s", item_cur);
                }
            }

            int64_t de_id = mf_ai_repo_daily_expense_insert(pool,
                                                            user_id,
                                                            ledger_id,
                                                            dt,
                                                            type,
                                                            amount,
                                                            eff_cur,
                                                            category_id,
                                                            asset_id,
                                                            note ? note : "");
            if (de_id <= 0) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = 500;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf, err_len, "动作 #%zu 写入收支失败", i + 1);
                }
                return -1;
            }

            int     is_inc = (strcmp(type, "income") == 0);
            money_t amt_m = db_get_money(it, "amount", currency_from_str(eff_cur));
            if (ledger_apply_expense_dated(pool,
                                           user_id,
                                           asset_id,
                                           amt_m,
                                           is_inc,
                                           de_id,
                                           note ? note : "AI 批量记账",
                                           dt) != 0) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = 500;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf, err_len, "动作 #%zu 联动账户余额失败", i + 1);
                }
                return -1;
            }

            csilk_json_t* item_res = csilk_json_object();
            csilk_json_add_string(item_res, "action_type", "daily_expense");
            csilk_json_add_number(item_res, "id", (double)de_id);
            csilk_json_add_bool(item_res, "success", true);
            csilk_json_array_append(results_arr, item_res);
        } else if (strcmp(action_type, "transfer") == 0) {
            int64_t from_id = (int64_t)db_get_num(it, "from_asset_id");
            int64_t to_id = (int64_t)db_get_num(it, "to_asset_id");
            if (from_id <= 0 || to_id <= 0 || from_id == to_id) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = 1002;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf, err_len, "动作 #%zu 转账双方账户无效或相同", i + 1);
                }
                return -1;
            }

            const char* cur = csilk_json_get_string(it, "currency");
            int64_t     arg_lid = (int64_t)db_get_num(it, "ledger_id");
            int64_t     from_lid = 0, to_lid = 0;
            if (asset_get_ledger_and_account(pool, from_id, &from_lid, NULL) == 0 &&
                asset_get_ledger_and_account(pool, to_id, &to_lid, NULL) == 0) {
                if (explicit_ledger_id > 0 && ((from_lid > 0 && explicit_ledger_id != from_lid) ||
                                               (to_lid > 0 && explicit_ledger_id != to_lid) ||
                                               (arg_lid > 0 && explicit_ledger_id != arg_lid))) {
                    db_tx_scope_rollback(pool, &scope);
                    csilk_json_free(results_arr);
                    if (out_code) {
                        *out_code = 1004;
                    }
                    if (err_buf && err_len > 0) {
                        snprintf(err_buf, err_len, "动作 #%zu 账本与请求账本不一致", i + 1);
                    }
                    return -1;
                }
                if (arg_lid > 0 &&
                    ((from_lid > 0 && arg_lid != from_lid) || (to_lid > 0 && arg_lid != to_lid))) {
                    db_tx_scope_rollback(pool, &scope);
                    csilk_json_free(results_arr);
                    if (out_code) {
                        *out_code = 1004;
                    }
                    if (err_buf && err_len > 0) {
                        snprintf(err_buf, err_len, "动作 #%zu 账本与划转资产所属账本不一致", i + 1);
                    }
                    return -1;
                }
            }
            int64_t ledger_id =
                (explicit_ledger_id > 0)
                    ? explicit_ledger_id
                    : ((from_lid > 0) ? from_lid : ((to_lid > 0) ? to_lid : arg_lid));
            char        t_amt_buf[64] = {0};
            const char* t_amt_str =
                it ? db_get_decimal_str(it, "amount", t_amt_buf, sizeof(t_amt_buf)) : NULL;
            create_transfer_cmd_t tcmd = {
                .user_id = user_id,
                .from_asset_id = from_id,
                .to_asset_id = to_id,
                .amount = amount,
                .amount_str = t_amt_str,
                .currency = (cur && cur[0]) ? cur : "CNY",
                .transfer_date = dt,
                .note = (note && note[0]) ? note : "AI 批量转账",
                .ledger_id = ledger_id,
            };
            transfer_usecase_result_t tres = {0};
            if (transfer_usecase_create(pool, &tcmd, &tres) != 0 || tres.code != 0) {
                db_tx_scope_rollback(pool, &scope);
                csilk_json_free(results_arr);
                if (out_code) {
                    *out_code = tres.code ? tres.code : 500;
                }
                if (err_buf && err_len > 0) {
                    snprintf(err_buf,
                             err_len,
                             "动作 #%zu %s",
                             i + 1,
                             tres.message[0] ? tres.message : "转账失败");
                }
                return -1;
            }

            csilk_json_t* item_res = csilk_json_object();
            csilk_json_add_string(item_res, "action_type", "transfer");
            csilk_json_add_number(item_res, "id", (double)tres.id);
            csilk_json_add_bool(item_res, "success", true);
            csilk_json_array_append(results_arr, item_res);
        } else {
            db_tx_scope_rollback(pool, &scope);
            csilk_json_free(results_arr);
            if (out_code) {
                *out_code = 1002;
            }
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "动作 #%zu 未知动作类型: %s", i + 1, action_type);
            }
            return -1;
        }
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        csilk_json_free(results_arr);
        if (out_code) {
            *out_code = 500;
        }
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "提交批量动作事务失败");
        }
        return -1;
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "executed_count", (double)cnt);
    csilk_json_add_array(resp, "action_results", results_arr);
    if (out_data) {
        *out_data = resp;
    } else {
        csilk_json_free(resp);
    }
    if (out_code) {
        *out_code = 0;
    }
    return 0;
}

int
ai_batch_actions_execute_for_session(csilk_db_pool_t*    pool,
                                     int64_t             user_id,
                                     int64_t             session_id,
                                     const csilk_json_t* actions,
                                     const char*         draft_token,
                                     csilk_json_t**      out_data,
                                     int*                out_code,
                                     char*               err_buf,
                                     size_t              err_len)
{
    return ai_batch_actions_execute_in_ledger(
        pool, user_id, session_id, 0, actions, draft_token, out_data, out_code, err_buf, err_len);
}

int
ai_batch_actions_execute(csilk_db_pool_t*    pool,
                         int64_t             user_id,
                         const csilk_json_t* actions,
                         const char*         draft_token,
                         csilk_json_t**      out_data,
                         int*                out_code,
                         char*               err_buf,
                         size_t              err_len)
{
    return ai_batch_actions_execute_in_ledger(
        pool, user_id, 0, 0, actions, draft_token, out_data, out_code, err_buf, err_len);
}
