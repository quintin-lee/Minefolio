#include "services/ai/workflows/financial_health.h"
#include "services/ai/workflow/context.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double
fh_get_asset_val(const csilk_json_t* a)
{
    if (!a) {
        return 0.0;
    }
    double v = db_get_num(a, "current_value");
    if (v == 0.0) {
        v = db_get_num(a, "balance");
    }
    return v;
}

/* ========================================================================= */
/*  Workflow: Health Score (wf_health_score)                                 */
/* ========================================================================= */

static char*
step_hs_collect(csilk_db_pool_t*    pool,
                int64_t             user_id,
                const csilk_json_t* params,
                const char*         ctx_json)
{
    (void)params;
    if (!pool) {
        return strdup("{\"error\":\"db not ready\"}");
    }
    int64_t ledger_id = ai_wf_ctx_ledger_id(ctx_json);

    double liquid = 0.0;
    double total_assets = 0.0, total_debt = 0.0;

    int64_t       tot = 0;
    csilk_json_t* arr = mf_ai_repo_asset_list_ledger(pool, user_id, ledger_id, 1, 200, NULL, &tot);
    if (arr && csilk_json_is_array(arr)) {
        size_t n = csilk_json_array_size(arr);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* a = csilk_json_array_get(arr, (int)i);
            if (!a) {
                continue;
            }
            const char* typ = csilk_json_get_string(a, "asset_type")
                                  ? csilk_json_get_string(a, "asset_type")
                                  : "";
            int64_t     pid = (int64_t)db_get_num(a, "parent_id");
            if (pid != 0) {
                continue;
            }
            double v = fh_get_asset_val(a);
            if (v < 0) {
                v = -v;
            }

            int is_liab = (strcmp(typ, "loan") == 0 || strcmp(typ, "credit_card") == 0 ||
                           strcmp(typ, "other_liability") == 0);
            if (is_liab) {
                total_debt += v;
            } else {
                total_assets += v;
                if (strcmp(typ, "cash") == 0 || strcmp(typ, "bank") == 0 ||
                    strcmp(typ, "other_asset") == 0) {
                    liquid += v;
                }
            }
        }
    }
    if (arr) {
        csilk_json_free(arr);
    }

    double avg_burn = mf_ai_repo_avg_monthly_burn_ledger(pool, user_id, ledger_id);
    double avg_income = mf_ai_repo_avg_monthly_income_ledger(pool, user_id, ledger_id, true);
    double savings_rate = 0.0;
    if (avg_income > 0.0) {
        savings_rate = (avg_income - avg_burn) / avg_income * 100.0;
        if (savings_rate < 0.0) {
            savings_rate = 0.0;
        }
    }
    double emergency_months = (avg_burn > 0.0) ? (liquid / avg_burn) : (liquid > 0.0 ? 12.0 : 0.0);
    double debt_ratio = (total_assets > 0.0) ? (total_debt / total_assets * 100.0)
                                           : (total_debt > 0.0 ? 100.0 : 0.0);

    csilk_json_t* out = csilk_json_object();
    csilk_json_add_number(out, "liquid_cash", liquid);
    csilk_json_add_number(out, "total_assets", total_assets);
    csilk_json_add_number(out, "total_debt", total_debt);
    csilk_json_add_number(out, "avg_burn", avg_burn);
    csilk_json_add_number(out, "avg_income", avg_income);
    csilk_json_add_number(out, "savings_rate", savings_rate);
    csilk_json_add_number(out, "emergency_months", emergency_months);
    csilk_json_add_number(out, "debt_ratio", debt_ratio);
    size_t sl = 0;
    char*  s = csilk_json_serialize(out, &sl);
    csilk_json_free(out);
    return s ? s : strdup("{}");
}

static char*
step_hs_score(csilk_db_pool_t*    pool,
              int64_t             user_id,
              const csilk_json_t* params,
              const char*         ctx_json)
{
    (void)pool;
    (void)user_id;
    (void)params;
    csilk_json_t* ctx = NULL;
    if (ctx_json && ctx_json[0]) {
        ctx = csilk_json_parse(ctx_json);
    }
    csilk_json_t* col = ctx ? csilk_json_get(ctx, "hs_collect") : NULL;
    double        emergency = col ? db_get_num(col, "emergency_months") : 0;
    double        debt_ratio = col ? db_get_num(col, "debt_ratio") : 0;
    double        savings_rate = col ? db_get_num(col, "savings_rate") : 0;
    double        avg_income = col ? db_get_num(col, "avg_income") : 0;
    double        avg_burn = col ? db_get_num(col, "avg_burn") : 0;

    int s_liquidity = 0;
    if (emergency >= 6) {
        s_liquidity = 25;
    } else if (emergency >= 3) {
        s_liquidity = 18;
    } else if (emergency >= 1) {
        s_liquidity = 10;
    } else if (emergency >= 0.5) {
        s_liquidity = 5;
    }

    int s_debt = 0;
    if (debt_ratio < 15) {
        s_debt = 25;
    } else if (debt_ratio < 30) {
        s_debt = 18;
    } else if (debt_ratio < 50) {
        s_debt = 10;
    } else if (debt_ratio < 70) {
        s_debt = 5;
    }

    int s_savings = 0;
    if (savings_rate >= 30) {
        s_savings = 25;
    } else if (savings_rate >= 15) {
        s_savings = 18;
    } else if (savings_rate >= 5) {
        s_savings = 10;
    } else if (savings_rate >= 0) {
        s_savings = 5;
    }

    int s_discipline = 0;
    if (avg_income > 0 && avg_burn < avg_income) {
        s_discipline = 25;
    } else if (avg_income > 0 && avg_burn < avg_income * 1.1) {
        s_discipline = 12;
    } else if (avg_income <= 0 && avg_burn < 1000) {
        s_discipline = 10;
    }

    int total = s_liquidity + s_debt + s_savings + s_discipline;
    if (total > 100) {
        total = 100;
    }
    const char* grade = "D";
    if (total >= 85) {
        grade = "A";
    } else if (total >= 70) {
        grade = "B";
    } else if (total >= 50) {
        grade = "C";
    }

    csilk_json_t* out = csilk_json_object();
    csilk_json_add_number(out, "score_liquidity", (double)s_liquidity);
    csilk_json_add_number(out, "score_debt", (double)s_debt);
    csilk_json_add_number(out, "score_savings", (double)s_savings);
    csilk_json_add_number(out, "score_discipline", (double)s_discipline);
    csilk_json_add_number(out, "total_score", (double)total);
    csilk_json_add_string(out, "grade", grade);
    size_t sl2 = 0;
    char*  s = csilk_json_serialize(out, &sl2);
    csilk_json_free(out);
    if (ctx) {
        csilk_json_free(ctx);
    }
    return s ? s : strdup("{}");
}

static char*
step_hs_report(csilk_db_pool_t*    pool,
               int64_t             user_id,
               const csilk_json_t* params,
               const char*         ctx_json)
{
    (void)pool;
    (void)user_id;
    (void)params;
    csilk_json_t* ctx = NULL;
    if (ctx_json && ctx_json[0]) {
        ctx = csilk_json_parse(ctx_json);
    }
    if (!ctx) {
        return strdup("{\"markdown\":\"暂无健康分数据。\"}");
    }
    csilk_json_t* col = csilk_json_get(ctx, "hs_collect");
    csilk_json_t* sc = csilk_json_get(ctx, "hs_score");
    double        liquid = col ? db_get_num(col, "liquid_cash") : 0;
    double        assets = col ? db_get_num(col, "total_assets") : 0;
    double        debt = col ? db_get_num(col, "total_debt") : 0;
    double        burn = col ? db_get_num(col, "avg_burn") : 0;
    double        income = col ? db_get_num(col, "avg_income") : 0;
    double        sr = col ? db_get_num(col, "savings_rate") : 0;
    double        emer = col ? db_get_num(col, "emergency_months") : 0;
    double        dr = col ? db_get_num(col, "debt_ratio") : 0;
    int           total = sc ? (int)db_get_num(sc, "total_score") : 0;
    const char*   grade = sc ? csilk_json_get_string(sc, "grade") : "D";
    if (!grade) {
        grade = "D";
    }
    int sl = sc ? (int)db_get_num(sc, "score_liquidity") : 0;
    int sd = sc ? (int)db_get_num(sc, "score_debt") : 0;
    int sv = sc ? (int)db_get_num(sc, "score_savings") : 0;
    int sdi = sc ? (int)db_get_num(sc, "score_discipline") : 0;

    const char* label = "需改进";
    if (total >= 85) {
        label = "优秀";
    } else if (total >= 70) {
        label = "良好";
    } else if (total >= 50) {
        label = "一般";
    }

    char suggest[512];
    if (total >= 85) {
        snprintf(suggest, sizeof(suggest), "财务状况优秀，继续保持当前储蓄与支出节奏");
    } else if (emer < 3) {
        snprintf(
            suggest, sizeof(suggest), "优先补足应急资金至 3-6 个月支出（当前 %.1f 个月）", emer);
    } else if (dr >= 50) {
        snprintf(suggest, sizeof(suggest), "负债率偏高（%.0f%%），建议优先降低高息负债", dr);
    } else if (sr < 10) {
        snprintf(suggest, sizeof(suggest), "储蓄率偏低（%.0f%%），建议检视非必要支出", sr);
    } else {
        snprintf(suggest, sizeof(suggest), "整体良好，可优化短板维度进一步提升");
    }

    char xychart[2048];
    snprintf(xychart,
             sizeof(xychart),
             "```mermaid\n"
             "xychart-beta\n"
             "    title \"财务健康分项（满分25）\"\n"
             "    x-axis [\"流动性\",\"负债\",\"储蓄\",\"纪律\"]\n"
             "    y-axis \"分数\" 0 --> 25\n"
             "    bar [%d,%d,%d,%d]\n"
             "```\n",
             sl,
             sd,
             sv,
             sdi);

    char buf[16384];
    snprintf(buf,
             sizeof(buf),
             "### 🏥 财务健康分报告\n\n"
             "**综合得分** `%d/100` ｜ **等级** `%s` ｜ **评价** `%s`\n\n"
             "%s\n"
             "| 维度 | 得分 | 满分 | 说明 |\n"
             "| :--- | :--- | :--- | :--- |\n"
             "| 流动性 | %d | 25 | 应急 %.1f 个月 |\n"
             "| 负债 | %d | 25 | 负债率 %.0f%% |\n"
             "| 储蓄 | %d | 25 | 储蓄率 %.0f%% |\n"
             "| 纪律 | %d | 25 | 收支 %s |\n"
             "| **合计** | **%d** | **100** | **%s** |\n\n"
             "**资产** `￥%.0f` ｜ **负债** `￥%.0f` ｜ **流动现金** `￥%.0f` ｜ "
             "**月均收入** `￥%.0f` ｜ **月均支出** `￥%.0f`\n\n"
             "#### 建议\n"
             "1. %s；\n"
             "2. 每月复盘时关注最低分的维度；\n"
             "3. 目标 3 个月内提升至 %d 分以上。\n",
             total,
             grade,
             label,
             xychart,
             sl,
             emer,
             sd,
             dr,
             sv,
             sr,
             sdi,
             burn < income ? "盈余" : "赤字",
             total,
             label,
             assets,
             debt,
             liquid,
             income,
             burn,
             suggest,
             total >= 85 ? 90 : total + 10);
    csilk_json_free(ctx);
    return strdup(buf);
}

static bool
condition_hs_has_debt(csilk_db_pool_t* pool, int64_t user_id, const csilk_json_t* shared_state)
{
    (void)pool;
    (void)user_id;
    if (!shared_state) {
        return false;
    }
    const csilk_json_t* coll = csilk_json_get(shared_state, "hs_collect");
    if (!coll) {
        return false;
    }
    double total_debt = db_get_num(coll, "total_debt");
    return total_debt > 0.0;
}

static char*
step_hs_debt_deepdive(csilk_db_pool_t*    pool,
                      int64_t             user_id,
                      const csilk_json_t* params,
                      const char*         ctx_json)
{
    (void)pool;
    (void)user_id;
    (void)params;
    csilk_json_t* ctx = ctx_json ? csilk_json_parse(ctx_json) : NULL;
    double        debt = 0.0, income = 0.0;
    if (ctx) {
        const csilk_json_t* coll = csilk_json_get(ctx, "hs_collect");
        if (coll) {
            debt = db_get_num(coll, "total_debt");
            income = db_get_num(coll, "avg_income");
        }
        csilk_json_free(ctx);
    }
    double      dti = (income > 0.0) ? (debt / (income * 12.0) * 100.0) : 0.0;
    const char* risk_level = (dti > 40.0) ? "high" : ((dti > 20.0) ? "medium" : "low");

    csilk_json_t* out = csilk_json_object();
    csilk_json_add_number(out, "debt_to_annual_income_pct", dti);
    csilk_json_add_string(out, "debt_risk_level", risk_level);
    csilk_json_add_string(
        out, "recommendation", (dti > 40.0) ? "优先清偿高息负债" : "负债处于健康安全线以内");
    char* s = csilk_json_serialize(out, NULL);
    csilk_json_free(out);
    return s;
}

static const ai_workflow_graph_t g_hs_graph = {
    .id = "wf_health_score",
    .title = "财务健康分评估",
    .description =
        "从流动性/负债/储蓄/纪律四维度计算 0-100 健康分，定位短板并给出 3 个月提升路径。",
    .icon = "ph:heart",
    .node_count = 4,
    .nodes =
        {
                {"hs_collect",
             "财务数据汇聚",
             "汇聚资产负债与月均收支",
             step_hs_collect,
             NULL,
             NULL,
             1},
                {"hs_debt_deepdive",
             "负债深度诊断",
             "评估负债收入比与偿债压力",
             step_hs_debt_deepdive,
             condition_hs_has_debt,
             NULL,
             0},
                {"hs_score",
             "四维度评分",
             "流动性/负债/储蓄/纪律加权评分",
             step_hs_score,
             NULL,
             NULL,
             0},
                {"generate_report",
             "健康分报告与提升建议",
             "生成健康分雷达图与短板改进方案",
             step_hs_report,
             NULL,
             NULL,
             0},
                },
};

const ai_workflow_graph_t*
ai_workflow_health_score_get_graph(void)
{
    return &g_hs_graph;
}
