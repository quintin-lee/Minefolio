#include "services/ai/model/provider.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/tool_router.h"
#include <assert.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

static void
test_rule_json_injection(void)
{
    ai_tool_router_reset_rules();
    ai_tool_registry_init();
    size_t                 full_cnt = 0;
    const csilk_ai_tool_t* full = ai_tool_get_csilk_definitions(&full_cnt);
    assert(full != NULL && full_cnt > 0);

    /* 1) Merge mode: injected tax/crypto rules, built-in defaults stay active */
    assert(ai_tool_router_apply_rules_json(
               "{\"rules\":[{\"group\":\"calc\",\"keywords\":[\"税务\",\"个税\",\"报税\"]},"
               "{\"group\":[\"asset_tx\"],\"keywords\":[\"usdt\",\"交易所\"]}]}") == 0);

    size_t           tax_cnt = 0;
    csilk_ai_tool_t* tax_sub =
        ai_tool_router_select(full, full_cnt, "帮我看看今年的税务情况", NULL, &tax_cnt);
    assert(tax_sub != NULL && tax_cnt > 0 && tax_cnt < full_cnt);
    assert(contains_tool(tax_sub, tax_cnt, "analyze_financial_health"));
    assert(!contains_tool(tax_sub, tax_cnt, "propose_daily_expense"));
    free(tax_sub);

    size_t           exp_cnt = 0;
    csilk_ai_tool_t* exp_sub =
        ai_tool_router_select(full, full_cnt, "今天午饭花了 38 元", NULL, &exp_cnt);
    assert(exp_sub != NULL && contains_tool(exp_sub, exp_cnt, "propose_daily_expense"));
    free(exp_sub);

    /* 2) Invalid / empty JSON never changes the current rule set */
    assert(ai_tool_router_apply_rules_json("{\"rules\": [") == -1);
    assert(ai_tool_router_apply_rules_json("not a json") == -1);
    assert(ai_tool_router_apply_rules_json(NULL) == -1);
    assert(ai_tool_router_apply_rules_json("{\"rules\":[]}") == -1);
    tax_sub = ai_tool_router_select(full, full_cnt, "帮我看看今年的税务情况", NULL, &tax_cnt);
    assert(tax_sub != NULL);
    free(tax_sub);

    /* 3) replace_defaults: built-in keywords disabled, injected rules only */
    assert(ai_tool_router_apply_rules_json(
               "{\"replace_defaults\":true,\"rules\":[{\"group\":\"expense\","
               "\"keywords\":[\"午饭\"]}]}") == 0);
    csilk_ai_tool_t* r1 = ai_tool_router_select(full, full_cnt, "午饭", NULL, &exp_cnt);
    assert(r1 != NULL && contains_tool(r1, exp_cnt, "propose_daily_expense"));
    free(r1);
    size_t all_cnt = 99;
    assert(ai_tool_router_select(full, full_cnt, "今天支出了 10 元", NULL, &all_cnt) == NULL);

    /* 4) Numeric bitmask (32 = DCA) + "all" group */
    ai_tool_router_reset_rules();
    assert(ai_tool_router_apply_rules_json(
               "{\"replace_defaults\":true,\"rules\":[{\"group\":32,"
               "\"keywords\":[\"黄金定投\"]},{\"group\":\"all\",\"keywords\":[\"年度财务\"]}]}") == 0);
    r1 = ai_tool_router_select(full, full_cnt, "看看我的黄金定投", NULL, &exp_cnt);
    assert(r1 != NULL && contains_tool(r1, exp_cnt, "get_dca_plans"));
    free(r1);
    all_cnt = 99;
    assert(ai_tool_router_select(full, full_cnt, "年度财务安排", NULL, &all_cnt) == NULL);

    /* 5) File loading (env override, nonexistent & malformed file keep current set) */
    char tmpl[] = "/tmp/mf_rr_rules_XXXXXX";
    int  fd     = mkstemp(tmpl);
    assert(fd >= 0);
    const char* file_json =
        "{\"replace_defaults\":true,\"rules\":[{\"group\":\"web_news\","
        "\"keywords\":[\"usdt行情\"]}]}";
    assert(write(fd, file_json, strlen(file_json)) == (ssize_t)strlen(file_json));
    close(fd);

    setenv("MINEFOLIO_AI_TOOL_ROUTING_KEYWORDS", tmpl, 1);
    assert(ai_tool_router_load_rules_file(NULL) == 0);
    r1 = ai_tool_router_select(full, full_cnt, "usdt行情", NULL, &exp_cnt);
    assert(r1 != NULL && contains_tool(r1, exp_cnt, "web_search"));
    assert(!contains_tool(r1, exp_cnt, "get_dca_plans"));
    free(r1);

    assert(ai_tool_router_load_rules_file("/nonexistent/mf_rr_rules.json") == -1);
    r1 = ai_tool_router_select(full, full_cnt, "usdt行情", NULL, &exp_cnt);
    assert(r1 != NULL && contains_tool(r1, exp_cnt, "web_search"));
    free(r1);

    char bad[] = "/tmp/mf_rr_rules_bad_XXXXXX";
    int  bdf   = mkstemp(bad);
    assert(bdf >= 0);
    assert(write(bdf, "{", 1) == 1);
    close(bdf);
    assert(ai_tool_router_load_rules_file(bad) == -1);
    r1 = ai_tool_router_select(full, full_cnt, "usdt行情", NULL, &exp_cnt);
    assert(r1 != NULL && contains_tool(r1, exp_cnt, "web_search"));
    free(r1);

    unsetenv("MINEFOLIO_AI_TOOL_ROUTING_KEYWORDS");
    unlink(tmpl);
    unlink(bad);
    ai_tool_router_reset_rules();

    /* 6) After reset, built-in defaults are active again */
    csilk_ai_tool_t* d1 =
        ai_tool_router_select(full, full_cnt, "今天午饭花了 38 元", NULL, &exp_cnt);
    assert(d1 != NULL && exp_cnt * 2 < full_cnt &&
           contains_tool(d1, exp_cnt, "propose_daily_expense"));
    free(d1);

    printf("PASS: test_rule_json_injection\n");
}

int
main(void)
{
    printf("=== Starting AI Tool Router & Driver Resolution Tests ===\n");
    test_driver_resolution();
    test_tool_routing();
    test_rule_json_injection();
    printf("=== All AI Tool Router Tests Passed! ===\n");
    return 0;
}
