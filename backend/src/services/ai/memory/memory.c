#include "services/ai/memory/memory.h"
#include <string.h>

csilk_json_t*
ai_memory_build_messages_with_context(const char*         system_prompt,
                                      const csilk_json_t* history_messages,
                                      const char*         user_prompt,
                                      int                 max_history,
                                      const char*         summary_text,
                                      const char*         runtime_context)
{
    csilk_json_t* messages = csilk_json_array();

    /* 1. System message */
    const char*   sys = (system_prompt && system_prompt[0])
                            ? system_prompt
                            : "你是一个专业的个人财务与财富管理AI助手。";
    csilk_json_t* sys_msg = csilk_json_object();
    csilk_json_add_string(sys_msg, "role", "system");
    csilk_json_add_string(sys_msg, "content", sys);
    csilk_json_array_append(messages, sys_msg);

    /* 2. 非持久化运行时上下文（如当前前端界面定位），仅作用于本轮推理 */
    if (runtime_context && runtime_context[0]) {
        csilk_json_t* ctx_msg = csilk_json_object();
        csilk_json_add_string(ctx_msg, "role", "system");
        csilk_json_add_string(ctx_msg, "content", runtime_context);
        csilk_json_array_append(messages, ctx_msg);
    }

    /* 3. 历史摘要 system 消息（滑动窗口之前注入） */
    if (summary_text && summary_text[0]) {
        char          combined[4096];
        csilk_json_t* sum_msg = csilk_json_object();
        snprintf(combined,
                 sizeof(combined),
                 "[历史对话摘要]\n%s\n[摘要结束]\n请结合以上摘要与后续对话上下文回答。",
                 summary_text);
        csilk_json_add_string(sum_msg, "role", "system");
        csilk_json_add_string(sum_msg, "content", combined);
        csilk_json_array_append(messages, sum_msg);
    }

    /* 4. Sliding window of history messages */
    int win_size = max_history > 0 ? max_history : 20;
    if (history_messages && csilk_json_is_array(history_messages)) {
        size_t total = csilk_json_array_size(history_messages);
        size_t start = total > (size_t)win_size ? total - (size_t)win_size : 0;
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
ai_memory_build_messages(const char*         system_prompt,
                         const csilk_json_t* history_messages,
                         const char*         user_prompt,
                         int                 max_history,
                         const char*         summary_text)
{
    return ai_memory_build_messages_with_context(
        system_prompt, history_messages, user_prompt, max_history, summary_text, NULL);
}
