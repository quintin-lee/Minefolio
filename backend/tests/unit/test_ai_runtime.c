#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdbool.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
#include "services/ai/runtime/error.h"
#include "services/ai/runtime/loop_internal.h"
#include "application/ai/config_provider.h"
#include "config/secret.h"

static void test_runtime_error_taxonomy(void) {
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_OK), "OK") == 0);
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_MODEL), "MODEL_ERROR") == 0);
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_TOOL), "TOOL_ERROR") == 0);
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_POLICY), "POLICY_ERROR") == 0);
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_TIMEOUT), "TIMEOUT") == 0);
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_CONTEXT_OVERFLOW), "CONTEXT_OVERFLOW") == 0);
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_VALIDATION), "VALIDATION_ERROR") == 0);
    assert(strcmp(ai_runtime_error_name(AI_RUNTIME_ERR_CANCELLED), "CANCELLED") == 0);

    ai_runtime_status_t st = {0};
    ai_runtime_status_set(&st, AI_RUNTIME_ERR_POLICY, "Permission denied for tool", "asset_delete requires ADMIN");
    assert(st.code == AI_RUNTIME_ERR_POLICY);
    assert(strcmp(st.message, "Permission denied for tool") == 0);
    assert(strcmp(st.detail, "asset_delete requires ADMIN") == 0);

    printf("PASS: test_runtime_error_taxonomy\n");
}

#include "services/ai/runtime/limits.h"

static void test_runtime_limits_and_budgets(void) {
    ai_runtime_limits_t limits = {
        .max_iterations = 5,
        .timeout_ms = 1000,
        .token_budget = 2000,
        .tool_budget = 3,
        .cost_budget = 0.05,
    };
    ai_runtime_stats_t stats = {0};
    ai_runtime_status_t status = {0};
    volatile bool cancel_flag = false;

    /* 1. 正常轮次检查 */
    assert(ai_runtime_limits_check_pre_turn(&limits, &stats, &cancel_flag, 0, &status) == true);
    assert(status.code == AI_RUNTIME_ERR_OK);

    /* 2. 迭代轮数超限 */
    stats.iterations_done = 5;
    assert(ai_runtime_limits_check_pre_turn(&limits, &stats, &cancel_flag, 0, &status) == false);
    assert(status.code == AI_RUNTIME_ERR_TIMEOUT);

    /* 重置并测试取消标记 */
    stats.iterations_done = 1;
    cancel_flag = true;
    assert(ai_runtime_limits_check_pre_turn(&limits, &stats, &cancel_flag, 0, &status) == false);
    assert(status.code == AI_RUNTIME_ERR_CANCELLED);
    cancel_flag = false;

    /* 3. Token 预算超限 */
    stats.total_tokens = 2500;
    assert(ai_runtime_limits_check_pre_turn(&limits, &stats, &cancel_flag, 0, &status) == false);
    assert(status.code == AI_RUNTIME_ERR_CONTEXT_OVERFLOW);
    stats.total_tokens = 1000;

    /* 4. 工具预算超限 */
    stats.tool_calls_count = 3;
    assert(ai_runtime_limits_check_tool_budget(&limits, &stats, 1, &status) == false);
    assert(status.code == AI_RUNTIME_ERR_TOOL);

    /* 5. 费用预算超限 */
    stats.total_cost = 0.06;
    assert(ai_runtime_limits_check_pre_turn(&limits, &stats, &cancel_flag, 0, &status) == false);
    assert(status.code == AI_RUNTIME_ERR_CONTEXT_OVERFLOW);

    printf("PASS: test_runtime_limits_and_budgets\n");
}

#include "services/ai/memory/memory.h"

static void test_runtime_memory_window(void) {
    csilk_json_t* hist = csilk_json_array();
    for (int i = 0; i < 10; i++) {
        csilk_json_t* m = csilk_json_object();
        csilk_json_add_string(m, "role", (i % 2 == 0) ? "user" : "assistant");
        char buf[32];
        snprintf(buf, sizeof(buf), "Message #%d", i);
        csilk_json_add_string(m, "content", buf);
        csilk_json_array_append(hist, m);
    }

    /* 1. 窗口截断为 4 条历史：应包含 1 个 system + 4 个历史消息 + 1 个最新 prompt = 6 条 */
    csilk_json_t* msgs = ai_memory_build_messages("System Prompt", hist, "Latest Input", 4, NULL);
    assert(msgs != NULL);
    assert(csilk_json_array_size(msgs) == 6);

    csilk_json_t* first = csilk_json_array_get(msgs, 0);
    assert(strcmp(csilk_json_get_string(first, "role"), "system") == 0);
    assert(strcmp(csilk_json_get_string(first, "content"), "System Prompt") == 0);

    csilk_json_t* last = csilk_json_array_get(msgs, 5);
    assert(strcmp(csilk_json_get_string(last, "role"), "user") == 0);
    assert(strcmp(csilk_json_get_string(last, "content"), "Latest Input") == 0);

    /* 2. 注入历史摘要：system + 摘要system + 4 条历史 + 1 个 user = 7 条 */
    csilk_json_t* msgs2 = ai_memory_build_messages("System Prompt", hist, "Latest Input", 4, "这是历史摘要");
    assert(msgs2 != NULL);
    assert(csilk_json_array_size(msgs2) == 7);
    csilk_json_t* summary_msg = csilk_json_array_get(msgs2, 1);
    assert(strcmp(csilk_json_get_string(summary_msg, "role"), "system") == 0);
    assert(strstr(csilk_json_get_string(summary_msg, "content"), "这是历史摘要") != NULL);
    csilk_json_free(msgs2);

    /* 3. 同时注入 runtime_context 与 summary：顺序必须为 system -> runtime_context -> summary -> history -> user */
    csilk_json_t* msgs3 = ai_memory_build_messages_with_context(
        "System Prompt", hist, "Latest Input", 4, "这是历史摘要", "[当前界面上下文]\n- 页面: holdings");
    assert(msgs3 != NULL);
    assert(csilk_json_array_size(msgs3) == 8);
    csilk_json_t* ctx_msg = csilk_json_array_get(msgs3, 1);
    csilk_json_t* sum3_msg = csilk_json_array_get(msgs3, 2);
    assert(strcmp(csilk_json_get_string(ctx_msg, "role"), "system") == 0);
    assert(strstr(csilk_json_get_string(ctx_msg, "content"), "页面: holdings") != NULL);
    assert(strcmp(csilk_json_get_string(sum3_msg, "role"), "system") == 0);
    assert(strstr(csilk_json_get_string(sum3_msg, "content"), "这是历史摘要") != NULL);
    csilk_json_free(msgs3);

    csilk_json_free(msgs);
    csilk_json_free(hist);

    printf("PASS: test_runtime_memory_window\n");
}

#include "services/ai/memory/summary.h"

static void test_summary_trigger_guards(void) {
    /* pool 为 NULL：跳过，不 spawn 线程 */
    ai_runtime_context_t ctx;
    ai_runtime_context_init(&ctx);
    ctx.session_id = 1;
    ctx.user_id = 1;
    ctx.stats.total_tokens = 100000;
    ai_summary_maybe_trigger(NULL, &ctx);
    ai_runtime_context_free(&ctx);

    /* session_id 为 0：跳过 */
    ai_runtime_context_init(&ctx);
    ctx.user_id = 1;
    ctx.stats.total_tokens = 100000;
    ai_summary_maybe_trigger((csilk_db_pool_t*)0x1, &ctx); /* 非 NULL pool，但 session 无效 */
    ai_runtime_context_free(&ctx);

    /* 未达 80% 阈值：跳过 */
    ai_runtime_context_init(&ctx);
    ctx.user_id = 1;
    ctx.session_id = 1;
    ctx.stats.total_tokens = 100;
    ctx.limits.token_budget = 1000;
    ai_summary_maybe_trigger((csilk_db_pool_t*)0x1, &ctx);
    ai_runtime_context_free(&ctx);

    printf("PASS: test_summary_trigger_guards\n");
}

#include "services/ai/runtime/context.h"

static void test_runtime_context_lifecycle(void) {
    ai_runtime_context_t ctx;
    ai_runtime_context_init(&ctx);

    ctx.user_id = 42;
    ctx.session_id = 100;
    strncpy(ctx.model_name, "gpt-4o-mini", sizeof(ctx.model_name) - 1);
    strncpy(ctx.provider_id, "openai", sizeof(ctx.provider_id) - 1);

    assert(ctx.user_id == 42);
    assert(ctx.session_id == 100);
    assert(ctx.limits.max_iterations == 10);
    assert(ctx.messages != NULL);

    ai_runtime_context_free(&ctx);
    printf("PASS: test_runtime_context_lifecycle\n");
}

#include "services/ai/runtime/runtime.h"

static void test_runtime_agent_loop_cancel(void) {
    ai_runtime_context_t ctx;
    ai_runtime_context_init(&ctx);
    ctx.user_id = 1;
    ctx.session_id = 1;

    volatile bool cancel = true;
    ctx.cancel_token = &cancel;

    ai_runtime_result_t res = ai_runtime_execute(NULL, &ctx, NULL);
    assert(res.status.code == AI_RUNTIME_ERR_CANCELLED);
    assert(res.final_content == NULL);

    ai_runtime_context_free(&ctx);
    printf("PASS: test_runtime_agent_loop_cancel\n");
}

static void test_runtime_validation_rejection(void) {
    ai_runtime_context_t ctx;
    ai_runtime_context_init(&ctx);
    ctx.user_id = 0; /* Invalid user_id */

    ai_runtime_result_t res = ai_runtime_execute(NULL, &ctx, NULL);
    assert(res.status.code == AI_RUNTIME_ERR_VALIDATION);
    assert(res.final_content == NULL);

    ai_runtime_context_free(&ctx);
    printf("PASS: test_runtime_validation_rejection\n");
}

static void test_runtime_elapsed_timeout(void) {
    ai_runtime_limits_t limits = ai_runtime_limits_default();
    limits.timeout_ms = 5000;
    ai_runtime_stats_t stats = {0};
    ai_runtime_status_t status = {0};

    /* 4000ms elapsed -> OK */
    assert(ai_runtime_limits_check_pre_turn(&limits, &stats, NULL, 4000, &status) == true);
    assert(status.code == AI_RUNTIME_ERR_OK);

    /* 5001ms elapsed -> TIMEOUT */
    assert(ai_runtime_limits_check_pre_turn(&limits, &stats, NULL, 5001, &status) == false);
    assert(status.code == AI_RUNTIME_ERR_TIMEOUT);
    assert(strstr(status.detail, "exceeded timeout") != NULL);

    printf("PASS: test_runtime_elapsed_timeout\n");
}

#include "services/ai/workflow/executor.h"
#include "services/ai/workflow/context.h"
#include "services/ai/workflow/graph.h"

static void test_workflow_executor_auth_boundary(void) {
    /* 1. NULL parameters rejection */
    assert(ai_workflow_execute_stream(NULL, NULL, NULL) == -1);

    /* 2. user_id <= 0 rejection */
    ai_workflow_graph_t dummy_graph = {
        .id = "dummy",
        .title = "Dummy Graph",
        .node_count = 0,
    };
    ai_wf_context_t* ctx_no_user = ai_wf_context_create(NULL, 0, 0, NULL);
    assert(ctx_no_user != NULL);
    assert(ai_workflow_execute_stream(NULL, &dummy_graph, ctx_no_user) == -1);
    ai_wf_context_free(ctx_no_user);

    ai_wf_context_t* ctx_neg_user = ai_wf_context_create(NULL, -5, 0, NULL);
    assert(ctx_neg_user != NULL);
    assert(ai_workflow_execute_stream(NULL, &dummy_graph, ctx_neg_user) == -1);
    ai_wf_context_free(ctx_neg_user);

    assert(ai_wf_ctx_ledger_id(NULL) == 0);
    assert(ai_wf_ctx_ledger_id("{}") == 0);
    assert(ai_wf_ctx_ledger_id("{\"ledger_id\":42}") == 42);
    assert(ai_wf_ctx_ledger_id("{\"ledger_id\":\"19\"}") == 19);

    printf("PASS: test_workflow_executor_auth_boundary\n");
}

#include "services/ai/runtime/fast_json.h"

static void
test_ai_json_escape_fast_comprehensive(void)
{
    printf("--- Running test_ai_json_escape_fast_comprehensive ---\n");

    /* 1. 常规无特殊字符文本 */
    {
        char out[128];
        int n = ai_json_escape_fast("hello world", 11, out, sizeof(out));
        assert(n == 11);
        assert(strcmp(out, "hello world") == 0);
    }

    /* 2. 引号与反斜杠 */
    {
        char out[128];
        const char* raw = "quote \" and slash \\ test";
        int n = ai_json_escape_fast(raw, strlen(raw), out, sizeof(out));
        assert(n > 0);
        assert(strcmp(out, "quote \\\" and slash \\\\ test") == 0);
    }

    /* 3. 控制字符 \n, \r, \t, 以及 \x01 */
    {
        char out[128];
        const char* raw = "line1\nline2\t\"tab\"\x01";
        int n = ai_json_escape_fast(raw, strlen(raw), out, sizeof(out));
        assert(n > 0);
        assert(strcmp(out, "line1\\nline2\\t\\\"tab\\\"\\u0001") == 0);
    }

    /* 4. UTF-8 中文与 Emoji 原样保留 */
    {
        char out[128];
        const char* raw = "投资组合 📈 $1000 🪙";
        int n = ai_json_escape_fast(raw, strlen(raw), out, sizeof(out));
        assert(n == (int)strlen(raw));
        assert(strcmp(out, raw) == 0);
    }

    /* 5. 缓冲区溢出保护 */
    {
        char out[8];
        const char* raw = "abcdefghijk";
        int n = ai_json_escape_fast(raw, strlen(raw), out, sizeof(out));
        assert(n == -1);
    }

    printf("PASS: test_ai_json_escape_fast_comprehensive\n");
}

#include "common/ai_trace.h"

static void
test_ai_trace_amortized_growth(void)
{
    printf("--- Running test_ai_trace_amortized_growth ---\n");

    ai_trace_t t;
    ai_trace_init(&t, 1, 100);

    assert(t.output_content != NULL);
    assert(t.output_len == 0);
    assert(t.output_cap >= 1024);

    /* 模拟追加 10,000 次短 Token */
    const char* token = "abc";
    for (int i = 0; i < 10000; i++) {
        ai_trace_append_output(&t, token);
    }

    assert(t.output_len == 30000);
    assert(t.output_cap >= 30001);
    assert(t.accumulated_len == 30000);
    assert(strlen(t.output_content) == 30000);

    /* 验证前缀与后缀完整性 */
    assert(strncmp(t.output_content, "abcabcabc", 9) == 0);
    assert(strcmp(t.output_content + 30000 - 3, "abc") == 0);

    ai_trace_free(&t);
    printf("PASS: test_ai_trace_amortized_growth\n");
}

static void
dummy_think_cb(const char* chunk, void* udata)
{
    char* buf = (char*)udata;
    strncat(buf, chunk, 255 - strlen(buf));
}

static void
test_runtime_thinking_callbacks(void)
{
    printf("--- Running test_runtime_thinking_callbacks ---\n");
    static char received[256] = {0};
    memset(received, 0, sizeof(received));

    ai_runtime_callbacks_t cbs = {
        .on_text_chunk = NULL,
        .on_thinking_chunk = dummy_think_cb,
        .on_tool_call = NULL,
        .on_tool_result = NULL,
        .on_error = NULL,
        .on_done = NULL,
    };

    assert(cbs.on_thinking_chunk != NULL);
    cbs.on_thinking_chunk("think_step_1;", received);
    cbs.on_thinking_chunk("think_step_2", received);
    assert(strcmp(received, "think_step_1;think_step_2") == 0);
    printf("PASS: test_runtime_thinking_callbacks\n");
}

static void
test_runtime_enable_thinking_context(void)
{
    printf("--- Running test_runtime_enable_thinking_context ---\n");
    ai_runtime_context_t ctx;
    ai_runtime_context_init(&ctx);

    assert(ctx.has_enable_thinking == false);
    assert(ctx.enable_thinking == false);

    ctx.has_enable_thinking = true;
    ctx.enable_thinking = true;

    csilk_ai_chat_request_t req = {
        .model = "agnes-3.0-flash",
        .has_enable_thinking = ctx.has_enable_thinking,
        .enable_thinking = ctx.enable_thinking,
    };

    assert(req.has_enable_thinking == true);
    assert(req.enable_thinking == true);

    ai_runtime_context_free(&ctx);
    printf("PASS: test_runtime_enable_thinking_context\n");
}

static void
test_loop_stream_large_first_chunk(void)
{
    printf("--- Running test_loop_stream_large_first_chunk ---\n");
    loop_stream_bridge_t b = {0};
    char                 large[1500];
    memset(large, 'A', sizeof(large) - 1);
    large[sizeof(large) - 1] = '\0';

    loop_stream_on_text_chunk("", &b);
    assert(b.accumulated != NULL);
    assert(b.accumulated[0] == '\0');
    free(b.accumulated);
    b.accumulated = NULL;
    b.accumulated_len = 0;
    b.accumulated_cap = 0;

    loop_stream_on_text_chunk(large, &b);
    assert(b.accumulated != NULL);
    assert(b.accumulated_len == sizeof(large) - 1);
    assert(strcmp(b.accumulated, large) == 0);
    free(b.accumulated);

    loop_stream_on_thinking_chunk(large, &b);
    assert(b.thinking_accumulated != NULL);
    assert(b.thinking_accumulated_len == sizeof(large) - 1);
    assert(strcmp(b.thinking_accumulated, large) == 0);
    free(b.thinking_accumulated);
    printf("PASS: test_loop_stream_large_first_chunk\n");
}

static void
test_runtime_disable_tools_context(void)
{
    ai_runtime_context_t ctx;
    ai_runtime_context_init(&ctx);
    assert(ctx.disable_tools == false);
    ctx.disable_tools = true;
    ctx.limits.max_iterations = 1;
    assert(ctx.disable_tools == true);
    ai_runtime_context_free(&ctx);
    printf("PASS: test_runtime_disable_tools_context\n");
}

static void
test_loop_finalize_trace_preserves_detail(void)
{
    ai_trace_t t;
    ai_trace_init(&t, 1, 1);

    ai_runtime_status_t st = {0};
    ai_runtime_status_set(
        &st, AI_RUNTIME_ERR_MODEL, "AI model request failed", "HTTP error 400: bad role sequence");
    loop_finalize_trace(&t, 0, NULL, 0.0, 0.0, 0, 0, &st);

    assert(strcmp(t.status, "error") == 0);
    assert(t.error_message != NULL);
    assert(strstr(t.error_message, "AI model request failed") != NULL);
    assert(strstr(t.error_message, "HTTP error 400: bad role sequence") != NULL);

    ai_trace_free(&t);
    printf("PASS: test_loop_finalize_trace_preserves_detail\n");
}

static void
test_loop_effective_max_tokens_passthrough(void)
{
    assert(loop_effective_max_tokens(true, 4096) == 4096);
    assert(loop_effective_max_tokens(false, 4096) == 4096);
    assert(loop_effective_max_tokens(true, 0) == 0);
    assert(loop_effective_max_tokens(false, 0) == 0);
    assert(loop_effective_max_tokens(true, -1) == 0);
    printf("PASS: test_loop_effective_max_tokens_passthrough\n");
}

typedef struct {
    int  listen_fd;
    char bodies[2][4096];
} mock_openai_srv_t;

static void*
mock_openai_srv_thread(void* arg)
{
    mock_openai_srv_t* srv = (mock_openai_srv_t*)arg;
    static const char* resp_bodies[2] = {
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"黄金价格 620 "
        "元/克\"}}],\"usage\":{\"prompt_tokens\":10,\"completion_tokens\":8,\"total_tokens\":18}}",
        "{\"error\":{\"message\":\"invalid model param\"}}",
    };
    static const int resp_codes[2] = {200, 400};
    static const char* resp_status[2] = {"200 OK", "400 Bad Request"};

    for (int r = 0; r < 2; r++) {
        int cfd = accept(srv->listen_fd, NULL, NULL);
        if (cfd < 0) {
            break;
        }
        char   buf[8192];
        size_t total = 0;
        size_t header_end = 0;
        size_t content_len = 0;
        while (total < sizeof(buf) - 1) {
            ssize_t n = recv(cfd, buf + total, sizeof(buf) - 1 - total, 0);
            if (n <= 0) {
                break;
            }
            total += (size_t)n;
            buf[total] = '\0';
            if (header_end == 0) {
                char* sep = strstr(buf, "\r\n\r\n");
                if (sep) {
                    header_end = (size_t)(sep - buf) + 4;
                    char* cl = strcasestr(buf, "Content-Length:");
                    if (cl && cl < sep) {
                        content_len = (size_t)atol(cl + 15);
                    }
                }
            }
            if (header_end > 0 && total >= header_end + content_len) {
                break;
            }
        }
        if (header_end > 0 && total >= header_end) {
            size_t body_have = total - header_end;
            if (body_have >= sizeof(srv->bodies[r])) {
                body_have = sizeof(srv->bodies[r]) - 1;
            }
            memcpy(srv->bodies[r], buf + header_end, body_have);
            srv->bodies[r][body_have] = '\0';
        }

        const char* body_out = resp_bodies[r];
        char        http_resp[1024];
        int         rlen = snprintf(http_resp,
                            sizeof(http_resp),
                            "HTTP/1.1 %s\r\n"
                            "Content-Type: application/json\r\n"
                            "Content-Length: %zu\r\n"
                            "Connection: close\r\n\r\n%s",
                            resp_status[r],
                            strlen(body_out),
                            body_out);
        (void)resp_codes[r];
        if (rlen > 0) {
            size_t sent = 0;
            while (sent < (size_t)rlen) {
                ssize_t w = send(cfd, http_resp + sent, (size_t)rlen - sent, 0);
                if (w <= 0) {
                    break;
                }
                sent += (size_t)w;
            }
        }
        close(cfd);
    }
    close(srv->listen_fd);
    srv->listen_fd = -1;
    return NULL;
}

static void
test_runtime_non_stream_openai_loopback(void)
{
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(lfd, (struct sockaddr*)&addr, sizeof(addr)) == 0);
    assert(listen(lfd, 4) == 0);

    socklen_t alen = sizeof(addr);
    assert(getsockname(lfd, (struct sockaddr*)&addr, &alen) == 0);
    unsigned short port = ntohs(addr.sin_port);

    mock_openai_srv_t srv;
    memset(&srv, 0, sizeof(srv));
    srv.listen_fd = lfd;

    pthread_t tid;
    assert(pthread_create(&tid, NULL, mock_openai_srv_thread, &srv) == 0);

    char cfg_path[256];
    snprintf(cfg_path, sizeof(cfg_path), "/tmp/mf_test_rt_cfg_%d.json", (int)getpid());
    FILE* f = fopen(cfg_path, "w");
    assert(f != NULL);
    fprintf(f,
            "{\"providers\":[{\"id\":\"openai\",\"name\":\"Mock OpenAI\","
            "\"api_key\":\"sk-test\",\"base_url\":\"http://127.0.0.1:%hu/v1\","
            "\"models\":[\"test-model\"]}],\"default_provider\":\"openai\","
            "\"default_model\":\"test-model\",\"context_size\":20,"
            "\"system_prompt\":\"test system prompt\"}",
            port);
    fclose(f);

    config_secret_set_test_override("AI_CONFIG", cfg_path);
    config_secret_set_test_override("MINEFOLIO_AI_ALLOW_LOCAL", "1");
    ai_config_provider_init(NULL);

    /* Request 1: 200 OK non-stream JSON with integer max_tokens=4096 */
    ai_runtime_context_t ctx1;
    ai_runtime_context_init(&ctx1);
    ctx1.user_id = 1;
    ctx1.disable_tools = true;
    ctx1.disable_stream = true;
    ctx1.max_tokens = 4096;
    snprintf(ctx1.provider_id, sizeof(ctx1.provider_id), "openai");
    snprintf(ctx1.model_name, sizeof(ctx1.model_name), "test-model");
    csilk_json_t* s1 = csilk_json_object();
    csilk_json_add_string(s1, "role", "system");
    csilk_json_add_string(s1, "content", "You are helpful.");
    csilk_json_array_append(ctx1.messages, s1);
    csilk_json_t* u1 = csilk_json_object();
    csilk_json_add_string(u1, "role", "user");
    csilk_json_add_string(u1, "content", "今日金价");
    csilk_json_array_append(ctx1.messages, u1);

    ai_runtime_result_t r1 = ai_runtime_execute(NULL, &ctx1, NULL);
    assert(r1.status.code == AI_RUNTIME_ERR_OK);
    assert(r1.final_content != NULL);
    assert(strstr(r1.final_content, "黄金价格 620 元/克") != NULL);
    assert(strstr(srv.bodies[0], "4096.0") == NULL);
    assert(strstr(srv.bodies[0], "\"max_tokens\":4096") != NULL);
    assert(strstr(srv.bodies[0], "\"stream\":true") == NULL);
    free(r1.final_content);
    ai_runtime_context_free(&ctx1);

    /* Request 2: 400 error preserves actual response body instead of "(no response body)" */
    ai_runtime_context_t ctx2;
    ai_runtime_context_init(&ctx2);
    ctx2.user_id = 1;
    ctx2.disable_tools = true;
    ctx2.disable_stream = true;
    snprintf(ctx2.provider_id, sizeof(ctx2.provider_id), "openai");
    snprintf(ctx2.model_name, sizeof(ctx2.model_name), "test-model");
    csilk_json_t* u2 = csilk_json_object();
    csilk_json_add_string(u2, "role", "user");
    csilk_json_add_string(u2, "content", "今日金价");
    csilk_json_array_append(ctx2.messages, u2);

    ai_runtime_result_t r2 = ai_runtime_execute(NULL, &ctx2, NULL);
    assert(r2.status.code == AI_RUNTIME_ERR_MODEL);
    assert(strstr(r2.status.detail, "invalid model param") != NULL);
    assert(strstr(r2.status.detail, "(no response body)") == NULL);
    free(r2.final_content);
    ai_runtime_context_free(&ctx2);

    pthread_join(tid, NULL);
    ai_config_provider_shutdown();
    config_secret_set_test_override("MINEFOLIO_AI_ALLOW_LOCAL", NULL);
    config_secret_set_test_override("AI_CONFIG", NULL);
    unlink(cfg_path);
    printf("PASS: test_runtime_non_stream_openai_loopback\n");
}

int main(void) {
    test_runtime_error_taxonomy();
    test_runtime_limits_and_budgets();
    test_runtime_memory_window();
    test_summary_trigger_guards();
    test_runtime_context_lifecycle();
    test_runtime_agent_loop_cancel();
    test_runtime_validation_rejection();
    test_runtime_elapsed_timeout();
    test_workflow_executor_auth_boundary();
    test_ai_json_escape_fast_comprehensive();
    test_ai_trace_amortized_growth();
    test_runtime_thinking_callbacks();
    test_runtime_enable_thinking_context();
    test_loop_stream_large_first_chunk();
    test_runtime_disable_tools_context();
    test_loop_finalize_trace_preserves_detail();
    test_loop_effective_max_tokens_passthrough();
    test_runtime_non_stream_openai_loopback();
    printf("All runtime unit and edge tests passed!\n");
    return 0;
}


