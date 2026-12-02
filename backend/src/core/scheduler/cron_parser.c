#include "core/scheduler/cron_parser.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/**
 * @file cron_parser.c
 * @brief 标准 5 段 cron 表达式解析器与「下一次触发时间」计算器
 *
 * 支持的语法：每段可为通配符、通配符加斜杠的步长形式（如星号后跟斜杠与数字）、
 * 纯数字、区间、区间加步长、单点加步长，多值用逗号分隔。解析结果以 64 位掩码
 * 表示可取值集合，便于 cron_next_after() 逐级递增时间点快速判定。
 * 星期字段允许 7 表示周日，并在掩码中归一化为 0。
 */

/**
 * @brief 严格解析 cron 子表达式中的十进制整数
 *
 * 要求：首字符必须是数字、整个字符串必须全部被消费、不得越界或为负。
 * 使用 strtol 并检查 errno == ERANGE，防止隐藏的溢出。
 *
 * @param s       待解析的字符串（以 '\0' 结尾）
 * @param out_val 输出解析得到的整数
 * @return 0 成功；-1 格式非法或超出 int 范围
 */
static int
parse_strict_cron_int(const char* s, int* out_val)
{
    if (!s || !isdigit((unsigned char)s[0])) {
        return -1;
    }
    errno = 0;
    char* end = NULL;
    long  v = strtol(s, &end, 10);
    if (errno == ERANGE || !end || *end != '\0' || v < 0 || v > INT_MAX) {
        return -1;
    }
    *out_val = (int)v;
    return 0;
}

/**
 * @brief 解析单个 cron 子 token（不含逗号），把命中值写入掩码
 *
 * 支持的子 token 形式：
 * - "*"：全部值；
 * - 通配符加斜杠与步长数：从 min_val 起每 n 步取一个值；
 * - "a"、"a-b"、区间加步长、单点加步长：区间/步长组合
 *   （不带斜杠时单个数字只匹配自身，带斜杠时区间上限为 max_val）。
 *
 * 星期字段（is_dow=true）中值 7 会被归一化为 0（周日）。
 * is_star 用于向调用方报告该 token 是否为通配符——这是 dom/dow
 * 「或」语义判定的关键：两者都通配时每天匹配，否则匹配其一。
 *
 * @param s       子 token 字符串
 * @param min_val 字段最小值
 * @param max_val 字段最大值
 * @param mask    输入输出：命中值掩码（按位或写入）
 * @param is_dow  是否星期字段
 * @param is_star 输出：该 token 是否为通配符（可选）
 * @return 0 成功；-1 语法非法或值越界
 */
static int
parse_subtoken(const char* s, int min_val, int max_val, uint64_t* mask, bool is_dow, bool* is_star)
{
    if (!s || !*s) {
        return -1;
    }

    if (s[0] == '*') {
        if (s[1] == '\0') {
            if (is_star) {
                *is_star = true;
            }
            for (int i = min_val; i <= max_val; ++i) {
                int val = (is_dow && i == 7) ? 0 : i;
                *mask |= (1ULL << val);
            }
            return 0;
        } else if (s[1] == '/') {
            int step = 0;
            if (parse_strict_cron_int(s + 2, &step) != 0 || step <= 0 || step > max_val) {
                return -1;
            }
            for (int i = min_val; i <= max_val; i += step) {
                int val = (is_dow && i == 7) ? 0 : i;
                *mask |= (1ULL << val);
            }
            return 0;
        }
        return -1;
    }

    /* 不是以通配符开头：按区间/步长形式解析 */
    char buf[64];
    if (strlen(s) >= sizeof(buf)) {
        return -1;
    }
    snprintf(buf, sizeof(buf), "%s", s);

    int   step = 1;
    char* slash = strchr(buf, '/');
    if (slash) {
        *slash = '\0';
        if (parse_strict_cron_int(slash + 1, &step) != 0 || step <= 0 || step > max_val) {
            return -1;
        }
    }

    int   start_val = 0;
    int   end_val = 0;
    char* dash = strchr(buf, '-');
    if (dash) {
        *dash = '\0';
        if (parse_strict_cron_int(buf, &start_val) != 0 ||
            parse_strict_cron_int(dash + 1, &end_val) != 0) {
            return -1;
        }
        if (start_val > end_val) {
            return -1;
        }
    } else {
        if (parse_strict_cron_int(buf, &start_val) != 0) {
            return -1;
        }
        end_val = slash ? max_val : start_val;
    }

    if (start_val < min_val || (start_val > max_val && !(is_dow && start_val == 7))) {
        return -1;
    }
    if (end_val < min_val || (end_val > max_val && !(is_dow && end_val == 7))) {
        return -1;
    }

    for (int i = start_val; i <= end_val; i += step) {
        int val = (is_dow && i == 7) ? 0 : i;
        if (val < min_val || val > max_val) {
            return -1;
        }
        *mask |= (1ULL << val);
    }

    return 0;
}

/**
 * @brief 解析一个 cron 字段（可含逗号分隔的多个子 token）
 *
 * 先把字段拷贝到本地缓冲区（strtok_r 会修改内容），再逐个 token 调用
 * parse_subtoken，结果按位或汇总到 mask。若整个字段恰好是单个通配符，
 * 通过 is_star 报告给调用方用于 dom/dow 语义判定。
 *
 * @param field   字段字符串（如 "1,3,5" 或带步长的语法）
 * @param min_val 字段最小值
 * @param max_val 字段最大值
 * @param mask    输出：命中值掩码
 * @param is_dow  是否星期字段
 * @param is_star 输出：字段是否为通配符（可选）
 * @return 0 成功；-1 字段为空或任一 token 非法
 */
static int
parse_field(const char* field, int min_val, int max_val, uint64_t* mask, bool is_dow, bool* is_star)
{
    *mask = 0;
    if (is_star) {
        *is_star = false;
    }

    char buf[128];
    snprintf(buf, sizeof(buf), "%s", field);

    char* saveptr = NULL;
    char* token = strtok_r(buf, ",", &saveptr);
    int   tokens_count = 0;
    while (token) {
        bool tok_star = false;
        if (parse_subtoken(token, min_val, max_val, mask, is_dow, &tok_star) != 0) {
            return -1;
        }
        if (tok_star && tokens_count == 0 && !saveptr) {
            if (is_star) {
                *is_star = true;
            }
        }
        tokens_count++;
        token = strtok_r(NULL, ",", &saveptr);
    }

    if (tokens_count == 1 && strcmp(field, "*") == 0 && is_star) {
        *is_star = true;
    }

    return tokens_count > 0 ? 0 : -1;
}

/**
 * @brief 解析完整的 5 段 cron 表达式为结构化掩码
 *
 * 字段顺序与标准 cron 一致：分(0-59) 时(0-23) 日(1-31) 月(1-12) 周(0-7)。
 * 解析前跳过前导空白，按空白切出 5 段；段数不足或有多余非空内容均视为非法。
 * 日与周字段分别记录 dom_star / dow_star 标志，供 cron_next_after 实现
 * 「两者通配则每天匹配，否则取逻辑或」的标准 cron 语义。
 *
 * @param expr       5 段 cron 表达式字符串
 * @param out_parsed 输出解析结果，不可为 NULL
 * @return 0 成功；-1 参数为空、字段数不为 5 或任一字段非法
 */
int
cron_parse_expr(const char* expr, cron_expr_t* out_parsed)
{
    if (!expr || !out_parsed) {
        return -1;
    }
    memset(out_parsed, 0, sizeof(*out_parsed));

    /* 跳过前导空白 */
    while (*expr && isspace((unsigned char)*expr)) {
        expr++;
    }
    if (!*expr) {
        return -1;
    }

    char fields[5][64];
    int  fidx = 0;
    int  char_idx = 0;

    const char* p = expr;
    while (*p && fidx < 5) {
        if (isspace((unsigned char)*p)) {
            if (char_idx > 0) {
                fields[fidx][char_idx] = '\0';
                fidx++;
                char_idx = 0;
            }
        } else {
            if (char_idx >= (int)sizeof(fields[0]) - 1) {
                return -1;
            }
            fields[fidx][char_idx++] = *p;
        }
        p++;
    }
    if (char_idx > 0 && fidx < 5) {
        fields[fidx][char_idx] = '\0';
        fidx++;
    }

    if (fidx != 5) {
        return -1;
    }

    /* 检查尾部是否存在多余的非空白字符 */
    while (*p) {
        if (!isspace((unsigned char)*p)) {
            return -1;
        }
        p++;
    }

    uint64_t mask = 0;

    /* 0: minute (0-59) */
    if (parse_field(fields[0], 0, 59, &mask, false, NULL) != 0) {
        return -1;
    }
    out_parsed->minutes = mask;

    /* 1: hour (0-23) */
    if (parse_field(fields[1], 0, 23, &mask, false, NULL) != 0) {
        return -1;
    }
    out_parsed->hours = (uint32_t)mask;

    /* 2: day of month (1-31) */
    bool dom_star = false;
    if (parse_field(fields[2], 1, 31, &mask, false, &dom_star) != 0) {
        return -1;
    }
    out_parsed->days_of_month = (uint32_t)mask;
    out_parsed->dom_star = dom_star;

    /* 3: month (1-12) */
    if (parse_field(fields[3], 1, 12, &mask, false, NULL) != 0) {
        return -1;
    }
    out_parsed->months = (uint16_t)mask;

    /* 4: day of week (0-6) */
    bool dow_star = false;
    if (parse_field(fields[4], 0, 7, &mask, true, &dow_star) != 0) {
        return -1;
    }
    out_parsed->days_of_week = (uint8_t)mask;
    out_parsed->dow_star = dow_star;

    return 0;
}

/**
 * @brief 计算严格晚于 after_time 的下一次触发时间
 *
 * 从 after_time 的「下一分钟」开始（秒清零），按 月→日→时→分 的顺序逐级检查
 * 各字段掩码；不匹配就把对应字段加 1 并把更细粒度字段归零后重新 mktime。
 * 日期匹配遵循标准 cron 规则：
 * - 日/周都通配：每天匹配；
 * - 仅一者通配：按另一者匹配；
 * - 都不通配：日或周任一匹配即可（逻辑或）。
 *
 * 为防止不可能满足的表达式（如 2 月 30 日）死循环，最多向前搜索 5 年，
 * 超过返回 (time_t)-1。DST 通过 tm_isdst = -1 交给 mktime 自动判定。
 *
 * @param parsed     已解析的 cron 表达式
 * @param after_time 基准时间（结果严格大于它）
 * @return 下一次触发的 time_t；(time_t)-1 表示参数非法、时间越界或 5 年内无匹配
 */
time_t
cron_next_after(const cron_expr_t* parsed, time_t after_time)
{
    if (!parsed) {
        return (time_t)-1;
    }

    /* 从严格晚于 after_time 的下一分钟开始（秒清零） */
    time_t    cur = after_time;
    struct tm tm_buf;
    if (!localtime_r(&cur, &tm_buf)) {
        return (time_t)-1;
    }
    tm_buf.tm_sec = 0;
    tm_buf.tm_min += 1;
    tm_buf.tm_isdst = -1;
    cur = mktime(&tm_buf);
    if (cur == (time_t)-1) {
        return (time_t)-1;
    }

    int start_year = tm_buf.tm_year;
    int max_years = 5;

    while (1) {
        if (!localtime_r(&cur, &tm_buf)) {
            return (time_t)-1;
        }

        /* 防止不可能满足的表达式导致死循环 */
        if (tm_buf.tm_year > start_year + max_years) {
            return (time_t)-1;
        }

        /* 1. Check Month */
        int mon = tm_buf.tm_mon + 1; /* 1-12 */
        if (!(parsed->months & (1U << mon))) {
            tm_buf.tm_mon += 1;
            tm_buf.tm_mday = 1;
            tm_buf.tm_hour = 0;
            tm_buf.tm_min = 0;
            tm_buf.tm_sec = 0;
            tm_buf.tm_isdst = -1;
            cur = mktime(&tm_buf);
            if (cur == (time_t)-1) {
                return (time_t)-1;
            }
            continue;
        }

        /* 2. Check Day */
        int  dom = tm_buf.tm_mday; /* 1-31 */
        int  dow = tm_buf.tm_wday; /* 0-6 */
        bool dom_match = (parsed->days_of_month & (1U << dom)) != 0;
        bool dow_match = (parsed->days_of_week & (1U << dow)) != 0;
        bool day_match = false;

        if (parsed->dom_star && parsed->dow_star) {
            day_match = true;
        } else if (!parsed->dom_star && parsed->dow_star) {
            day_match = dom_match;
        } else if (parsed->dom_star && !parsed->dow_star) {
            day_match = dow_match;
        } else {
            day_match = dom_match || dow_match;
        }

        if (!day_match) {
            tm_buf.tm_mday += 1;
            tm_buf.tm_hour = 0;
            tm_buf.tm_min = 0;
            tm_buf.tm_sec = 0;
            tm_buf.tm_isdst = -1;
            cur = mktime(&tm_buf);
            if (cur == (time_t)-1) {
                return (time_t)-1;
            }
            continue;
        }

        /* 3. Check Hour */
        int hour = tm_buf.tm_hour; /* 0-23 */
        if (!(parsed->hours & (1U << hour))) {
            tm_buf.tm_hour += 1;
            tm_buf.tm_min = 0;
            tm_buf.tm_sec = 0;
            tm_buf.tm_isdst = -1;
            cur = mktime(&tm_buf);
            if (cur == (time_t)-1) {
                return (time_t)-1;
            }
            continue;
        }

        /* 4. Check Minute */
        int min = tm_buf.tm_min; /* 0-59 */
        if (!(parsed->minutes & (1ULL << min))) {
            tm_buf.tm_min += 1;
            tm_buf.tm_sec = 0;
            tm_buf.tm_isdst = -1;
            cur = mktime(&tm_buf);
            if (cur == (time_t)-1) {
                return (time_t)-1;
            }
            continue;
        }

        /* 所有字段均匹配，返回当前时间 */
        return cur;
    }
}

/**
 * @brief 便捷函数：解析表达式、算下一次触发并格式化为 SQL datetime 字符串
 *
 * 依次调用 cron_parse_expr → cron_next_after → strftime，
 * 输出格式 "%Y-%m-%d %H:%M:%S"。任一步失败返回 -1。
 *
 * @param expr       5 段 cron 表达式
 * @param after_time 基准时间
 * @param out_buf    输出缓冲区（至少 20 字节）
 * @param buf_len    缓冲区容量
 * @return 0 成功；-1 表达式非法、无匹配时间或缓冲区不足
 */
int
cron_format_next_str(const char* expr, time_t after_time, char* out_buf, size_t buf_len)
{
    if (!expr || !out_buf || buf_len < 20) {
        return -1;
    }

    cron_expr_t parsed;
    if (cron_parse_expr(expr, &parsed) != 0) {
        return -1;
    }

    time_t next_t = cron_next_after(&parsed, after_time);
    if (next_t == (time_t)-1) {
        return -1;
    }

    struct tm tm_buf;
    if (!localtime_r(&next_t, &tm_buf)) {
        return -1;
    }

    strftime(out_buf, buf_len, "%Y-%m-%d %H:%M:%S", &tm_buf);
    return 0;
}
