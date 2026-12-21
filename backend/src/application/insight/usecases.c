#include "application/insight/insight_internal.h"
#include "application/notification/usecases.h"

int
insight_usecase_evaluate(csilk_db_pool_t*                     pool,
                         int64_t                   user_id,
                         int64_t                   ledger_id,
                         csilk_json_t**            out_resp,
                         insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_resp) {
        mf_insight_set_res(out_res, 1002, "无效的请求参数");
        return -1;
    }

    time_t now = time(NULL);
    char   today_ymd[16], evaluated_at[32];
    mf_insight_format_date_offset(now, 0, today_ymd, sizeof(today_ymd));
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    strftime(evaluated_at, sizeof(evaluated_at), "%Y-%m-%d %H:%M:%S", &tm_buf);

    mf_insight_repo_purge_expired_dismissals(pool, user_id, ledger_id, today_ymd);

    mf_insight_item_t candidates[MF_INSIGHT_MAX_CANDIDATES];
    size_t            total_cand = mf_insight_collect_candidates(
        pool, user_id, ledger_id, today_ymd, candidates, MF_INSIGHT_MAX_CANDIDATES);

    mf_insight_item_t active[MF_INSIGHT_MAX_CANDIDATES];
    size_t            active_n = 0;
    size_t            dismissed_n = 0;
    for (size_t i = 0; i < total_cand; i++) {
        bool is_dis = false;
        if (mf_insight_repo_is_dismissed(
                pool, user_id, ledger_id, candidates[i].fingerprint, today_ymd, &is_dis) == 0 &&
            is_dis) {
            dismissed_n++;
        } else {
            active[active_n++] = candidates[i];
        }
    }

    size_t        returned_n = mf_insight_sort_and_cap(active, active_n, MF_INSIGHT_MAX_RETURNED);
    csilk_json_t* items_arr = csilk_json_array();
    for (size_t i = 0; i < returned_n; i++) {
        csilk_json_array_append(items_arr, mf_insight_item_to_json(&active[i]));
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_array(resp, "items", items_arr);
    csilk_json_add_number(resp, "total_evaluated", (double)total_cand);
    csilk_json_add_number(resp, "dismissed_count", (double)dismissed_n);
    csilk_json_add_string(resp, "evaluated_at", evaluated_at);

    *out_resp = resp;
    mf_insight_set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_dismiss(csilk_db_pool_t*                        pool,
                        const insight_dismiss_cmd_t* cmd,
                        csilk_json_t**               out_resp,
                        insight_usecase_result_t*    out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || cmd->ledger_id <= 0 ||
        !mf_insight_validate_fingerprint(cmd->fingerprint) ||
        !mf_insight_validate_dismiss_days(cmd->days)) {
        mf_insight_set_res(out_res, 1002, "fingerprint 或静默天数非法");
        return -1;
    }
    char snooze_until[16];
    if (cmd->days == 0) {
        snprintf(snooze_until, sizeof(snooze_until), "9999-12-31");
    } else {
        mf_insight_format_date_offset(time(NULL), cmd->days, snooze_until, sizeof(snooze_until));
    }

    if (mf_insight_repo_upsert_dismissal(
            pool, cmd->user_id, cmd->ledger_id, cmd->fingerprint, snooze_until) != 0) {
        mf_insight_set_res(out_res, 500, "保存忽略记录失败");
        return -1;
    }
    if (out_resp) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_string(resp, "fingerprint", cmd->fingerprint);
        csilk_json_add_string(resp, "snooze_until", snooze_until);
        *out_resp = resp;
    }
    mf_insight_set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_restore_dismissals(csilk_db_pool_t*                     pool,
                                   int64_t                   user_id,
                                   int64_t                   ledger_id,
                                   const char*               fingerprint,
                                   int64_t*                  out_restored,
                                   insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        mf_insight_set_res(out_res, 1002, "无效的参数");
        return -1;
    }
    if (fingerprint && fingerprint[0] && !mf_insight_validate_fingerprint(fingerprint)) {
        mf_insight_set_res(out_res, 1002, "fingerprint 格式非法");
        return -1;
    }
    if (mf_insight_repo_delete_dismissals(pool, user_id, ledger_id, fingerprint, out_restored) !=
        0) {
        mf_insight_set_res(out_res, 500, "恢复忽略失败");
        return -1;
    }
    mf_insight_set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_get_push_pref(csilk_db_pool_t*                     pool,
                              int64_t                   user_id,
                              int64_t                   ledger_id,
                              csilk_json_t**            out_resp,
                              insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_resp) {
        mf_insight_set_res(out_res, 1002, "无效的参数");
        return -1;
    }
    mf_insight_push_pref_t pref;
    if (mf_insight_repo_get_push_pref(pool, user_id, ledger_id, &pref) != 0) {
        mf_insight_set_res(out_res, 500, "读取推送偏好失败");
        return -1;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_bool(resp, "enabled", pref.enabled);
    csilk_json_add_string(resp, "min_severity", mf_insight_severity_str(pref.min_severity));
    csilk_json_add_string(resp, "last_push_date", pref.last_push_date);
    *out_resp = resp;
    mf_insight_set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_set_push_pref(csilk_db_pool_t*                     pool,
                              int64_t                   user_id,
                              int64_t                   ledger_id,
                              bool                      enabled,
                              mf_insight_severity_t     min_severity,
                              insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 ||
        (min_severity != MF_INSIGHT_SEV_WARNING && min_severity != MF_INSIGHT_SEV_CRITICAL)) {
        mf_insight_set_res(out_res, 1002, "min_severity 仅允许 warning 或 critical");
        return -1;
    }
    if (mf_insight_repo_upsert_push_pref(pool, user_id, ledger_id, enabled, min_severity) != 0) {
        mf_insight_set_res(out_res, 500, "更新推送偏好失败");
        return -1;
    }
    mf_insight_set_res(out_res, 0, "ok");
    return 0;
}

static size_t
build_digest_message(const csilk_json_t*   eval_resp,
                     mf_insight_severity_t min_severity,
                     const char*           header,
                     char*                 out_body,
                     size_t                body_cap,
                     char*                 out_fp_hash,
                     size_t                hash_cap)
{
    csilk_json_t* items = csilk_json_get(eval_resp, "items");
    size_t        item_n = items ? csilk_json_array_size(items) : 0;
    const char*   matched_fps[MF_INSIGHT_MAX_RETURNED];
    size_t        matched_n = 0;
    size_t        off = 0;
    int           n_written = snprintf(out_body, body_cap, "%s\n", header);
    if (n_written > 0) {
        off = (size_t)n_written < body_cap ? (size_t)n_written : body_cap - 1;
    }

    for (size_t j = 0; j < item_n && matched_n < MF_INSIGHT_MAX_RETURNED; j++) {
        csilk_json_t*         it = csilk_json_array_get(items, j);
        const char*           sev_s = csilk_json_get_string(it, "severity");
        mf_insight_severity_t sev = mf_insight_parse_severity(sev_s);
        if (sev < min_severity) {
            continue;
        }
        const char* fp = csilk_json_get_string(it, "fingerprint");
        const char* title = csilk_json_get_string(it, "title");
        const char* sum = csilk_json_get_string(it, "summary");
        matched_fps[matched_n++] = fp;
        if (off < body_cap - 1) {
            int add = snprintf(out_body + off,
                               body_cap - off,
                               "• [%s] %s：%s\n",
                               sev == MF_INSIGHT_SEV_CRITICAL ? "严重" : "预警",
                               title ? title : "",
                               sum ? sum : "");
            if (add > 0) {
                off += (size_t)add;
                if (off >= body_cap) {
                    off = body_cap - 1;
                }
            }
        }
    }

    if (matched_n > 0) {
        mf_insight_hash_fingerprints(matched_fps, matched_n, out_fp_hash, hash_cap);
    }
    return matched_n;
}

static int
default_realtime_enqueue_fn(
    csilk_db_pool_t* pool, int64_t user_id, const char* title, const char* content, void* udata)
{
    (void)udata;
    int64_t push_id = 0;
    char    err[256] = {0};
    return im_push_usecase_enqueue(
        pool, user_id, 0, "scheduler", title, content, 1800, &push_id, err, sizeof(err));
}

int
insight_usecase_run_daily_digest(csilk_db_pool_t* pool, insight_push_enqueue_fn enqueue_fn, void* udata)
{
    if (!pool || !enqueue_fn) {
        return -1;
    }
    mf_insight_push_pref_t* prefs = NULL;
    size_t                  pref_n = 0;
    if (mf_insight_repo_list_enabled_push_prefs(pool, &prefs, &pref_n) != 0 || pref_n == 0) {
        free(prefs);
        return 0;
    }

    char today_ymd[16];
    mf_insight_format_date_offset(time(NULL), 0, today_ymd, sizeof(today_ymd));

    for (size_t i = 0; i < pref_n; i++) {
        const mf_insight_push_pref_t* p = &prefs[i];
        char                          role[32] = {0};
        if (!ledger_get_user_role(
                pool, p->ledger_id, p->user_id, role, sizeof(role))) {
            continue;
        }
        if (strcmp(p->last_push_date, today_ymd) == 0) {
            continue;
        }

        csilk_json_t*            eval_resp = NULL;
        insight_usecase_result_t res = {0};
        if (insight_usecase_evaluate(pool, p->user_id, p->ledger_id, &eval_resp, &res) != 0 ||
            !eval_resp) {
            continue;
        }

        char   body[1800];
        char   fp_hash[32] = {0};
        size_t matched_n = build_digest_message(eval_resp,
                                                p->min_severity,
                                                "今日检测到以下高优财务提醒：",
                                                body,
                                                sizeof(body),
                                                fp_hash,
                                                sizeof(fp_hash));

        if (matched_n > 0) {
            bool same_fp = (strcmp(fp_hash, p->last_fingerprints_hash) == 0);
            int  age_days = p->last_push_date[0]
                                ? mf_insight_days_between_dates(p->last_push_date, today_ymd)
                                : 9999;
            if (!same_fp || age_days >= 3) {
                char dedup_key[96];
                snprintf(dedup_key,
                         sizeof(dedup_key),
                         "insight:digest:%lld:%s:%s",
                         (long long)p->ledger_id,
                         today_ymd,
                         fp_hash);
                notification_emit_cmd_t ncmd = {
                    .user_id = p->user_id,
                    .ledger_id = p->ledger_id,
                    .category = "insight",
                    .severity = "warning",
                    .title = "每日财务预警汇总",
                    .content = body,
                    .action_url = "/dashboard",
                    .dedup_key = dedup_key,
                };
                notification_usecase_emit(pool, &ncmd, NULL);
                if (enqueue_fn(pool, p->user_id, "【Minefolio 财务预警汇总】", body, udata) == 0) {
                    mf_insight_repo_mark_pushed(pool, p->user_id, p->ledger_id, today_ymd, fp_hash);
                }
            }
        }
        csilk_json_free(eval_resp);
    }

    free(prefs);
    return 0;
}

int
insight_usecase_notify_realtime(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, insight_push_enqueue_fn enqueue_fn, void* udata)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        return -1;
    }

    mf_insight_push_pref_t pref;
    if (mf_insight_repo_get_push_pref(pool, user_id, ledger_id, &pref) != 0 || !pref.enabled) {
        return 0;
    }

    csilk_json_t*            eval_resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_evaluate(pool, user_id, ledger_id, &eval_resp, &res) != 0 || !eval_resp) {
        return -1;
    }

    char   body[1800];
    char   fp_hash[32] = {0};
    size_t matched_n = build_digest_message(eval_resp,
                                            pref.min_severity,
                                            "检测到新的高优财务异动：",
                                            body,
                                            sizeof(body),
                                            fp_hash,
                                            sizeof(fp_hash));
    if (matched_n > 0 && strcmp(fp_hash, pref.last_fingerprints_hash) != 0) {
        char today_ymd[16];
        mf_insight_format_date_offset(time(NULL), 0, today_ymd, sizeof(today_ymd));
        char dedup_key[96];
        snprintf(dedup_key,
                 sizeof(dedup_key),
                 "insight:rt:%lld:%s:%s",
                 (long long)ledger_id,
                 today_ymd,
                 fp_hash);
        notification_emit_cmd_t ncmd = {
            .user_id = user_id,
            .ledger_id = ledger_id,
            .category = "insight",
            .severity = "warning",
            .title = "实时财务异动预警",
            .content = body,
            .action_url = "/dashboard",
            .dedup_key = dedup_key,
        };
        notification_usecase_emit(pool, &ncmd, NULL);

        insight_push_enqueue_fn eff_enqueue = enqueue_fn ? enqueue_fn : default_realtime_enqueue_fn;
        if (eff_enqueue(pool, user_id, "【Minefolio 实时财务预警】", body, udata) == 0) {
            mf_insight_repo_mark_pushed(pool, user_id, ledger_id, today_ymd, fp_hash);
        }
    }

    csilk_json_free(eval_resp);
    return 0;
}
