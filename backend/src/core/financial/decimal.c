#include "core/financial/decimal.h"
#include "core/financial/decimal_internal.h"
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
