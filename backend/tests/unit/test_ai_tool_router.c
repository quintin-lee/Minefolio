#include "services/ai/model/provider.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/tool_router.h"
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool
contains_tool(const csilk_ai_tool_t* tools, size_t count, const char* name)
{
    for (size_t i = 0; i < count; i++) {
        if (tools[i].function.name && strcmp(tools[i].function.name, name) == 0) {
            return true;
        }
    }
    return false;
}

static void
test_driver_resolution(void)
{
    assert(strcmp(ai_model_resolve_driver("ollama", NULL), "ollama") == 0);
    assert(strcmp(ai_model_resolve_driver("Ollama-Local", NULL), "ollama") == 0);
    assert(strcmp(ai_model_resolve_driver("anthropic", NULL), "anthropic") == 0);
    assert(strcmp(ai_model_resolve_driver("claude", NULL), "anthropic") == 0);
    assert(strcmp(ai_model_resolve_driver("claude-prod", NULL), "anthropic") == 0);
    assert(strcmp(ai_model_resolve_driver("custom", "https://api.anthropic.com/v1"), "anthropic") ==
           0);
    assert(strcmp(ai_model_resolve_driver("openai", NULL), "openai") == 0);
    assert(strcmp(ai_model_resolve_driver("deepseek", "https://api.deepseek.com/v1"), "openai") ==
           0);
    assert(strcmp(ai_model_resolve_driver(NULL, NULL), "openai") == 0);

    ai_provider_t claude_prov = {0};
    snprintf(claude_prov.id, sizeof(claude_prov.id), "claude-prod");
    char url[256] = {0};
    assert(ai_model_build_chat_url(&claude_prov, url, sizeof(url)) == 0);
    assert(strcmp(url, "https://api.anthropic.com/v1/messages") == 0);

    ai_provider_t oai_prov = {0};
    snprintf(oai_prov.id, sizeof(oai_prov.id), "openai");
    assert(ai_model_build_chat_url(&oai_prov, url, sizeof(url)) == 0);
    assert(strcmp(url, "https://api.openai.com/v1/chat/completions") == 0);

    /* Explicit driver declarations & fallback */
    assert(strcmp(ai_provider_normalize_driver("OpenAI"), "openai") == 0);
    assert(strcmp(ai_provider_normalize_driver("ANTHROPIC"), "anthropic") == 0);
    assert(strcmp(ai_provider_normalize_driver("ollama"), "ollama") == 0);
    assert(ai_provider_normalize_driver("") == NULL);
    assert(ai_provider_normalize_driver("gemini") == NULL);

    assert(strcmp(ai_model_resolve_driver_ex(
                      "anthropic", "my-relay", "https://relay.example.com/v1"),
                  "anthropic") == 0);
    assert(strcmp(ai_model_resolve_driver_ex("openai", "claude-compat", NULL), "openai") == 0);
    assert(strcmp(ai_model_resolve_driver_ex(NULL, "ollama-local", NULL), "ollama") == 0);

    ai_provider_t custom_anth = {0};
    snprintf(custom_anth.id, sizeof(custom_anth.id), "my-relay");
    snprintf(custom_anth.driver, sizeof(custom_anth.driver), "anthropic");
    snprintf(custom_anth.base_url, sizeof(custom_anth.base_url), "https://relay.example.com/v1");
    assert(strcmp(ai_provider_resolve_driver(&custom_anth), "anthropic") == 0);
    assert(ai_model_build_chat_url(&custom_anth, url, sizeof(url)) == 0);
    assert(strcmp(url, "https://relay.example.com/v1/messages") == 0);

    ai_config_t cfg_drv = {0};
    assert(ai_config_load_json(
               "{\"providers\":[{\"id\":\"custom-p\",\"name\":\"Relay\",\"driver\":\"anthropic\","
               "\"base_url\":\"https://relay.example.com/v1\"}]}",
               &cfg_drv) == 0);
    assert(cfg_drv.provider_count == 1);
    assert(strcmp(cfg_drv.providers[0].driver, "anthropic") == 0);
    assert(strcmp(ai_provider_resolve_driver(&cfg_drv.providers[0]), "anthropic") == 0);
    ai_config_free(&cfg_drv);

    printf("PASS: test_driver_resolution\n");
}

static void
test_tool_routing(void)
{
    ai_tool_registry_init();
    size_t                 full_cnt = 0;
    const csilk_ai_tool_t* full = ai_tool_get_csilk_definitions(&full_cnt);
    assert(full != NULL && full_cnt >= 30);

    /* 1. Expense bookkeeping prompt narrows tool set < 50% */
    size_t           exp_cnt = 0;
    csilk_ai_tool_t* exp_sub =
        ai_tool_router_select(full, full_cnt, "今天午饭花了 38 元，帮我记一笔支出", NULL, &exp_cnt);
    assert(exp_sub != NULL && exp_cnt > 0 && exp_cnt * 2 < full_cnt);
    assert(contains_tool(exp_sub, exp_cnt, "propose_daily_expense"));
    assert(contains_tool(exp_sub, exp_cnt, "get_summary")); /* CORE always kept */
    assert(!contains_tool(exp_sub, exp_cnt, "propose_create_dca_plan"));
    assert(!contains_tool(exp_sub, exp_cnt, "web_search"));
    free(exp_sub);

    /* 2. Loan / calculation prompt */
    size_t           calc_cnt = 0;
    csilk_ai_tool_t* calc_sub =
        ai_tool_router_select(full, full_cnt, "帮我算下 100 万房贷等额本息月供", NULL, &calc_cnt);
    assert(calc_sub != NULL && calc_cnt > 0 && calc_cnt < full_cnt);
    assert(contains_tool(calc_sub, calc_cnt, "calculate_loan_repayment"));
    assert(!contains_tool(calc_sub, calc_cnt, "propose_daily_expense"));
    assert(!contains_tool(calc_sub, calc_cnt, "propose_create_dca_plan"));
    free(calc_sub);

    /* 3. DCA plan prompt */
    size_t           dca_cnt = 0;
    csilk_ai_tool_t* dca_sub =
        ai_tool_router_select(full, full_cnt, "帮我查看或新增一个基金定投计划", NULL, &dca_cnt);
    assert(dca_sub != NULL && dca_cnt > 0 && dca_cnt < full_cnt);
    assert(contains_tool(dca_sub, dca_cnt, "get_dca_plans"));
    assert(contains_tool(dca_sub, dca_cnt, "propose_create_dca_plan"));
    assert(!contains_tool(dca_sub, dca_cnt, "propose_daily_expense"));
    free(dca_sub);

    /* 4. Broad & unmatched prompts fall back cleanly (return NULL) */
    size_t cnt_broad = 99;
    assert(ai_tool_router_select(
               full, full_cnt, "帮我做一次全面的个人财务复盘体检", NULL, &cnt_broad) == NULL);
    assert(cnt_broad == 0);
    assert(ai_tool_router_select(full, full_cnt, "你好", NULL, &cnt_broad) == NULL);

    /* 5. Generic user prompt + /plans runtime_context activates DCA/Cashflow/Goal */
    size_t           ctx_cnt = 0;
    csilk_ai_tool_t* ctx_sub =
        ai_tool_router_select(full, full_cnt, "帮我看看这里", "当前页面: /plans", &ctx_cnt);
    assert(ctx_sub != NULL && ctx_cnt > 0 && ctx_cnt < full_cnt);
    assert(contains_tool(ctx_sub, ctx_cnt, "get_dca_plans"));
    assert(contains_tool(ctx_sub, ctx_cnt, "get_cashflow_schedules"));
    assert(contains_tool(ctx_sub, ctx_cnt, "get_savings_goals"));
    assert(!contains_tool(ctx_sub, ctx_cnt, "propose_daily_expense"));
    free(ctx_sub);

    /* 6. External MCP tool and unknown custom tool are always preserved */
    csilk_ai_tool_t* with_ext = (csilk_ai_tool_t*)calloc(full_cnt + 2, sizeof(csilk_ai_tool_t));
    assert(with_ext != NULL);
    memcpy(with_ext, full, sizeof(csilk_ai_tool_t) * full_cnt);
    with_ext[full_cnt] = (csilk_ai_tool_t){
        .type = "function",
        .function = {.name = "mcp:demo:echo", .description = "ext mcp"},
    };
    with_ext[full_cnt + 1] = (csilk_ai_tool_t){
        .type = "function",
        .function = {.name = "custom_future_tool", .description = "unmapped tool"},
    };

    size_t           ext_cnt = 0;
    csilk_ai_tool_t* ext_sub = ai_tool_router_select(
        with_ext, full_cnt + 2, "今天午饭花了 25 元", NULL, &ext_cnt);
    assert(ext_sub != NULL && ext_cnt < full_cnt + 2);
    assert(contains_tool(ext_sub, ext_cnt, "mcp:demo:echo"));
    assert(contains_tool(ext_sub, ext_cnt, "custom_future_tool"));
    assert(contains_tool(ext_sub, ext_cnt, "propose_daily_expense"));
    free(ext_sub);
    free(with_ext);

    /* 7. Env disable toggle */
    setenv("MINEFOLIO_AI_TOOL_ROUTING", "0", 1);
    assert(!ai_tool_router_is_enabled());
    assert(ai_tool_router_select(full, full_cnt, "今天午饭花了 38 元", NULL, &ext_cnt) == NULL);
    unsetenv("MINEFOLIO_AI_TOOL_ROUTING");
    assert(ai_tool_router_is_enabled());

    printf("PASS: test_tool_routing\n");
}

int
main(void)
{
    printf("=== Starting AI Tool Router & Driver Resolution Tests ===\n");
    test_driver_resolution();
    test_tool_routing();
    printf("=== All AI Tool Router Tests Passed! ===\n");
    return 0;
}
