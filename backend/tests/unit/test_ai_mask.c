#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "csilk/csilk.h"
#include "services/ai/tools/mask.h"

static void
expect_pii(const char* in, const char* expected)
{
    size_t out_len = strlen(in) + 1;
    char* out = (char*)malloc(out_len);
    assert(out);
    ai_mask_pii_text(in, out, out_len);
    if (strcmp(out, expected) != 0) {
        fprintf(stderr,
                "PII mismatch:\n  in      = %s\n  out     = %s\n  expected= %s\n",
                in, out, expected);
    }
    assert(strcmp(out, expected) == 0);
    free(out);
}

int
main(void)
{
    printf("Running test_ai_mask...\n");

    /* 银行卡：连续 16 位，保留末 4 */
    expect_pii("卡号 6222021234567890 尾", "卡号 ************7890 尾");
    /* 银行卡：4 位分组（4×4=16），保留末 4 */
    expect_pii("6222 0212 3456 7890", "**** **** **** 7890");
    /* 手机：11 位 13x 开头，保留前 3 + 末 4 */
    expect_pii("电话 13812345678", "电话 138****5678");
    /* 身份证 18 位：保留前 6 + 末 4 */
    expect_pii("110101199001011234", "110101********1234");
    /* 日期不误伤 */
    expect_pii("2026-11-22 12:34:56", "2026-11-22 12:34:56");
    /* 邮箱：local 保留首字符（domain 保留） */
    expect_pii("联系 a@b.com 或 x.y@ex.org", "联系 a@b.com 或 x**@ex.org");

    /* 键名黑名单：user_id 被丢弃，draft_token 保留（opaque 不脱敏） */
    {
        char* masked =
            ai_mask_tool_result("propose_daily_expense",
                                "{\"user_id\":7,\"draft_token\":\"abc123\",\"amount\":100}");
        assert(masked);
        csilk_json_t* j = csilk_json_parse(masked);
        assert(j);
        assert(csilk_json_get(j, "user_id") == NULL);
        assert(csilk_json_get(j, "draft_token"));
        assert(strcmp(csilk_json_get_string(j, "draft_token"), "abc123") == 0);
        csilk_json_free(j);
        free(masked);
    }

    /* 金额分级：默认保留；MINEFOLIO_AI_MASK_AMOUNTS=1 时量化到 1 位有效数字 */
    {
        const char* raw = "{\"total_assets\":600000.0,\"current_value\":1.2,\"savings_rate_pct\":10.5}";
        setenv("MINEFOLIO_AI_MASK_AMOUNTS", "0", 1);
        char* m0 = ai_mask_tool_result("get_summary", raw);
        assert(m0);
        csilk_json_t* j0 = csilk_json_parse(m0);
        assert(j0);
        assert(fabs(csilk_json_get_number(j0, "total_assets") - 600000.0) < 1e-6);
        csilk_json_free(j0);
        free(m0);

        setenv("MINEFOLIO_AI_MASK_AMOUNTS", "1", 1);
        char* m1 = ai_mask_tool_result("get_summary", raw);
        assert(m1);
        csilk_json_t* j1 = csilk_json_parse(m1);
        assert(j1);
        double ta = csilk_json_get_number(j1, "total_assets");
        assert(ta == 600000.0 || ta == 600000.0); /* 1 位有效数字 */
        double cv = csilk_json_get_number(j1, "current_value");
        assert(cv == 1.0 || cv == 2.0); /* 1.2 → 1 */
        /* pct 不量化 */
        assert(fabs(csilk_json_get_number(j1, "savings_rate_pct") - 10.5) < 1e-6);
        csilk_json_free(j1);
        free(m1);
        unsetenv("MINEFOLIO_AI_MASK_AMOUNTS");
    }

    /* 无 PII 且默认金额模式 → 逐字节不变 */
    {
        const char* raw = "{\"total\":3,\"assets\":[{\"name\":\"茅台\"}]}";
        char* m = ai_mask_tool_result("get_assets", raw);
        assert(m);
        assert(strcmp(m, raw) == 0);
        free(m);
    }

    /* 隐私模式解析、序列化与单调递增校验 */
    assert(ai_privacy_mode_parse(NULL) == AI_PRIVACY_FULL);
    assert(ai_privacy_mode_parse("full") == AI_PRIVACY_FULL);
    assert(ai_privacy_mode_parse("quantized") == AI_PRIVACY_QUANTIZED);
    assert(ai_privacy_mode_parse("ratio_only") == AI_PRIVACY_RATIO_ONLY);
    assert(strcmp(ai_privacy_mode_to_string(AI_PRIVACY_RATIO_ONLY), "ratio_only") == 0);
    assert(ai_privacy_mode_effective(AI_PRIVACY_RATIO_ONLY, AI_PRIVACY_FULL, AI_PRIVACY_FULL) ==
           AI_PRIVACY_RATIO_ONLY);
    assert(ai_privacy_mode_effective(AI_PRIVACY_FULL, AI_PRIVACY_QUANTIZED, AI_PRIVACY_FULL) ==
           AI_PRIVACY_QUANTIZED);
    assert(ai_privacy_mode_effective(AI_PRIVACY_FULL, AI_PRIVACY_QUANTIZED, AI_PRIVACY_RATIO_ONLY) ==
           AI_PRIVACY_RATIO_ONLY);

    /* AI_PRIVACY_RATIO_ONLY：彻底删除金额与数量侧信道，同时自动注入数组 weight_pct */
    {
        const char* raw =
            "{\"total_assets\":100000,\"monthly_limit\":5000,"
            "\"assets\":["
            "{\"id\":1,\"name\":\"现金账户\",\"current_value\":25000,\"quantity\":1,\"fee\":5},"
            "{\"id\":2,\"name\":\"沪深300ETF\",\"current_value\":75000,\"quantity\":1500,\"avg_buy_price\":45.2,\"cost_basis\":67800}"
            "]}";
        char* masked = ai_mask_tool_result_ex("get_assets", raw, AI_PRIVACY_RATIO_ONLY);
        assert(masked);
        csilk_json_t* j = csilk_json_parse(masked);
        assert(j);
        assert(csilk_json_get(j, "total_assets") == NULL);
        assert(csilk_json_get(j, "monthly_limit") == NULL);
        const csilk_json_t* arr = csilk_json_get(j, "assets");
        assert(arr && csilk_json_array_size(arr) == 2);
        const csilk_json_t* a0 = csilk_json_array_get(arr, 0);
        const csilk_json_t* a1 = csilk_json_array_get(arr, 1);
        assert(csilk_json_get(a0, "current_value") == NULL);
        assert(csilk_json_get(a0, "quantity") == NULL);
        assert(csilk_json_get(a0, "fee") == NULL);
        assert(csilk_json_get(a1, "cost_basis") == NULL);
        assert(csilk_json_get(a1, "avg_buy_price") == NULL);
        assert(fabs(csilk_json_get_number(a0, "weight_pct") - 25.0) < 0.01);
        assert(fabs(csilk_json_get_number(a1, "weight_pct") - 75.0) < 0.01);
        csilk_json_free(j);
        free(masked);
    }

    /* 纯无状态计算器工具在 ratio_only 下不破坏返回结果 */
    {
        const char* calc = "{\"final_balance\":12000,\"total_interest\":2000}";
        char*       out =
            ai_mask_tool_result_ex("calculate_compound_interest", calc, AI_PRIVACY_RATIO_ONLY);
        assert(out && strcmp(out, calc) == 0);
        free(out);
    }

    /* 原地脱敏（in == out）不应触发 memcpy 重叠 UB */
    {
        char buf[128] = "卡号 6222021234567890 联系 x.y@ex.org";
        ai_mask_pii_text(buf, buf, sizeof(buf));
        assert(strcmp(buf, "卡号 ************7890 联系 x**@ex.org") == 0);
    }

    /* Stage B：工作流扩展金额键量化 + ADR-006 字符串金额量化 + ratio_only 权重注入 */
    {
        const char* wf_raw =
            "{\"budget\":12345.67,\"projected\":\"9876.54\",\"cur_total\":4500.0,"
            "\"assets\":["
            "{\"name\":\"现金\",\"current_value\":\"25000.00\"},"
            "{\"name\":\"国债\",\"current_value\":\"75000.00\"}"
            "]}";
        char* qm = ai_mask_workflow_context_ex("wf_budget_guard", wf_raw, AI_PRIVACY_QUANTIZED);
        assert(qm);
        csilk_json_t* qj = csilk_json_parse(qm);
        assert(qj);
        assert(fabs(csilk_json_get_number(qj, "budget") - 10000.0) < 1e-6);
        assert(strcmp(csilk_json_get_string(qj, "projected"), "10000") == 0);
        assert(fabs(csilk_json_get_number(qj, "cur_total") - 5000.0) < 1e-6);
        csilk_json_free(qj);
        free(qm);

        char* rm = ai_mask_workflow_context_ex("wf_budget_guard", wf_raw, AI_PRIVACY_RATIO_ONLY);
        assert(rm);
        csilk_json_t* rj = csilk_json_parse(rm);
        assert(rj);
        assert(csilk_json_get(rj, "budget") == NULL);
        assert(csilk_json_get(rj, "projected") == NULL);
        assert(csilk_json_get(rj, "cur_total") == NULL);
        const csilk_json_t* arr = csilk_json_get(rj, "assets");
        assert(arr && csilk_json_array_size(arr) == 2);
        const csilk_json_t* e0 = csilk_json_array_get(arr, 0);
        const csilk_json_t* e1 = csilk_json_array_get(arr, 1);
        assert(csilk_json_get(e0, "current_value") == NULL);
        assert(fabs(csilk_json_get_number(e0, "weight_pct") - 25.0) < 0.01);
        assert(fabs(csilk_json_get_number(e1, "weight_pct") - 75.0) < 0.01);
        csilk_json_free(rj);
        free(rm);
    }

    /* Stage 3：expected_amount 量化、RATIO_ONLY 丢弃以及数组权重注入 */
    {
        const char* sched_raw =
            "{\"schedules\":[{\"name\":\"房租\",\"expected_amount\":2000},"
            "{\"name\":\"水电\",\"expected_amount\":6000}]}";
        char* qm = ai_mask_tool_result_ex("get_cashflow_schedules", sched_raw, AI_PRIVACY_QUANTIZED);
        assert(qm);
        csilk_json_t* qj = csilk_json_parse(qm);
        assert(qj);
        const csilk_json_t* qarr = csilk_json_get(qj, "schedules");
        assert(qarr && csilk_json_array_size(qarr) == 2);
        assert(fabs(csilk_json_get_number(csilk_json_array_get(qarr, 0), "expected_amount") - 2000.0) < 1e-6);
        csilk_json_free(qj);
        free(qm);

        char* rm = ai_mask_tool_result_ex("get_cashflow_schedules", sched_raw, AI_PRIVACY_RATIO_ONLY);
        assert(rm);
        csilk_json_t* rj = csilk_json_parse(rm);
        assert(rj);
        const csilk_json_t* rarr = csilk_json_get(rj, "schedules");
        assert(rarr && csilk_json_array_size(rarr) == 2);
        const csilk_json_t* s0 = csilk_json_array_get(rarr, 0);
        const csilk_json_t* s1 = csilk_json_array_get(rarr, 1);
        assert(csilk_json_get(s0, "expected_amount") == NULL);
        assert(fabs(csilk_json_get_number(s0, "weight_pct") - 25.0) < 0.01);
        assert(fabs(csilk_json_get_number(s1, "weight_pct") - 75.0) < 0.01);
        csilk_json_free(rj);
        free(rm);
    }

    printf("test_ai_mask passed\n");
    return 0;
}
