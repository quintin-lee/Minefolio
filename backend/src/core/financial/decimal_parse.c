#include "core/financial/decimal.h"
#include "core/financial/decimal_internal.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

decimal_err_t
decimal_from_string(const char* str, decimal_t* out)
{
    if (!out) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (!str || !*str) {
        *out = decimal_zero();
        return DECIMAL_OK;
    }

    /* Skip leading whitespace */
    while (isspace((unsigned char)*str)) {
        str++;
    }

    if (!*str) {
        *out = decimal_zero();
        return DECIMAL_OK;
    }

    int sign = 1;
    if (*str == '-') {
        sign = -1;
        str++;
    } else if (*str == '+') {
        str++;
    }

    unsigned __int128 integer_part = 0;
    unsigned __int128 frac_part = 0;
    int32_t           scale = 0;
    int32_t           exp_offset = 0;
    bool              has_dot = false;
    bool              has_digits = false;
    bool              last_was_comma = false;

    while (*str) {
        unsigned char ch = (unsigned char)*str;
        if (ch >= '0' && ch <= '9') {
            has_digits = true;
            last_was_comma = false;
            if (!has_dot) {
                u256_t p = u128_mul_u128(integer_part, 10);
                p = u256_add(p, u256_from_u128((unsigned __int128)(ch - '0')));
                if (p.hi != 0) {
                    *out = decimal_zero();
                    return DECIMAL_ERR_OVERFLOW;
                }
                integer_part = p.lo;
            } else {
                if (scale < DECIMAL_MAX_SCALE) {
                    frac_part = frac_part * 10 + (unsigned __int128)(ch - '0');
                    scale++;
                }
            }
        } else if (ch == '.') {
            if (has_dot || last_was_comma) {
                *out = decimal_zero();
                return DECIMAL_ERR_PARSE;
            }
            has_dot = true;
        } else if (ch == ',') {
            /* Thousands separator allowed only between integer digits */
            if (!has_digits || has_dot || last_was_comma) {
                *out = decimal_zero();
                return DECIMAL_ERR_PARSE;
            }
            last_was_comma = true;
        } else if (ch == 'e' || ch == 'E') {
            if (!has_digits || last_was_comma) {
                *out = decimal_zero();
                return DECIMAL_ERR_PARSE;
            }
            str++;
            int exp_sign = 1;
            if (*str == '-') {
                exp_sign = -1;
                str++;
            } else if (*str == '+') {
                str++;
            }
            if (*str < '0' || *str > '9') {
                *out = decimal_zero();
                return DECIMAL_ERR_PARSE;
            }
            int32_t exp_val = 0;
            while (*str >= '0' && *str <= '9') {
                if (exp_val < 100000) {
                    exp_val = exp_val * 10 + (*str - '0');
                }
                str++;
            }
            exp_offset = exp_sign * exp_val;
            break;
        } else if (isspace(ch)) {
            break;
        } else {
            *out = decimal_zero();
            return DECIMAL_ERR_PARSE;
        }
        str++;
    }

    /* Trailing whitespace only; reject middle whitespace or trailing non-whitespace characters */
    while (isspace((unsigned char)*str)) {
        str++;
    }

    if (*str != '\0' || !has_digits || last_was_comma) {
        *out = decimal_zero();
        return DECIMAL_ERR_PARSE;
    }

    u256_t scaled = u128_mul_u128(integer_part, pow10_u128(scale));
    scaled = u256_add(scaled, u256_from_u128(frac_part));
    if (scaled.hi != 0) {
        *out = decimal_zero();
        return DECIMAL_ERR_OVERFLOW;
    }

    int32_t eff_scale = scale - exp_offset;
    if (scaled.lo == 0) {
        out->mantissa = 0;
        if (eff_scale < 0) {
            out->scale = 0;
        } else if (eff_scale > DECIMAL_MAX_SCALE) {
            out->scale = DECIMAL_MAX_SCALE;
        } else {
            out->scale = eff_scale;
        }
        return DECIMAL_OK;
    }

    if (eff_scale < 0) {
        int32_t shift = -eff_scale;
        if (shift > 38) {
            *out = decimal_zero();
            return DECIMAL_ERR_OVERFLOW;
        }
        u256_t p = u128_mul_u128(scaled.lo, pow10_u128(shift));
        if (p.hi != 0) {
            *out = decimal_zero();
            return DECIMAL_ERR_OVERFLOW;
        }
        scaled.lo = p.lo;
        eff_scale = 0;
    } else if (eff_scale > DECIMAL_MAX_SCALE) {
        int32_t drop = eff_scale - DECIMAL_MAX_SCALE;
        if (drop > 38) {
            scaled.lo = 0;
        } else {
            unsigned __int128 div = pow10_u128(drop);
            unsigned __int128 q = scaled.lo / div;
            unsigned __int128 rem = scaled.lo % div;
            if (rem >= div / 2) {
                q++;
            }
            scaled.lo = q;
        }
        eff_scale = DECIMAL_MAX_SCALE;
    }

    if (sign < 0) {
        if (scaled.lo > ((unsigned __int128)1 << 127)) {
            *out = decimal_zero();
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = (__int128_t)(-(unsigned __int128)scaled.lo);
    } else {
        if (scaled.lo > (((unsigned __int128)1 << 127) - 1)) {
            *out = decimal_zero();
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = (__int128_t)scaled.lo;
    }

    out->scale = eff_scale;
    return DECIMAL_OK;
}

/**
 * @brief 由 double 构造定点数（系统对外的浮点转换边界）
 *
 * 做法：先用 snprintf("%.*f", scale, d) 按目标精度格式化为字符串，
 * 再交给 decimal_from_string() 解析。这样复用字符串解析的溢出检测，
 * 且不受二进制浮点表示误差的累积影响（仅在转换边界出现一次）。
 * NaN/Inf 拒绝；scale 钳制到 [0, DECIMAL_MAX_SCALE]。
 *
 * @param d     浮点值（不得为 NaN/Inf）
 * @param scale 目标小数位数
 * @param out   输出定点数，不可为 NULL
 * @return DECIMAL_OK 成功；DECIMAL_ERR_INVALID_ARG 参数/NAN/Inf；
 *         DECIMAL_ERR_OVERFLOW 格式化缓冲不足或数值溢出
 */
decimal_err_t
decimal_from_double(double d, int32_t scale, decimal_t* out)
{
    if (!out) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (isnan(d) || isinf(d)) {
        *out = decimal_zero();
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (scale < 0) {
        scale = 0;
    }
    if (scale > DECIMAL_MAX_SCALE) {
        scale = DECIMAL_MAX_SCALE;
    }

    char buf[64];
    int  n = snprintf(buf, sizeof(buf), "%.*f", (int)scale, d);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        *out = decimal_zero();
        return DECIMAL_ERR_OVERFLOW;
    }
    return decimal_from_string(buf, out);
}

/**
 * @brief 定点数转 double（仅供展示/DTO 边界使用）
 *
 * 计算 mantissa / 10^scale。结果可能丢失精度；禁止把返回值再喂回业务计算。
 *
 * @param d 定点数
 * @return 浮点数近似值
 */
double
decimal_to_double(decimal_t d)
{
    return (double)d.mantissa / (double)pow10_val(d.scale);
}

/**
 * @brief 按内部原始 scale 将定点数格式化为十进制字符串
 *
 * @param d        定点数
 * @param buf      输出缓冲区
 * @param buf_size 缓冲区容量
 * @return 写入字符数（不含结尾 '\0'）；缓冲区为空时返回 0
 */
int
decimal_to_string(decimal_t d, char* buf, size_t buf_size)
{
    return decimal_to_string_fixed(d, d.scale, buf, buf_size);
}

/**
 * @brief 按指定 scale 将定点数格式化为十进制字符串
 *
 * 若 d.scale > target_scale，先用 ROUND_HALF_UP 舍入；若 d.scale < target_scale，
 * 小数部分右侧补 '0'。例如 19.9 以 target_scale=2 输出 "19.90"。
 * 负零（mantissa 为 0）统一输出为 "0"。
 *
 * @param d            定点数
 * @param target_scale 目标小数位数（钳制到 [0, 18]）
 * @param buf          输出缓冲区
 * @param buf_size     缓冲区容量
 * @return 写入字符数（不含结尾 '\0'）；缓冲区为空时返回 0
 */
int
decimal_to_string_fixed(decimal_t d, int32_t target_scale, char* buf, size_t buf_size)
{
    if (!buf || buf_size == 0) {
        return 0;
    }

    if (target_scale < 0) {
        target_scale = 0;
    }
    if (target_scale > DECIMAL_MAX_SCALE) {
        target_scale = DECIMAL_MAX_SCALE;
    }

    if (d.scale < 0 || d.scale > DECIMAL_MAX_SCALE) {
        return snprintf(buf, buf_size, "0");
    }

    decimal_t rounded = d;
    if (d.scale > target_scale) {
        if (decimal_round(d, target_scale, ROUND_HALF_UP, &rounded) != DECIMAL_OK ||
            rounded.scale < 0 || rounded.scale > DECIMAL_MAX_SCALE) {
            return snprintf(buf, buf_size, "0");
        }
    }

    bool              is_neg = (rounded.mantissa < 0);
    unsigned __int128 u = is_neg ? (unsigned __int128)(-(unsigned __int128)rounded.mantissa)
                                 : (unsigned __int128)rounded.mantissa;

    unsigned __int128 p = pow10_u128(rounded.scale);
    unsigned __int128 int_part = (p > 0) ? (u / p) : u;
    unsigned __int128 frac_part = (p > 0) ? (u % p) : 0;

    if (u == 0) {
        is_neg = false;
    }

    char int_str[64];
    char frac_str[64];

    /* Format int part */
    if (int_part == 0) {
        strcpy(int_str, "0");
    } else {
        int idx = 0;
        while (int_part > 0) {
            int_str[idx++] = (char)('0' + (int_part % 10));
            int_part /= 10;
        }
        int_str[idx] = '\0';
        /* Reverse */
        for (int i = 0, j = idx - 1; i < j; i++, j--) {
            char tmp = int_str[i];
            int_str[i] = int_str[j];
            int_str[j] = tmp;
        }
    }

    /* Format frac part */
    if (target_scale > 0) {
        int idx = rounded.scale;
        frac_str[idx] = '\0';
        while (idx > 0) {
            frac_str[--idx] = (char)('0' + (frac_part % 10));
            frac_part /= 10;
        }
        int current_len = rounded.scale;
        while (current_len < target_scale && current_len < (int)sizeof(frac_str) - 1) {
            frac_str[current_len++] = '0';
        }
        frac_str[current_len] = '\0';
        return snprintf(buf, buf_size, "%s%s.%s", is_neg ? "-" : "", int_str, frac_str);
    }

    return snprintf(buf, buf_size, "%s%s", is_neg ? "-" : "", int_str);
}
