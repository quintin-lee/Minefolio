/**
 * @file tool_router.c
 * @brief 基于意图分类的动态 AI Tool 路由与子集筛选实现
 */

#include "services/ai/tools/tool_router.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const char* name;
    uint32_t    groups;
} tool_group_entry_t;

typedef struct {
    const char* const* keywords;
    size_t             keyword_count;
    uint32_t           group_mask;
} intent_rule_t;

static const tool_group_entry_t s_tool_groups[] = {
    /* CORE */
    {"get_summary", AI_TOOL_GROUP_CORE},
    {"get_assets", AI_TOOL_GROUP_CORE},
    {"get_categories", AI_TOOL_GROUP_CORE},
    {"get_accounts", AI_TOOL_GROUP_CORE},
    {"get_current_time", AI_TOOL_GROUP_CORE},
    {"calculate_date_range", AI_TOOL_GROUP_CORE},
    {"list_user_memories", AI_TOOL_GROUP_CORE},
    {"save_user_memory", AI_TOOL_GROUP_CORE},
    {"delete_user_memory", AI_TOOL_GROUP_CORE},
    {"search_past_sessions", AI_TOOL_GROUP_CORE},
    {"list_skills", AI_TOOL_GROUP_CORE},
    {"use_skill", AI_TOOL_GROUP_CORE},

    /* EXPENSE */
    {"get_daily_expenses", AI_TOOL_GROUP_EXPENSE | AI_TOOL_GROUP_BUDGET},
    {"get_expense_by_category", AI_TOOL_GROUP_EXPENSE | AI_TOOL_GROUP_BUDGET},
    {"get_expense_by_tag", AI_TOOL_GROUP_EXPENSE},
    {"get_expense_trend", AI_TOOL_GROUP_EXPENSE | AI_TOOL_GROUP_ASSET_TX},
    {"get_tags", AI_TOOL_GROUP_EXPENSE | AI_TOOL_GROUP_META_WRITE},
    {"propose_daily_expense", AI_TOOL_GROUP_EXPENSE},
    {"propose_update_daily_expense", AI_TOOL_GROUP_EXPENSE},
    {"propose_delete_daily_expense", AI_TOOL_GROUP_EXPENSE},
    {"propose_batch_actions",
     AI_TOOL_GROUP_EXPENSE | AI_TOOL_GROUP_ASSET_TX | AI_TOOL_GROUP_TRANSFER},

    /* ASSET_TX */
    {"get_asset_detail", AI_TOOL_GROUP_ASSET_TX | AI_TOOL_GROUP_DCA},
    {"get_asset_breakdown", AI_TOOL_GROUP_ASSET_TX},
    {"get_transactions", AI_TOOL_GROUP_ASSET_TX},
    {"get_ledgers", AI_TOOL_GROUP_ASSET_TX | AI_TOOL_GROUP_META_WRITE},
    {"get_ledger_detail", AI_TOOL_GROUP_ASSET_TX | AI_TOOL_GROUP_META_WRITE},
    {"propose_create_asset", AI_TOOL_GROUP_ASSET_TX},
    {"propose_update_asset", AI_TOOL_GROUP_ASSET_TX},
    {"propose_delete_asset", AI_TOOL_GROUP_ASSET_TX},
    {"propose_transaction", AI_TOOL_GROUP_ASSET_TX},
    {"propose_update_transaction", AI_TOOL_GROUP_ASSET_TX},
    {"propose_delete_transaction", AI_TOOL_GROUP_ASSET_TX},

    /* TRANSFER */
    {"propose_transfer", AI_TOOL_GROUP_TRANSFER},

    /* BUDGET */
    {"get_budget_status", AI_TOOL_GROUP_BUDGET},
    {"propose_set_budget", AI_TOOL_GROUP_BUDGET},
    {"propose_delete_budget", AI_TOOL_GROUP_BUDGET},

    /* DCA */
    {"get_dca_plans", AI_TOOL_GROUP_DCA},
    {"propose_create_dca_plan", AI_TOOL_GROUP_DCA},
    {"propose_update_dca_plan", AI_TOOL_GROUP_DCA},
    {"propose_toggle_dca_plan", AI_TOOL_GROUP_DCA},
    {"propose_delete_dca_plan", AI_TOOL_GROUP_DCA},

    /* CASHFLOW */
    {"get_cashflow_schedules", AI_TOOL_GROUP_CASHFLOW},
    {"get_exchange_rate", AI_TOOL_GROUP_CASHFLOW | AI_TOOL_GROUP_CALC | AI_TOOL_GROUP_ASSET_TX},

    /* GOAL */
    {"get_savings_goals", AI_TOOL_GROUP_GOAL},
    {"propose_savings_goal", AI_TOOL_GROUP_GOAL},
    {"propose_delete_savings_goal", AI_TOOL_GROUP_GOAL},

    /* CALC */
    {"analyze_financial_health", AI_TOOL_GROUP_CALC},
    {"calculate_compound_interest", AI_TOOL_GROUP_CALC},
    {"calculate_loan_repayment", AI_TOOL_GROUP_CALC},

    /* WEB_NEWS */
    {"get_market_pulse", AI_TOOL_GROUP_WEB_NEWS},
    {"web_search", AI_TOOL_GROUP_WEB_NEWS},
    {"fetch_webpage", AI_TOOL_GROUP_WEB_NEWS},

    /* META_WRITE */
    {"propose_create_category", AI_TOOL_GROUP_META_WRITE},
    {"propose_create_tag", AI_TOOL_GROUP_META_WRITE},
};

static bool
contains_ci(const char* haystack, const char* needle)
{
    if (!haystack || !needle || !needle[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char* p = haystack; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool
matches_any_keyword(const char* text, const char* const* keywords, size_t count)
{
    if (!text || !text[0]) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (contains_ci(text, keywords[i])) {
            return true;
        }
    }
    return false;
}

static uint32_t
lookup_tool_groups(const char* name)
{
    if (!name || !name[0]) {
        return AI_TOOL_GROUP_ALL; /* fail-open */
    }
    if (strncmp(name, "mcp:", 4) == 0) {
        return AI_TOOL_GROUP_CORE; /* always keep external MCP tools */
    }
    size_t n = sizeof(s_tool_groups) / sizeof(s_tool_groups[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(s_tool_groups[i].name, name) == 0) {
            return s_tool_groups[i].groups;
        }
    }
    return AI_TOOL_GROUP_ALL; /* fail-open for any newly added unmapped tool */
}

bool
ai_tool_router_is_enabled(void)
{
    const char* env = getenv("MINEFOLIO_AI_TOOL_ROUTING");
    if (!env || !env[0]) {
        return true;
    }
    if (strcmp(env, "0") == 0 || strcasecmp(env, "false") == 0 || strcasecmp(env, "off") == 0) {
        return false;
    }
    return true;
}

uint32_t
ai_tool_router_classify_intent(const char* user_prompt, const char* runtime_context)
{
    if (!user_prompt || !user_prompt[0]) {
        return AI_TOOL_GROUP_ALL;
    }

    static const char* const kw_broad[] = {
        "综合",     "全面",       "体检",          "复盘",       "总结",
        "整体",     "所有",       "全部",          "诊断",       "overview",
        "full review", "health check", "diagnos", "summarize all",
    };
    if (matches_any_keyword(user_prompt, kw_broad, sizeof(kw_broad) / sizeof(kw_broad[0]))) {
        return AI_TOOL_GROUP_ALL;
    }

    static const char* const kw_expense[] = {
        "记账",   "记一笔", "支出",           "消费",         "花了",    "花掉",    "买菜",
        "午饭",   "晚饭",   "早餐",           "咖啡",         "餐饮",    "日常",    "报销",
        "小票",   "账单",   "标签",           "批量",         "收入",    "工资",    "expense",
        "spend",  "receipt", "daily-expenses", "daily_expense",
    };
    static const char* const kw_asset_tx[] = {
        "资产",      "持仓",  "股票",  "基金",      "债券",        "黄金",     "加密",
        "比特币",    "买入",  "卖出",  "加仓",      "减仓",        "净值",     "市值",
        "盈亏",      "收益",  "交易",  "负债",      "信用卡",      "账户",     "估值",
        "holding",   "asset", "stock", "fund",      "portfolio",   "transaction", "/holdings",
        "/assets",   "/transactions",
    };
    static const char* const kw_transfer[] = {
        "转账", "转入", "转出", "调拨", "还款", "提现", "充值", "划转", "transfer", "repay",
    };
    static const char* const kw_budget[] = {
        "预算", "超支", "限额", "budget",
    };
    static const char* const kw_dca[] = {
        "定投", "止盈", "定期投", "dca", "/plans",
    };
    static const char* const kw_cashflow[] = {
        "现金流", "股息", "分红", "利息", "房租", "到期", "排期", "cashflow", "dividend", "/plans",
    };
    static const char* const kw_goal[] = {
        "目标", "储蓄", "存钱", "攒钱", "心愿", "goal", "saving", "/plans",
    };
    static const char* const kw_calc[] = {
        "复利",      "月供",   "等额本息", "贷款",    "房贷",     "车贷",
        "健康分",    "备用金", "汇率",     "换算",    "美元",     "港币",
        "日元",      "欧元",   "外汇",     "compound", "loan",    "mortgage",
        "exchange rate", "forex", "/market",
    };
    static const char* const kw_web_news[] = {
        "搜索",   "联网", "新闻", "脉搏", "资讯", "最新", "股价",  "金价",    "宏观",
        "网页",   "http://", "https://", "search", "news", "pulse", "/news", "/market",
    };
    static const char* const kw_meta_write[] = {
        "新建分类", "添加分类", "创建分类", "新建标签", "添加标签",
        "创建标签", "账本",     "category", "ledger",   "/categories",
    };

    const intent_rule_t rules[] = {
        {kw_expense, sizeof(kw_expense) / sizeof(kw_expense[0]), AI_TOOL_GROUP_EXPENSE},
        {kw_asset_tx, sizeof(kw_asset_tx) / sizeof(kw_asset_tx[0]), AI_TOOL_GROUP_ASSET_TX},
        {kw_transfer, sizeof(kw_transfer) / sizeof(kw_transfer[0]), AI_TOOL_GROUP_TRANSFER},
        {kw_budget, sizeof(kw_budget) / sizeof(kw_budget[0]), AI_TOOL_GROUP_BUDGET},
        {kw_dca, sizeof(kw_dca) / sizeof(kw_dca[0]), AI_TOOL_GROUP_DCA},
        {kw_cashflow, sizeof(kw_cashflow) / sizeof(kw_cashflow[0]), AI_TOOL_GROUP_CASHFLOW},
        {kw_goal, sizeof(kw_goal) / sizeof(kw_goal[0]), AI_TOOL_GROUP_GOAL},
        {kw_calc, sizeof(kw_calc) / sizeof(kw_calc[0]), AI_TOOL_GROUP_CALC},
        {kw_web_news, sizeof(kw_web_news) / sizeof(kw_web_news[0]), AI_TOOL_GROUP_WEB_NEWS},
        {kw_meta_write, sizeof(kw_meta_write) / sizeof(kw_meta_write[0]), AI_TOOL_GROUP_META_WRITE},
    };

    uint32_t matched_bits = 0;
    size_t   rule_count = sizeof(rules) / sizeof(rules[0]);
    for (size_t i = 0; i < rule_count; i++) {
        if (matches_any_keyword(user_prompt, rules[i].keywords, rules[i].keyword_count) ||
            matches_any_keyword(runtime_context, rules[i].keywords, rules[i].keyword_count)) {
            matched_bits |= rules[i].group_mask;
        }
    }

    if (matched_bits == 0) {
        return AI_TOOL_GROUP_ALL;
    }
    return AI_TOOL_GROUP_CORE | matched_bits;
}

csilk_ai_tool_t*
ai_tool_router_select(const csilk_ai_tool_t* all_tools,
                      size_t                 all_count,
                      const char*            user_prompt,
                      const char*            runtime_context,
                      size_t*                out_count)
{
    if (out_count) {
        *out_count = 0;
    }
    if (!all_tools || all_count == 0 || !ai_tool_router_is_enabled()) {
        return NULL;
    }

    uint32_t active_mask = ai_tool_router_classify_intent(user_prompt, runtime_context);
    if (active_mask == AI_TOOL_GROUP_ALL) {
        return NULL;
    }

    size_t kept = 0;
    for (size_t i = 0; i < all_count; i++) {
        uint32_t g = lookup_tool_groups(all_tools[i].function.name);
        if ((g & active_mask) != 0) {
            kept++;
        }
    }

    if (kept == 0 || kept == all_count) {
        return NULL;
    }

    csilk_ai_tool_t* subset = (csilk_ai_tool_t*)malloc(sizeof(csilk_ai_tool_t) * kept);
    if (!subset) {
        return NULL;
    }

    size_t idx = 0;
    for (size_t i = 0; i < all_count; i++) {
        uint32_t g = lookup_tool_groups(all_tools[i].function.name);
        if ((g & active_mask) != 0) {
            subset[idx++] = all_tools[i];
        }
    }

    if (out_count) {
        *out_count = idx;
    }
    return subset;
}
