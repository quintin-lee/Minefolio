#include "core/scheduler/scheduler_events.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/**
 * @file scheduler_events.c
 * @brief 市场事件总线实现（进程内单例，互斥锁保护）
 *
 * 用两个定长数组分别保存「事件键冷却表」和「订阅者列表」，全部访问受
 * s_events_lock 保护。发布事件时先在锁内快照订阅者列表，再在锁外逐个回调，
 * 避免回调中再次订阅/发布造成死锁。冷却表满时覆盖第 0 项（简单淘汰策略）。
 */

#define MAX_COOLDOWN_ENTRIES 256
#define MAX_SUBSCRIBERS 16

/** 冷却表条目：事件键 + 上次触发时间 */
typedef struct {
    char   key[128];       /**< 事件唯一键 */
    time_t last_triggered; /**< 上次触发的 Unix 时间戳 */
} cooldown_entry_t;

static cooldown_entry_t           s_cooldowns[MAX_COOLDOWN_ENTRIES]; /**< 冷却表 */
static int                        s_num_cooldowns = 0;            /**< 冷却表当前条目数 */
static scheduler_event_listener_t s_subscribers[MAX_SUBSCRIBERS]; /**< 监听器数组 */
static void*                      s_sub_data[MAX_SUBSCRIBERS];    /**< 各监听器上下文 */
static int                        s_num_subscribers = 0;          /**< 当前订阅者数 */
static pthread_mutex_t            s_events_lock = PTHREAD_MUTEX_INITIALIZER; /**< 全局锁 */

/**
 * @brief 检查并更新事件冷却状态
 *
 * 在锁内查找 key：若存在且距上次触发不足 cooldown_sec 则返回 false；
 * 否则更新时间戳返回 true。key 不存在时插入新条目；表满则覆盖第 0 项。
 *
 * @param key          事件唯一键（非空）
 * @param cooldown_sec 冷却秒数（<=0 时取默认 4 小时）
 * @return true 表示允许触发；false 表示键为空或仍在冷却期
 */
bool
scheduler_event_check_and_update_cooldown(const char* key, int cooldown_sec)
{
    if (!key || !*key) {
        return false;
    }
    if (cooldown_sec <= 0) {
        cooldown_sec = SCHEDULER_DEFAULT_COOLDOWN_SEC;
    }

    time_t now = time(NULL);

    pthread_mutex_lock(&s_events_lock);

    /* 查找已有键，同时记录首个已过期槽与最旧槽以便表满淘汰 */
    int    expired_idx = -1;
    int    oldest_idx = 0;
    time_t oldest_ts = (s_num_cooldowns > 0) ? s_cooldowns[0].last_triggered : now;
    for (int i = 0; i < s_num_cooldowns; i++) {
        if (strcmp(s_cooldowns[i].key, key) == 0) {
            if (now - s_cooldowns[i].last_triggered < cooldown_sec) {
                pthread_mutex_unlock(&s_events_lock);
                return false; /* 仍在冷却期内 */
            }
            s_cooldowns[i].last_triggered = now;
            pthread_mutex_unlock(&s_events_lock);
            return true;
        }
        if (expired_idx < 0 && now - s_cooldowns[i].last_triggered >= cooldown_sec) {
            expired_idx = i;
        }
        if (s_cooldowns[i].last_triggered < oldest_ts) {
            oldest_ts = s_cooldowns[i].last_triggered;
            oldest_idx = i;
        }
    }

    /* 未找到：插入新条目；表满优先淘汰已过期槽，否则淘汰最旧槽 */
    if (s_num_cooldowns < MAX_COOLDOWN_ENTRIES) {
        snprintf(s_cooldowns[s_num_cooldowns].key, sizeof(s_cooldowns[0].key), "%s", key);
        s_cooldowns[s_num_cooldowns].last_triggered = now;
        s_num_cooldowns++;
    } else {
        int evict = (expired_idx >= 0) ? expired_idx : oldest_idx;
        snprintf(s_cooldowns[evict].key, sizeof(s_cooldowns[0].key), "%s", key);
        s_cooldowns[evict].last_triggered = now;
    }

    pthread_mutex_unlock(&s_events_lock);
    return true;
}

/**
 * @brief 注册事件监听器（去重）
 *
 * listener 为 NULL 直接忽略；若相同 listener + user_data 已存在则不重复添加。
 * 达到 MAX_SUBSCRIBERS 后新订阅会被静默丢弃。
 *
 * @param listener  监听函数
 * @param user_data 不透明上下文
 */
void
scheduler_event_subscribe(scheduler_event_listener_t listener, void* user_data)
{
    if (!listener) {
        return;
    }

    pthread_mutex_lock(&s_events_lock);
    for (int i = 0; i < s_num_subscribers; i++) {
        if (s_subscribers[i] == listener && s_sub_data[i] == user_data) {
            pthread_mutex_unlock(&s_events_lock);
            return;
        }
    }

    if (s_num_subscribers < MAX_SUBSCRIBERS) {
        s_subscribers[s_num_subscribers] = listener;
        s_sub_data[s_num_subscribers] = user_data;
        s_num_subscribers++;
    }
    pthread_mutex_unlock(&s_events_lock);
}

/**
 * @brief 发布价格异动事件
 *
 * 冷却键为 "spike_<symbol>_<asset_id>"；通过冷却检查后，在锁内快照订阅者
 * 列表，锁外逐个回调 SCHEDULER_EVENT_PRICE_SPIKE，val 为涨跌幅百分比。
 *
 * @param asset_id    资产 ID
 * @param symbol      标的代码（NULL 时用 "unknown"）
 * @param change_pct  涨跌幅百分比
 */
void
scheduler_event_publish_price_spike(int64_t asset_id, const char* symbol, double change_pct)
{
    char key[128];
    snprintf(key, sizeof(key), "spike_%s_%lld", symbol ? symbol : "unknown", (long long)asset_id);

    if (!scheduler_event_check_and_update_cooldown(key, SCHEDULER_DEFAULT_COOLDOWN_SEC)) {
        return; /* 冷却期内，跳过 */
    }

    /* 在锁内快照订阅者，锁外回调，避免回调重入死锁 */
    pthread_mutex_lock(&s_events_lock);
    int                        count = s_num_subscribers;
    scheduler_event_listener_t subs[MAX_SUBSCRIBERS];
    void*                      datas[MAX_SUBSCRIBERS];
    for (int i = 0; i < count; i++) {
        subs[i] = s_subscribers[i];
        datas[i] = s_sub_data[i];
    }
    pthread_mutex_unlock(&s_events_lock);

    for (int i = 0; i < count; i++) {
        if (subs[i]) {
            subs[i](SCHEDULER_EVENT_PRICE_SPIKE, symbol ? symbol : "", change_pct, datas[i]);
        }
    }
}

/**
 * @brief 发布市场关闭事件
 *
 * 冷却键为 "market_closed_<market_code>"；回调时 val 固定为 0.0。
 *
 * @param market_code 市场代码（NULL 时用 "ALL"）
 */
void
scheduler_event_publish_market_closed(const char* market_code)
{
    char key[128];
    snprintf(key, sizeof(key), "market_closed_%s", market_code ? market_code : "ALL");

    if (!scheduler_event_check_and_update_cooldown(key, SCHEDULER_DEFAULT_COOLDOWN_SEC)) {
        return; /* 冷却期内，跳过 */
    }

    pthread_mutex_lock(&s_events_lock);
    int                        count = s_num_subscribers;
    scheduler_event_listener_t subs[MAX_SUBSCRIBERS];
    void*                      datas[MAX_SUBSCRIBERS];
    for (int i = 0; i < count; i++) {
        subs[i] = s_subscribers[i];
        datas[i] = s_sub_data[i];
    }
    pthread_mutex_unlock(&s_events_lock);

    for (int i = 0; i < count; i++) {
        if (subs[i]) {
            subs[i](SCHEDULER_EVENT_MARKET_CLOSED, market_code ? market_code : "", 0.0, datas[i]);
        }
    }
}

/**
 * @brief 清空订阅者与冷却状态
 *
 * 只把计数归零（不逐项清理内容），下次订阅/触发会覆盖旧槽位。
 * 用于单元测试间隔离或进程关闭。
 */
void
scheduler_event_reset(void)
{
    pthread_mutex_lock(&s_events_lock);
    s_num_cooldowns = 0;
    s_num_subscribers = 0;
    pthread_mutex_unlock(&s_events_lock);
}
