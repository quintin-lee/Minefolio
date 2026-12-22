#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "domain/auth/repository.h"
#include "domain/mcp/entity.h"
#include "domain/mcp/repository.h"
#include "services/ai/policy/permission.h"
#include "services/ai/policy/policy.h"
#include "services/ai/policy/risk.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/mcp/mcp_bridge.h"
#include "services/ai/tools/mcp/mcp_config.h"

static const char* TEST_DB_PATH = "/tmp/test_mf_policy_mcp_risk.db";

static csilk_db_pool_t*
setup_test_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_policy_mcp_risk_32b!");

    csilk_db_pool_t* pool = NULL;
    int              rc = db_init(&pool);
    assert(rc == 0 && pool != NULL);

    rc = db_run_migrations(pool);
    assert(rc == 0);
    return pool;
}

int
main(void)
{
    /* Pin deterministic rules: confirmation enforced for medium+, no freq cap in the way. */
    ai_policy_rules_t rules = {
        .single_amount_limit = 500000.0,
        .large_amount_threshold = 50000.0,
        .max_frequency_per_minute = 60,
        .enforce_confirmation = true,
    };
    ai_policy_set_rules(&rules);
    ai_policy_reset_frequency_limits();

    /* A real user id so auth passes; tool name looks like a read tool by prefix
     * so the name-pattern fallback would compute a low/readonly risk. */
    const char* tool = "mcp:7:get_foo";

    /* No override -> today's name-pattern behavior (low-ish, not CRITICAL). */
    ai_policy_decision_t* d1 = ai_policy_evaluate(1, 0, tool, NULL, AI_RISK_NO_OVERRIDE);
    assert(d1);
    assert(d1->risk_level < AI_RISK_CRITICAL);
    ai_policy_decision_free(d1);

    /* Override with HIGH -> the decision must carry HIGH and require confirmation
     * (enforce_confirmation is pinned true above). */
    ai_policy_decision_t* d2 = ai_policy_evaluate(1, 0, tool, NULL, AI_RISK_HIGH);
    assert(d2);
    assert(d2->risk_level == AI_RISK_HIGH);
    assert(d2->requires_confirmation == true);
    ai_policy_decision_free(d2);

    /* Downgrade attempt: delete_asset is CRITICAL by default; overriding with
     * AI_RISK_LOW must NOT lower the risk level. */
    ai_policy_decision_t* d3 = ai_policy_evaluate(1, 0, "delete_asset", NULL, AI_RISK_LOW);
    assert(d3);
    assert(d3->risk_level == AI_RISK_CRITICAL);
    ai_policy_decision_free(d3);

    /* Downgrade attempt on an allowed confirmation tool must preserve HIGH and confirmation. */
    ai_permission_set_user_role(2, AI_USER_ROLE_ADMIN);
    ai_policy_decision_t* d4 =
        ai_policy_evaluate(2, 0, "confirm_proposed_transfer", NULL, AI_RISK_READ_ONLY);
    assert(d4);
    assert(d4->allowed == true);
    assert(d4->risk_level == AI_RISK_HIGH);
    assert(d4->requires_confirmation == true);
    ai_policy_decision_free(d4);

    /* Regression: policy-denied mcp_bridge_dispatch must copy decision->reason before
     * freeing decision (prevents heap use-after-free under ASan). */
    csilk_db_pool_t* pool = setup_test_db();
    int64_t          uid = 0;
    int              rc = mf_auth_repo_create(pool, "mcp_risk_tester", "hash_pw_123456", &uid);
    assert(rc == 0 && uid > 0);
    ai_permission_set_user_role(uid, AI_USER_ROLE_STANDARD);

    mf_mcp_server_t srv = {0};
    snprintf(srv.name, sizeof(srv.name), "risk_probe_srv");
    srv.transport = MCP_TRANSPORT_HTTP;
    snprintf(srv.url, sizeof(srv.url), "http://127.0.0.1:1/mcp");
    srv.enabled = true;
    srv.timeout_ms = 1000;
    int64_t server_id = 0;
    assert(mf_mcp_server_repo_create(pool, uid, &srv, &server_id) == 0 && server_id > 0);

    ai_tool_context_t* ctx = ai_tool_context_create(pool, uid, 0, "trace_mcp_risk");
    assert(ctx != NULL);
    ctx->permissions = (1u << AI_PERM_READ) | (1u << AI_PERM_WRITE);

    char qualified_tool[128];
    snprintf(qualified_tool, sizeof(qualified_tool), "mcp:%lld:do_transfer", (long long)server_id);

    csilk_json_t* args = csilk_json_object();
    csilk_json_add_number(args, "amount", 99999999.0); /* exceeds single_amount_limit */

    char* dispatch_out = mcp_bridge_dispatch(ctx, qualified_tool, args);
    assert(dispatch_out != NULL);

    csilk_json_t* parsed = csilk_json_parse(dispatch_out);
    assert(parsed != NULL);
    const char* err_str = csilk_json_get_string(parsed, "error");
    const char* reason_str = csilk_json_get_string(parsed, "reason");
    assert(err_str != NULL && strcmp(err_str, "policy_denied") == 0);
    assert(reason_str != NULL && reason_str[0] != '\0');

    csilk_json_free(parsed);
    free(dispatch_out);
    csilk_json_free(args);
    ai_tool_context_free(ctx);

    /* 接线回归：MCP 专属限频（MINEFOLIO_MCP_RATE_PER_MIN）端到端生效。
     * 组件级语义（窗口计数/LRU/reset）由 test_ai_rate_limit 覆盖；本段验证
     * mcp_bridge_dispatch → mf_mcp_config_rate_per_min → mcp_rate_limited
     * 结构化错误的接线（设计 §5 rate_limited / §9 环境变量）。 */
    {
        /* 关闭全局频次上限，确保触发的是 MCP 专属限频而非全局 60/分 */
        ai_policy_rules_t no_freq_rules = {
            .single_amount_limit = 500000.0,
            .large_amount_threshold = 50000.0,
            .max_frequency_per_minute = 0,
            .enforce_confirmation = true,
        };
        ai_policy_set_rules(&no_freq_rules);

        setenv("MINEFOLIO_MCP_RATE_PER_MIN", "2", 1);
        assert(mf_mcp_config_rate_per_min() == 2);

        /* 新用户 + 新服务器：限频计数按 user_id 维度，避免与上方用例交叉污染 */
        int64_t uid2 = 0;
        assert(mf_auth_repo_create(pool, "mcp_rate_probe", "hash_pw_123456", &uid2) == 0 &&
               uid2 > 0);
        ai_permission_set_user_role(uid2, AI_USER_ROLE_STANDARD);

        mf_mcp_server_t srv2 = {0};
        snprintf(srv2.name, sizeof(srv2.name), "rate_probe_srv");
        srv2.transport = MCP_TRANSPORT_HTTP;
        snprintf(srv2.url, sizeof(srv2.url), "http://127.0.0.1:1/mcp");
        srv2.enabled   = true;
        srv2.timeout_ms = 500;
        int64_t server_id2 = 0;
        assert(mf_mcp_server_repo_create(pool, uid2, &srv2, &server_id2) == 0 &&
               server_id2 > 0);

        /* 低风险只读缓存工具：前两次调用可过策略门（无需确认），
         * 远端调用本身预期失败（端口不可达），但错误不得是 mcp_rate_limited */
        mf_mcp_server_tool_t probe = {0};
        snprintf(probe.tool_name, sizeof(probe.tool_name), "rate_probe");
        snprintf(probe.qualified_name,
                 sizeof(probe.qualified_name),
                 "mcp:%lld:rate_probe",
                 (long long)server_id2);
        snprintf(probe.description, sizeof(probe.description), "rate limit probe tool");
        snprintf(probe.input_schema, sizeof(probe.input_schema), "{}");
        probe.is_mutation = false;
        snprintf(probe.risk_level, sizeof(probe.risk_level), "low");
        assert(mf_mcp_server_tool_repo_upsert(pool, uid2, server_id2, &probe, 1) == 0);

        ai_tool_context_t* ctx2 = ai_tool_context_create(pool, uid2, 0, "trace_mcp_rate");
        assert(ctx2 != NULL);
        ctx2->permissions = (1u << AI_PERM_READ);

        char qname[128];
        snprintf(qname, sizeof(qname), "mcp:%lld:rate_probe", (long long)server_id2);

        /* 前两次调用（上限 2/分）：限频不触发；错误应为传输层失败而非限流 */
        for (int i = 0; i < 2; i++) {
            char* out = mcp_bridge_dispatch(ctx2, qname, NULL);
            assert(out != NULL);
            csilk_json_t* parsed = csilk_json_parse(out);
            assert(parsed != NULL);
            const char* err_str = csilk_json_get_string(parsed, "error");
            assert(err_str != NULL);
            assert(strcmp(err_str, "mcp_rate_limited") != 0);
            csilk_json_free(parsed);
            free(out);
        }

        /* 第三次调用：触发 MCP 专属限频 → 结构化 mcp_rate_limited */
        char* out3 = mcp_bridge_dispatch(ctx2, qname, NULL);
        assert(out3 != NULL);
        csilk_json_t* parsed3 = csilk_json_parse(out3);
        assert(parsed3 != NULL);
        const char* err3 = csilk_json_get_string(parsed3, "error");
        assert(err3 != NULL && strcmp(err3, "mcp_rate_limited") == 0);
        csilk_json_free(parsed3);
        free(out3);

        ai_tool_context_free(ctx2);
        unsetenv("MINEFOLIO_MCP_RATE_PER_MIN");

        /* 恢复默认规则，避免影响同进程后续断言 */
        ai_policy_rules_t default_rules = {
            .single_amount_limit = 500000.0,
            .large_amount_threshold = 50000.0,
            .max_frequency_per_minute = 60,
            .enforce_confirmation = true,
        };
        ai_policy_set_rules(&default_rules);
        printf("PASS: mcp_rate_limit_wiring (MINEFOLIO_MCP_RATE_PER_MIN=2)\n");
    }

    unlink(TEST_DB_PATH);
    {
        char shm[256], wal[256];
        snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
        snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
        unlink(shm);
        unlink(wal);
    }

    printf("PASS: test_policy_mcp_risk\n");
    return 0;
}
