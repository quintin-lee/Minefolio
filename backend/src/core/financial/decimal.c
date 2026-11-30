#include "core/financial/decimal.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/**
 * @file decimal.c
 * @brief 128 位定点高精度十进制运算引擎实现
 *
 * 核心表示：真实数值 = mantissa * 10^(-scale)（mantissa 为 __int128_t 有符号整数）。
 * 例如 19.99 → mantissa=1999, scale=2。引擎保证：
 * - 加减：对齐到较大 scale 后做溢出检测的整数运算；
 * - 乘除：用自实现的 256 位无符号中间量完成精确乘除，最后一次性舍入；
 * - 舍入：支持 HALF_UP/HALF_EVEN/DOWN/UP/CEIL/FLOOR 六种模式；
 * - 边界：所有可能溢出的路径都返回 DECIMAL_ERR_OVERFLOW，绝不让 UB 发生。
 * 本文件是金融计算精度的基础——禁止在业务层用 double 替代这里的运算。
 */

/* 预计算的 10^0 ~ 10^38 幂表（10^38 仍在 128 位无符号整数范围内）。
 * 10^19 及以后无法用 ULL 字面量直接表示，故拆为高 64 位 << 64 | 低 64 位的形式书写。 */

static const unsigned __int128 k_pow10[39] = {
    (unsigned __int128)1ULL,                                                     /* 10^0 */
    (unsigned __int128)10ULL,                                                    /* 10^1 */
    (unsigned __int128)100ULL,                                                   /* 10^2 */
    (unsigned __int128)1000ULL,                                                  /* 10^3 */
    (unsigned __int128)10000ULL,                                                 /* 10^4 */
    (unsigned __int128)100000ULL,                                                /* 10^5 */
    (unsigned __int128)1000000ULL,                                               /* 10^6 */
    (unsigned __int128)10000000ULL,                                              /* 10^7 */
    (unsigned __int128)100000000ULL,                                             /* 10^8 */
    (unsigned __int128)1000000000ULL,                                            /* 10^9 */
    (unsigned __int128)10000000000ULL,                                           /* 10^10 */
    (unsigned __int128)100000000000ULL,                                          /* 10^11 */
    (unsigned __int128)1000000000000ULL,                                         /* 10^12 */
    (unsigned __int128)10000000000000ULL,                                        /* 10^13 */
    (unsigned __int128)100000000000000ULL,                                       /* 10^14 */
    (unsigned __int128)1000000000000000ULL,                                      /* 10^15 */
    (unsigned __int128)10000000000000000ULL,                                     /* 10^16 */
    (unsigned __int128)100000000000000000ULL,                                    /* 10^17 */
    (unsigned __int128)1000000000000000000ULL,                                   /* 10^18 */
    (unsigned __int128)10000000000000000000ULL,                                  /* 10^19 */
    (((unsigned __int128)5ULL << 64) | 7766279631452241920ULL),                  /* 10^20 */
    (((unsigned __int128)54ULL << 64) | 3875820019684212736ULL),                 /* 10^21 */
    (((unsigned __int128)542ULL << 64) | 1864712049423024128ULL),                /* 10^22 */
    (((unsigned __int128)5421ULL << 64) | 200376420520689664ULL),                /* 10^23 */
    (((unsigned __int128)54210ULL << 64) | 2003764205206896640ULL),              /* 10^24 */
    (((unsigned __int128)542101ULL << 64) | 1590897978359414784ULL),             /* 10^25 */
    (((unsigned __int128)5421010ULL << 64) | 15908979783594147840ULL),           /* 10^26 */
    (((unsigned __int128)54210108ULL << 64) | 11515845246265065472ULL),          /* 10^27 */
    (((unsigned __int128)542101086ULL << 64) | 4477988020393345024ULL),          /* 10^28 */
    (((unsigned __int128)5421010862ULL << 64) | 7886392056514347008ULL),         /* 10^29 */
    (((unsigned __int128)54210108624ULL << 64) | 5076944270305263616ULL),        /* 10^30 */
    (((unsigned __int128)542101086242ULL << 64) | 13875954555633532928ULL),      /* 10^31 */
    (((unsigned __int128)5421010862427ULL << 64) | 9632337040368467968ULL),      /* 10^32 */
    (((unsigned __int128)54210108624275ULL << 64) | 4089650035136921600ULL),     /* 10^33 */
    (((unsigned __int128)542101086242752ULL << 64) | 4003012203950112768ULL),    /* 10^34 */
    (((unsigned __int128)5421010862427522ULL << 64) | 3136633892082024448ULL),   /* 10^35 */
    (((unsigned __int128)54210108624275221ULL << 64) | 12919594847110692864ULL), /* 10^36 */
    (((unsigned __int128)542101086242752217ULL << 64) | 68739955140067328ULL),   /* 10^37 */
    (((unsigned __int128)5421010862427522170ULL << 64) | 687399551400673280ULL)  /* 10^38 */
};

/**
 * @brief 查表返回 10^scale 的无符号值
 *
 * scale <= 0 时按 10^0 = 1 处理；超出表范围（> 38）时返回 0 作为哨兵值，
 * 调用方需自行判断。该表覆盖 DECIMAL_MAX_SCALE(18) 及乘除中间对齐所需的最大位数。
 *
 * @param scale 指数（0-38）
 * @return 10^scale 的 128 位无符号值；越界返回 0
 */
static inline unsigned __int128
pow10_u128(int32_t scale)
{
    if (scale <= 0) {
        return 1;
    }
    if (scale <= 38) {
        return k_pow10[scale];
    }
    return 0;
}

/**
 * @brief 查表返回 10^scale 的有符号值（pow10_u128 的有符号版本）
 *
 * @param scale 指数（0-38）
 * @return 10^scale 的 128 位有符号值；越界返回 0
 */
static inline __int128_t
pow10_val(int32_t scale)
{
    if (scale <= 0) {
        return 1;
    }
    if (scale <= 38) {
        return (__int128_t)k_pow10[scale];
    }
    return 0;
}

/**
 * @brief 把无符号幅值（调用方已保证 <= 2^127）转为对应的负数表示
 *
 * 关键点：直接在有符号域取负 `-(__int128_t)mag` 当 mag == 2^127 时会触发
 * 有符号溢出（未定义行为）。而在无符号域做 0 - mag 再转成有符号类型，
 * 依赖补码表示，可以安全地表达 INT128_MIN，是唯一可移植的做法。
 *
 * @param mag 无符号幅值（<= 2^127）
 * @return 对应的负 128 位有符号整数
 */
static inline __int128_t
decimal_negate_magnitude(unsigned __int128 mag)
{
    return (__int128_t)((unsigned __int128)0 - mag);
}

/* =========================================================================
 * 256 位无符号整数运算（仅用于乘除/比较的中间精确计算）
 *
 * 之所以需要 256 位：两个 128 位 mantissa 相乘结果可达 256 位；
 * 除法时中间被除数还需再乘 10^shift。用 256 位中间量可以先保留完整精度，
 * 最后一步再舍入回 128 位，避免中间舍入误差。
 * 结构上以 hi/lo 两个 128 位半字拼成一个 256 位大端数值。
 * ========================================================================= */
typedef struct {
    unsigned __int128 hi; /**< 高 128 位 */
    unsigned __int128 lo; /**< 低 128 位 */
} u256_t;

/**
 * @brief 构造 256 位零值
 *
 * @return hi=0, lo=0 的 u256_t
 */
static inline u256_t
u256_zero(void)
{
    u256_t r = {0, 0};
    return r;
}

/**
 * @brief 判断 256 位数是否为 0
 *
 * @param a 待判断的 256 位数
 * @return true 表示 hi 与 lo 均为 0
 */
static inline bool
u256_is_zero(u256_t a)
{
    return (a.hi == 0 && a.lo == 0);
}

/**
 * @brief 把 128 位无符号数零扩展为 256 位数（hi=0, lo=v）
 *
 * @param v 128 位无符号值
 * @return 对应的 256 位表示
 */
static inline u256_t
u256_from_u128(unsigned __int128 v)
{
    u256_t r = {0, v};
    return r;
}

/**
 * @brief 比较两个 256 位无符号数的大小
 *
 * 先比高 128 位 hi，再比低 128 位 lo。
 *
 * @param a 第一个数
 * @param b 第二个数
 * @return <0 / 0 / >0 分别表示 a < b / a == b / a > b
 */
static inline int
u256_cmp(u256_t a, u256_t b)
{
    if (a.hi < b.hi) {
        return -1;
    }
    if (a.hi > b.hi) {
        return 1;
    }
    if (a.lo < b.lo) {
        return -1;
    }
    if (a.lo > b.lo) {
        return 1;
    }
    return 0;
}

/**
 * @brief 256 位无符号加法，低位溢出时向高位进 1
 *
 * @param a 加数
 * @param b 加数
 * @return a + b 的 256 位结果（高位溢出被忽略，调用方需保证不溢出）
 */
static inline u256_t
u256_add(u256_t a, u256_t b)
{
    u256_t r;
    r.lo = a.lo + b.lo;
    r.hi = a.hi + b.hi + (r.lo < a.lo ? 1 : 0);
    return r;
}

/**
 * @brief 256 位无符号减法，低位借位时向高位借 1
 *
 * 前置条件 a >= b，否则结果为模 2^256 的回绕值。
 *
 * @param a 被减数
 * @param b 减数
 * @return a - b 的 256 位结果
 */
static inline u256_t
u256_sub(u256_t a, u256_t b)
{
    u256_t r;
    r.lo = a.lo - b.lo;
    r.hi = a.hi - b.hi - (a.lo < b.lo ? 1 : 0);
    return r;
}

/**
 * @brief 256 位数整体右移 1 位
 *
 * lo 的最高位（bit127）移入 hi 的最低位，实现跨半字的连续移位。
 * 除法循环中每步把 current_den 减半即调用此函数。
 *
 * @param a 待移位的数
 * @return a >> 1 的结果
 */
static inline u256_t
u256_shr1(u256_t a)
{
    u256_t r;
    r.lo = (a.lo >> 1) | (a.hi << 127);
    r.hi = a.hi >> 1;
    return r;
}

/**
 * @brief 256 位数整体左移 shift 位
 *
 * 分三种情况：shift<=0 原样返回；shift>=256 返回 0；
 * shift>=128 时只有原 lo 能移入 hi；否则 hi/lo 之间需要跨半字搬运位。
 *
 * @param a     待移位的数
 * @param shift 左移位数的位数（0-255）
 * @return a << shift 的结果
 */
static inline u256_t
u256_shl(u256_t a, int shift)
{
    if (shift <= 0) {
        return a;
    }
    if (shift >= 256) {
        return u256_zero();
    }
    if (shift >= 128) {
        u256_t r = {.hi = a.lo << (shift - 128), .lo = 0};
        return r;
    }
    u256_t r = {.hi = (a.hi << shift) | (a.lo >> (128 - shift)), .lo = a.lo << shift};
    return r;
}

/**
 * @brief 计算 256 位数的前导零个数（count leading zeros）
 *
 * 用 __builtin_clzll 分段统计：先判 hi，再按 64 位块定位最高非零块。
 * 全为 0 时返回 256。用于 u256_div_rem 计算归一化移位量。
 *
 * @param a 待统计的数
 * @return 前导零位数（0-256）
 */
static inline int
u256_clz(u256_t a)
{
    if (a.hi != 0) {
        uint64_t hi_hi = (uint64_t)(a.hi >> 64);
        if (hi_hi != 0) {
            return __builtin_clzll(hi_hi);
        }
        return 64 + __builtin_clzll((uint64_t)a.hi);
    }
    if (a.lo != 0) {
        uint64_t lo_hi = (uint64_t)(a.lo >> 64);
        if (lo_hi != 0) {
            return 128 + __builtin_clzll(lo_hi);
        }
        return 192 + __builtin_clzll((uint64_t)a.lo);
    }
    return 256;
}

/**
 * @brief 两个 128 位数相乘得到精确的 256 位乘积
 *
 * 把 a、b 各拆成高低两个 64 位半字，做 4 次 64×64→128 乘法：
 * p0=alo*blo, p1=alo*bhi, p2=ahi*blo, p3=ahi*bhi。
 * 中间项 mid = p1 + (p0>>64) + p2 可能两次进位，分别用 carry_hi 累积到高半部。
 * 最终 lo = (mid2低64位 << 64) | p0低64位，hi = p3 + (mid2>>64) + carry_hi。
 *
 * @param a 128 位无符号乘数
 * @param b 128 位无符号乘数
 * @return 精确的 256 位乘积
 */
static inline u256_t
u128_mul_u128(unsigned __int128 a, unsigned __int128 b)
{
    uint64_t a_lo = (uint64_t)a;
    uint64_t a_hi = (uint64_t)(a >> 64);
    uint64_t b_lo = (uint64_t)b;
    uint64_t b_hi = (uint64_t)(b >> 64);

    unsigned __int128 p0 = (unsigned __int128)a_lo * b_lo;
    unsigned __int128 p1 = (unsigned __int128)a_lo * b_hi;
    unsigned __int128 p2 = (unsigned __int128)a_hi * b_lo;
    unsigned __int128 p3 = (unsigned __int128)a_hi * b_hi;

    unsigned __int128 mid = p1 + (uint64_t)(p0 >> 64);
    unsigned __int128 carry_hi = 0;
    if (mid < p1) {
        carry_hi += ((unsigned __int128)1 << 64);
    }

    unsigned __int128 mid2 = mid + p2;
    if (mid2 < mid) {
        carry_hi += ((unsigned __int128)1 << 64);
    }

    u256_t r;
    r.lo = ((unsigned __int128)(uint64_t)mid2 << 64) | (uint64_t)p0;
    r.hi = p3 + (mid2 >> 64) + carry_hi;
    return r;
}

/**
 * @brief 256 位无符号除法：num / den，同时输出商和余数
 *
 * 采用移位相减（restoring division）算法：
 * 1. 分母为 0 时输出全 0（调用方负责避免除零）；
 * 2. num < den 时商 0 余 num；num == den 时商 1 余 0；
 * 3. 否则先按最高位差归一化：den 左移 shift 使其逼近 num，
 *    然后从 i=shift 递减到 0，每步若 num >= current_den 则相减并把商的第 i 位置 1，
 *    再把 current_den 右移 1 位。最终 num 即为余数。
 *
 * @param num     被除数
 * @param den     除数（不可为 0）
 * @param q_out   输出商（可为 NULL 表示不关心）
 * @param rem_out 输出余数（可为 NULL 表示不关心）
 */
static void
u256_div_rem(u256_t num, u256_t den, u256_t* q_out, u256_t* rem_out)
{
    if (u256_is_zero(den)) {
        if (q_out) {
            *q_out = u256_zero();
        }
        if (rem_out) {
            *rem_out = u256_zero();
        }
        return;
    }

    int cmp = u256_cmp(num, den);
    if (cmp < 0) {
        if (q_out) {
            *q_out = u256_zero();
        }
        if (rem_out) {
            *rem_out = num;
        }
        return;
    }
    if (cmp == 0) {
        if (q_out) {
            *q_out = u256_from_u128(1);
        }
        if (rem_out) {
            *rem_out = u256_zero();
        }
        return;
    }

    int    shift = u256_clz(den) - u256_clz(num);
    u256_t current_den = u256_shl(den, shift);
    u256_t q = u256_zero();

    for (int i = shift; i >= 0; i--) {
        if (u256_cmp(num, current_den) >= 0) {
            num = u256_sub(num, current_den);
            if (i >= 128) {
                q.hi |= ((unsigned __int128)1 << (i - 128));
            } else {
                q.lo |= ((unsigned __int128)1 << i);
            }
        }
        current_den = u256_shr1(current_den);
    }

    if (q_out) {
        *q_out = q;
    }
    if (rem_out) {
        *rem_out = num;
    }
}

/**
 * @brief 构造零值（mantissa=0, scale=0）
 *
 * @return 表示数值 0 的定点数
 */
decimal_t
decimal_zero(void)
{
    decimal_t d = {.mantissa = 0, .scale = 0};
    return d;
}

/**
 * @brief 构造单位值 1（mantissa=1, scale=0）
 *
 * 常用作除法分子（如 rate_invert 中的 1/factor）和错误路径占位值。
 *
 * @return 表示数值 1 的定点数
 */
decimal_t
decimal_one(void)
{
    decimal_t d = {.mantissa = 1, .scale = 0};
    return d;
}

/**
 * @brief 由 64 位整数构造定点数（scale 固定为 0）
 *
 * @param val 整数值（int64 范围内必然可被 128 位 mantissa 容纳）
 * @return 对应的定点数
 */
decimal_t
decimal_from_int(int64_t val)
{
    decimal_t d = {.mantissa = (__int128_t)val, .scale = 0};
    return d;
}

/**
 * @brief 由整数部分与小数部分分别构造定点数
 *
 * 计算规则：mantissa = integer_part * 10^scale ± fractional_part。
 * 小数部分按「数值位」传入，例如构造 19.99 应传 (19, 99, 2)。
 * 整数为负时小数部分做减法，保证 -19.99 的 mantissa 为 -1999。
 * scale 会被钳制到 [0, DECIMAL_MAX_SCALE]。
 *
 * @param integer_part    整数部分（可为负）
 * @param fractional_part 小数部分的数值位（非负）
 * @param scale           小数位数
 * @return 组合得到的定点数
 */
decimal_t
decimal_from_parts(int64_t integer_part, int64_t fractional_part, int32_t scale)
{
    if (scale < 0) {
        scale = 0;
    }
    if (scale > DECIMAL_MAX_SCALE) {
        scale = DECIMAL_MAX_SCALE;
    }

    __int128_t m = (__int128_t)integer_part * pow10_val(scale);
    if (integer_part >= 0) {
        m += (__int128_t)fractional_part;
    } else {
        m -= (__int128_t)fractional_part;
    }

    decimal_t d = {.mantissa = m, .scale = scale};
    return d;
}

/**
 * @brief 从十进制字符串解析定点数
 *
 * 支持的语法：
 * - 可选前导空白与正负号（'+'/'-'）；
 * - 整数部分允许 ',' 千分位分隔符（仅出现在数字之间，小数点前）；
 * - 小数点后最多保留 DECIMAL_MAX_SCALE(18) 位，多余位直接截断；
 * - 尾部空白允许，但中间或末尾的非空白非法字符会导致 DECIMAL_ERR_PARSE。
 * 空串或全空白按 0 处理。整数部分用 256 位累加以检测 128 位溢出；
 * 负数的幅值上限为 2^127（支持 INT128_MIN），正数为 2^127-1。
 *
 * @param str 待解析的十进制字符串
 * @param out 输出定点数，不可为 NULL
 * @return DECIMAL_OK 成功；DECIMAL_ERR_INVALID_ARG 参数为空；
 *         DECIMAL_ERR_PARSE 格式错误；DECIMAL_ERR_OVERFLOW 数值溢出
 */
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
        return DECIMAL_ERR_OVERFLOW;
    }

    if (sign < 0) {
        if (scaled.lo > ((unsigned __int128)1 << 127)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = (__int128_t)(-(unsigned __int128)scaled.lo);
    } else {
        if (scaled.lo > (((unsigned __int128)1 << 127) - 1)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = (__int128_t)scaled.lo;
    }

    out->scale = scale;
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

    decimal_t rounded = d;
    if (d.scale > target_scale) {
        decimal_round(d, target_scale, ROUND_HALF_UP, &rounded);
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

/**
 * @brief 定点数加法：先对齐 scale，再做带溢出检测的整数加法
 *
 * 两数 scale 不一致时，把较小 scale 的 mantissa 乘以 10^(差值)，
 * 统一到 max_scale 后相加；每一步乘法与加法都用 __builtin_*_overflow 检测溢出。
 *
 * @param a   左操作数
 * @param b   右操作数
 * @param out 输出 a + b，不可为 NULL
 * @return DECIMAL_OK 成功；DECIMAL_ERR_INVALID_ARG 参数非法；
 *         DECIMAL_ERR_OVERFLOW 对齐或相加溢出
 */
decimal_err_t
decimal_add(decimal_t a, decimal_t b, decimal_t* out)
{
    if (!out) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (a.scale < 0 || a.scale > DECIMAL_MAX_SCALE || b.scale < 0 || b.scale > DECIMAL_MAX_SCALE) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    int32_t    max_scale = a.scale > b.scale ? a.scale : b.scale;
    __int128_t m_a = a.mantissa;
    __int128_t m_b = b.mantissa;

    if (a.scale < max_scale) {
        int32_t diff = max_scale - a.scale;
        if (__builtin_mul_overflow(m_a, pow10_val(diff), &m_a)) {
            return DECIMAL_ERR_OVERFLOW;
        }
    }
    if (b.scale < max_scale) {
        int32_t diff = max_scale - b.scale;
        if (__builtin_mul_overflow(m_b, pow10_val(diff), &m_b)) {
            return DECIMAL_ERR_OVERFLOW;
        }
    }

    if (__builtin_add_overflow(m_a, m_b, &out->mantissa)) {
        return DECIMAL_ERR_OVERFLOW;
    }
    out->scale = max_scale;
    return DECIMAL_OK;
}

/**
 * @brief 定点数减法：先对齐 scale，再做带溢出检测的整数减法
 *
 * 实现与 decimal_add 对称，仅最终运算改为 __builtin_sub_overflow。
 *
 * @param a   被减数
 * @param b   减数
 * @param out 输出 a - b，不可为 NULL
 * @return DECIMAL_OK 成功；DECIMAL_ERR_INVALID_ARG 参数非法；
 *         DECIMAL_ERR_OVERFLOW 对齐或相减溢出
 */
decimal_err_t
decimal_sub(decimal_t a, decimal_t b, decimal_t* out)
{
    if (!out) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (a.scale < 0 || a.scale > DECIMAL_MAX_SCALE || b.scale < 0 || b.scale > DECIMAL_MAX_SCALE) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    int32_t    max_scale = a.scale > b.scale ? a.scale : b.scale;
    __int128_t m_a = a.mantissa;
    __int128_t m_b = b.mantissa;

    if (a.scale < max_scale) {
        int32_t diff = max_scale - a.scale;
        if (__builtin_mul_overflow(m_a, pow10_val(diff), &m_a)) {
            return DECIMAL_ERR_OVERFLOW;
        }
    }
    if (b.scale < max_scale) {
        int32_t diff = max_scale - b.scale;
        if (__builtin_mul_overflow(m_b, pow10_val(diff), &m_b)) {
            return DECIMAL_ERR_OVERFLOW;
        }
    }

    if (__builtin_sub_overflow(m_a, m_b, &out->mantissa)) {
        return DECIMAL_ERR_OVERFLOW;
    }
    out->scale = max_scale;
    return DECIMAL_OK;
}

/**
 * @brief 定点数乘法：用 256 位中间量精确相乘，必要时一次性舍入
 *
 * 数学上：a*b = (ma*mb) * 10^(-(sa+sb))，所以结果 scale = sa + sb。
 * 流程：
 * 1. 符号分离：取两操作数无符号幅值相乘，最后按异或决定符号；
 * 2. 用 u128_mul_u128 得到 256 位精确乘积；
 * 3. 若 scale 超过 18，除以 10^(scale-18) 并按 ROUND_HALF_UP 舍入到 18 位；
 * 4. 校验 256 位结果能安全收纳进 128 位有符号范围（含 INT128_MIN 特判）。
 * 任一步越界都返回 DECIMAL_ERR_OVERFLOW。
 *
 * @param a   左乘数
 * @param b   右乘数
 * @param out 输出 a * b，不可为 NULL
 * @return DECIMAL_OK 成功；DECIMAL_ERR_INVALID_ARG 参数非法；
 *         DECIMAL_ERR_OVERFLOW 乘积或舍入后溢出
 */
decimal_err_t
decimal_mul(decimal_t a, decimal_t b, decimal_t* out)
{
    if (!out) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (a.scale < 0 || a.scale > DECIMAL_MAX_SCALE || b.scale < 0 || b.scale > DECIMAL_MAX_SCALE) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    int32_t scale = a.scale + b.scale;
    if (a.mantissa == 0 || b.mantissa == 0) {
        if (scale > DECIMAL_MAX_SCALE) {
            scale = DECIMAL_MAX_SCALE;
        }
        *out = (decimal_t){.mantissa = 0, .scale = scale};
        return DECIMAL_OK;
    }

    bool a_neg = (a.mantissa < 0);
    bool b_neg = (b.mantissa < 0);
    bool is_neg = (a_neg != b_neg);

    unsigned __int128 u_a =
        a_neg ? (unsigned __int128)(-(unsigned __int128)a.mantissa) : (unsigned __int128)a.mantissa;
    unsigned __int128 u_b =
        b_neg ? (unsigned __int128)(-(unsigned __int128)b.mantissa) : (unsigned __int128)b.mantissa;

    u256_t prod = u128_mul_u128(u_a, u_b);

    if (scale > DECIMAL_MAX_SCALE) {
        int32_t diff = scale - DECIMAL_MAX_SCALE;
        u256_t  D = u256_from_u128(pow10_u128(diff));
        u256_t  Q, Rem;
        u256_div_rem(prod, D, &Q, &Rem);

        int cmp_half = u256_cmp(u256_add(Rem, Rem), D);
        if (cmp_half >= 0) {
            Q = u256_add(Q, u256_from_u128(1));
        }

        if (Q.hi != 0) {
            return DECIMAL_ERR_OVERFLOW;
        }
        if (is_neg) {
            if (Q.lo > ((unsigned __int128)1 << 127)) {
                return DECIMAL_ERR_OVERFLOW;
            }
            out->mantissa = decimal_negate_magnitude(Q.lo);
        } else {
            if (Q.lo > (((unsigned __int128)1 << 127) - 1)) {
                return DECIMAL_ERR_OVERFLOW;
            }
            out->mantissa = (__int128_t)Q.lo;
        }
        out->scale = DECIMAL_MAX_SCALE;
        return DECIMAL_OK;
    }

    if (prod.hi != 0) {
        return DECIMAL_ERR_OVERFLOW;
    }
    if (is_neg) {
        if (prod.lo > ((unsigned __int128)1 << 127)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = decimal_negate_magnitude(prod.lo);
    } else {
        if (prod.lo > (((unsigned __int128)1 << 127) - 1)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = (__int128_t)prod.lo;
    }
    out->scale = scale;
    return DECIMAL_OK;
}

/**
 * @brief 定点数除法：用 256 位中间量精确相除，按指定模式舍入到目标 scale
 *
 * 数学推导：a/b = (ma/mb) * 10^(sb-sa)。要让结果 scale 为 target_scale，
 * 需计算 (ma * 10^(target_scale+sb-sa)) / mb，再把整数商作为 mantissa。
 * 当 shift 为负时改为放大分母 mb * 10^(-shift)，保证被除数仍是整数。
 * 舍入由比较 2*余数 与除数（cmp_half）配合六种模式完成；除法本身和舍入
 * 全程用 256 位运算，最后一次性收窄到 128 位。
 *
 * @param a            被除数
 * @param b            除数（mantissa 不可为 0）
 * @param target_scale 结果小数位数（0-18）
 * @param mode         舍入模式
 * @param out          输出 a / b，不可为 NULL
 * @return DECIMAL_OK 成功；DECIMAL_ERR_INVALID_ARG 参数非法；
 *         DECIMAL_ERR_DIV_BY_ZERO 除数为 0；DECIMAL_ERR_OVERFLOW 结果溢出
 */
decimal_err_t
decimal_div(decimal_t a, decimal_t b, int32_t target_scale, round_mode_t mode, decimal_t* out)
{
    if (!out) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (b.mantissa == 0) {
        *out = decimal_zero();
        return DECIMAL_ERR_DIV_BY_ZERO;
    }
    if (target_scale < 0 || target_scale > DECIMAL_MAX_SCALE) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (mode < ROUND_HALF_UP || mode > ROUND_FLOOR) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (a.scale < 0 || a.scale > DECIMAL_MAX_SCALE || b.scale < 0 || b.scale > DECIMAL_MAX_SCALE) {
        return DECIMAL_ERR_INVALID_ARG;
    }

    if (a.mantissa == 0) {
        *out = (decimal_t){.mantissa = 0, .scale = target_scale};
        return DECIMAL_OK;
    }

    bool a_neg = (a.mantissa < 0);
    bool b_neg = (b.mantissa < 0);
    bool is_neg = (a_neg != b_neg);

    unsigned __int128 u_a =
        a_neg ? (unsigned __int128)(-(unsigned __int128)a.mantissa) : (unsigned __int128)a.mantissa;
    unsigned __int128 u_b =
        b_neg ? (unsigned __int128)(-(unsigned __int128)b.mantissa) : (unsigned __int128)b.mantissa;

    int32_t shift = target_scale + b.scale - a.scale;
    u256_t  N, D;
    if (shift >= 0) {
        N = u128_mul_u128(u_a, pow10_u128(shift));
        D = u256_from_u128(u_b);
    } else {
        N = u256_from_u128(u_a);
        D = u128_mul_u128(u_b, pow10_u128(-shift));
    }

    u256_t Q, Rem;
    u256_div_rem(N, D, &Q, &Rem);

    bool has_rem = !u256_is_zero(Rem);
    int  cmp_half = u256_cmp(u256_add(Rem, Rem), D);

    bool round_up = false;
    switch (mode) {
    case ROUND_HALF_UP:
        if (cmp_half >= 0) {
            round_up = true;
        }
        break;
    case ROUND_HALF_EVEN:
        if (cmp_half > 0) {
            round_up = true;
        } else if (cmp_half == 0) {
            if ((Q.lo & 1) != 0) {
                round_up = true;
            }
        }
        break;
    case ROUND_DOWN:
        round_up = false;
        break;
    case ROUND_UP:
        if (has_rem) {
            round_up = true;
        }
        break;
    case ROUND_CEIL:
        if (!is_neg && has_rem) {
            round_up = true;
        }
        break;
    case ROUND_FLOOR:
        if (is_neg && has_rem) {
            round_up = true;
        }
        break;
    }

    if (round_up) {
        Q = u256_add(Q, u256_from_u128(1));
    }

    if (Q.hi != 0) {
        return DECIMAL_ERR_OVERFLOW;
    }
    if (is_neg) {
        if (Q.lo > ((unsigned __int128)1 << 127)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = decimal_negate_magnitude(Q.lo);
    } else {
        if (Q.lo > (((unsigned __int128)1 << 127) - 1)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = (__int128_t)Q.lo;
    }
    out->scale = target_scale;
    return DECIMAL_OK;
}

/**
 * @brief 返回定点数的绝对值
 *
 * 对 INT128_MIN（幅值恰好 2^127）特殊处理：取负会溢出，故原样返回。
 *
 * @param d 定点数
 * @return |d|
 */
decimal_t
decimal_abs(decimal_t d)
{
    if (d.mantissa < 0 && d.mantissa != ((__int128_t)((unsigned __int128)1 << 127))) {
        d.mantissa = -d.mantissa;
    }
    return d;
}

/**
 * @brief 返回定点数的相反数
 *
 * 对 INT128_MIN 特判：无法在 128 位有符号范围内表示其相反数，原样返回。
 *
 * @param d 定点数
 * @return -d（INT128_MIN 时原样返回）
 */
decimal_t
decimal_neg(decimal_t d)
{
    if (d.mantissa == ((__int128_t)((unsigned __int128)1 << 127))) {
        return d;
    }
    d.mantissa = -d.mantissa;
    return d;
}

/**
 * @brief 比较两个定点数的大小
 *
 * 流程：先处理 0 与符号不同的快捷路径；同号时把两数幅值都对齐到 max_scale，
 * 用 u256 比较无符号幅值，最后根据原符号翻转结果。对齐乘法不会产生误判，
 * 因为只用于比较（即便幅值溢出 128 位，256 位仍可容纳 18 位 scale 的对齐）。
 *
 * @param a 第一个数
 * @param b 第二个数
 * @return <0 / 0 / >0 分别表示 a < b / a == b / a > b
 */
int
decimal_cmp(decimal_t a, decimal_t b)
{
    if (a.mantissa == 0 && b.mantissa == 0) {
        return 0;
    }
    bool a_neg = (a.mantissa < 0);
    bool b_neg = (b.mantissa < 0);

    if (a.mantissa == 0) {
        return b_neg ? 1 : -1;
    }
    if (b.mantissa == 0) {
        return a_neg ? -1 : 1;
    }
    if (a_neg != b_neg) {
        return a_neg ? -1 : 1;
    }

    unsigned __int128 u_a =
        a_neg ? (unsigned __int128)(-(unsigned __int128)a.mantissa) : (unsigned __int128)a.mantissa;
    unsigned __int128 u_b =
        b_neg ? (unsigned __int128)(-(unsigned __int128)b.mantissa) : (unsigned __int128)b.mantissa;

    int32_t max_scale = a.scale > b.scale ? a.scale : b.scale;
    u256_t  a_val = u128_mul_u128(u_a, pow10_u128(max_scale - a.scale));
    u256_t  b_val = u128_mul_u128(u_b, pow10_u128(max_scale - b.scale));

    int cmp = u256_cmp(a_val, b_val);
    return a_neg ? -cmp : cmp;
}

/**
 * @brief 判断定点数是否为 0（只看 mantissa，与 scale 无关）
 *
 * @param d 定点数
 * @return true 表示数值为 0
 */
bool
decimal_is_zero(decimal_t d)
{
    return d.mantissa == 0;
}

/**
 * @brief 判断定点数是否为负数
 *
 * @param d 定点数
 * @return true 表示 mantissa < 0
 */
bool
decimal_is_negative(decimal_t d)
{
    return d.mantissa < 0;
}

/**
 * @brief 判断定点数是否为正数
 *
 * @param d 定点数
 * @return true 表示 mantissa > 0
 */
bool
decimal_is_positive(decimal_t d)
{
    return d.mantissa > 0;
}

/**
 * @brief 按指定模式与小数位数对定点数舍入
 *
 * 情况分支：
 * - d.scale == target_scale：直接复制；
 * - d.scale < target_scale：mantissa 乘以 10^(差值) 扩展精度（补零，不涉及舍入）；
 * - d.scale > target_scale：除以 10^(差值)，利用余数 rem 与 p-rem 的比较，
 *   配合六种 round_mode_t 决定商是否加 1，再按符号收窄回 128 位。
 * ROUND_HALF_EVEN 在恰好一半时看商的最低位是奇数则进位（银行家舍入）。
 *
 * @param d            待舍入的定点数
 * @param target_scale 目标小数位数（0-18）
 * @param mode         舍入模式
 * @param out          输出舍入结果，不可为 NULL
 * @return DECIMAL_OK 成功；DECIMAL_ERR_INVALID_ARG 参数非法；
 *         DECIMAL_ERR_OVERFLOW 扩展或收窄时溢出
 */
decimal_err_t
decimal_round(decimal_t d, int32_t target_scale, round_mode_t mode, decimal_t* out)
{
    if (!out) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (target_scale < 0 || target_scale > DECIMAL_MAX_SCALE) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (mode < ROUND_HALF_UP || mode > ROUND_FLOOR) {
        return DECIMAL_ERR_INVALID_ARG;
    }
    if (d.scale < 0 || d.scale > DECIMAL_MAX_SCALE) {
        return DECIMAL_ERR_INVALID_ARG;
    }

    if (d.mantissa == 0) {
        *out = (decimal_t){.mantissa = 0, .scale = target_scale};
        return DECIMAL_OK;
    }

    if (d.scale <= target_scale) {
        int32_t diff = target_scale - d.scale;
        if (diff == 0) {
            *out = d;
            return DECIMAL_OK;
        }
        __int128_t m;
        if (__builtin_mul_overflow(d.mantissa, pow10_val(diff), &m)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = m;
        out->scale = target_scale;
        return DECIMAL_OK;
    }

    int32_t           diff = d.scale - target_scale;
    unsigned __int128 p = pow10_u128(diff);

    bool              is_neg = (d.mantissa < 0);
    unsigned __int128 u = is_neg ? (unsigned __int128)(-(unsigned __int128)d.mantissa)
                                 : (unsigned __int128)d.mantissa;

    unsigned __int128 q = u / p;
    unsigned __int128 rem = u % p;
    bool              has_rem = (rem > 0);

    bool round_up = false;
    switch (mode) {
    case ROUND_HALF_UP:
        if (rem >= p - rem) {
            round_up = true;
        }
        break;
    case ROUND_HALF_EVEN:
        if (rem > p - rem) {
            round_up = true;
        } else if (rem == p - rem) {
            if ((q & 1) != 0) {
                round_up = true;
            }
        }
        break;
    case ROUND_DOWN:
        round_up = false;
        break;
    case ROUND_UP:
        if (has_rem) {
            round_up = true;
        }
        break;
    case ROUND_CEIL:
        if (!is_neg && has_rem) {
            round_up = true;
        }
        break;
    case ROUND_FLOOR:
        if (is_neg && has_rem) {
            round_up = true;
        }
        break;
    }

    if (round_up) {
        q += 1;
    }

    if (is_neg) {
        if (q > ((unsigned __int128)1 << 127)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = decimal_negate_magnitude(q);
    } else {
        if (q > (((unsigned __int128)1 << 127) - 1)) {
            return DECIMAL_ERR_OVERFLOW;
        }
        out->mantissa = (__int128_t)q;
    }
    out->scale = target_scale;
    return DECIMAL_OK;
}

/**
 * @brief 以 ROUND_HALF_UP 重设定点数的小数位数（不报错版本）
 *
 * decimal_round 失败时（如参数越界）原样返回 d，保证调用方总能拿到值。
 * 适合展示层等不关心错误码的场景。
 *
 * @param d            定点数
 * @param target_scale 目标小数位数
 * @return 重设 scale 后的定点数；失败时返回原值
 */
decimal_t
decimal_rescale(decimal_t d, int32_t target_scale)
{
    decimal_t out;
    if (decimal_round(d, target_scale, ROUND_HALF_UP, &out) == DECIMAL_OK) {
        return out;
    }
    return d;
}

/**
 * @brief 返回两个定点数中的较小值
 *
 * @param a 第一个数
 * @param b 第二个数
 * @return a <= b 时返回 a，否则返回 b
 */
decimal_t
decimal_min(decimal_t a, decimal_t b)
{
    return decimal_cmp(a, b) <= 0 ? a : b;
}

/**
 * @brief 返回两个定点数中的较大值
 *
 * @param a 第一个数
 * @param b 第二个数
 * @return a >= b 时返回 a，否则返回 b
 */
decimal_t
decimal_max(decimal_t a, decimal_t b)
{
    return decimal_cmp(a, b) >= 0 ? a : b;
}
