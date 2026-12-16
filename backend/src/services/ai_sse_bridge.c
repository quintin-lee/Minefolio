#include "services/ai_service_internal.h"
#include "services/ai/memory/user_memory.h"
#include "services/ai/model/provider.h"
#include "common/http_safety.h"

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

void
mf_ai_sse_bridge_text_chunk(const char* delta, void* udata)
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

void
mf_ai_sse_bridge_thinking_chunk(const char* delta, void* udata)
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

void
mf_ai_sse_bridge_tool_call(const char* id, const char* name, const char* args_json, void* udata)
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

void
mf_ai_sse_bridge_tool_result(const char* id, const char* name, const char* result_json, void* udata)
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

void
mf_ai_sse_bridge_error(const ai_runtime_status_t* status, void* udata)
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

void
mf_ai_sse_bridge_done(const ai_runtime_stats_t* stats, void* udata)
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
void
mf_ai_sse_bridge_message_persisted(const char* role, int64_t message_id, void* udata)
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

static csilk_json_t*
ai_sse_strip_scratch_arrays(const csilk_json_t* val, int depth)
{
    if (!val) {
        return NULL;
    }
    if (depth > 4 || !csilk_json_is_object(val)) {
        return csilk_json_copy(val);
    }
    csilk_json_t* out = csilk_json_object();
    if (!out) {
        return NULL;
    }
    size_t n = csilk_json_object_size(val);
    for (size_t i = 0; i < n; i++) {
        const char*   k = csilk_json_object_key(val, i);
        csilk_json_t* child = csilk_json_object_val(val, i);
        if (!k || !child) {
            continue;
        }
        if (csilk_json_is_array(child) &&
            (strcmp(k, "recent") == 0 || strcmp(k, "tx_recent") == 0 ||
             strcmp(k, "grouped") == 0)) {
            continue;
        }
        csilk_json_add_object(out, k, ai_sse_strip_scratch_arrays(child, depth + 1));
    }
    return out;
}

static char*
ai_sse_compact_workflow_json(const char* raw_json)
{
    if (!raw_json || !raw_json[0]) {
        return NULL;
    }
    csilk_json_t* parsed = csilk_json_parse(raw_json);
    if (!parsed) {
        return NULL;
    }
    if (!csilk_json_is_object(parsed)) {
        csilk_json_free(parsed);
        return NULL;
    }
    csilk_json_t* stripped = ai_sse_strip_scratch_arrays(parsed, 0);
    csilk_json_free(parsed);
    if (!stripped) {
        return NULL;
    }
    char* compact = csilk_json_serialize(stripped, NULL);
    csilk_json_free(stripped);
    return compact;
}

static size_t
ai_sse_utf8_clamp_len(const char* s, size_t max_bytes)
{
    if (!s) {
        return 0;
    }
    size_t len = strlen(s);
    if (len <= max_bytes) {
        return len;
    }
    size_t cut = max_bytes;
    while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) {
        cut--;
    }
    if (cut < max_bytes && ((unsigned char)s[cut] & 0x80) != 0) {
        unsigned char lead = (unsigned char)s[cut];
        size_t        seq = 1;
        if ((lead & 0xE0) == 0xC0) {
            seq = 2;
        } else if ((lead & 0xF0) == 0xE0) {
            seq = 3;
        } else if ((lead & 0xF8) == 0xF0) {
            seq = 4;
        }
        if (cut + seq > max_bytes) {
            return cut;
        }
    }
    return cut;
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
        c, user_id, session_id, workflow_title, structured_data_json, user_prompt, NULL, NULL);
}

int
ai_service_stream_report_ex(csilk_ctx_t*   c,
                            int64_t        user_id,
                            int64_t        session_id,
                            const char*    workflow_title,
                            const char*    structured_data_json,
                            const char*    user_prompt,
                            const char*    req_privacy_mode,
                            volatile bool* cancel_token)
{
    ai_config_t* cfg = ai_config_acquire();
    if (!cfg || !cfg->default_provider[0] || !cfg->default_model[0]) {
        ai_config_release(cfg);
        return 0; /* 未配置 → 调用方可回退模板报告 */
    }
    ai_provider_t* prov = ai_config_find_provider(cfg, cfg->default_provider);
    char           key_chk[512] = {0};
    bool           has_key =
        (prov && ai_provider_resolve_api_key(prov, key_chk, sizeof(key_chk)) == 0);
    explicit_bzero(key_chk, sizeof(key_chk));
    const char* dname = prov ? ai_provider_resolve_driver(prov) : "";
    if (!prov || (!has_key && strcmp(dname, "ollama") != 0)) {
        ai_config_release(cfg);
        return 0; /* 未配置可回退 → 调用方可回退模板报告 */
    }
    if (prov->base_url[0]) {
        char url_buf[512];
        snprintf(url_buf, sizeof(url_buf), "%s", prov->base_url);
        if (mf_http_validate_and_resolve_url(
                url_buf, sizeof(url_buf), ai_provider_allow_local(dname), false, NULL, 0) != 0) {
            ai_config_release(cfg);
            return 0;
        }
    }

    ai_privacy_mode_t effective_mode =
        ai_privacy_mode_effective(ai_privacy_mode_from_env(),
                                  ai_privacy_mode_parse(cfg->privacy_mode),
                                  ai_privacy_mode_parse(req_privacy_mode));

    const char* sys_prompt =
        (effective_mode == AI_PRIVACY_RATIO_ONLY)
            ? "你是一名资深全栈私人财务顾问与资产配置专家。你正在执行自动化财务工作流（纯比例隐私模"
              "式："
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
    char* compact_ctx = ai_sse_compact_workflow_json(structured_data_json);
    const char* ctx_in = compact_ctx ? compact_ctx : structured_data_json;
    char*       masked_ctx = ai_mask_workflow_context_ex(workflow_title, ctx_in, effective_mode);
    free(compact_ctx);
    if (structured_data_json && structured_data_json[0] && !masked_ctx) {
        ai_config_release(cfg);
        return 0;
    }
    const char* ctx_json = masked_ctx ? masked_ctx : "{}";
    size_t      ctx_clamp_len = ai_sse_utf8_clamp_len(ctx_json, 65536);
    size_t      prompt_cap = ctx_clamp_len + 1024;
    char*       llm_prompt = (char*)malloc(prompt_cap);
    if (!llm_prompt) {
        free(masked_ctx);
        ai_config_release(cfg);
        return 0;
    }
    snprintf(llm_prompt,
             prompt_cap,
             "【当前工作流】：%s\n"
             "【隐私脱敏模式】：%s\n"
             "【当前真实时间】：%s（服务器本地真实时间）\n\n"
             "【系统从数据库提取的用户财务上下文 JSON】：\n"
             "%.*s\n\n"
             "【指令与防幻觉要求】：\n"
             "请基于上述经服务端脱敏策略过滤的真实财务结构数据与当前时间，直接生成专业结构化的"
             "财务诊断复盘报告与优化建议。"
             "所有引用的指标、比例与分类必须完全忠实于上下文数据，严禁编造任何未提供的绝对金额"
             "或模拟数字；如数据为空请如实说明。",
             workflow_title ? workflow_title : "智能财务工作流",
             ai_privacy_mode_to_string(effective_mode),
             now_str,
             (int)ctx_clamp_len,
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
    int64_t          ledger_id = 0;
    if (structured_data_json && structured_data_json[0]) {
        csilk_json_t* sdoc = csilk_json_parse(structured_data_json);
        if (sdoc) {
            ledger_id = db_get_int(sdoc, "ledger_id");
            csilk_json_free(sdoc);
        }
    }
    if (ledger_id <= 0 && pool) {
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
    /* 调用方取消 token（ctx->cancel_token）与内部 SSE 写失败标志合并：
     * 任一置位即视为取消，杜绝报错/取消后叠加二次模板报告并双写 DB */
    sse_bridge_t sse_bridge = {
          .ctx = c,
          .last_send_time = {0},
          .sse_initialized = 1,
          .trace = &trace,
          .arena = arena,
          .cancel_token = &client_gone,
    };
    clock_gettime(CLOCK_MONOTONIC, &sse_bridge.last_send_time);

    /* 若调用方传入 cancel_token，立即同步初始状态；
     * Runtime 通过 rctx.cancel_token 检查（与 SSE 写失败合并判断） */
    if (cancel_token && *cancel_token) {
        client_gone = true;
    }

    ai_runtime_callbacks_t cbs = {
        .on_text_chunk = mf_ai_sse_bridge_text_chunk,
        .on_thinking_chunk = mf_ai_sse_bridge_thinking_chunk,
        .on_tool_call = mf_ai_sse_bridge_tool_call,
        .on_tool_result = mf_ai_sse_bridge_tool_result,
        .on_error = mf_ai_sse_bridge_error,
        .on_done = mf_ai_sse_bridge_done,
        .on_message_persisted = mf_ai_sse_bridge_message_persisted,
    };

    ai_runtime_context_t rctx;
    ai_runtime_context_init(&rctx);
    rctx.user_id = user_id;
    rctx.session_id = session_id;
    if (ledger_id > 0) {
        csilk_json_add_int(rctx.metadata, "ledger_id", ledger_id);
    }
    csilk_json_add_string(rctx.metadata, "privacy_mode", ai_privacy_mode_to_string(effective_mode));
    snprintf(rctx.provider_id, sizeof(rctx.provider_id), "%s", prov->id);
    snprintf(rctx.model_name, sizeof(rctx.model_name), "%s", cfg->default_model);
    if (rctx.model_name[0] && (strstr(rctx.model_name, "agnes") || strstr(rctx.model_name, "r1") ||
                               strstr(rctx.model_name, "reasoner"))) {
        rctx.has_enable_thinking = true;
        rctx.enable_thinking = true;
    }
    char          wf_mem_buf[3072] = {0};
    csilk_json_t* wf_mem_refs = NULL;
    if (pool && user_id > 0) {
        ai_user_memory_retrieve_prompt(pool,
                                       user_id,
                                       ledger_id,
                                       workflow_title,
                                       "workflow_report",
                                       effective_mode,
                                       8,
                                       wf_mem_buf,
                                       sizeof(wf_mem_buf),
                                       &wf_mem_refs);
    }
    if (wf_mem_refs) {
        if (csilk_json_array_size(wf_mem_refs) > 0) {
            size_t rlen = 0;
            char*  rstr = csilk_json_serialize(wf_mem_refs, &rlen);
            if (rstr) {
                csilk_json_add_string(rctx.metadata, "_memory_refs_json", rstr);
                free(rstr);
            }
            if (!client_gone) {
                csilk_json_t* mem_ev = csilk_json_object();
                csilk_json_add_array(mem_ev, "items", wf_mem_refs);
                size_t mlen = 0;
                char*  mstr = csilk_json_serialize(mem_ev, &mlen);
                csilk_json_free(mem_ev);
                if (mstr) {
                    if (mf_sse_send(c, "memory_context", mstr) < 0) {
                        client_gone = true;
                    }
                    free(mstr);
                }
            } else {
                csilk_json_free(wf_mem_refs);
            }
        } else {
            csilk_json_free(wf_mem_refs);
        }
        wf_mem_refs = NULL;
    }
    csilk_json_free(rctx.messages);
    rctx.messages = ai_memory_build_messages_with_context(
        sys_prompt, NULL, llm_prompt, 1, NULL, wf_mem_buf[0] ? wf_mem_buf : NULL);
    free(llm_prompt);
    rctx.trace = &trace;
    rctx.cancel_token = &client_gone;

    ai_runtime_status_t status = ai_runtime_execute_stream(db_get_pool(), &rctx, &cbs, &sse_bridge);
    if (arena) {
        csilk_arena_free(arena);
    }
    ai_config_release(cfg);
    ai_trace_free(&trace);
    ai_runtime_context_free(&rctx);

    /*
     * 已开流后的契约：
     *  - 成功：返回 1，调用方跳过模板回退（模型已自行落库）
     *  - 失败 / 取消：返回 -1，调用方不得再叠加二次模板报告或 DB 双写
     * 调用方仅当收到 0 时才应执行模板报告回退。
     */
    return (status.code == AI_RUNTIME_ERR_OK) ? 1 : -1;
}

bool
mf_ai_history_tail_matches_user(const csilk_json_t* history, const char* content)
{
    if (!history || !content || !csilk_json_is_array(history)) {
        return false;
    }
    size_t sz = csilk_json_array_size(history);
    if (sz == 0) {
        return false;
    }
    const csilk_json_t* last = csilk_json_array_get(history, sz - 1);
    const char*         role = csilk_json_get_string(last, "role");
    const char*         msg = csilk_json_get_string(last, "content");
    return role && strcmp(role, "user") == 0 && msg && strcmp(msg, content) == 0;
}

void
mf_ai_trace_populate_input_messages(ai_trace_t*         trace,
                                    const char*         system_prompt,
                                    const char*         runtime_ctx_buf,
                                    const csilk_json_t* history,
                                    const char*         append_user_content)
{
    if (!trace) {
        return;
    }
    csilk_json_t* input_arr = csilk_json_array();
    csilk_json_t* sys_msg = csilk_json_object();
    csilk_json_add_string(sys_msg, "role", "system");
    csilk_json_add_string(sys_msg, "content", system_prompt ? system_prompt : "");
    csilk_json_array_append(input_arr, sys_msg);
    if (runtime_ctx_buf && runtime_ctx_buf[0]) {
        csilk_json_t* ctx_trace_msg = csilk_json_object();
        csilk_json_add_string(ctx_trace_msg, "role", "system");
        csilk_json_add_string(ctx_trace_msg, "content", runtime_ctx_buf);
        csilk_json_array_append(input_arr, ctx_trace_msg);
    }
    int hsz = history ? (int)csilk_json_array_size(history) : 0;
    for (int i = 0; i < hsz; i++) {
        const csilk_json_t* m = csilk_json_array_get(history, i);
        csilk_json_t*       im = csilk_json_object();
        csilk_json_add_string(
            im, "role", csilk_json_get_string(m, "role") ? csilk_json_get_string(m, "role") : "");
        csilk_json_add_string(im,
                              "content",
                              csilk_json_get_string(m, "content") ? csilk_json_get_string(m, "content")
                                                                  : "");
        csilk_json_array_append(input_arr, im);
    }
    if (append_user_content && append_user_content[0]) {
        csilk_json_t* usr_msg = csilk_json_object();
        csilk_json_add_string(usr_msg, "role", "user");
        csilk_json_add_string(usr_msg, "content", append_user_content);
        csilk_json_array_append(input_arr, usr_msg);
    }
    ai_trace_serialize_messages(trace, input_arr);
    csilk_json_free(input_arr);
}
