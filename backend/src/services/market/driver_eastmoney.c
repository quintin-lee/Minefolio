#include "services/market/quote_driver.h"
#include "services/market/quote_engine.h"
#include "csilk/csilk.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

static int
eastmoney_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    char url[512];
    snprintf(url,
             sizeof(url),
             "https://fundsuggest.eastmoney.com/FundSearch/api/FundSearchAPI.ashx?m=1&key=%s",
             keyword);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 4, &len);
    if (!body || len == 0) {
        return 0;
    }

    int           found = 0;
    csilk_json_t* root = csilk_json_parse(body);
    free(body);
    if (!root) {
        return 0;
    }

    csilk_json_t* datas = csilk_json_get(root, "Datas");
    if (datas && csilk_json_is_array(datas)) {
        size_t n = csilk_json_array_size(datas);
        for (size_t i = 0; i < n && found < max_items; i++) {
            csilk_json_t* item = csilk_json_array_get(datas, i);
            const char*   code = csilk_json_get_string(item, "CODE");
            const char*   name = csilk_json_get_string(item, "NAME");
            const char*   ftype = csilk_json_get_string(item, "FundBaseInfo.FTYPE");
            if (!code || !name) {
                continue;
            }

            market_search_item_t* res = &out_items[found];
            strncpy(res->symbol, code, sizeof(res->symbol) - 1);
            strncpy(res->name, name, sizeof(res->name) - 1);
            strncpy(res->source, "fund_cn", sizeof(res->source) - 1);
            snprintf(res->market_desc, sizeof(res->market_desc), "公募基金 %s", ftype ? ftype : "");
            res->current_price = 0.0;
            strncpy(res->currency, "CNY", sizeof(res->currency) - 1);
            found++;
        }
    }

    csilk_json_free(root);
    return found;
}

static int
eastmoney_fetch_single(const char* symbol, market_quote_t* out_quote)
{
    if (!symbol || !symbol[0] || !out_quote) {
        return -1;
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
        char jj_sym[32];
        snprintf(jj_sym, sizeof(jj_sym), "jj%s", code);
        return get_tencent_driver()->fetch_single(jj_sym, out_quote);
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
        char           jj_sym[32];
        market_quote_t official_q;
        snprintf(jj_sym, sizeof(jj_sym), "jj%s", code);
        if (get_tencent_driver()->fetch_single(jj_sym, &official_q) == 0 &&
            official_q.current_price > 0.0 && official_q.nav_date[0] != '\0' &&
            (gz_date[0] == '\0' || strcmp(official_q.nav_date, gz_date) >= 0)) {
            *out_quote = official_q;
            out_quote->is_estimated = false;
            if (sym_copy[0]) {
                snprintf(out_quote->symbol, sizeof(out_quote->symbol), "%s", sym_copy);
            }
            if (dwjz > 0.0 && jz_date[0] != '\0' && strcmp(jz_date, official_q.nav_date) < 0) {
                out_quote->prev_close = dwjz;
                snprintf(
                    out_quote->prev_nav_date, sizeof(out_quote->prev_nav_date), "%s", jz_date);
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

static quote_driver_t g_eastmoney_driver = {
    .name = "eastmoney",
    .source_type = "fund_cn",
    .search = eastmoney_search,
    .fetch_single = eastmoney_fetch_single,
    .fetch_batch = NULL,
};

quote_driver_t*
get_eastmoney_driver(void)
{
    return &g_eastmoney_driver;
}
