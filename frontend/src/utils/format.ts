/**
 * @file 数据展示格式化工具模块
 * @description 提供金额货币符号格式化 (¥)、带符号盈亏格式化 (±¥)、日期本地化转换等公共工具函数
 */

// frontend/src/utils/format.ts

import i18n from '@/composables/useI18n'

/** 默认币种 (与历史行为保持一致，用于未显式传币种的调用方) */
const DEFAULT_CURRENCY = 'CNY'

/**
 * 分组/货币显示跟随界面语言；读取 vue-i18n 全局 locale 使其在渲染中保持响应式
 * (仅支持 zh-CN / en-US，其余回退 zh-CN 以保持既有显示)。
 */
function numberLocale(): string {
  return i18n.global.locale.value === 'en-US' ? 'en-US' : 'zh-CN'
}

/** 货币格式化器缓存 (键: `币种代码|显示语言`) */
const formatterCache = new Map<string, Intl.NumberFormat>()

/**
 * 获取缓存化的货币格式化器
 * @param currency ISO 4217 币种代码 (如 'CNY', 'USD')
 * @returns 货币格式化器 (币种非法时抛出 RangeError，由调用方兜底)
 */
function currencyFormatter(currency: string): Intl.NumberFormat {
  const code = (currency || DEFAULT_CURRENCY).toUpperCase()
  const locale = numberLocale()
  const cacheKey = `${code}|${locale}`
  let formatter = formatterCache.get(cacheKey)
  if (!formatter) {
    formatter = new Intl.NumberFormat(locale, { style: 'currency', currency: code })
    formatterCache.set(cacheKey, formatter)
  }
  return formatter
}

/**
 * 非 ISO 4217 币种或非法代码的兜底文本 (如 "BTC 123.45")
 * @param val 金额数值
 * @param currency 币种代码
 * @returns 保留两位小数的"代码 + 数值"文本
 */
function formatPlainCurrency(val: number, currency: string): string {
  const code = (currency || DEFAULT_CURRENCY).toUpperCase()
  return `${code} ${val.toLocaleString(numberLocale(), { minimumFractionDigits: 2, maximumFractionDigits: 2 })}`
}

/**
 * 格式化数值为指定币种货币字符串
 * @param val 金额数值 (如 120.5)
 * @param currency ISO 4217 币种代码 (如 'CNY', 'USD')，默认 'CNY'
 * @returns 格式化后的货币文本 (如 "¥120.50"、"$120.50"；非法币种代码回退为 "BTC 120.50" 形式)
 * @example
 * formatCurrency(120.5)     // "¥120.50"
 * formatCurrency(120.5, 'USD') // "$120.50"
 */
export function formatCurrency(val: number, currency = DEFAULT_CURRENCY): string {
  const value = Number(val ?? 0)
  const code = (currency || DEFAULT_CURRENCY).toUpperCase()
  if (value < 0) {
    return `-${formatCurrency(Math.abs(value), code)}`
  }
  try {
    return currencyFormatter(code).format(value)
  } catch {
    return formatPlainCurrency(value, code)
  }
}

/**
 * 资产选择器展示名：携带归属账户前缀（如「招行 · 余额宝」），无账户时仅显示资产名
 * @param asset 含 name / account_name 的对象（Asset 或同形状结构）
 * @returns 展示标签
 */
export function assetLabel(asset: { name?: string | null; account_name?: string | null }): string {
  const name = asset.name ?? ''
  const acc = asset.account_name
  return acc ? `${acc} · ${name}` : name
}

/**
 * 格式化带正负符号的指定币种货币字符串 (正数加 +，负数加 -)
 * @param val 盈亏金额数值 (如 50 或 -50)
 * @param currency ISO 4217 币种代码 (如 'CNY', 'USD')，默认 'CNY'
 * @returns 带正负前缀的货币文本 (如 "+¥50.00" 或 "-$50.00")
 * @example
 * formatSigned(50)  // "+¥50.00"
 * formatSigned(-50) // "-¥50.00"
 */
export function formatSigned(val: number, currency = DEFAULT_CURRENCY): string {
  const value = val ?? 0
  const s = formatCurrency(Math.abs(value), currency)
  if (value > 0) return `+${s}`
  if (value < 0) return `-${s}`
  return s
}

/**
 * 取本地时区的“今天”日期字符串 (YYYY-MM-DD)。
 *
 * 注意不要用 `new Date().toISOString().slice(0, 10)` —— toISOString 返回 UTC 日期，
 * 在 UTC+ 时区（如东八区）本地凌晨 0:00–8:00 之间会错到前一天。
 * @example localToday() // "2026-09-07"（本地时区）
 */
export function localToday(): string {
  const d = new Date()
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`
}

/**
 * 取本地时区的当前时间字符串 (YYYY-MM-DD HH:mm:ss)。
 *
 * 与 localToday() 一样基于本地时间构造，避免 toISOString() 的 UTC 偏移问题。
 * 用于新建记账记录的默认业务时间；后端按前 10 位做按天分组/筛选。
 * @example localNow() // "2026-09-07 14:35:20"（本地时区）
 */
export function localNow(): string {
  const d = new Date()
  const p = (n: number) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`
}

/**
 * 将历史 YYYY-MM-DD、ISO T 分隔或空日期归一化为 YYYY-MM-DD HH:mm:ss，
 * 确保 Element Plus `<el-date-picker type="datetime" value-format="YYYY-MM-DD HH:mm:ss">`
 * 能正确解析历史无时间字段与 OCR/AI 返回的日期字符串。
 */
export function normalizeDateTime(val?: string | null, fallback = localNow()): string {
  const s = (val ?? '').trim()
  if (!s) return fallback
  if (/^\d{4}-\d{2}-\d{2}$/.test(s)) return `${s} 00:00:00`
  if (/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}/.test(s)) return s.slice(0, 19).replace('T', ' ')
  return s
}

/**
 * 为闭区间日期筛选上界补齐当日结束时间 `23:59:59`，避免离线 sql.js 查询漏掉当日带时分秒的记录。
 */
export function endOfDayBound(date: string): string {
  return /^\d{4}-\d{2}-\d{2}$/.test(date) ? `${date} 23:59:59` : date
}

/**
 * 取本地时区的“本月”前缀 (YYYY-MM)。
 * @example localThisMonth() // "2026-09"（本地时区）
 */
export function localThisMonth(): string {
  const d = new Date()
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}`
}

/**
 * 将 ISO 日期字符串 (YYYY-MM-DD) 格式化为当前语言环境日期文本
 * @param val ISO 日期字符串 (如 "2026-08-15")
 * @returns 本地化格式日期文本 (中文: "2026年8月15日", 英文: "2026-08-15")
 * @example
 * formatDate("2026-08-05") // "2026年8月5日" 或 "2026-08-05"
 */
export function formatDate(val: string): string {
  if (!val) return ''
  const [y, m, d] = val.slice(0, 10).split('-')
  if (!y || !m || !d) return val
  if (numberLocale() === 'en-US') {
    return `${y}-${m}-${d}`
  }
  return `${y}年${Number(m)}月${Number(d)}日`
}

const LEGACY_INCOME_TX_TYPES = new Set([
  'deposit',
  'transfer_in',
  'income',
  'interest',
  'sell',
  'dividend',
  'split',
  'stock_dividend',
  'drip',
])

/**
 * 判断交易是否为资金流入方向：优先依据后端权威 `direction` 字段，缺省时才兼容旧版 `transaction_type` 映射
 */
export function isIncomeTransaction(tx: {
  direction?: string
  transaction_type?: string
}): boolean {
  if (tx.direction === 'in') return true
  if (tx.direction === 'out') return false
  return LEGACY_INCOME_TX_TYPES.has(tx.transaction_type || '')
}

/**
 * 根据数值正负零返回语义化颜色类名，零值统一返回中性色类名
 */
export function amountClass(
  val: number | null | undefined,
  positiveClass = 'income-text',
  negativeClass = 'expense-text',
  zeroClass = 'zero-text',
): string {
  const n = Number(val) || 0
  if (n > 0) return positiveClass
  if (n < 0) return negativeClass
  return zeroClass
}

/**
 * 仅区分「非零正向」与「零值」的语义化类名（如总资产、总负债、总投入）
 */
export function positiveAmountClass(
  val: number | null | undefined,
  activeClass: string,
  zeroClass = 'zero-text',
): string {
  return (Number(val) || 0) > 0 ? activeClass : zeroClass
}
