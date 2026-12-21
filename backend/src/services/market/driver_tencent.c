#include "services/market/quote_driver.h"
#include "services/market/quote_engine.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <iconv.h>
#include <stdint.h>

static void gbk_to_utf8(const char* in, char* out, size_t out_cap);

static bool
is_valid_utf8(const char* s)
{
    if (!s) {
        return false;
    }
    for (const unsigned char* p = (const unsigned char*)s; *p;) {
        if (*p < 0x80) {
            p++;
        } else if ((*p & 0xE0) == 0xC0) {
            if (*p < 0xC2 || (p[1] & 0xC0) != 0x80) {
                return false;
            }
            p += 2;
        } else if ((*p & 0xF0) == 0xE0) {
            if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) {
                return false;
            }
            uint32_t cp = ((uint32_t)(*p & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) |
                          (uint32_t)(p[2] & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) {
                return false;
            }
            p += 3;
        } else if ((*p & 0xF8) == 0xF0) {
            if (*p > 0xF4 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 ||
                (p[3] & 0xC0) != 0x80) {
                return false;
            }
            uint32_t cp = ((uint32_t)(*p & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                          ((uint32_t)(p[2] & 0x3F) << 6) | (uint32_t)(p[3] & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) {
                return false;
            }
            p += 4;
        } else {
            return false;
        }
    }
    return true;
}

static int
parse_hex4(const char* p, uint32_t* out)
{
    uint32_t val = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)p[i];
        int           d = (c >= '0' && c <= '9')   ? (c - '0')
                          : (c >= 'a' && c <= 'f') ? (c - 'a' + 10)
                          : (c >= 'A' && c <= 'F') ? (c - 'A' + 10)
                                                   : -1;
        if (d < 0) {
            return -1;
        }
        val = (val << 4) | (uint32_t)d;
    }
    *out = val;
    return 0;
}

static void
append_utf8_cp(uint32_t cp, char* out, size_t* pos, size_t cap)
{
    size_t p = *pos;
    if (cp <= 0x7F && p + 1 < cap) {
        out[p++] = (char)cp;
    } else if (cp <= 0x7FF && p + 2 < cap) {
        out[p++] = (char)(0xC0 | (cp >> 6));
        out[p++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF && p + 3 < cap) {
        out[p++] = (char)(0xE0 | (cp >> 12));
        out[p++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[p++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF && p + 4 < cap) {
        out[p++] = (char)(0xF0 | (cp >> 18));
        out[p++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[p++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[p++] = (char)(0x80 | (cp & 0x3F));
    }
    *pos = p;
}

static void
decode_tencent_field(const char* src, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!src || !src[0]) {
        return;
    }

    char   tmp[512];
    size_t pos = 0;
    bool   decoded_unicode = false;

    for (const char* p = src; *p && pos + 1 < sizeof(tmp);) {
        if (*p == '\\' && p[1] != '\0') {
            if (p[1] == 'u') {
                uint32_t hi = 0, lo = 0;
                if (parse_hex4(p + 2, &hi) == 0) {
                    uint32_t cp = hi;
                    size_t   step = 6;
                    if (hi >= 0xD800 && hi <= 0xDBFF && p[6] == '\\' && p[7] == 'u' &&
                        parse_hex4(p + 8, &lo) == 0 && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + (((hi - 0xD800) << 10) | (lo - 0xDC00));
                        step = 12;
                    }
                    if (!(cp >= 0xD800 && cp <= 0xDFFF)) {
                        append_utf8_cp(cp, tmp, &pos, sizeof(tmp));
                        decoded_unicode = true;
                        p += step;
                        continue;
                    }
                }
            } else if (p[1] == '\\' || p[1] == '"' || p[1] == '/') {
                tmp[pos++] = p[1];
                p += 2;
                continue;
            } else if (p[1] == 't' || p[1] == 'r' || p[1] == 'n') {
                tmp[pos++] = (p[1] == 't') ? '\t' : (p[1] == 'r') ? '\r' : '\n';
                p += 2;
                continue;
            }
        }
        tmp[pos++] = *p++;
    }
    tmp[pos] = '\0';

    if (decoded_unicode || is_valid_utf8(tmp)) {
        snprintf(out, out_cap, "%s", tmp);
        return;
    }
    gbk_to_utf8(tmp, out, out_cap);
    if (!out[0] && tmp[0]) {
        snprintf(out, out_cap, "%s", tmp);
    }
}

static void
format_market_desc(char* dst, size_t cap, const char* label, const char* type_desc)
{
    if (type_desc && type_desc[0]) {
        snprintf(dst, cap, "%s %s", label, type_desc);
    } else {
        snprintf(dst, cap, "%s", label);
    }
}

static void
gbk_to_utf8(const char* in, char* out, size_t out_cap)
{
    if (!in || !out || out_cap == 0) {
        return;
    }
    iconv_t cd = iconv_open("UTF-8//IGNORE", "GBK");
    if (cd == (iconv_t)-1) {
        strncpy(out, in, out_cap - 1);
        out[out_cap - 1] = '\0';
        return;
    }
    char*  in_ptr = (char*)in;
    size_t in_bytes = strlen(in);
    char*  out_ptr = out;
    size_t out_bytes = out_cap - 1;
    iconv(cd, &in_ptr, &in_bytes, &out_ptr, &out_bytes);
    *out_ptr = '\0';
    iconv_close(cd);
}

/* Helper to normalize Tencent symbol: 600519/SH600519 -> sh600519, 00700.HK/00700/HK00700 -> hk00700 */
void
driver_tencent_normalize_symbol(const char* raw_in, char* out, size_t out_cap)
{
    if (!raw_in || !out || out_cap == 0) {
        if (out && out_cap > 0) {
            out[0] = '\0';
        }
        return;
    }

    char in[64];
    driver_trim_symbol(raw_in, in, sizeof(in));
    if (!in[0]) {
        out[0] = '\0';
        return;
    }

    if (strncasecmp(in, "sh", 2) == 0 || strncasecmp(in, "sz", 2) == 0 ||
        strncasecmp(in, "bj", 2) == 0 || strncasecmp(in, "hk", 2) == 0 ||
        strncasecmp(in, "us", 2) == 0 || strncasecmp(in, "jj", 2) == 0) {
        snprintf(out,
                 out_cap,
                 "%c%c%s",
                 (char)tolower((unsigned char)in[0]),
                 (char)tolower((unsigned char)in[1]),
                 in + 2);
        return;
    }
    if (strncasecmp(in, "s_", 2) == 0 || strncasecmp(in, "hf_", 3) == 0) {
        size_t plen = (strncasecmp(in, "s_", 2) == 0) ? 2 : 3;
        snprintf(out, out_cap, "%s", in);
        for (size_t i = 0; i < plen && out[i]; i++) {
            out[i] = (char)tolower((unsigned char)out[i]);
        }
        return;
    }

    /* Check for dotted market suffixes: .SH, .SS, .SZ, .BJ, .HK, .US */
    const char* dot = strchr(in, '.');
    if (dot) {
        int         code_len = (int)(dot - in);
        const char* suffix = dot + 1;
        if (strcasecmp(suffix, "SH") == 0 || strcasecmp(suffix, "SS") == 0) {
            snprintf(out, out_cap, "sh%.*s", code_len, in);
            return;
        } else if (strcasecmp(suffix, "SZ") == 0) {
            snprintf(out, out_cap, "sz%.*s", code_len, in);
            return;
        } else if (strcasecmp(suffix, "BJ") == 0) {
            snprintf(out, out_cap, "bj%.*s", code_len, in);
            return;
        } else if (strcasecmp(suffix, "HK") == 0) {
            /* tencent 港股代码为 5 位零填充 (hk00700)。按字符串补零，避免 atoi
             * 整数往返在异常输入下溢出或改动前导零；与相邻 sh/sz/bj/us 分支一致。 */
            int  pad = (code_len > 5) ? 5 : code_len;
            char padded[8];
            for (int i = 0; i < 5; i++) {
                int idx = i - (5 - pad);
                padded[i] = (idx >= 0 && idx < pad) ? in[idx] : '0';
            }
            padded[5] = '\0';
            snprintf(out, out_cap, "hk%s", padded);
            return;
        } else if (strcasecmp(suffix, "US") == 0) {
            snprintf(out, out_cap, "us%.*s", code_len, in);
            return;
        }
    }

    /* Check if 5 digits -> Hong Kong stock (e.g. 00700, 09988) */
    bool all_digits = true;
    for (size_t i = 0; in[i]; i++) {
        if (!isdigit((unsigned char)in[i])) {
            all_digits = false;
            break;
        }
    }
    if (all_digits && strlen(in) == 5) {
        snprintf(out, out_cap, "hk%s", in);
        return;
    }

    /* Check if 6 digits starting with 6/9/5 -> sh, 0/3/1/2 -> sz, 4/8 -> bj */
    if (all_digits && strlen(in) == 6) {
        if (in[0] == '6' || in[0] == '9' || in[0] == '5') {
            snprintf(out, out_cap, "sh%s", in);
        } else if (in[0] == '8' || in[0] == '4') {
            snprintf(out, out_cap, "bj%s", in);
        } else {
            snprintf(out, out_cap, "sz%s", in);
        }
        return;
    }

    /* Check if US stock ticker (alphabetic, e.g. AAPL, TSLA) */
    bool is_alpha = true;
    for (int i = 0; in[i]; i++) {
        if (!isalpha((unsigned char)in[i]) && in[i] != '.') {
            is_alpha = false;
            break;
        }
    }
    if (is_alpha && strlen(in) <= 6) {
        snprintf(out, out_cap, "us%s", in);
        return;
    }

    /* Fallback */
    strncpy(out, in, out_cap - 1);
    out[out_cap - 1] = '\0';
}

static inline void
normalize_tencent_symbol(const char* in, char* out, size_t out_cap)
{
    driver_tencent_normalize_symbol(in, out, out_cap);
}

int
driver_tencent_parse_search(const char* body, market_search_item_t* out_items, int max_items)
{
    if (!body || !out_items || max_items <= 0) {
        return 0;
    }

    /* Format: v_hint="sh~600519~贵州茅台~gzmt~GP-A^sz~000001~平安银行~payh~GP-A"; */
    const char* p1 = strchr(body, '"');
    const char* p2 = strrchr(body, '"');
    if (!p1 || !p2 || p2 <= p1) {
        return 0;
    }

    size_t content_len = (size_t)(p2 - (p1 + 1));
    char*  buf = (char*)malloc(content_len + 1);
    if (!buf) {
        return 0;
    }
    memcpy(buf, p1 + 1, content_len);
    buf[content_len] = '\0';

    int   found = 0;
    char* saveptr1 = NULL;
    char* line = strtok_r(buf, "^", &saveptr1);
    while (line && found < max_items) {
        /* Line format: market~code~name~pinyin~type */
        char* parts[8] = {0};
        int   part_count = 0;
        char* cur = line;
        while (part_count < 8) {
            parts[part_count++] = cur;
            char* sep = strchr(cur, '~');
            if (!sep) {
                break;
            }
            *sep = '\0';
            cur = sep + 1;
        }

        if (part_count >= 3 && parts[0][0] && parts[1][0]) {
            const char* mkt = parts[0];
            const char* code = parts[1];
            const char* name = parts[2];
            const char* type_desc = part_count >= 5 ? parts[4] : "";

            char decoded_type[64];
            decode_tencent_field(type_desc, decoded_type, sizeof(decoded_type));

            market_search_item_t* res = &out_items[found];
            memset(res, 0, sizeof(*res));
            if (strcmp(mkt, "us") == 0) {
                snprintf(res->symbol, sizeof(res->symbol), "us%s", code);
                strncpy(res->source, "stock_us", sizeof(res->source) - 1);
                strncpy(res->currency, "USD", sizeof(res->currency) - 1);
                format_market_desc(
                    res->market_desc, sizeof(res->market_desc), "美股", decoded_type);
            } else if (strcmp(mkt, "hk") == 0) {
                snprintf(res->symbol, sizeof(res->symbol), "hk%s", code);
                strncpy(res->source, "stock_hk", sizeof(res->source) - 1);
                strncpy(res->currency, "HKD", sizeof(res->currency) - 1);
                format_market_desc(
                    res->market_desc, sizeof(res->market_desc), "港股", decoded_type);
            } else if (strcmp(mkt, "jj") == 0) {
                snprintf(res->symbol, sizeof(res->symbol), "%s", code);
                strncpy(res->source, "fund_cn", sizeof(res->source) - 1);
                strncpy(res->currency, "CNY", sizeof(res->currency) - 1);
                format_market_desc(
                    res->market_desc, sizeof(res->market_desc), "公募基金", decoded_type);
            } else {
                snprintf(res->symbol, sizeof(res->symbol), "%s%s", mkt, code);
                strncpy(res->source, "stock_cn", sizeof(res->source) - 1);
                strncpy(res->currency, "CNY", sizeof(res->currency) - 1);
                format_market_desc(
                    res->market_desc, sizeof(res->market_desc), "A股/ETF", decoded_type);
            }

            decode_tencent_field(name, res->name, sizeof(res->name));
            res->current_price = 0.0;
            found++;
        }
        line = strtok_r(NULL, "^", &saveptr1);
    }

    free(buf);
    return found;
}

static int
tencent_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    char url[512];
    snprintf(url, sizeof(url), "https://smartbox.gtimg.cn/s3/?t=all&q=%s", keyword);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 3, &len);
    if (!body || len == 0) {
        free(body);
        return 0;
    }

    int found = driver_tencent_parse_search(body, out_items, max_items);
    free(body);
    return found;
}

static int
split_by_tilde(char* buf, char** parts, int max_parts)
{
    if (!buf || !parts || max_parts <= 0) {
        return 0;
    }
    int   count = 0;
    char* cur = buf;
    while (count < max_parts) {
        parts[count++] = cur;
        char* sep = strchr(cur, '~');
        if (!sep) {
            break;
        }
        *sep = '\0';
        cur = sep + 1;
    }
    return count;
}

int
driver_tencent_parse_line(const char* line, market_quote_t* out_quote)
{
    if (!line || !out_quote) {
        return -1;
    }
    /* Format stock: v_sh600519="1~贵州茅台~600519~1420.50~1415.00~1418.00~...~[empty at 29]~20261127161427~129.61~3.73~3610.72~3467.41~..."; */
    /* Format fund:  v_jj110011="110011~易方达精选~0.0000~0.0000~~4.2064~5.9964~-0.1638~2026-08-27~"; */
    const char* p1 = strchr(line, '"');
    const char* p2 = strrchr(line, '"');
    if (!p1 || !p2 || p2 <= p1) {
        return -1;
    }

    bool is_fund_line = (strstr(line, "v_jj") != NULL);

    char   buf[2048];
    size_t content_len = (size_t)(p2 - (p1 + 1));
    if (content_len >= sizeof(buf)) {
        content_len = sizeof(buf) - 1;
    }
    memcpy(buf, p1 + 1, content_len);
    buf[content_len] = '\0';

    char* parts[64] = {0};
    int   count = split_by_tilde(buf, parts, 64);

    if (is_fund_line) {
        if (count < 6) {
            return -1;
        }
        const char* code = parts[0];
        const char* raw_name = parts[1];
        double      price = count > 5 ? atof(parts[5]) : 0.0; /* net value after empty field */
        if (price <= 0.0 && count > 6) {
            price = atof(parts[6]);
        }
        if (price <= 0.0 && count > 4) {
            price = atof(parts[4]);
        }
        double      change_pct = count > 7 ? atof(parts[7]) : 0.0;
        const char* date_time = count > 8 ? parts[8] : "";

        memset(out_quote, 0, sizeof(*out_quote));
        strncpy(out_quote->symbol, code, sizeof(out_quote->symbol) - 1);
        gbk_to_utf8(raw_name, out_quote->name, sizeof(out_quote->name));
        out_quote->current_price = price;
        out_quote->change_percent = change_pct;
        if (price > 0.0 && (1.0 + change_pct / 100.0) > 1e-6) {
            out_quote->prev_close = price / (1.0 + change_pct / 100.0);
            out_quote->change_amount = price - out_quote->prev_close;
        }
        out_quote->is_estimated = false;
        strncpy(out_quote->source, "fund_cn", sizeof(out_quote->source) - 1);
        strncpy(out_quote->currency, "CNY", sizeof(out_quote->currency) - 1);
        strncpy(out_quote->quote_time, date_time, sizeof(out_quote->quote_time) - 1);
        mf_extract_ymd(date_time, out_quote->nav_date);
        return price > 0 ? 0 : -1;
    }

    if (count < 4) {
        return -1;
    }

    const char* raw_name = parts[1];
    const char* code = parts[2];
    double      price = atof(parts[3]);
    double      prev_close = count > 4 ? atof(parts[4]) : 0.0;
    double      open_price = count > 5 ? atof(parts[5]) : 0.0;
    const char* date_time = count > 30 ? parts[30] : "";
    double      change_amt = count > 31 ? atof(parts[31]) : 0.0;
    double      change_pct = count > 32 ? atof(parts[32]) : 0.0;
    double      high_price = count > 33 ? atof(parts[33]) : 0.0;
    double      low_price = count > 34 ? atof(parts[34]) : 0.0;

    if (change_amt == 0.0 && prev_close > 0.0 && price > 0.0) {
        change_amt = price - prev_close;
    }
    if (change_pct == 0.0 && prev_close > 0.0 && price > 0.0) {
        change_pct = ((price - prev_close) / prev_close) * 100.0;
    }

    const char* source = "stock_cn";
    const char* currency = "CNY";
    if (strstr(line, "v_hk") != NULL) {
        source = "stock_hk";
        currency = "HKD";
    } else if (strstr(line, "v_us") != NULL) {
        source = "stock_us";
        currency = "USD";
    }

    memset(out_quote, 0, sizeof(*out_quote));
    strncpy(out_quote->symbol, code, sizeof(out_quote->symbol) - 1);
    gbk_to_utf8(raw_name, out_quote->name, sizeof(out_quote->name));
    out_quote->current_price = price;
    out_quote->change_amount = change_amt;
    out_quote->change_percent = change_pct;
    out_quote->prev_close = prev_close;
    out_quote->open_price = open_price;
    out_quote->high_price = high_price;
    out_quote->low_price = low_price;
    strncpy(out_quote->source, source, sizeof(out_quote->source) - 1);
    strncpy(out_quote->currency, currency, sizeof(out_quote->currency) - 1);

    if (date_time && date_time[0]) {
        if (strchr(date_time, '/') != NULL) {
            snprintf(out_quote->quote_time, sizeof(out_quote->quote_time), "%s", date_time);
            for (char* q = out_quote->quote_time; *q; q++) {
                if (*q == '/') {
                    *q = '-';
                }
            }
        } else if (strlen(date_time) >= 14 && isdigit((unsigned char)date_time[0])) {
            snprintf(out_quote->quote_time,
                     sizeof(out_quote->quote_time),
                     "%.4s-%.2s-%.2s %.2s:%.2s:%.2s",
                     date_time,
                     date_time + 4,
                     date_time + 6,
                     date_time + 8,
                     date_time + 10,
                     date_time + 12);
        } else {
            strncpy(out_quote->quote_time, date_time, sizeof(out_quote->quote_time) - 1);
        }
    }
    out_quote->is_estimated = false;
    mf_extract_ymd(out_quote->quote_time, out_quote->nav_date);

    return price > 0 ? 0 : -1;
}

static int
tencent_fetch_single(const char* symbol, market_quote_t* out_quote)
{
    if (!symbol || !symbol[0] || !out_quote) {
        return -1;
    }

    char norm_sym[64];
    normalize_tencent_symbol(symbol, norm_sym, sizeof(norm_sym));

    char url[256];
    snprintf(url, sizeof(url), "https://qt.gtimg.cn/q=%s", norm_sym);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 5, &len);
    if (!body || len == 0) {
        return -1;
    }

    int res = driver_tencent_parse_line(body, out_quote);
    if (res == 0) {
        strncpy(out_quote->symbol, symbol, sizeof(out_quote->symbol) - 1);
    }
    free(body);
    return res;
}

static int
tencent_fetch_batch(const char** symbols, int count, market_quote_t* out_quotes, int* out_count)
{
    if (!symbols || count <= 0 || !out_quotes || !out_count) {
        return -1;
    }

    char   query[2048] = {0};
    size_t qlen = 0;
    for (int i = 0; i < count; i++) {
        char norm[64];
        normalize_tencent_symbol(symbols[i], norm, sizeof(norm));
        if (i > 0) {
            strncat(query, ",", sizeof(query) - qlen - 1);
            qlen++;
        }
        strncat(query, norm, sizeof(query) - qlen - 1);
        qlen += strlen(norm);
    }

    char url[2560];
    snprintf(url, sizeof(url), "https://qt.gtimg.cn/q=%s", query);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    if (!body || len == 0) {
        return -1;
    }

    int   parsed_count = 0;
    char* saveptr = NULL;
    char* line = strtok_r(body, ";", &saveptr);
    while (line && parsed_count < count) {
        while (*line == '\r' || *line == '\n' || *line == ' ') {
            line++;
        }
        if (*line) {
            market_quote_t q;
            if (driver_tencent_parse_line(line, &q) == 0) {
                out_quotes[parsed_count++] = q;
            }
        }
        line = strtok_r(NULL, ";", &saveptr);
    }

    free(body);
    *out_count = parsed_count;
    return parsed_count > 0 ? 0 : -1;
}

int
driver_tencent_parse_kline_json(const char*           body,
                                const char*           norm_sym,
                                const char*           currency,
                                const char*           start_date,
                                const char*           end_date,
                                market_history_bar_t* out_bars,
                                int                   max_bars,
                                int*                  out_count)
{
    if (!body || !norm_sym || !norm_sym[0] || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    csilk_json_t* root = csilk_json_parse(body);
    if (!root) {
        return -1;
    }
    csilk_json_t* data = csilk_json_get(root, "data");
    csilk_json_t* sym_obj = data ? csilk_json_get(data, norm_sym) : NULL;
    csilk_json_t* days = sym_obj ? csilk_json_get_array(sym_obj, "day") : NULL;
    if (!days || !csilk_json_is_array(days)) {
        csilk_json_free(root);
        return -1;
    }

    const char* cur = (currency && currency[0]) ? currency : "CNY";
    double      last_close = 0.0;
    size_t      n = csilk_json_array_size(days);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* row = csilk_json_array_get(days, i);
        if (!row || !csilk_json_is_array(row) || csilk_json_array_size(row) < 3) {
            continue;
        }
        const char* raw_d = csilk_json_string_value(csilk_json_array_get(row, 0));
        char        ymd[16];
        if (!mf_extract_ymd(raw_d, ymd)) {
            continue;
        }
        double close_val = csilk_json_as_double(csilk_json_array_get(row, 2), 0.0);
        if (close_val <= 0.0) {
            continue;
        }
        if (mf_ymd_in_range(ymd, start_date, end_date)) {
            driver_history_append_bar(
                out_bars, max_bars, out_count, ymd, close_val, last_close, cur);
        }
        last_close = close_val;
    }

    csilk_json_free(root);
    return *out_count > 0 ? 0 : -1;
}

static int
tencent_fetch_history_key(const char*           key,
                          const char*           currency,
                          const char*           start_date,
                          const char*           end_date,
                          market_history_bar_t* out_bars,
                          int                   max_bars,
                          int*                  out_count)
{
    int  limit = max_bars > 0 && max_bars < 1100 ? max_bars : 1100;
    char url[512];
    snprintf(url,
             sizeof(url),
             "https://web.ifzq.gtimg.cn/appstock/app/fqkline/get?param=%s,day,%s,%s,%d,",
             key,
             (start_date && start_date[0]) ? start_date : "",
             (end_date && end_date[0]) ? end_date : "",
             limit);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    if (!body || len == 0) {
        return -1;
    }
    int rc = driver_tencent_parse_kline_json(
        body, key, currency, start_date, end_date, out_bars, max_bars, out_count);
    free(body);
    return rc;
}

static int
tencent_fetch_history(const char*           symbol,
                      const char*           start_date,
                      const char*           end_date,
                      market_history_bar_t* out_bars,
                      int                   max_bars,
                      int*                  out_count)
{
    if (!symbol || !symbol[0] || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    char norm_sym[64];
    normalize_tencent_symbol(symbol, norm_sym, sizeof(norm_sym));
    if (!norm_sym[0] || strncmp(norm_sym, "jj", 2) == 0) {
        return -1;
    }

    const char* cur = "CNY";
    if (strncmp(norm_sym, "hk", 2) == 0) {
        cur = "HKD";
    } else if (strncmp(norm_sym, "us", 2) == 0) {
        cur = "USD";
    }

    if (strncmp(norm_sym, "us", 2) == 0 && strchr(norm_sym, '.') == NULL) {
        static const char* const us_suffixes[] = {".OQ", ".N", ".AM", ""};
        for (int i = 0; i < 4; i++) {
            char cand[80];
            snprintf(cand, sizeof(cand), "%s%s", norm_sym, us_suffixes[i]);
            if (tencent_fetch_history_key(
                    cand, cur, start_date, end_date, out_bars, max_bars, out_count) == 0 &&
                *out_count > 0) {
                return 0;
            }
        }
        return -1;
    }

    return tencent_fetch_history_key(
        norm_sym, cur, start_date, end_date, out_bars, max_bars, out_count);
}

static const char* const k_tencent_aliases[] = {"stock_hk", "stock_us", NULL};

static quote_driver_t g_tencent_driver = {
    .name = "tencent",
    .source_type = "stock_cn",
    .description = "腾讯行情 (中港股票)",
    .source_aliases = k_tencent_aliases,
    .search_async = true,
    .allow_fallback = true,
    .default_priority = 20,
    .history_priority = 30,
    .supports_search_hints = NULL,
    .search = tencent_search,
    .fetch_single = tencent_fetch_single,
    .fetch_batch = tencent_fetch_batch,
    .fetch_history = tencent_fetch_history,
};

quote_driver_t*
get_tencent_driver(void)
{
    return &g_tencent_driver;
}
