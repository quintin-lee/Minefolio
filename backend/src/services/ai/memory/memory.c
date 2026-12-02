#include "services/ai/memory/memory.h"
#include <string.h>

int
ai_memory_estimate_tokens(const char* text)
{
    if (!text || !text[0]) {
        return 0;
    }
    size_t ascii_cnt = 0;
    size_t mb_chars = 0;
    for (size_t i = 0; text[i] != '\0'; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x80) {
            ascii_cnt++;
        } else if (c >= 0xC0) {
            mb_chars++;
        }
    }
    size_t est = (ascii_cnt + 3) / 4 + mb_chars;
    return est > 0 ? (int)est : 1;
}

csilk_json_t*
ai_memory_build_messages_budgeted(const char*         system_prompt,
                                  const csilk_json_t* history_messages,
                                  const char*         user_prompt,
                                  int                 max_history,
                                  int                 max_tokens,
                                  const char*         summary_text,
                                  const char*         runtime_context)
{
    csilk_json_t* messages = csilk_json_array();
    int           fixed_tokens = 0;

    /* 1. System message */
    const char*   sys = (system_prompt && system_prompt[0])
                            ? system_prompt
                            : "你是一个专业的个人财务与财富管理AI助手。";
    csilk_json_t* sys_msg = csilk_json_object();
    csilk_json_add_string(sys_msg, "role", "system");
    csilk_json_add_string(sys_msg, "content", sys);
    csilk_json_array_append(messages, sys_msg);
    fixed_tokens += ai_memory_estimate_tokens(sys) + 4;

    /* 2. 非持久化运行时上下文（如当前前端界面定位），仅作用于本轮推理 */
    if (runtime_context && runtime_context[0]) {
        csilk_json_t* ctx_msg = csilk_json_object();
        csilk_json_add_string(ctx_msg, "role", "system");
        csilk_json_add_string(ctx_msg, "content", runtime_context);
        csilk_json_array_append(messages, ctx_msg);
        fixed_tokens += ai_memory_estimate_tokens(runtime_context) + 4;
    }

    /* 3. 历史摘要 system 消息（滑动窗口之前注入） */
    if (summary_text && summary_text[0]) {
        char safe_summary[3840];
        size_t slen = strlen(summary_text);
        if (slen >= sizeof(safe_summary)) {
            slen = sizeof(safe_summary) - 1;
            size_t i = slen;
            while (i > 0 && ((unsigned char)summary_text[i - 1] & 0xC0) == 0x80) {
                i--;
            }
            if (i < slen && i > 0) {
                unsigned char lead = (unsigned char)summary_text[i - 1];
                size_t        expected = ((lead & 0xE0) == 0xC0)
                                             ? 2
                                             : (((lead & 0xF0) == 0xE0) ? 3 : (((lead & 0xF8) == 0xF0) ? 4 : 1));
                if (slen - (i - 1) < expected) {
                    slen = i - 1;
                }
            } else if (i == slen && (unsigned char)summary_text[slen - 1] >= 0xC0) {
                slen--;
            }
        }
        memcpy(safe_summary, summary_text, slen);
        safe_summary[slen] = '\0';

        char          combined[4096];
        csilk_json_t* sum_msg = csilk_json_object();
        snprintf(combined,
                 sizeof(combined),
                 "[历史对话摘要]\n%s\n[摘要结束]\n请结合以上摘要与后续对话上下文回答。",
                 safe_summary);
        csilk_json_add_string(sum_msg, "role", "system");
        csilk_json_add_string(sum_msg, "content", combined);
        csilk_json_array_append(messages, sum_msg);
        fixed_tokens += ai_memory_estimate_tokens(combined) + 4;
    }

    if (user_prompt && user_prompt[0]) {
        fixed_tokens += ai_memory_estimate_tokens(user_prompt) + 4;
    }

    /* 4. Sliding window + optional backward token-budget pruning */
    int win_size = max_history > 0 ? max_history : 20;
    if (history_messages && csilk_json_is_array(history_messages)) {
        size_t total = csilk_json_array_size(history_messages);
        size_t min_start = total > (size_t)win_size ? total - (size_t)win_size : 0;
        size_t start = min_start;

        if (max_tokens > 0 && total > min_start) {
            int budget = max_tokens - fixed_tokens;
            if (budget < 0) {
                budget = 0;
            }
            start = total;
            for (size_t i = total; i > min_start;) {
                i--;
                csilk_json_t* item = csilk_json_array_get(history_messages, i);
                const char*   content = item ? csilk_json_get_string(item, "content") : NULL;
                int           msg_tok = ai_memory_estimate_tokens(content) + 4;
                if (msg_tok <= budget) {
                    budget -= msg_tok;
                    start = i;
                } else {
                    break;
                }
            }
        }

        for (size_t i = start; i < total; i++) {
            csilk_json_t* item = csilk_json_array_get(history_messages, i);
            if (item) {
                csilk_json_t* m = csilk_json_object();
                const char*   role = csilk_json_get_string(item, "role");
                const char*   content = csilk_json_get_string(item, "content");
                csilk_json_add_string(m, "role", role ? role : "user");
                csilk_json_add_string(m, "content", content ? content : "");
                csilk_json_array_append(messages, m);
            }
        }
    }

    /* 5. Latest User Prompt */
    if (user_prompt && user_prompt[0]) {
        csilk_json_t* u_msg = csilk_json_object();
        csilk_json_add_string(u_msg, "role", "user");
        csilk_json_add_string(u_msg, "content", user_prompt);
        csilk_json_array_append(messages, u_msg);
    }

    return messages;
}

csilk_json_t*
ai_memory_build_messages_with_context(const char*         system_prompt,
                                      const csilk_json_t* history_messages,
                                      const char*         user_prompt,
                                      int                 max_history,
                                      const char*         summary_text,
                                      const char*         runtime_context)
{
    return ai_memory_build_messages_budgeted(
        system_prompt, history_messages, user_prompt, max_history, 0, summary_text, runtime_context);
}

csilk_json_t*
ai_memory_build_messages(const char*         system_prompt,
                         const csilk_json_t* history_messages,
                         const char*         user_prompt,
                         int                 max_history,
                         const char*         summary_text)
{
    return ai_memory_build_messages_with_context(
        system_prompt, history_messages, user_prompt, max_history, summary_text, NULL);
}
