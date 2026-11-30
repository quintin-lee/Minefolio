#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/**
 * @file scheduler_events.h
 * @brief 调度器内部市场事件总线（发布/订阅 + 冷却去重）
 *
 * 行情刷新任务在检测到价格异动或市场关闭时发布事件，订阅者（如 AI 新闻任务、
 * 推送服务）据此触发后续动作。事件带冷却窗口，避免同一事件被重复通知。
 */

#ifdef __cplusplus
extern "C" {
#endif

/** 事件类型：价格异动 */
#define SCHEDULER_EVENT_PRICE_SPIKE 1
/** 事件类型：市场关闭 */
#define SCHEDULER_EVENT_MARKET_CLOSED 2

/** 默认冷却时间 4 小时（240 分钟） */
#define SCHEDULER_DEFAULT_COOLDOWN_SEC 14400

/**
 * 事件监听器签名
 *
 * @param event_type 事件类型（SCHEDULER_EVENT_*）
 * @param key        事件关联的业务键（如 symbol / market_code）
 * @param val        事件数值（如涨跌幅百分比）
 * @param user_data  订阅时传入的不透明上下文
 */
typedef void (*scheduler_event_listener_t)(int         event_type,
                                           const char* key,
                                           double      val,
                                           void*       user_data);

/**
 * @brief 检查事件键是否处于冷却窗口；若不在则更新触发时间并返回 true
 *
 * @param key          事件唯一键（用于冷却去重）
 * @param cooldown_sec 冷却秒数（<=0 时使用默认值 4 小时）
 * @return true 表示可以触发（已更新 last_triggered）；false 表示仍在冷却期内
 */
bool scheduler_event_check_and_update_cooldown(const char* key, int cooldown_sec);

/**
 * @brief 订阅市场事件（相同 listener+user_data 重复订阅会被忽略）
 *
 * @param listener  监听函数
 * @param user_data 传给监听函数的不透明上下文
 */
void scheduler_event_subscribe(scheduler_event_listener_t listener, void* user_data);

/**
 * @brief 发布价格异动事件（带冷却去重）
 *
 * @param asset_id    资产 ID
 * @param symbol      标的代码
 * @param change_pct  涨跌幅百分比
 */
void scheduler_event_publish_price_spike(int64_t asset_id, const char* symbol, double change_pct);

/**
 * @brief 发布市场关闭事件（带冷却去重）
 *
 * @param market_code 市场代码（如 "CN"/"US"/"HK"）
 */
void scheduler_event_publish_market_closed(const char* market_code);

/**
 * @brief 清空所有订阅者与冷却状态（用于单测与进程关闭）
 */
void scheduler_event_reset(void);

#ifdef __cplusplus
}
#endif
