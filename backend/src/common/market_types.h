#pragma once

/**
 * @file market_types.h
 * @brief 市场行情与证券搜索数据模型定义
 *
 * 定义证券资产的实时/历史行情报价（market_quote_t）、
 * 代码搜索结果条目（market_search_item_t）以及市场数据源全局同步配置（market_settings_t）。
 */

#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>
#include <string.h>

/**
 * @struct market_quote_t
 * @brief 资产行情报价数据模型
 */
typedef struct {
    char   symbol[64];     /**< 标的代码（如 "AAPL", "00700.HK", "600519.SH"） */
    char   name[128];      /**< 标的名称/公司简称 */
    char   source[32];     /**< 行情数据来源通道（如 "sina", "tencent", "alphavantage" 等） */
    double current_price;  /**< 最新成交价 */
    double change_amount;  /**< 当日涨跌额 */
    double change_percent; /**< 当日涨跌幅百分比（如 2.35 表示 +2.35%） */
    double open_price;     /**< 当日开盘价 */
    double high_price;     /**< 当日最高价 */
    double low_price;      /**< 当日最低价 */
    double prev_close;     /**< 昨收价 */
    char   currency[16];   /**< 标的计价货币代码（如 "CNY", "USD", "HKD"） */
    char   quote_time[32]; /**< 行情报价产生或更新时间戳 */
    double sparkline[12];  /**< 真实分时/近期点位序列 */
    int    sparkline_count;/**< sparkline 有效点数 */
    char   nav_date[16];      /**< 净值/交易日期 YYYY-MM-DD */
    char   prev_nav_date[16]; /**< 上一确认净值日期 YYYY-MM-DD（基金 jzrq） */
    bool   is_estimated;      /**< true=盘中估算净值（基金 gsz），false=正式确认净值/行情价 */
} market_quote_t;

static inline bool
mf_extract_ymd(const char* src, char out[16])
{
    if (!out) {
        return false;
    }
    out[0] = '\0';
    if (!src || strlen(src) < 10) {
        return false;
    }
    if (isdigit((unsigned char)src[0]) && isdigit((unsigned char)src[1]) &&
        isdigit((unsigned char)src[2]) && isdigit((unsigned char)src[3]) && src[4] == '-' &&
        isdigit((unsigned char)src[5]) && isdigit((unsigned char)src[6]) && src[7] == '-' &&
        isdigit((unsigned char)src[8]) && isdigit((unsigned char)src[9])) {
        memcpy(out, src, 10);
        out[10] = '\0';
        return true;
    }
    return false;
}

static inline bool
mf_ymd_in_range(const char* d, const char* start_date, const char* end_date)
{
    if (!d || strlen(d) < 10) {
        return false;
    }
    if (start_date && start_date[0] && strncmp(d, start_date, 10) < 0) {
        return false;
    }
    if (end_date && end_date[0] && strncmp(d, end_date, 10) > 0) {
        return false;
    }
    return true;
}

/**
 * @struct market_history_bar_t
 * @brief 证券/基金/黄金历史日净值或未复权日收盘价记录
 */
typedef struct {
    char   date[16];     /**< 交易/净值日期 YYYY-MM-DD */
    double close_price;  /**< 收盘价/单位净值（不复权真实价） */
    double prev_close;   /**< 上一交易日收盘价/净值（0 表示由前一条推导） */
    char   currency[16]; /**< 行情币种（CNY/HKD/USD/...） */
} market_history_bar_t;

/**
 * @struct market_search_item_t
 * @brief 证券代码搜索候选项模型
 */
typedef struct {
    char   symbol[64];      /**< 标的代码 */
    char   name[128];       /**< 标的名称 */
    char   source[32];      /**< 数据源 */
    char   market_desc[64]; /**< 市场板块或分类描述（如 "A股", "港股", "美股"） */
    double current_price;   /**< 搜索时刻的最新价格 */
    char   currency[16];    /**< 计价货币 */
} market_search_item_t;

/**
 * @struct market_settings_t
 * @brief 市场行情同步与网络代理系统配置模型
 */
typedef struct {
    char market_proxy[256];        /**< HTTP/HTTPS/SOCKS5 网络代理地址（用于访问境外行情源） */
    bool market_auto_sync;         /**< 是否启用后台行情自动同步定时任务 */
    int  market_sync_interval_min; /**< 自动同步轮询间隔时间（分钟） */
    char market_sync_mode[32];     /**< 同步模式策略（如 "realtime", "daily_close"） */
} market_settings_t;

/**
 * @struct global_index_item_t
 * @brief 全球宏观大盘指数模型
 */
typedef struct {
    char   symbol[64];
    char   name[128];
    char   category[32];    /* "cn", "us", "hk", "global", "crypto" */
    char   region_flag[16]; /* "🇨🇳", "🇺🇸", "🇭🇰", "🇯🇵", "🇬🇧", "🪙" */
    double current_price;
    double change_amount;
    double change_percent;
    double open_price;
    double high_price;
    double low_price;
    double prev_close;
    char   currency[16];
    char   quote_time[32];
    double sparkline[12];
    int    sparkline_count;
} global_index_item_t;

/**
 * @struct market_clock_item_t
 * @brief 全球交易所交易钟模型
 */
typedef struct {
    char market[32];   /* "SSE_SZSE", "HKEX", "TSE", "LSE", "NYSE" */
    char name[64];     /* "A股 (沪深)", "港股", ... */
    char timezone[64]; /* "Asia/Shanghai", ... */
    char status[16];   /* "open", "closed", "pre", "after" */
    char open_time[16];
    char close_time[16];
} market_clock_item_t;
