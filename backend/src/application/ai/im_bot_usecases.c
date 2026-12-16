#include "application/ai/im_bot_usecases.h"
#include "application/ai/config_provider.h"
#include "application/ai/im_bot_confirm_usecases.h"
#include "application/auth/usecases.h"
#include "application/task/async_task_manager.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "services/ai/runtime/loop.h"
#include "services/ai/runtime/context.h"
#include "services/ai/runtime/session.h"
#include "services/ai/trace/trace.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/mask.h"
#include "services/ai/tools/tool_router.h"
#include "services/ai/memory/memory.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/summary.h"
#include "services/ai/memory/user_memory.h"
#include "common/db.h"
#include "common/jwt.h"
#include "common/ledger_utils.h"
#include "common/mf_bcrypt.h"
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IM_MAX_DRAFTS_PER_TURN 5

/** IM 记账草案短码捕获上下文（仅 query+confirm 能力档使用，支持单轮最多 5 条）。 */
typedef struct {
    csilk_db_pool_t* pool;
    int64_t          user_id;
    int64_t          session_id;
    int64_t          ledger_id;
    char             platform[32];
    char             im_user_id[256];
    char             codes[IM_MAX_DRAFTS_PER_TURN][16];
    char             action_types[IM_MAX_DRAFTS_PER_TURN][32];
    size_t           count;
    int64_t          persisted_assistant_id;
} im_propose_capture_t;

typedef struct {
    int64_t session_id;
    char*   message;
    char    capability[32];
    char    platform[32];
    char    im_user_id[256];
} im_chat_task_arg_t;

static void
im_chat_task_cleanup(void* raw)
{
    im_chat_task_arg_t* arg = (im_chat_task_arg_t*)raw;
    if (!arg) {
        return;
    }
    free(arg->message);
    free(arg);
}

/** 剥离模型可能回显的 draft_token（纵深防御；确认只走独立端点）。 */
static char*
im_strip_draft_tokens(const char* text)
{
    if (!text) {
        return NULL;
    }
    size_t len = strlen(text);
    char*  out = (char*)malloc(len + 1);
    if (!out) {
        return NULL;
    }
    size_t j = 0;
    for (size_t i = 0; i < len;) {
        if (strncmp(text + i, "mf_v2.", 6) == 0) {
            i += 6;
            while (i < len && !isspace((unsigned char)text[i])) {
                i++;
            }
            continue;
        }
        out[j++] = text[i++];
    }
    out[j] = '\0';
    return out;
}

/** 生成 8 位大写短码（排除易混淆的 O/0/I/1）。 */
static int
im_generate_confirm_code(char* out, size_t cap)
{
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    const size_t      alen = sizeof(alphabet) - 1;
    unsigned char     rnd[8];
    if (!out || cap < 9 || RAND_bytes(rnd, (int)sizeof(rnd)) != 1) {
        return -1;
    }
    for (size_t i = 0; i < 8; i++) {
        out[i] = alphabet[rnd[i] % alen];
    }
    out[8] = '\0';
    OPENSSL_cleanse(rnd, sizeof(rnd));
    return 0;
}

static const char*
im_resolve_propose_action_type(const char* tool_name)
{
    if (!tool_name) {
        return NULL;
    }
    if (strcmp(tool_name, "propose_daily_expense") == 0) {
        return "daily_expense";
    }
    if (strcmp(tool_name, "propose_transfer") == 0) {
        return "transfer";
    }
    if (strcmp(tool_name, "propose_transaction") == 0) {
        return "transaction";
    }
    return NULL;
}

/** 捕获 propose_* 工具结果，写入 V067 待确认草案。 */
static void
im_on_tool_result(const char* id, const char* name, const char* result_json, void* udata)
{
    (void)id;
    im_propose_capture_t* cap = (im_propose_capture_t*)udata;
    const char*           action_type = im_resolve_propose_action_type(name);
    if (!cap || !cap->pool || !action_type || !result_json ||
        cap->count >= IM_MAX_DRAFTS_PER_TURN) {
        return;
    }
    csilk_json_t* res = csilk_json_parse(result_json);
    if (!res) {
        return;
    }
    const char* draft = csilk_json_get_string(res, "draft_token");
    const char* raw_args = csilk_json_get_string(res, "draft_args_json");
    if (!draft || !draft[0] || !raw_args || !raw_args[0]) {
        csilk_json_free(res);
        return;
    }
    char* summary_json = im_bot_build_action_summary_json(action_type, res);
    char* args_json = strdup(raw_args);
    csilk_json_free(res);
    if (!args_json) {
        free(summary_json);
        return;
    }

    char code[9];
    if (im_generate_confirm_code(code, sizeof(code)) != 0) {
        free(args_json);
        free(summary_json);
        return;
    }
    int64_t                       now = (int64_t)time(NULL);
    mf_im_pending_action_create_t req = {
        .code = code,
        .user_id = cap->user_id,
        .session_id = cap->session_id,
        .ledger_id = cap->ledger_id,
        .platform = cap->platform[0] ? cap->platform : "wechat",
        .im_user_id = cap->im_user_id,
        .action_type = action_type,
        .source = "chat",
        .draft_token = draft,
        .args_json = args_json,
        .summary_json = summary_json ? summary_json : "{}",
        .expires_at = now + 300,
    };
    if (mf_im_bot_pending_action_insert_v2(cap->pool, &req) == 0) {
        size_t idx = cap->count++;
        snprintf(cap->codes[idx], sizeof(cap->codes[idx]), "%s", code);
        snprintf(cap->action_types[idx], sizeof(cap->action_types[idx]), "%s", action_type);
    }
    free(args_json);
    free(summary_json);
}

static void
im_on_message_persisted(const char* role, int64_t message_id, void* udata)
{
    im_propose_capture_t* cap = (im_propose_capture_t*)udata;
    if (!cap || !role || message_id <= 0) {
        return;
    }
    if (strcmp(role, "assistant") == 0) {
        cap->persisted_assistant_id = message_id;
    }
}

static int
im_chat_task_fn(void*   pool,
                int64_t task_id,
                int64_t user_id,
                int64_t ledger_id,
                void*   arg,
                char**  out_result_json,
                char*   err_buf,
                size_t  err_cap)
{
    im_chat_task_arg_t* targ = (im_chat_task_arg_t*)arg;
    if (!targ || targ->session_id <= 0 || !targ->message) {
        snprintf(err_buf, err_cap, "参数错误");
        return -1;
    }

    csilk_db_pool_t*  db_pool = (csilk_db_pool_t*)pool;
    ai_config_t*      cfg = ai_config_acquire();
    ai_privacy_mode_t effective_mode =
        ai_privacy_mode_effective(ai_privacy_mode_from_env(),
                                  ai_privacy_mode_parse(cfg ? cfg->privacy_mode : NULL),
                                  AI_PRIVACY_FULL);

    int can_book = (strcmp(targ->capability, "query+confirm") == 0);
    if (effective_mode == AI_PRIVACY_RATIO_ONLY) {
        can_book = 0;
    }
    mf_async_task_update_progress(
        pool, task_id, 20, can_book ? "正在执行 AI 记账助手" : "正在执行只读 AI 查账");

    int64_t eff_ledger_id = (ledger_id > 0) ? ledger_id : ledger_get_default(db_pool, user_id);
    const char* model_cfg = (cfg && cfg->default_model[0]) ? cfg->default_model : "";
    const ai_provider_t* def_prov = cfg ? ai_config_default_provider(cfg) : NULL;
    const char*          model_hint =
        model_cfg[0]
                     ? model_cfg
                     : ((def_prov && def_prov->models && def_prov->model_count > 0 &&
                def_prov->models[0] && def_prov->models[0][0])
                            ? def_prov->models[0]
                            : "");

    ai_runtime_context_t rctx;
    ai_runtime_context_init(&rctx);
    rctx.user_id = user_id;
    rctx.session_id = targ->session_id;
    if (eff_ledger_id > 0) {
        csilk_json_add_int(rctx.metadata, "ledger_id", eff_ledger_id);
    }
    csilk_json_add_string(rctx.metadata, "privacy_mode", ai_privacy_mode_to_string(effective_mode));
    if (model_cfg[0]) {
        snprintf(rctx.model_name, sizeof(rctx.model_name), "%s", model_cfg);
    }
    rctx.temperature = 0.7;
    rctx.max_tokens = 0;
    rctx.limits.max_iterations = 6;
    rctx.limits.token_budget = 32768;
    if (model_hint[0] && (strstr(model_hint, "agnes") || strstr(model_hint, "r1") ||
                          strstr(model_hint, "reasoner"))) {
        rctx.has_enable_thinking = true;
        rctx.enable_thinking = true;
    }

    /* 工具白名单：只读集恒定可用；query+confirm 额外放行收支/转账/交易提案。
       confirm_* 为 internal_only，这里永远不会暴露给模型。 */
    csilk_ai_tool_t        tools[AI_TOOL_MAX_TOOLS];
    size_t                 ntools = 0;
    size_t                 ro_count = 0;
    const csilk_ai_tool_t* ro_tools = ai_tool_get_readonly_csilk_definitions(&ro_count);
    for (size_t i = 0; i < ro_count && ntools < AI_TOOL_MAX_TOOLS; i++) {
        tools[ntools++] = ro_tools[i];
    }
    static const char* const kWriteNames[] = {
        "propose_daily_expense", "propose_transfer", "propose_transaction"};
    csilk_ai_tool_t pinned_write[3] = {0};
    size_t          pinned_cnt = 0;
    if (can_book) {
        pinned_cnt = ai_tool_get_csilk_definitions_subset(
            kWriteNames, 3, tools + ntools, AI_TOOL_MAX_TOOLS - ntools);
        for (size_t i = 0; i < pinned_cnt && i < 3; i++) {
            pinned_write[i] = tools[ntools + i];
        }
        ntools += pinned_cnt;
    }

    csilk_ai_tool_t  effective_tools[AI_TOOL_MAX_TOOLS];
    size_t           routed_cnt = 0;
    csilk_ai_tool_t* routed_tools =
        ai_tool_router_select(tools, ntools, targ->message, NULL, &routed_cnt);
    if (routed_tools && routed_cnt > 0) {
        size_t eff_cnt = 0;
        for (size_t i = 0; i < routed_cnt && eff_cnt < AI_TOOL_MAX_TOOLS; i++) {
            effective_tools[eff_cnt++] = routed_tools[i];
        }
        for (size_t w = 0; w < pinned_cnt && eff_cnt < AI_TOOL_MAX_TOOLS; w++) {
            const char* wn = pinned_write[w].function.name;
            bool        seen = false;
            for (size_t j = 0; j < eff_cnt; j++) {
                if (wn && effective_tools[j].function.name &&
                    strcmp(effective_tools[j].function.name, wn) == 0) {
                    seen = true;
                    break;
                }
            }
            if (!seen) {
                effective_tools[eff_cnt++] = pinned_write[w];
            }
        }
        rctx.tools = effective_tools;
        rctx.tool_count = eff_cnt;
    } else {
        rctx.tools = tools;
        rctx.tool_count = ntools;
    }

    int           ctx_size = (cfg && cfg->context_size > 0) ? cfg->context_size : 20;
    csilk_json_t* history = mf_ai_message_recent(db_pool, targ->session_id, ctx_size);
    static const char kIlinkBookInstruction[] =
        "当前为 IM 记账通道。用户要求记账、转账或证券交易时，只能调用 propose_daily_expense、"
        "propose_transfer 或 propose_transaction 生成草案，并用中文简述核心要素（金额/分类/"
        "账户/标的/数量/单价）；不得要求用户提供 draft_token，不得自行确认或声称已记账。"
        "系统会自动发送确认码，用户回复后才会真正落账。";
    static const char kIlinkRatioOnlyBlock[] =
        "[PRIVACY_MODE: RATIO_ONLY]\n"
        "当前已开启「纯比例隐私模式」：所有账户、资产、收支与预算工具仅返回占比与无量纲指标，"
        "已屏蔽绝对金额与持仓份额，仅支持只读比例分析，严禁猜测或编造绝对金额。[/PRIVACY_MODE]";
    const char* base_sys = (cfg && cfg->system_prompt[0]) ? cfg->system_prompt : NULL;
    char*       merged_sys = NULL;
    const char* sys_prompt = base_sys;
    if (can_book) {
        size_t blen = base_sys ? strlen(base_sys) : 0;
        size_t msz = blen + sizeof(kIlinkBookInstruction) + 4;
        merged_sys = (char*)malloc(msz);
        if (merged_sys) {
            if (blen > 0) {
                snprintf(merged_sys, msz, "%s\n\n%s", base_sys, kIlinkBookInstruction);
            } else {
                snprintf(merged_sys, msz, "%s", kIlinkBookInstruction);
            }
            sys_prompt = merged_sys;
        } else if (!sys_prompt) {
            sys_prompt = kIlinkBookInstruction;
        }
    }
    /* im_bot_usecase_chat_submit 已提前将当前用户消息写入 ai_messages，
       若 history 末尾已包含本条用户消息则不再重复传 targ->message。 */
    const char* extra_user_prompt = targ->message;
    if (history && csilk_json_array_size(history) > 0) {
        size_t              hsz = csilk_json_array_size(history);
        const csilk_json_t* last_row = csilk_json_array_get(history, hsz - 1);
        const char*         last_role = last_row ? csilk_json_get_string(last_row, "role") : NULL;
        const char*         last_cnt = last_row ? csilk_json_get_string(last_row, "content") : NULL;
        if (last_role && strcmp(last_role, "user") == 0 && last_cnt &&
            strcmp(last_cnt, targ->message) == 0) {
            extra_user_prompt = NULL;
        }
    }
    char im_mem_query[640] = {0};
    ai_user_memory_build_multiturn_query(history, targ->message, im_mem_query, sizeof(im_mem_query));

    char im_mem_buf[3072] = {0};
    ai_user_memory_retrieve_prompt(db_pool,
                                   user_id,
                                   eff_ledger_id,
                                   im_mem_query[0] ? im_mem_query : targ->message,
                                   "im_chat",
                                   effective_mode,
                                   8,
                                   im_mem_buf,
                                   sizeof(im_mem_buf),
                                   NULL);
    char im_runtime_ctx[4200] = {0};
    if (im_mem_buf[0] && effective_mode == AI_PRIVACY_RATIO_ONLY) {
        snprintf(im_runtime_ctx, sizeof(im_runtime_ctx), "%s\n\n%s", im_mem_buf, kIlinkRatioOnlyBlock);
    } else if (im_mem_buf[0]) {
        snprintf(im_runtime_ctx, sizeof(im_runtime_ctx), "%s", im_mem_buf);
    } else if (effective_mode == AI_PRIVACY_RATIO_ONLY) {
        snprintf(im_runtime_ctx, sizeof(im_runtime_ctx), "%s", kIlinkRatioOnlyBlock);
    }
    ai_summary_flush_pending(db_pool, targ->session_id);
    char* im_summary = mf_ai_summary_get(db_pool, targ->session_id);
    csilk_json_free(rctx.messages);
    rctx.messages = ai_memory_build_messages_budgeted(sys_prompt,
                                                      history,
                                                      extra_user_prompt,
                                                      ctx_size,
                                                      rctx.limits.token_budget * 3 / 4,
                                                      im_summary,
                                                      im_runtime_ctx[0] ? im_runtime_ctx : NULL);
    free(im_summary);
    ai_trace_t* trace = ai_trace_create(user_id, targ->session_id);
    if (trace) {
        ai_trace_set_system_prompt(trace, sys_prompt ? sys_prompt : "");
        ai_trace_serialize_messages(trace, rctx.messages);
        rctx.trace = trace;
    }
    free(merged_sys);
    csilk_json_free(history);

    im_propose_capture_t capture = {.pool = db_pool,
                                    .user_id = user_id,
                                    .session_id = targ->session_id,
                                    .ledger_id = eff_ledger_id};
    snprintf(capture.platform, sizeof(capture.platform), "%s", targ->platform);
    snprintf(capture.im_user_id, sizeof(capture.im_user_id), "%s", targ->im_user_id);
    ai_runtime_callbacks_t cbs = {0};
    cbs.on_tool_result = im_on_tool_result;
    cbs.on_message_persisted = im_on_message_persisted;
    ai_runtime_result_t res =
        ai_runtime_execute_with_callbacks(db_pool, &rctx, &cbs, &capture, NULL);
    ai_memory_distill_maybe_trigger(db_pool, user_id, targ->session_id, eff_ledger_id);
    ai_summary_maybe_trigger_topic(db_pool, &rctx);
    ai_runtime_context_free(&rctx);
    free(routed_tools);

    const char* persist_model =
        (trace && trace->model[0]) ? trace->model : (model_hint[0] ? model_hint : "default");

    const char* final_text = res.final_content ? res.final_content : "";
    char*       clean = im_strip_draft_tokens(final_text);
    char*       reply = clean ? clean : strdup("");
    if (capture.count > 0) {
        const char* pub_url = getenv("MINEFOLIO_PUBLIC_URL");
        bool        has_pub = pub_url && (strncmp(pub_url, "http://", 7) == 0 ||
                                   strncmp(pub_url, "https://", 8) == 0);
        size_t      pub_len = has_pub ? strlen(pub_url) : 0;
        while (pub_len > 0 && pub_url[pub_len - 1] == '/') {
            pub_len--;
        }
        size_t need = strlen(reply) + capture.count * (192 + (has_pub ? pub_len + 48 : 0)) + 64;
        char*  with_code = (char*)malloc(need);
        if (with_code) {
            size_t pos = (size_t)snprintf(with_code, need, "%s\n", reply);
            for (size_t i = 0; i < capture.count && pos + 16 < need; i++) {
                const char* cstr = capture.codes[i];
                pos += (size_t)snprintf(
                    with_code + pos,
                    need - pos,
                    "\n回复「确认 %s」记账，或「取消 %s」作废（5 分钟内有效，仅你本人可用）。",
                    cstr,
                    cstr);
                if (has_pub && pos + pub_len + 48 < need) {
                    pos += (size_t)snprintf(with_code + pos,
                                            need - pos,
                                            "\nApp 编辑确认：%.*s/settings?tab=im&confirm=%s",
                                            (int)pub_len,
                                            pub_url,
                                            cstr);
                }
            }
            free(reply);
            reply = with_code;
        }
    }

    csilk_json_t* data = csilk_json_object();
    if (res.status.code != 0) {
        CSILK_LOG_W("im_chat_task_fn: user=%lld session=%lld failed code=%d msg=%s detail=%s",
                    (long long)user_id,
                    (long long)targ->session_id,
                    (int)res.status.code,
                    res.status.message,
                    res.status.detail);
        csilk_json_add_string(data, "reply", "AI 查询失败，请稍后再试。");
    } else {
        /* runtime 已通过 loop_persist_assistant_message 落库原始响应；仅当非空时持久化剥离 token + 确认码的版本 */
        if (reply && reply[0]) {
            if (capture.persisted_assistant_id > 0) {
                mf_ai_message_delete_last_assistant(db_pool, targ->session_id);
            }
            mf_ai_message_insert(
                db_pool, targ->session_id, "assistant", reply, persist_model, NULL, NULL);
        }
        csilk_json_add_string(data, "reply", reply ? reply : "");
    }
    if (trace) {
        ai_trace_destroy(trace);
        trace = NULL;
    }
    csilk_json_add_int(data, "bound", 1);
    csilk_json_add_int(data, "session_id", targ->session_id);

    if (out_result_json) {
        *out_result_json = csilk_json_serialize(data, NULL);
    }
    csilk_json_free(data);
    free(reply);
    free(res.final_content);

    if (cfg) {
        ai_config_release(cfg);
    }
    return 0;
}

char*
im_bot_usecase_generate_bind_token(void* pool, csilk_ctx_t* c, int64_t user_id)
{
    int       token_version = 0;
    mf_user_t user = {0};
    if (pool && mf_auth_repo_get_by_id((csilk_db_pool_t*)pool, user_id, &user) == 0) {
        token_version = (int)user.token_version;
    }
    return jwt_generate_im_bind_token(c, user_id, token_version, 300);
}

csilk_json_t*
im_bot_usecase_list_bindings_paged(
    void* pool, int64_t user_id, int64_t page, int64_t page_size, int64_t* out_total)
{
    if (!pool || user_id < 0) {
        if (out_total) {
            *out_total = 0;
        }
        return csilk_json_array();
    }
    csilk_json_t* list = mf_im_bot_repo_list_for_user_paged(
        (csilk_db_pool_t*)pool, user_id, page, page_size, out_total);
    return list ? list : csilk_json_array();
}

csilk_json_t*
im_bot_usecase_list_bindings(void* pool, int64_t user_id)
{
    return im_bot_usecase_list_bindings_paged(pool, user_id, 1, 500, NULL);
}

int
im_bot_usecase_unbind(void* pool, const char* platform, const char* im_user_id, int64_t user_id)
{
    if (!pool || !platform || !im_user_id || user_id < 0) {
        return -1;
    }
    return mf_im_bot_repo_unbind((csilk_db_pool_t*)pool, platform, im_user_id, user_id);
}

int
im_bot_usecase_bind(void*          pool,
                    csilk_ctx_t*   c,
                    int64_t        user_id,
                    const char*    platform,
                    const char*    im_user_id,
                    csilk_json_t** out_data,
                    int*           out_code,
                    char*          err_buf,
                    size_t         err_cap)
{
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    char             pre_scope[32] = "readonly";
    int64_t          pre_bound =
        mf_im_bot_repo_lookup(db_pool, platform, im_user_id, pre_scope, sizeof(pre_scope));
    if (pre_bound > 0 && pre_bound != user_id) {
        *out_code = 1004;
        snprintf(err_buf, err_cap, "该 IM 账号已被其他用户绑定");
        return -1;
    }

    int rc = mf_im_bot_repo_upsert(db_pool, platform, im_user_id, user_id, "readonly");
    if (rc != 0) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "绑定失败");
        return -1;
    }

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "platform", platform);
    csilk_json_add_string(data, "im_user_id", im_user_id);
    csilk_json_add_string(data, "scope", "readonly");
    csilk_json_add_string(data, "message", "绑定成功，现在可以问我持仓/汇率了");

    int       token_version = 0;
    mf_user_t user = {0};
    if (mf_auth_repo_get_by_id(db_pool, user_id, &user) == 0) {
        token_version = (int)user.token_version;
    }
    char* long_token =
        jwt_generate_im_chat_token(c, user_id, token_version, platform, im_user_id, 365 * 86400);
    if (long_token) {
        csilk_json_add_string(data, "bind_token", long_token);
        free(long_token);
    }

    *out_data = data;
    *out_code = 0;
    return 0;
}

int
im_bot_usecase_bind_auth(void*          pool,
                         csilk_ctx_t*   c,
                         const char*    platform,
                         const char*    im_user_id,
                         const char*    username,
                         const char*    password,
                         csilk_json_t** out_data,
                         int*           out_code,
                         char*          err_buf,
                         size_t         err_cap)
{
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    char             password_buf[128];
    snprintf(password_buf, sizeof(password_buf), "%s", password);

    mf_user_t user;
    memset(&user, 0, sizeof(user));
    int rc = mf_auth_repo_find_by_username(db_pool, username, &user);

    if (rc != 0 || user.id <= 0 || user.password_hash[0] == 0) {
        mf_bcrypt_verify(password_buf,
                            strlen(password_buf),
                            "$2b$12$abcdefghijklmnopqrstuuABCDEFGHIJKLMNOPQRSTUVWXYZ01234");
        OPENSSL_cleanse(password_buf, sizeof(password_buf));
        *out_code = 1004;
        snprintf(err_buf, err_cap, "用户名或密码错误");
        return -1;
    }
    if (auth_usecase_verify_and_upgrade_password(
            pool, user.id, password_buf, strlen(password_buf), user.password_hash) != 0) {
        OPENSSL_cleanse(password_buf, sizeof(password_buf));
        *out_code = 1004;
        snprintf(err_buf, err_cap, "用户名或密码错误");
        return -1;
    }
    OPENSSL_cleanse(password_buf, sizeof(password_buf));

    if (user.disabled != 0) {
        *out_code = 1004;
        snprintf(err_buf, err_cap, "账号已被禁用，请联系管理员");
        return -1;
    }

    int is_2fa_active = (user.totp_secret[0] != '\0') &&
                        (user.totp_enabled || (user.totp_backup_codes[0] != '\0' &&
                                               strcmp(user.totp_backup_codes, "[]") != 0));
    if (is_2fa_active) {
        *out_code = 1004;
        snprintf(err_buf,
                 err_cap,
                 "该账号已启用 2FA 双因素认证，请在 Web 端生成绑定码后使用 /bind <绑定码> 绑定");
        return -1;
    }

    char    pre_scope[32] = "readonly";
    int64_t pre_bound =
        mf_im_bot_repo_lookup(db_pool, platform, im_user_id, pre_scope, sizeof(pre_scope));
    if (pre_bound > 0 && pre_bound != user.id) {
        *out_code = 1004;
        snprintf(err_buf, err_cap, "该 IM 账号已被其他用户绑定");
        return -1;
    }

    int up = mf_im_bot_repo_upsert(db_pool, platform, im_user_id, user.id, "readonly");
    if (up != 0) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "绑定失败");
        return -1;
    }

    char* bind_token = jwt_generate_im_chat_token(
        c, user.id, (int)user.token_version, platform, im_user_id, 365 * 86400);
    if (!bind_token) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "生成绑定码失败");
        return -1;
    }

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "platform", platform);
    csilk_json_add_string(data, "im_user_id", im_user_id);
    csilk_json_add_string(data, "scope", "readonly");
    csilk_json_add_string(data, "bind_token", bind_token);
    csilk_json_add_int(data, "ttl_sec", 365 * 86400);
    csilk_json_add_string(data, "message", "绑定成功，现在可以问我持仓/汇率了");
    free(bind_token);

    *out_data = data;
    *out_code = 0;
    return 0;
}

csilk_json_t*
im_bot_usecase_get_chat_task(void* pool, int64_t user_id, int64_t task_id)
{
    if (!pool || user_id <= 0 || task_id <= 0) {
        return NULL;
    }
    csilk_json_t* task = mf_async_task_get((csilk_db_pool_t*)pool, user_id, task_id);
    if (!task) {
        return NULL;
    }
    const char* task_type = csilk_json_get_string(task, "task_type");
    if (!task_type || strcmp(task_type, "im_chat") != 0) {
        csilk_json_free(task);
        return NULL;
    }
    return task;
}

int
im_bot_usecase_chat_submit(void*          pool,
                           int64_t        user_id,
                           const char*    platform,
                           const char*    im_user_id,
                           const char*    message,
                           const char*    scope_override,
                           csilk_json_t** out_sync_data,
                           int64_t*       out_task_id,
                           bool*          out_deduplicated,
                           int64_t*       out_session_id,
                           int*           out_code,
                           char*          err_buf,
                           size_t         err_cap)
{
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    char             scope[32] = "readonly";
    int64_t bound = mf_im_bot_repo_lookup(db_pool, platform, im_user_id, scope, sizeof(scope));
    if (bound > 0 && scope_override && scope_override[0]) {
        snprintf(scope, sizeof(scope), "%s", scope_override);
    }
    if (bound <= 0 || bound != user_id) {
        csilk_json_t* data = csilk_json_object();
        csilk_json_add_string(data,
                              "reply",
                              "尚未绑定。请在 IM 里发送 /bind <用户名> <密码> 完成绑定，或到 "
                              "App「IM 机器人」生成绑定码。");
        csilk_json_add_int(data, "bound", 0);
        *out_sync_data = data;
        *out_code = 0;
        return 0;
    }

    char sess_title[128];
    snprintf(sess_title, sizeof(sess_title), "IM: %s@%s", platform, im_user_id);
    int64_t session_id = mf_ai_session_find_by_title(db_pool, user_id, sess_title);
    if (session_id <= 0) {
        session_id = mf_ai_session_insert(db_pool, user_id, sess_title, "im-bot", "system");
    }
    if (session_id <= 0) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "创建会话失败");
        return -1;
    }

    mf_ai_message_insert(db_pool, session_id, "user", message, "im-bot", NULL, NULL);

    im_chat_task_arg_t* arg = calloc(1, sizeof(*arg));
    if (!arg) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "内存不足");
        return -1;
    }
    arg->session_id = session_id;
    snprintf(arg->capability, sizeof(arg->capability), "%s", scope);
    snprintf(arg->platform, sizeof(arg->platform), "%s", platform ? platform : "wechat");
    snprintf(arg->im_user_id, sizeof(arg->im_user_id), "%s", im_user_id ? im_user_id : "");
    arg->message = strdup(message);
    if (!arg->message) {
        free(arg);
        *out_code = 500;
        snprintf(err_buf, err_cap, "内存不足");
        return -1;
    }

    bool    dedup = false;
    int64_t task_id = mf_async_task_submit(db_pool,
                                           user_id,
                                           0,
                                           "im_chat",
                                           NULL,
                                           "正在查询 AI 助手",
                                           im_chat_task_fn,
                                           arg,
                                           im_chat_task_cleanup,
                                           &dedup);
    if (task_id <= 0) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "提交异步 AI 查账任务失败");
        return -1;
    }

    *out_sync_data = NULL;
    *out_task_id = task_id;
    *out_deduplicated = dedup;
    *out_session_id = session_id;
    *out_code = 0;
    return 0;
}
