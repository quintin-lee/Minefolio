#include "services/market/quote_driver.h"
#include "services/market/quote_engine.h"
#include "csilk/csilk.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>

static bool
is_sge_gold_symbol(const char* symbol, char out_code[32])
{
    if (!symbol || !symbol[0]) {
        return false;
    }
    const char* s = symbol;
    if (strncasecmp(s, "118.", 4) == 0 || strncasecmp(s, "SGE.", 4) == 0) {
        s += 4;
    }
    char   norm[32] = {0};
    size_t j = 0;
    for (size_t i = 0; s[i] && j + 1 < sizeof(norm); i++) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c)) {
            norm[j++] = (char)toupper(c);
        }
    }
    norm[j] = '\0';
    if (strcmp(norm, "AU9999") == 0 || strcmp(norm, "AU999") == 0) {
        if (out_code) {
            snprintf(out_code, 32, "AU9999");
        }
        return true;
    }
    if (strcmp(norm, "AUTD") == 0) {
        if (out_code) {
            snprintf(out_code, 32, "AUTD");
        }
        return true;
    }
    return false;
}

static void
date_to_compact(const char* ymd, char out[16])
{
    if (!out) {
        return;
    }
    out[0] = '\0';
    if (!ymd || strlen(ymd) < 10) {
        return;
    }
    snprintf(out, 16, "%.4s%.2s%.2s", ymd, ymd + 5, ymd + 8);
}

int
driver_eastmoney_parse_search(const char* body, market_search_item_t* out_items, int max_items)
{
    if (!body || !out_items || max_items <= 0) {
        return 0;
    }

    csilk_json_t* root = csilk_json_parse(body);
    if (!root) {
        return 0;
    }

    int           found = 0;
    csilk_json_t* datas = csilk_json_get(root, "Datas");
    if (datas && csilk_json_is_array(datas)) {
        size_t n = csilk_json_array_size(datas);
        for (size_t i = 0; i < n && found < max_items; i++) {
            csilk_json_t* item = csilk_json_array_get(datas, i);
            csilk_json_t* cat_node = csilk_json_get(item, "CATEGORY");
            if (cat_node != NULL) {
                if (db_get_int(item, "CATEGORY") != 700) {
                    continue;
                }
            } else {
                const char* cat_desc = csilk_json_get_string(item, "CATEGORYDESC");
                if (cat_desc && cat_desc[0] && strcmp(cat_desc, "基金") != 0) {
                    continue;
                }
            }

            const char* code = csilk_json_get_string(item, "CODE");
            const char* name = csilk_json_get_string(item, "NAME");
            if (!code || !code[0] || !name || !name[0]) {
                continue;
            }

            csilk_json_t* fbi = csilk_json_get(item, "FundBaseInfo");
            const char*   ftype =
                (fbi && csilk_json_is_object(fbi)) ? csilk_json_get_string(fbi, "FTYPE") : NULL;

            market_search_item_t* res = &out_items[found];
            memset(res, 0, sizeof(*res));
            strncpy(res->symbol, code, sizeof(res->symbol) - 1);
            strncpy(res->name, name, sizeof(res->name) - 1);
            strncpy(res->source, "fund_cn", sizeof(res->source) - 1);
            if (ftype && ftype[0]) {
                snprintf(res->market_desc, sizeof(res->market_desc), "公募基金 %s", ftype);
            } else {
                snprintf(res->market_desc, sizeof(res->market_desc), "公募基金");
            }
            res->current_price = 0.0;
            strncpy(res->currency, "CNY", sizeof(res->currency) - 1);
            found++;
        }
    }

    csilk_json_free(root);
    return found;
}

static int
eastmoney_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    int found = 0;
    if (strstr(keyword, "黄金") != NULL || strstr(keyword, "金") != NULL ||
        strcasestr(keyword, "gold") != NULL || strcasestr(keyword, "AU99") != NULL ||
        strcasestr(keyword, "AUTD") != NULL) {
        static const struct {
            const char* code;
            const char* name;
        } sge_presets[] = {
            {"AU9999", "黄金9999 (上金所人民币/克)"},
            {"AUTD",   "黄金T+D (上金所人民币/克)" },
        };
        for (int i = 0; i < 2 && found < max_items; i++) {
            market_search_item_t* res = &out_items[found++];
            memset(res, 0, sizeof(*res));
            snprintf(res->symbol, sizeof(res->symbol), "%s", sge_presets[i].code);
            snprintf(res->name, sizeof(res->name), "%s", sge_presets[i].name);
            snprintf(res->source, sizeof(res->source), "commodity_cn");
            snprintf(res->market_desc, sizeof(res->market_desc), "国内现货黄金");
            snprintf(res->currency, sizeof(res->currency), "CNY");
        }
    }

    char url[512];
    snprintf(url,
             sizeof(url),
             "https://fundsuggest.eastmoney.com/FundSearch/api/FundSearchAPI.ashx?m=1&key=%s",
             keyword);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 3, &len);
    if (!body || len == 0) {
        free(body);
        return found;
    }

    found += driver_eastmoney_parse_search(body, out_items + found, max_items - found);
    free(body);
    return found;
}

int
driver_eastmoney_parse_sge_kline(const char*           body,
                                 const char*           start_date,
                                 const char*           end_date,
                                 market_history_bar_t* out_bars,
                                 int                   max_bars,
                                 int*                  out_count)
{
    if (!body || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    csilk_json_t* root = csilk_json_parse(body);
    if (!root) {
        return -1;
    }
    csilk_json_t* data = csilk_json_get(root, "data");
    csilk_json_t* klines = data ? csilk_json_get_array(data, "klines") : NULL;
    if (!klines || !csilk_json_is_array(klines)) {
        csilk_json_free(root);
        return -1;
    }

    double last_close = data ? db_get_num(data, "preKPrice") : 0.0;
    if (last_close < 0.0) {
        last_close = 0.0;
    }

    size_t n = csilk_json_array_size(klines);
    for (size_t i = 0; i < n; i++) {
        const char* row_s = csilk_json_string_value(csilk_json_array_get(klines, i));
        if (!row_s || strlen(row_s) < 12) {
            continue;
        }
        char buf[128];
        snprintf(buf, sizeof(buf), "%s", row_s);
        char* p_date = buf;
        char* c1 = strchr(p_date, ',');
        if (!c1) {
            continue;
        }
        *c1 = '\0';
        char* c2 = strchr(c1 + 1, ',');
        if (!c2) {
            continue;
        }
        char* p_close = c2 + 1;
        char* c3 = strchr(p_close, ',');
        if (c3) {
            *c3 = '\0';
        }

        char ymd[16];
        if (!mf_extract_ymd(p_date, ymd)) {
            continue;
        }
        double close_val = atof(p_close);
        if (close_val <= 0.0) {
            continue;
        }

        if (mf_ymd_in_range(ymd, start_date, end_date)) {
            driver_history_append_bar(
                out_bars, max_bars, out_count, ymd, close_val, last_close, "CNY");
        }
        last_close = close_val;
    }

    csilk_json_free(root);
    return *out_count > 0 ? 0 : -1;
}

int
driver_eastmoney_parse_pingzhongdata(const char*           body,
                                     const char*           start_date,
                                     const char*           end_date,
                                     market_history_bar_t* out_bars,
                                     int                   max_bars,
                                     int*                  out_count)
{
    if (!body || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    const char* key = strstr(body, "Data_netWorthTrend");
    if (!key) {
        return -1;
    }
    const char* arr_start = strchr(key, '[');
    if (!arr_start) {
        return -1;
    }

    int         depth = 0;
    bool        in_str = false;
    bool        escaped = false;
    const char* arr_end = NULL;
    for (const char* p = arr_start; *p; p++) {
        char ch = *p;
        if (escaped) {
            escaped = false;
            continue;
        }
        if (ch == '\\' && in_str) {
            escaped = true;
            continue;
        }
        if (ch == '"') {
            in_str = !in_str;
            continue;
        }
        if (in_str) {
            continue;
        }
        if (ch == '[') {
            depth++;
        } else if (ch == ']') {
            depth--;
            if (depth == 0) {
                arr_end = p;
                break;
            }
        }
    }
    if (!arr_end || arr_end <= arr_start) {
        return -1;
    }

    size_t arr_len = (size_t)(arr_end - arr_start + 1);
    char*  arr_buf = malloc(arr_len + 1);
    if (!arr_buf) {
        return -1;
    }
    memcpy(arr_buf, arr_start, arr_len);
    arr_buf[arr_len] = '\0';

    csilk_json_t* arr = csilk_json_parse(arr_buf);
    free(arr_buf);
    if (!arr || !csilk_json_is_array(arr)) {
        if (arr) {
            csilk_json_free(arr);
        }
        return -1;
    }

    double last_nav = 0.0;
    size_t n = csilk_json_array_size(arr);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* pt = csilk_json_array_get(arr, i);
        double        x_ms = db_get_num(pt, "x");
        double        y_nav = db_get_num(pt, "y");
        if (x_ms <= 0.0 || y_nav <= 0.0) {
            continue;
        }

        time_t    ts = (time_t)(x_ms / 1000.0) + 8 * 3600;
        struct tm tm_cst;
        gmtime_r(&ts, &tm_cst);
        char ymd[16];
        strftime(ymd, sizeof(ymd), "%Y-%m-%d", &tm_cst);

        if (mf_ymd_in_range(ymd, start_date, end_date)) {
            driver_history_append_bar(out_bars, max_bars, out_count, ymd, y_nav, last_nav, "CNY");
        }
        last_nav = y_nav;
    }

    csilk_json_free(arr);
    return *out_count > 0 ? 0 : -1;
}

int
driver_eastmoney_parse_sina_gold_kline(const char*           body,
                                       const char*           start_date,
                                       const char*           end_date,
                                       market_history_bar_t* out_bars,
                                       int                   max_bars,
                                       int*                  out_count)
{
    if (!body || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    const char* arr_start = strchr(body, '[');
    const char* arr_end = strrchr(body, ']');
    if (!arr_start || !arr_end || arr_end <= arr_start) {
        return -1;
    }

    size_t arr_len = (size_t)(arr_end - arr_start + 1);
    char*  arr_buf = malloc(arr_len + 1);
    if (!arr_buf) {
        return -1;
    }
    memcpy(arr_buf, arr_start, arr_len);
    arr_buf[arr_len] = '\0';

    csilk_json_t* arr = csilk_json_parse(arr_buf);
    free(arr_buf);
    if (!arr || !csilk_json_is_array(arr)) {
        if (arr) {
            csilk_json_free(arr);
        }
        return -1;
    }

    double last_close = 0.0;
    size_t n = csilk_json_array_size(arr);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* pt = csilk_json_array_get(arr, i);
        const char*   raw_d = csilk_json_get_string(pt, "d");
        char          ymd[16];
        if (!mf_extract_ymd(raw_d, ymd)) {
            continue;
        }
        double close_val = db_get_num(pt, "c");
        if (close_val <= 0.0) {
            continue;
        }
        if (mf_ymd_in_range(ymd, start_date, end_date)) {
            driver_history_append_bar(
                out_bars, max_bars, out_count, ymd, close_val, last_close, "CNY");
        }
        last_close = close_val;
    }

    csilk_json_free(arr);
    return *out_count > 0 ? 0 : -1;
}

static int
eastmoney_fetch_sge_range(const char*           sge_code,
                          const char*           start_date,
                          const char*           end_date,
                          market_history_bar_t* out_bars,
                          int                   max_bars,
                          int*                  out_count)
{
    char beg[16] = "19900101";
    char end[16] = "20991231";
    if (start_date && strlen(start_date) >= 10) {
        date_to_compact(start_date, beg);
    }
    if (end_date && strlen(end_date) >= 10) {
        date_to_compact(end_date, end);
    }

    char url[512];
    snprintf(url,
             sizeof(url),
             "https://push2his.eastmoney.com/api/qt/stock/kline/get?"
             "secid=118.%s&fields1=f1,f2,f3,f4,f5,f6&fields2=f51,f52,f53,f54,f55,f56"
             "&klt=101&fqt=0&beg=%s&end=%s",
             sge_code,
             beg,
             end);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    int    rc = -1;
    if (body && len > 0) {
        rc = driver_eastmoney_parse_sge_kline(
            body, start_date, end_date, out_bars, max_bars, out_count);
        free(body);
    }
    if (rc == 0 && *out_count > 0) {
        return 0;
    }

    /* 东财 push2his 对部分 OpenSSL 客户端 TLS 重置时，降级新浪国内黄金主力合约日线（人民币/克） */
    size_t slen = 0;
    char*  sbody =
        quote_engine_http_get("https://stock2.finance.sina.com.cn/futures/api/jsonp.php/var/"
                              "InnerFuturesNewService.getDailyKLine?symbol=AU0",
                              NULL,
                              8,
                              &slen);
    if (!sbody || slen == 0) {
        return -1;
    }
    rc = driver_eastmoney_parse_sina_gold_kline(
        sbody, start_date, end_date, out_bars, max_bars, out_count);
    free(sbody);
    return rc;
}

static int
eastmoney_fetch_single(const char* raw_symbol, market_quote_t* out_quote)
{
    if (!raw_symbol || !raw_symbol[0] || !out_quote) {
        return -1;
    }
    char symbol[64];
    driver_trim_symbol(raw_symbol, symbol, sizeof(symbol));
    if (!symbol[0]) {
        return -1;
    }

    char sge_code[32] = {0};
    if (is_sge_gold_symbol(symbol, sge_code)) {
        time_t    now_t = time(NULL);
        time_t    beg_t = now_t - (time_t)21 * 86400;
        struct tm tm_now, tm_beg;
        localtime_r(&now_t, &tm_now);
        localtime_r(&beg_t, &tm_beg);
        char start_s[16], end_s[16];
        strftime(start_s, sizeof(start_s), "%Y-%m-%d", &tm_beg);
        strftime(end_s, sizeof(end_s), "%Y-%m-%d", &tm_now);

        market_history_bar_t bars[32];
        int                  cnt = 0;
        if (eastmoney_fetch_sge_range(sge_code, start_s, end_s, bars, 32, &cnt) != 0 || cnt <= 0) {
            return -1;
        }
        const market_history_bar_t* last = &bars[cnt - 1];
        memset(out_quote, 0, sizeof(*out_quote));
        snprintf(out_quote->symbol, sizeof(out_quote->symbol), "%s", sge_code);
        snprintf(out_quote->name,
                 sizeof(out_quote->name),
                 "%s",
                 strcmp(sge_code, "AUTD") == 0 ? "黄金T+D" : "黄金9999");
        snprintf(out_quote->source, sizeof(out_quote->source), "commodity_cn");
        snprintf(out_quote->currency, sizeof(out_quote->currency), "CNY");
        out_quote->current_price = last->close_price;
        out_quote->prev_close = last->prev_close;
        if (last->prev_close > 0.0) {
            out_quote->change_amount = last->close_price - last->prev_close;
            out_quote->change_percent = (out_quote->change_amount / last->prev_close) * 100.0;
        }
        snprintf(out_quote->nav_date, sizeof(out_quote->nav_date), "%s", last->date);
        snprintf(out_quote->quote_time, sizeof(out_quote->quote_time), "%s", last->date);
        if (cnt >= 2) {
            snprintf(out_quote->prev_nav_date,
                     sizeof(out_quote->prev_nav_date),
                     "%s",
                     bars[cnt - 2].date);
        }
        out_quote->is_estimated = false;
        return 0;
    }

    /* Extract pure 6-digit numeric code if prefixed */
    const char* code = symbol;
    while (*code && !isdigit((unsigned char)*code)) {
        code++;
    }
    if (!*code) {
        code = symbol;
    }

    char url[256];
    snprintf(url, sizeof(url), "https://fundgz.1234567.com.cn/js/%s.js", code);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 5, &len);
    if (!body || len == 0 || strstr(body, "jsonpgz") == NULL) {
        if (body) {
            free(body);
        }
        /* Fallback: try Tencent fund endpoint qt.gtimg.cn/q=jj{code} */
        char            jj_sym[32];
        quote_driver_t* tc = quote_driver_find("tencent");
        snprintf(jj_sym, sizeof(jj_sym), "jj%s", code);
        return (tc && tc->fetch_single) ? tc->fetch_single(jj_sym, out_quote) : -1;
    }

    /* Response format: jsonpgz({"fundcode":"110011","name":"易方达中小盘混合","jzrq":"2021-09-02","dwjz":"7.5250","gsz":"7.5250","gszzl":"0.00","gztime":"2026-08-28 15:00"}); */
    char* p1 = strchr(body, '(');
    char* p2 = strrchr(body, ')');
    if (!p1 || !p2 || p2 <= p1) {
        free(body);
        return -1;
    }

    *p2 = '\0';
    char* json_str = p1 + 1;

    csilk_json_t* root = csilk_json_parse(json_str);
    if (!root) {
        free(body);
        return -1;
    }

    const char* fcode = csilk_json_get_string(root, "fundcode");
    const char* name = csilk_json_get_string(root, "name");
    const char* dwjz_str = csilk_json_get_string(root, "dwjz");
    const char* gsz_str = csilk_json_get_string(root, "gsz");
    const char* gszzl_str = csilk_json_get_string(root, "gszzl");
    const char* jzrq = csilk_json_get_string(root, "jzrq");
    const char* gztime = csilk_json_get_string(root, "gztime");

    double dwjz = dwjz_str ? atof(dwjz_str) : 0.0;
    double gsz = gsz_str ? atof(gsz_str) : 0.0;
    double gszzl = gszzl_str ? atof(gszzl_str) : 0.0;

    char gz_date[16] = {0};
    char jz_date[16] = {0};
    mf_extract_ymd(gztime, gz_date);
    mf_extract_ymd(jzrq, jz_date);

    char sym_copy[64] = {0};
    snprintf(sym_copy, sizeof(sym_copy), "%s", fcode ? fcode : symbol);
    char name_copy[128] = {0};
    snprintf(name_copy, sizeof(name_copy), "%s", name ? name : "");
    char qtime_copy[32] = {0};
    if (gztime && gztime[0]) {
        snprintf(qtime_copy, sizeof(qtime_copy), "%s", gztime);
    } else if (jzrq && jzrq[0]) {
        snprintf(qtime_copy, sizeof(qtime_copy), "%s", jzrq);
    }

    csilk_json_free(root);
    free(body);

    time_t    now_t = time(NULL);
    struct tm tm_now;
    localtime_r(&now_t, &tm_now);

    /* 晚间 19:00 后或正式净值日期已追上估值日期时，优先尝试从腾讯基金接口获取当日正式确认净值 */
    bool should_try_official =
        (tm_now.tm_hour >= 19) || (gz_date[0] == '\0') ||
        (jz_date[0] != '\0' && gz_date[0] != '\0' && strcmp(jz_date, gz_date) >= 0);

    if (should_try_official) {
        char            jj_sym[32];
        market_quote_t  official_q;
        quote_driver_t* tc = quote_driver_find("tencent");
        snprintf(jj_sym, sizeof(jj_sym), "jj%s", code);
        if (tc && tc->fetch_single && tc->fetch_single(jj_sym, &official_q) == 0 &&
            official_q.current_price > 0.0 && official_q.nav_date[0] != '\0' &&
            (gz_date[0] == '\0' || strcmp(official_q.nav_date, gz_date) >= 0)) {
            *out_quote = official_q;
            out_quote->is_estimated = false;
            if (sym_copy[0]) {
                snprintf(out_quote->symbol, sizeof(out_quote->symbol), "%s", sym_copy);
            }
            if (dwjz > 0.0 && jz_date[0] != '\0' && strcmp(jz_date, official_q.nav_date) < 0) {
                out_quote->prev_close = dwjz;
                snprintf(out_quote->prev_nav_date, sizeof(out_quote->prev_nav_date), "%s", jz_date);
                out_quote->change_amount = official_q.current_price - dwjz;
                out_quote->change_percent = (out_quote->change_amount / dwjz) * 100.0;
            }
            return 0;
        }
    }

    memset(out_quote, 0, sizeof(*out_quote));
    snprintf(out_quote->symbol, sizeof(out_quote->symbol), "%s", sym_copy);
    snprintf(out_quote->name, sizeof(out_quote->name), "%s", name_copy);
    snprintf(out_quote->source, sizeof(out_quote->source), "fund_cn");
    snprintf(out_quote->currency, sizeof(out_quote->currency), "CNY");
    snprintf(out_quote->quote_time, sizeof(out_quote->quote_time), "%s", qtime_copy);

    double price = 0.0;
    if (gsz > 0.0 && gz_date[0] != '\0' && (jz_date[0] == '\0' || strcmp(gz_date, jz_date) > 0)) {
        /* 盘中估值模式：gsz 为今日估算净值，dwjz 为上一交易日确认净值 */
        price = gsz;
        out_quote->current_price = price;
        if (dwjz > 0.0) {
            out_quote->prev_close = dwjz;
        } else if ((1.0 + gszzl / 100.0) > 1e-6) {
            out_quote->prev_close = price / (1.0 + gszzl / 100.0);
        }
        out_quote->change_amount =
            out_quote->prev_close > 0.0 ? (price - out_quote->prev_close) : 0.0;
        out_quote->change_percent = gszzl;
        snprintf(out_quote->nav_date, sizeof(out_quote->nav_date), "%s", gz_date);
        if (jz_date[0] != '\0') {
            snprintf(out_quote->prev_nav_date, sizeof(out_quote->prev_nav_date), "%s", jz_date);
        }
        out_quote->is_estimated = true;
    } else {
        /* 正式净值已确认或非盘中估值：使用 dwjz */
        price = dwjz > 0.0 ? dwjz : gsz;
        out_quote->current_price = price;
        out_quote->is_estimated = false;
        if (jz_date[0] != '\0') {
            snprintf(out_quote->nav_date, sizeof(out_quote->nav_date), "%s", jz_date);
        } else if (gz_date[0] != '\0') {
            snprintf(out_quote->nav_date, sizeof(out_quote->nav_date), "%s", gz_date);
        }
        if (gszzl != 0.0 && price > 0.0 && (1.0 + gszzl / 100.0) > 1e-6) {
            out_quote->prev_close = price / (1.0 + gszzl / 100.0);
            out_quote->change_amount = price - out_quote->prev_close;
            out_quote->change_percent = gszzl;
        }
    }

    return price > 0 ? 0 : -1;
}

static int
eastmoney_fetch_history(const char*           raw_symbol,
                        const char*           start_date,
                        const char*           end_date,
                        market_history_bar_t* out_bars,
                        int                   max_bars,
                        int*                  out_count)
{
    if (!raw_symbol || !raw_symbol[0] || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    char symbol[64];
    driver_trim_symbol(raw_symbol, symbol, sizeof(symbol));
    if (!symbol[0]) {
        return -1;
    }

    char sge_code[32] = {0};
    if (is_sge_gold_symbol(symbol, sge_code)) {
        return eastmoney_fetch_sge_range(
            sge_code, start_date, end_date, out_bars, max_bars, out_count);
    }

    const char* code = symbol;
    while (*code && !isdigit((unsigned char)*code)) {
        code++;
    }
    if (!*code || strlen(code) < 6) {
        return -1;
    }
    char fund_code[16];
    snprintf(fund_code, sizeof(fund_code), "%.6s", code);

    char url[256];
    snprintf(url, sizeof(url), "https://fund.eastmoney.com/pingzhongdata/%s.js", fund_code);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 10, &len);
    if (!body || len == 0) {
        return -1;
    }
    int rc = driver_eastmoney_parse_pingzhongdata(
        body, start_date, end_date, out_bars, max_bars, out_count);
    free(body);
    return rc;
}

static const char* const k_eastmoney_aliases[] = {"fund", "commodity_cn", "gold_cn", NULL};

static bool
eastmoney_supports_search(const quote_search_hints_t* h)
{
    return h && (h->is_cn_code || h->has_non_ascii || h->looks_gold);
}

static quote_driver_t g_eastmoney_driver = {
    .name = "eastmoney",
    .source_type = "fund_cn",
    .description = "东方财富 (A股/场内基金/商品/黄金)",
    .source_aliases = k_eastmoney_aliases,
    .search_async = true,
    .allow_fallback = true,
    .default_priority = 10,
    .history_priority = 40,
    .supports_search_hints = eastmoney_supports_search,
    .search = eastmoney_search,
    .fetch_single = eastmoney_fetch_single,
    .fetch_batch = NULL,
    .fetch_history = eastmoney_fetch_history,
};

quote_driver_t*
get_eastmoney_driver(void)
{
    return &g_eastmoney_driver;
}
