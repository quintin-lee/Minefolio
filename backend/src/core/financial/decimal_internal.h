#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "core/financial/decimal.h"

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
static inline void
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
