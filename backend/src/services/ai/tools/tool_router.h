/**
 * @file tool_router.h
 * @brief 基于意图的动态 AI Tool 路由与子集裁剪
 */
#pragma once

#include "csilk/drivers/ai.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AI_TOOL_GROUP_CORE       (1u << 0)
#define AI_TOOL_GROUP_EXPENSE    (1u << 1)
#define AI_TOOL_GROUP_ASSET_TX   (1u << 2)
#define AI_TOOL_GROUP_TRANSFER   (1u << 3)
#define AI_TOOL_GROUP_BUDGET     (1u << 4)
#define AI_TOOL_GROUP_DCA        (1u << 5)
#define AI_TOOL_GROUP_CASHFLOW   (1u << 6)
#define AI_TOOL_GROUP_GOAL       (1u << 7)
#define AI_TOOL_GROUP_CALC       (1u << 8)
#define AI_TOOL_GROUP_WEB_NEWS   (1u << 9)
#define AI_TOOL_GROUP_META_WRITE (1u << 10)
#define AI_TOOL_GROUP_ALL        0xFFFFFFFFu

/**
 * @brief 检查环境变量是否启用了动态工具路由（默认启用，MINEFOLIO_AI_TOOL_ROUTING=0/false/off 关闭）
 */
bool ai_tool_router_is_enabled(void);

/**
 * @brief 根据用户输入与非持久化运行时页面上下文计算目标工具分组位掩码
 */
uint32_t ai_tool_router_classify_intent(const char* user_prompt, const char* runtime_context);

/**
 * @brief 按意图从全量工具列表中筛选浅拷贝子集（自动保留 CORE、mcp:* 及未映射工具）
 *
 * @return 新分配的 csilk_ai_tool_t 数组（调用方仅需 free() 返回指针，不得释放内部字段），
 *         或 NULL（当禁用、回退全量 AI_TOOL_GROUP_ALL、或筛选数量与全量一致时）。
 */
csilk_ai_tool_t* ai_tool_router_select(const csilk_ai_tool_t* all_tools,
                                       size_t                 all_count,
                                       const char*            user_prompt,
                                       const char*            runtime_context,
                                       size_t*                out_count);

#ifdef __cplusplus
}
#endif
