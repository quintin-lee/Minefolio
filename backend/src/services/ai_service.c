#include "services/ai_service.h"
#include "services/ai_tools.h"
#include "services/ai/runtime/runtime.h"
#include "services/ai/runtime/page_context.h"
#include "services/ai/memory/summary.h"
#include "services/ai/memory/user_memory.h"
#include "domain/ledger/repository.h"
#include "application/ai/config_provider.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "infrastructure/repositories/ai_settings_repo_impl.h"
#include "common/ai_config.h"
#include "common/ai_trace.h"
#include "common/db.h"
#include "common/response.h"
#include "common/ctx.h"
#include "common/ledger_utils.h"
#include "csilk/drivers/ai.h"
#include "common/sse.h"
#include "config/key_manager.h"
#include "config/secret.h"
#include "csilk/core/server/server.h"
#include "services/ai/runtime/fast_json.h"
#include "services/ai/tools/mcp/mcp_stdio_pool.h"
#include "services/ai/tools/mask.h"
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdatomic.h>
#include <pthread.h>

static void
utf8_truncate(char* str, size_t max_chars, size_t max_bytes)
{
    if (!str || !*str) {
        return;
    }
    size_t char_count = 0;
    size_t byte_idx = 0;
    size_t valid_byte_len = 0;

    while (str[byte_idx] != '\0') {
        unsigned char c = (unsigned char)str[byte_idx];
        size_t        char_len = 1;
        if ((c & 0x80) == 0) {
            char_len = 1;
        } else if ((c & 0xE0) == 0xC0) {
            char_len = 2;
        } else if ((c & 0xF0) == 0xE0) {
            char_len = 3;
        } else if ((c & 0xF8) == 0xF0) {
            char_len = 4;
        } else {
            char_len = 1;
        }

        /* Check if full character sequence exists in buffer */
        int complete = 1;
        for (size_t i = 1; i < char_len; i++) {
            if (str[byte_idx + i] == '\0' || ((unsigned char)str[byte_idx + i] & 0xC0) != 0x80) {
                complete = 0;
                break;
            }
        }
        if (!complete) {
            break;
        }

        if (char_count >= max_chars || (byte_idx + char_len) > max_bytes) {
            break;
        }

        byte_idx += char_len;
        valid_byte_len = byte_idx;
        char_count++;
    }

    str[valid_byte_len] = '\0';
}

void
ai_init(csilk_db_pool_t* pool)
{
    ai_config_provider_init(pool);
    ai_summary_pool_init();
}

void
ai_shutdown(void)
{
    ai_summary_pool_shutdown();
    /* 先关 MCP stdio 子进程池（SIGTERM→SIGKILL），避免遗留孤儿进程 */
    int killed = mf_mcp_stdio_pool_shutdown();
    if (killed > 0) {
        CSILK_LOG_I("ai_shutdown: terminated %d idle MCP stdio children", killed);
    }
    ai_config_provider_shutdown();
}

/**
 * @brief 发送 done 事件（携带终止原因与用量统计，供前端展示 tokens/成本/耗时）
 * @return mf_sse_send 的返回值（<0 表示客户端已断开）
 */
static int
send_done(csilk_ctx_t* c, const ai_runtime_stats_t* stats)
{
    char        payload[384];
    const char* fr = (stats && stats->finish_reason[0]) ? stats->finish_reason : "stop";
    if (stats) {
        snprintf(payload,
                 sizeof(payload),
                 "{\"finish_reason\":\"%s\",\"prompt_tokens\":%d,\"completion_tokens\":%d,"
                 "\"total_tokens\":%d,\"cost_usd\":%.6f,\"elapsed_ms\":%lld,"
                 "\"iterations\":%d,\"tool_calls\":%d}",
                 fr,
                 stats->prompt_tokens,
                 stats->completion_tokens,
                 stats->total_tokens,
                 stats->total_cost,
                 (long long)stats->elapsed_ms,
                 stats->iterations_done,
                 stats->tool_calls_count);
    } else {
        snprintf(payload, sizeof(payload), "{\"finish_reason\":\"%s\"}", fr);
    }
    return mf_sse_send(c, "done", payload);
}

static void
format_friendly_error(const char* raw_err, char* out_buf, size_t out_cap)
{
    if (!raw_err || !raw_err[0]) {
        snprintf(out_buf, out_cap, "AI 请求失败");
        return;
    }
    if (strstr(raw_err, "401") || strstr(raw_err, "Unauthorized")) {
        snprintf(out_buf,
                 out_cap,
                 "API Key 无效或未配置 (HTTP 401)，请前往「设置 - AI 助手」检查并配置有效 API Key");
    } else if (strstr(raw_err, "404") || strstr(raw_err, "Not Found")) {
        snprintf(
            out_buf, out_cap, "模型不存在或接口地址错误 (HTTP 404)，请检查模型名称和 Base URL");
    } else if (strstr(raw_err, "429")) {
        snprintf(out_buf, out_cap, "请求过于频繁或额度不足 (HTTP 429)，请检查账户额度或稍后重试");
    } else {
        strncpy(out_buf, raw_err, out_cap - 1);
        out_buf[out_cap - 1] = '\0';
    }
}

/**
 * @brief 发送 error 事件（携带结构化错误码，便于前端分型提示）
 * @return mf_sse_send 的返回值（<0 表示客户端已断开）
 */
static int
send_error(csilk_ctx_t* c, const char* err, int code)
{
    char friendly_err[512];
    format_friendly_error(err, friendly_err, sizeof(friendly_err));
    csilk_json_t* d = csilk_json_object();
    csilk_json_add_number(d, "code", code);
    csilk_json_add_string(d, "message", friendly_err);
    size_t slen = 0;
    char*  s = csilk_json_serialize(d, &slen);
    int    rc = mf_sse_send(c, "error", s ? s : "");
    free(s);
    csilk_json_free(d);
    return rc;
}

typedef struct {
    csilk_ctx_t*    ctx;
    struct timespec last_send_time;
    int             sse_initialized;
    ai_trace_t*     trace;
    csilk_arena_t*  arena;
    /** 客户端断开协作取消标志：任一 SSE 写失败即置位，Runtime 据此停止后续轮次 */
    volatile bool* cancel_token;
} sse_bridge_t;

/**
 * @brief 统一处理 SSE 发送结果：写失败（<0）即认定客户端断开并置位协作取消标志
 *
 * @note 尽力而为：csilk 处理器同步执行在事件循环线程上，libuv 的写完成回调需等循环
 *       恢复运行才会触发，因此处理器阻塞期间本检测未必能及时发现断开。Runtime 会在
 *       每个流式分块与每轮开始检查该标志，一旦置位立即停止后续轮次与工具执行。
 */
static void
sse_note_send_result(sse_bridge_t* b, int send_rc)
{
    if (send_rc < 0 && b && b->cancel_token) {
        if (!*(b->cancel_token)) {
            CSILK_LOG_I("SSE: client disconnected (send rc=%d), cancelling runtime", send_rc);
        }
        *(b->cancel_token) = true;
    }
}

static void
sse_bridge_text_chunk(const char* delta, void* udata)
{
    sse_bridge_t* b = (sse_bridge_t*)udata;
    if (!delta || !b || !b->ctx) {
        return;
    }
    if (!b->sse_initialized) {
        mf_sse_init(b->ctx);
        clock_gettime(CLOCK_MONOTONIC, &b->last_send_time);
        b->sse_initialized = 1;
    }
    if (b->trace) {
        ai_trace_record_first_token(b->trace);
        ai_trace_append_output(b->trace, delta);
    }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long elapsed_ms = (now.tv_sec - b->last_send_time.tv_sec) * 1000 +
                      (now.tv_nsec - b->last_send_time.tv_nsec) / 1000000;
    if (elapsed_ms >= 15000) {
        sse_note_send_result(b, mf_sse_send(b->ctx, NULL, NULL));
    }

    struct timespec real_now;
    clock_gettime(CLOCK_REALTIME, &real_now);
    int64_t   ts_ms = (int64_t)real_now.tv_sec * 1000 + (real_now.tv_nsec / 1000000);
    struct tm tm_buf;
    localtime_r(&real_now.tv_sec, &tm_buf);
    char time_str[64];
    int  ms = (int)(real_now.tv_nsec / 1000000);
    snprintf(time_str,
             sizeof(time_str),
             "%04d-%02d-%02d %02d:%02d:%02d.%03d",
             tm_buf.tm_year + 1900,
             tm_buf.tm_mon + 1,
             tm_buf.tm_mday,
             tm_buf.tm_hour,
             tm_buf.tm_min,
             tm_buf.tm_sec,
             ms);

    char   stack_buf[4096];
    char*  target_buf = stack_buf;
    size_t dlen = strlen(delta);
    size_t max_needed = dlen * 6 + 128;

    if (max_needed > sizeof(stack_buf)) {
        if (b->arena) {
            target_buf = (char*)csilk_arena_alloc(b->arena, max_needed);
        } else {
            target_buf = (char*)malloc(max_needed);
        }
        if (!target_buf) {
            return;
        }
    }

    int written = snprintf(target_buf, max_needed, "{\"content\":\"");
    if (written > 0 && (size_t)written < max_needed) {
        int esc_len =
            ai_json_escape_fast(delta, dlen, target_buf + written, max_needed - written - 64);
        if (esc_len >= 0) {
            written += esc_len;
            snprintf(target_buf + written,
                     max_needed - written,
                     "\",\"timestamp\":%lld,\"time\":\"%s\"}",
                     (long long)ts_ms,
                     time_str);
            sse_note_send_result(b, mf_sse_send(b->ctx, "delta", target_buf));
        }
    }

    if (target_buf != stack_buf && !b->arena) {
        free(target_buf);
    }
    b->last_send_time = now;
}

static void
sse_bridge_thinking_chunk(const char* delta, void* udata)
{
    sse_bridge_t* b = (sse_bridge_t*)udata;
    if (!delta || !b || !b->ctx) {
        return;
    }
    if (!b->sse_initialized) {
        mf_sse_init(b->ctx);
        clock_gettime(CLOCK_MONOTONIC, &b->last_send_time);
        b->sse_initialized = 1;
    }
    if (b->trace) {
        ai_trace_record_first_token(b->trace);
    }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long elapsed_ms = (now.tv_sec - b->last_send_time.tv_sec) * 1000 +
                      (now.tv_nsec - b->last_send_time.tv_nsec) / 1000000;
    if (elapsed_ms >= 15000) {
        sse_note_send_result(b, mf_sse_send(b->ctx, NULL, NULL));
    }

    struct timespec real_now;
    clock_gettime(CLOCK_REALTIME, &real_now);
    int64_t   ts_ms = (int64_t)real_now.tv_sec * 1000 + (real_now.tv_nsec / 1000000);
    struct tm tm_buf;
    localtime_r(&real_now.tv_sec, &tm_buf);
    char time_str[64];
    int  ms = (int)(real_now.tv_nsec / 1000000);
    snprintf(time_str,
             sizeof(time_str),
             "%04d-%02d-%02d %02d:%02d:%02d.%03d",
             tm_buf.tm_year + 1900,
             tm_buf.tm_mon + 1,
             tm_buf.tm_mday,
             tm_buf.tm_hour,
             tm_buf.tm_min,
             tm_buf.tm_sec,
             ms);

    char   stack_buf[4096];
    char*  target_buf = stack_buf;
    size_t dlen = strlen(delta);
    size_t max_needed = dlen * 6 + 128;

    if (max_needed > sizeof(stack_buf)) {
        if (b->arena) {
            target_buf = (char*)csilk_arena_alloc(b->arena, max_needed);
        } else {
            target_buf = (char*)malloc(max_needed);
        }
        if (!target_buf) {
            return;
        }
    }

    int written = snprintf(target_buf, max_needed, "{\"content\":\"");
    if (written > 0 && (size_t)written < max_needed) {
        int esc_len =
            ai_json_escape_fast(delta, dlen, target_buf + written, max_needed - written - 64);
        if (esc_len >= 0) {
            written += esc_len;
            snprintf(target_buf + written,
                     max_needed - written,
                     "\",\"timestamp\":%lld,\"time\":\"%s\"}",
                     (long long)ts_ms,
                     time_str);
            sse_note_send_result(b, mf_sse_send(b->ctx, "thinking", target_buf));
        }
    }

    if (target_buf != stack_buf && !b->arena) {
        free(target_buf);
    }
    b->last_send_time = now;
}

static void
sse_bridge_tool_call(const char* id, const char* name, const char* args_json, void* udata)
{
    sse_bridge_t* b = (sse_bridge_t*)udata;
    if (!b || !b->ctx) {
        return;
    }
    if (!b->sse_initialized) {
        mf_sse_init(b->ctx);
        clock_gettime(CLOCK_MONOTONIC, &b->last_send_time);
        b->sse_initialized = 1;
    }
    csilk_json_t* evt = csilk_json_object();
    csilk_json_add_string(evt, "id", id ? id : "");
    csilk_json_add_string(evt, "name", name ? name : "");
    csilk_json_add_string(evt, "arguments", args_json ? args_json : "");
    size_t ev_len = 0;
    char*  ev_str = csilk_json_serialize(evt, &ev_len);
    sse_note_send_result(b, mf_sse_send(b->ctx, "tool_call", ev_str ? ev_str : ""));
    free(ev_str);
    csilk_json_free(evt);
}

static void
sse_bridge_tool_result(const char* id, const char* name, const char* result_json, void* udata)
{
    sse_bridge_t* b = (sse_bridge_t*)udata;
    if (!b || !b->ctx) {
        return;
    }
    if (!b->sse_initialized) {
        mf_sse_init(b->ctx);
        clock_gettime(CLOCK_MONOTONIC, &b->last_send_time);
        b->sse_initialized = 1;
    }
    csilk_json_t* evt = csilk_json_object();
    csilk_json_add_string(evt, "tool_call_id", id ? id : "");
    csilk_json_add_string(evt, "name", name ? name : "");
    csilk_json_t* parsed = csilk_json_parse(result_json ? result_json : "{}");
    if (parsed) {
        csilk_json_add_object(evt, "result", parsed);
    } else {
        csilk_json_add_string(evt, "result", result_json ? result_json : "");
    }
    size_t ev_len = 0;
    char*  ev_str = csilk_json_serialize(evt, &ev_len);
    sse_note_send_result(b, mf_sse_send(b->ctx, "tool_result", ev_str ? ev_str : ""));
    free(ev_str);
    csilk_json_free(evt);
}

static void
sse_bridge_error(const ai_runtime_status_t* status, void* udata)
{
    sse_bridge_t* b = (sse_bridge_t*)udata;
    if (!b || !b->ctx) {
        return;
    }
    if (!b->sse_initialized) {
        mf_sse_init(b->ctx);
        b->sse_initialized = 1;
    }
    const char* emsg =
        (status && status->detail[0])
            ? status->detail
            : ((status && status->message[0]) ? status->message : "AI request failed");
    sse_note_send_result(b, send_error(b->ctx, emsg, status ? status->code : 0));
}

static void
sse_bridge_done(const ai_runtime_stats_t* stats, void* udata)
{
    sse_bridge_t* b = (sse_bridge_t*)udata;
    if (!b || !b->ctx) {
        return;
    }
    if (!b->sse_initialized) {
        mf_sse_init(b->ctx);
        b->sse_initialized = 1;
    }
    sse_note_send_result(b, send_done(b->ctx, stats));
}

/**
 * @brief 消息落库后向前端回传真实数据库 ID
 * @description 前端本地消息使用 Date.now() 占位 ID，编辑重发需要以此 ID 截断服务端历史；
 *              id 以字符串序列化，复用前端 SSE 解析器已有的 id 字段映射
 */
static void
sse_bridge_message_persisted(const char* role, int64_t message_id, void* udata)
{
    sse_bridge_t* b = (sse_bridge_t*)udata;
    if (!b || !b->ctx || !role || message_id <= 0) {
        return;
    }
    if (!b->sse_initialized) {
        mf_sse_init(b->ctx);
        b->sse_initialized = 1;
    }
    char payload[96];
    snprintf(payload, sizeof(payload), "{\"id\":\"%lld\"}", (long long)message_id);
    sse_note_send_result(
        b,
        mf_sse_send(b->ctx,
                    strcmp(role, "user") == 0 ? "user_message_id" : "assistant_message_id",
                    payload));
}

void
ai_chat_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    /* 客户端断开协作取消标志：任一 SSE 写失败即置位，Runtime 停止后续轮次 */
    volatile bool client_gone = false;

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    int64_t     session_id = db_get_int(body, "session_id");
    const char* content = csilk_json_get_string(body, "content");
    const char* model_override = csilk_json_get_string(body, "model");
    const char* provider_override = csilk_json_get_string(body, "provider");
    int         regenerate = csilk_json_get_bool(body, "regenerate");
    /* 编辑重发：截断该消息（含）之后的历史后再落库新内容；缺省 0 表示不截断 */
    int64_t truncate_from_id = db_get_int(body, "truncate_from_id");
    double  req_temperature = db_get_num(body, "temperature");
    int     req_max_tokens = (int)db_get_int(body, "max_tokens");
    double  req_top_p = db_get_num(body, "top_p");

    csilk_json_t* et_node = csilk_json_get(body, "enable_thinking");
    bool          has_enable_thinking = false;
    bool          enable_thinking = false;
    if (et_node) {
        has_enable_thinking = true;
        enable_thinking = csilk_json_as_bool(et_node, false);
    }

    /* 获取 AI 配置快照引用（整个 handler 期间持有，热重载不会使 prov/cfg 指针悬空） */
    ai_config_t* cfg = ai_config_acquire();
    csilk_ai_t*  snap_ai = ai_snapshot_ai_instance(cfg);

    if (!content || content[0] == '\0') {
        csilk_json_free(body);
        respond_bad_request(c, "content 不能为空");
        ai_config_release(cfg);
        return;
    }

    if (!snap_ai) {
        csilk_json_free(body);
        respond_error(c, 500, "AI 服务未配置，请先在设置中配置供应商");
        ai_config_release(cfg);
        return;
    }

    csilk_db_pool_t* pool = db_get_pool();
    int64_t          ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        csilk_json_free(body);
        ai_config_release(cfg);
        return;
    }
    int64_t body_lid = db_get_int(body, "ledger_id");
    if (body_lid > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(pool, body_lid, user_id, role, sizeof(role))) {
            csilk_json_free(body);
            ai_config_release(cfg);
            respond_error(c, 1004, "Forbidden: you are not a member of this ledger");
            return;
        }
        ledger_id = body_lid;
    }

    const char*       req_privacy = csilk_json_get_string(body, "privacy_mode");
    ai_privacy_mode_t effective_mode = ai_privacy_mode_effective(
        ai_privacy_mode_from_env(),
        ai_privacy_mode_parse(cfg->privacy_mode),
        ai_privacy_mode_parse(req_privacy));

    ai_provider_t* prov = NULL;
    char           provider_buf[64] = {0};
    char           model_buf[128] = {0};
    if (provider_override && provider_override[0]) {
        strncpy(provider_buf, provider_override, sizeof(provider_buf) - 1);
        prov = ai_config_find_provider(cfg, provider_buf);
    }
    if (!prov) {
        prov = ai_config_default_provider(cfg);
    }
    if (!prov) {
        csilk_json_free(body);
        respond_error(c, 500, "未找到可用 AI 供应商");
        ai_config_release(cfg);
        return;
    }
    /* 模型选择优先级：显式 model_override > ai_settings.default_model > provider.models[0]。
     * default_model 是用户实际选定的模型；models[0] 仅是供应商模型列表首项，
     * 常为不可用/旧模型（如 01-ai/yi-large），直接命中会 404。 */
    const char* model_sel =
        model_override ? model_override
                       : (cfg->default_model[0] ? cfg->default_model
                                                : ((prov->models && prov->model_count > 0 &&
                                                    prov->models[0] && prov->models[0][0])
                                                       ? prov->models[0]
                                                       : "default"));
    if (!model_sel) {
        model_sel = "default";
    }
    snprintf(model_buf, sizeof(model_buf), "%s", model_sel);

    /* session: create if new, or auto-title default "新对话" session */
    int64_t sid = session_id;
    if (sid <= 0) {
        char title[256];
        strncpy(title, content, sizeof(title) - 1);
        title[sizeof(title) - 1] = '\0';
        utf8_truncate(title, 20, 60);
        if (title[0] == '\0') {
            strcpy(title, "新对话");
        }
        sid = mf_ai_session_insert(pool, user_id, title, model_buf, prov->id);
        if (sid <= 0) {
            csilk_json_free(body);
            respond_error(c, 500, "创建会话失败");
            ai_config_release(cfg);
            return;
        }
    } else {
        csilk_json_t* sess = mf_ai_session_get(pool, user_id, sid);
        if (!sess) {
            csilk_json_free(body);
            respond_not_found(c);
            ai_config_release(cfg);
            return;
        }
        const char* current_title = csilk_json_get_string(csilk_json_array_get(sess, 0), "title");
        if (current_title && strcmp(current_title, "新对话") == 0 && !regenerate) {
            char title[256];
            strncpy(title, content, sizeof(title) - 1);
            title[sizeof(title) - 1] = '\0';
            utf8_truncate(title, 20, 60);
            if (title[0] != '\0') {
                mf_ai_session_update(pool, user_id, sid, title, NULL);
            }
        }
        csilk_json_free(sess);
        if (regenerate) {
            mf_ai_message_delete_last_assistant(pool, sid);
        }
        /* 编辑重发：先截断被编辑消息（含）之后的所有历史，再落库新内容。
           必须在 load history 之前执行，否则上下文会带上即将被删除的旧尾巴 */
        if (!regenerate && truncate_from_id > 0) {
            mf_ai_messages_delete_from(pool, sid, truncate_from_id);
        }
    }

    /* load history */
    int           ctx_size = cfg->context_size > 0 ? cfg->context_size : 20;
    csilk_json_t* history = mf_ai_message_recent(pool, sid, ctx_size);

    /* persist user message (skip on regenerate — already in history) */
    int64_t user_msg_id = 0;
    if (!regenerate) {
        user_msg_id = mf_ai_message_insert(pool, sid, "user", content, model_buf, NULL, NULL);
    }

    /* 构造统一 AI Runtime 上下文 */
    ai_runtime_context_t rctx;
    ai_runtime_context_init(&rctx);
    rctx.user_id = user_id;
    rctx.session_id = sid;
    if (ledger_id > 0) {
        csilk_json_add_int(rctx.metadata, "ledger_id", ledger_id);
    }
    csilk_json_add_string(
        rctx.metadata, "privacy_mode", ai_privacy_mode_to_string(effective_mode));
    snprintf(rctx.provider_id, sizeof(rctx.provider_id), "%s", prov->id);
    snprintf(rctx.model_name, sizeof(rctx.model_name), "%s", model_buf);
    rctx.temperature = (req_temperature > 0.0) ? req_temperature : 0.7;
    rctx.max_tokens = req_max_tokens;
    rctx.top_p = req_top_p;
    if (!has_enable_thinking) {
        /* Auto-detect thinking mode for Agnes, DeepSeek R1, or reasoner models if not specified */
        if (model_buf[0] && (strstr(model_buf, "agnes") || strstr(model_buf, "r1") ||
                             strstr(model_buf, "reasoner"))) {
            has_enable_thinking = true;
            enable_thinking = true;
        }
    }
    rctx.has_enable_thinking = has_enable_thinking;
    rctx.enable_thinking = enable_thinking;

    /* 解析长期财务记忆与可选结构化 page_context（仅作为非持久化 system 上下文注入） */
    char user_mem_buf[2600] = {0};
    ai_user_memory_format_prompt(pool, user_id, ledger_id, user_mem_buf, sizeof(user_mem_buf));
    if (effective_mode == AI_PRIVACY_RATIO_ONLY && user_mem_buf[0]) {
        ai_mask_pii_text(user_mem_buf, user_mem_buf, sizeof(user_mem_buf));
    }

    char          page_ctx_buf[1536] = {0};
    csilk_json_t* raw_page_ctx = csilk_json_get(body, "page_context");
    if (raw_page_ctx) {
        mf_ledger_t ledger_info;
        memset(&ledger_info, 0, sizeof(ledger_info));
        const char* ledger_name = NULL;
        const char* ledger_currency = NULL;
        if (ledger_id > 0 && mf_ledger_repo_get(pool, ledger_id, &ledger_info) == 0) {
            ledger_name = ledger_info.name;
            ledger_currency = ledger_info.currency;
        }
        ai_page_context_parse_and_format(raw_page_ctx,
                                         ledger_id,
                                         ledger_name,
                                         ledger_currency,
                                         page_ctx_buf,
                                         sizeof(page_ctx_buf));
    }

    static const char kRatioOnlyPromptBlock[] =
        "[PRIVACY_MODE: RATIO_ONLY]\n"
        "当前已开启「纯比例隐私模式」：所有账户、资产、收支、预算与定投工具仅返回相对占比（"
        "weight_pct / share_pct / debt_ratio_pct / savings_rate_pct / usage_pct "
        "等百分比与结构指标），已屏蔽绝对金额与持仓份额。\n"
        "严格遵守：\n"
        "1. 严禁猜测、估算、反推或编造任何绝对金额或持仓份额。\n"
        "2. 所有配置诊断、调仓再平衡、预算控制与储蓄建议，一律使用百分比（%）或比例表述。\n"
        "3. "
        "若用户要求查看某笔历史金额或发起记账/修改/删除资金操作，请如实说明纯比例模式下已锁定"
        "只读分析，建议临时关闭「仅传比例」开关或使用本地模型。\n"
        "[/PRIVACY_MODE]";

    char   runtime_ctx_buf[5632] = {0};
    size_t rctx_off = 0;
    if (user_mem_buf[0]) {
        int w = snprintf(runtime_ctx_buf + rctx_off,
                         sizeof(runtime_ctx_buf) - rctx_off,
                         "%s",
                         user_mem_buf);
        if (w > 0) {
            rctx_off += (size_t)w;
        }
    }
    if (page_ctx_buf[0] && rctx_off + 2 < sizeof(runtime_ctx_buf)) {
        int w = snprintf(runtime_ctx_buf + rctx_off,
                         sizeof(runtime_ctx_buf) - rctx_off,
                         "%s%s",
                         rctx_off > 0 ? "\n\n" : "",
                         page_ctx_buf);
        if (w > 0) {
            rctx_off += (size_t)w;
        }
    }
    if (effective_mode == AI_PRIVACY_RATIO_ONLY && rctx_off + 2 < sizeof(runtime_ctx_buf)) {
        snprintf(runtime_ctx_buf + rctx_off,
                 sizeof(runtime_ctx_buf) - rctx_off,
                 "%s%s",
                 rctx_off > 0 ? "\n\n" : "",
                 kRatioOnlyPromptBlock);
    }

    /* 构建受控记忆窗口 messages */
    csilk_json_free(rctx.messages);
    /* 异步摘要的落库统一在主线程：先持久化上一轮 worker 暂存的结果，再读取注入 */
    ai_summary_flush_pending(pool, sid);
    char* summary = mf_ai_summary_get(pool, sid);
    rctx.messages = ai_memory_build_messages_with_context(
        cfg->system_prompt,
        history,
        regenerate ? NULL : content,
        ctx_size,
        summary,
        runtime_ctx_buf[0] ? runtime_ctx_buf : NULL);
    free(summary);

    /* 初始化 Trace */
    ai_trace_t trace;
    ai_trace_init(&trace, user_id, sid);
    ai_trace_set_provider(&trace, prov->id, model_buf);
    ai_trace_set_params(&trace, req_temperature, req_max_tokens, req_top_p);
    ai_trace_set_system_prompt(&trace, cfg->system_prompt);

    csilk_json_t* input_arr = csilk_json_array();
    csilk_json_t* sys_msg = csilk_json_object();
    csilk_json_add_string(sys_msg, "role", "system");
    csilk_json_add_string(sys_msg, "content", cfg->system_prompt);
    csilk_json_array_append(input_arr, sys_msg);
    if (runtime_ctx_buf[0]) {
        csilk_json_t* ctx_trace_msg = csilk_json_object();
        csilk_json_add_string(ctx_trace_msg, "role", "system");
        csilk_json_add_string(ctx_trace_msg, "content", runtime_ctx_buf);
        csilk_json_array_append(input_arr, ctx_trace_msg);
    }
    int hsz = history ? (int)csilk_json_array_size(history) : 0;
    for (int i = 0; i < hsz; i++) {
        csilk_json_t* m = csilk_json_array_get(history, i);
        csilk_json_t* im = csilk_json_object();
        csilk_json_add_string(
            im, "role", csilk_json_get_string(m, "role") ? csilk_json_get_string(m, "role") : "");
        csilk_json_add_string(
            im,
            "content",
            csilk_json_get_string(m, "content") ? csilk_json_get_string(m, "content") : "");
        csilk_json_array_append(input_arr, im);
    }
    if (!regenerate) {
        csilk_json_t* usr_msg = csilk_json_object();
        csilk_json_add_string(usr_msg, "role", "user");
        csilk_json_add_string(usr_msg, "content", content);
        csilk_json_array_append(input_arr, usr_msg);
    }
    ai_trace_serialize_messages(&trace, input_arr);
    csilk_json_free(input_arr);

    rctx.trace = &trace;
    rctx.cancel_token = &client_gone;

    /* SSE init: establish event-stream connection immediately so proxies never time out,
       preserving CORS and security headers via common/sse. */
    mf_sse_init(c);

    /* 回传已落库的用户消息真实 ID（编辑重发据此截断服务端历史） */
    if (user_msg_id > 0) {
        char payload[96];
        snprintf(payload, sizeof(payload), "{\"id\":\"%lld\"}", (long long)user_msg_id);
        if (mf_sse_send(c, "user_message_id", payload) < 0) {
            client_gone = true;
        }
    }

    csilk_arena_t* arena = csilk_arena_new(16384);
    sse_bridge_t   sse_bridge = {
        .ctx = c,
        .last_send_time = {0},
        .sse_initialized = 1,
        .trace = &trace,
        .arena = arena,
        .cancel_token = &client_gone,
    };
    clock_gettime(CLOCK_MONOTONIC, &sse_bridge.last_send_time);

    ai_runtime_callbacks_t cbs = {
        .on_text_chunk = sse_bridge_text_chunk,
        .on_thinking_chunk = sse_bridge_thinking_chunk,
        .on_tool_call = sse_bridge_tool_call,
        .on_tool_result = sse_bridge_tool_result,
        .on_error = sse_bridge_error,
        .on_done = sse_bridge_done,
        .on_message_persisted = sse_bridge_message_persisted,
    };

    /* 委托 AI Runtime 执行 Agent 循环 */
    ai_runtime_execute_stream(pool, &rctx, &cbs, &sse_bridge);

    /* 结束 chunked SSE 流：写 "0\r\n\r\n" 并按 Connection: close 安全收尾 */
    mf_sse_end(c);
    if (arena) {
        csilk_arena_free(arena);
    }
    ai_trace_free(&trace);
    ai_runtime_context_free(&rctx);
    if (history) {
        csilk_json_free(history);
    }
    csilk_json_free(body);
    ai_config_release(cfg);
}

int
ai_service_stream_report(csilk_ctx_t* c,
                         int64_t      user_id,
                         int64_t      session_id,
                         const char*  workflow_title,
                         const char*  structured_data_json,
                         const char*  user_prompt)
{
    return ai_service_stream_report_ex(
        c, user_id, session_id, workflow_title, structured_data_json, user_prompt, NULL);
}

int
ai_service_stream_report_ex(csilk_ctx_t* c,
                            int64_t      user_id,
                            int64_t      session_id,
                            const char*  workflow_title,
                            const char*  structured_data_json,
                            const char*  user_prompt,
                            const char*  req_privacy_mode)
{
    ai_config_t* cfg = ai_config_acquire();
    if (!cfg || !cfg->default_provider[0] || !cfg->default_model[0]) {
        ai_config_release(cfg);
        return 0;
    }
    ai_provider_t* prov = ai_config_find_provider(cfg, cfg->default_provider);
    if (!prov || (!prov->api_key[0] && strcmp(prov->id, "ollama") != 0)) {
        ai_config_release(cfg);
        return 0;
    }

    ai_privacy_mode_t effective_mode = ai_privacy_mode_effective(
        ai_privacy_mode_from_env(),
        ai_privacy_mode_parse(cfg->privacy_mode),
        ai_privacy_mode_parse(req_privacy_mode));

    const char* sys_prompt =
        (effective_mode == AI_PRIVACY_RATIO_ONLY)
            ? "你是一名资深全栈私人财务顾问与资产配置专家。你正在执行自动化财务工作流（纯比例隐私模式："
              "RATIO_ONLY）。\n"
              "【纯比例脱敏与防编造铁律（最高优先级）】\n"
              "1. 当前系统已剥离全部真实绝对金额与持仓份额，JSON 上下文中仅包含占比（weight_pct "
              "/ share_pct）、比率与进度百分比。\n"
              "2. 严禁猜测、反推或编造任何绝对金额或份额；所有分析、表格与 Mermaid "
              "图表必须仅使用百分比（%）。\n"
              "3. 若某项数据为空数组或暂无记录，如实说明「当前暂无相关数据」，严禁杜撰示例数据。\n"
              "4. 使用规范清晰的 Markdown 输出诊断复盘与 3 条按比例表述的优化建议（本模式下勿输出"
              "写账单 action 卡片）。"
            : "你是一名资深全栈私人财务顾问与资产配置专家。你正在执行自动化财务工作流。\n"
              "【真实性与防编造铁律（最高优先级）】\n"
              "1. "
              "严格基于真实数据：报告中的所有数字、金额、资产名称、分类名称、日期、比例、负债与"
              "交易明细，必须 100% 严格来源于系统提供的真实 JSON 上下文。\n"
              "2. 绝对严禁编造或假设：严禁凭空捏造、杜撰或虚构任何未在数据中出现的项目、数字或"
              "假数据。\n"
              "3. 数据缺失/为0处理：若某项数据在 JSON 中为 0、空数组 [] "
              "或暂无记录，必须如实向用户陈述「当前暂无相关数据」或显示为 "
              "0，并给出如何开始记账/完善资产的实操建议，严禁自行编造示例数据！\n"
              "4. Mermaid 图表规范：Mermaid 图表（如饼图、柱状图）中的标签与数值必须与真实 "
              "JSON 完全对应。若分类为空或数据为 "
              "0，严禁生成假数据图表，应直接以文字提示说明。\n"
              "5. 输出要求：使用规范优雅的 Markdown 格式，结构清晰、重点突出；在报告末尾提供 3 "
              "条切实可行的优化建议，如需记账或调仓可输出合法 ```action { ... } ``` 操作卡片。";

    char now_str[64];
    {
        time_t    now = time(NULL);
        struct tm tm_buf;
        localtime_r(&now, &tm_buf);
        snprintf(now_str,
                 sizeof(now_str),
                 "%04d-%02d-%02d %02d:%02d:%02d",
                 tm_buf.tm_year + 1900,
                 tm_buf.tm_mon + 1,
                 tm_buf.tm_mday,
                 tm_buf.tm_hour,
                 tm_buf.tm_min,
                 tm_buf.tm_sec);
    }
    char  llm_prompt[16384];
    char* masked_ctx =
        ai_mask_workflow_context_ex(workflow_title, structured_data_json, effective_mode);
    const char* ctx_json =
        masked_ctx ? masked_ctx : (structured_data_json ? structured_data_json : "{}");
    snprintf(llm_prompt,
             sizeof(llm_prompt),
             "【当前工作流】：%s\n"
             "【隐私脱敏模式】：%s\n"
             "【当前真实时间】：%s（服务器本地真实时间）\n\n"
             "【系统从数据库提取的用户财务上下文 JSON】：\n"
             "%s\n\n"
             "【指令与防幻觉要求】：\n"
             "请基于上述经服务端脱敏策略过滤的真实财务结构数据与当前时间，直接生成专业结构化的"
             "财务诊断复盘报告与优化建议。"
             "所有引用的指标、比例与分类必须完全忠实于上下文数据，严禁编造任何未提供的绝对金额"
             "或模拟数字；如数据为空请如实说明。",
             workflow_title ? workflow_title : "智能财务工作流",
             ai_privacy_mode_to_string(effective_mode),
             now_str,
             ctx_json);
    free(masked_ctx);

    ai_trace_t trace;
    ai_trace_init(&trace, user_id, session_id);
    ai_trace_set_provider(&trace, prov->id, cfg->default_model);
    ai_trace_set_system_prompt(&trace, sys_prompt);

    csilk_json_t* input_arr = csilk_json_array();
    csilk_json_t* sys_msg = csilk_json_object();
    csilk_json_add_string(sys_msg, "role", "system");
    csilk_json_add_string(sys_msg, "content", sys_prompt);
    csilk_json_array_append(input_arr, sys_msg);
    csilk_json_t* usr_msg = csilk_json_object();
    csilk_json_add_string(usr_msg, "role", "user");
    csilk_json_add_string(usr_msg, "content", llm_prompt);
    csilk_json_array_append(input_arr, usr_msg);
    ai_trace_serialize_messages(&trace, input_arr);
    csilk_json_free(input_arr);

    /* 工作流用户提示落库（与 chat 路径对齐）：刷新后会话历史完整可还原。
       优先使用调用方传入的用户展示提示（真实发起指令） */
    csilk_db_pool_t* pool = db_get_pool();
    int64_t          ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id <= 0) {
        ledger_id = ledger_get_default(pool, user_id);
    }
    if (pool && session_id > 0 && user_prompt && user_prompt[0]) {
        int64_t umid = mf_ai_message_insert(
            pool, session_id, "user", user_prompt, "workflow-report", NULL, NULL);
        if (umid > 0) {
            char mid_buf[48];
            snprintf(mid_buf, sizeof(mid_buf), "{\"id\":\"%lld\"}", (long long)umid);
            mf_sse_send(c, "user_message_id", mid_buf);
        }
    }

    /* 客户端断开协作取消标志：SSE 写失败即置位，Runtime 停止后续轮次 */
    volatile bool client_gone = false;

    csilk_arena_t* arena = csilk_arena_new(16384);
    sse_bridge_t   sse_bridge = {
        .ctx = c,
        .last_send_time = {0},
        .sse_initialized = 1,
        .trace = &trace,
        .arena = arena,
        .cancel_token = &client_gone,
    };
    clock_gettime(CLOCK_MONOTONIC, &sse_bridge.last_send_time);

    ai_runtime_callbacks_t cbs = {
        .on_text_chunk = sse_bridge_text_chunk,
        .on_thinking_chunk = sse_bridge_thinking_chunk,
        .on_tool_call = sse_bridge_tool_call,
        .on_tool_result = sse_bridge_tool_result,
        .on_error = sse_bridge_error,
        .on_done = sse_bridge_done,
    };

    ai_runtime_context_t rctx;
    ai_runtime_context_init(&rctx);
    rctx.user_id = user_id;
    rctx.session_id = session_id;
    if (ledger_id > 0) {
        csilk_json_add_int(rctx.metadata, "ledger_id", ledger_id);
    }
    csilk_json_add_string(
        rctx.metadata, "privacy_mode", ai_privacy_mode_to_string(effective_mode));
    snprintf(rctx.provider_id, sizeof(rctx.provider_id), "%s", prov->id);
    snprintf(rctx.model_name, sizeof(rctx.model_name), "%s", cfg->default_model);
    if (rctx.model_name[0] && (strstr(rctx.model_name, "agnes") || strstr(rctx.model_name, "r1") ||
                               strstr(rctx.model_name, "reasoner"))) {
        rctx.has_enable_thinking = true;
        rctx.enable_thinking = true;
    }
    csilk_json_free(rctx.messages);
    rctx.messages = ai_memory_build_messages(sys_prompt, NULL, llm_prompt, 1, NULL);
    rctx.trace = &trace;
    rctx.cancel_token = &client_gone;

    ai_runtime_status_t status = ai_runtime_execute_stream(db_get_pool(), &rctx, &cbs, &sse_bridge);
    if (arena) {
        csilk_arena_free(arena);
    }
    ai_config_release(cfg);
    ai_trace_free(&trace);
    ai_runtime_context_free(&rctx);

    return (status.code == AI_RUNTIME_ERR_OK) ? 1 : 0;
}
