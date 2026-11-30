#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/**
 * @file cron_parser.h
 * @brief 标准 5 段 cron 表达式的解析与下次触发时间计算接口
 */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 解析后的 cron 表达式（各字段以位掩码表示可取值集合）
 */
typedef struct {
    uint64_t minutes;       /**< 分钟掩码 bit 0-59 */
    uint32_t hours;         /**< 小时掩码 bit 0-23 */
    uint32_t days_of_month; /**< 日期掩码 bit 1-31 */
    uint16_t months;        /**< 月份掩码 bit 1-12 */
    uint8_t  days_of_week;  /**< 星期掩码 bit 0-6（0=周日，1=周一，...，6=周六） */
    bool     dom_star;      /**< 日期字段是否为 '*'（影响 dom/dow 或语义） */
    bool     dow_star;      /**< 星期字段是否为 '*' */
} cron_expr_t;

/**
 * @brief 解析标准 5 段 cron 表达式："<分> <时> <日> <月> <周>"
 *
 * @param expr       表达式字符串
 * @param out_parsed 输出解析结果，不可为 NULL
 * @return 0 成功；-1 表达式非法（字段数不为 5 或值越界）
 */
int cron_parse_expr(const char* expr, cron_expr_t* out_parsed);

/**
 * @brief 计算严格晚于 after_time 的下一次匹配时间
 *
 * @param parsed     已解析的表达式
 * @param after_time 基准时间
 * @return 下一次触发的 time_t；5 年内无匹配或参数非法返回 (time_t)-1
 */
time_t cron_next_after(const cron_expr_t* parsed, time_t after_time);

/**
 * @brief 便捷函数：解析表达式 → 计算下次时间 → 格式化为本地时间字符串
 *
 * 输出格式为 "YYYY-MM-DD HH:MM:SS"，缓冲区至少 20 字节。
 *
 * @param expr       表达式字符串
 * @param after_time 基准时间
 * @param out_buf    输出缓冲区
 * @param buf_len    缓冲区容量
 * @return 0 成功；-1 表达式非法、无匹配或缓冲区不足
 */
int cron_format_next_str(const char* expr, time_t after_time, char* out_buf, size_t buf_len);

#ifdef __cplusplus
}
#endif
