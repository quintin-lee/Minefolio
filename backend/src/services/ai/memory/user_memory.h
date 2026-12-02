/**
 * @file user_memory.h
 * @brief 长期个人财务记忆净化、键名规范化与运行时上下文格式化
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 校验记忆类型（profile / preference / rule / fact）
 */
bool ai_user_memory_validate_kind(const char* kind);

/**
 * @brief 规范化记忆键名（raw_key 为空或非 ASCII 时根据标题生成确定性 mem_<hash>）
 */
void ai_user_memory_normalize_key(const char* raw_key,
                                  const char* fallback_title,
                                  char*       out,
                                  size_t      out_sz);

/**
 * @brief 对记忆文本进行提示注入清洗（移除控制字符、压缩空白并转义标记围栏）
 */
void ai_user_memory_sanitize_text(const char* in, char* out, size_t out_sz);

/**
 * @brief 加载并格式化用户长期财务记忆，注入到受控运行时上下文中
 * @return 写入字节数（不含结尾 NUL）；无启用记忆或出错返回 0
 */
size_t ai_user_memory_format_prompt(
    void* pool, int64_t user_id, int64_t ledger_id, char* out_buf, size_t out_sz);

/**
 * @brief 基于当前查询词相关性排序（rule/profile/账本权重 + 关键词重合）并截取 Top-K 长期记忆
 */
size_t ai_user_memory_format_prompt_for_query(void*       pool,
                                              int64_t     user_id,
                                              int64_t     ledger_id,
                                              const char* query,
                                              size_t      max_items,
                                              char*       out_buf,
                                              size_t      out_sz);

#ifdef __cplusplus
}
#endif
