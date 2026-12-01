/**
 * @file 每日盈亏建仓日展示与异常处理工具
 */

export interface DailyPnlDisplayInput {
  dailyPnl?: number
  dailyPnlPct?: number
  isOpeningDay?: boolean
  prevMarketValue?: number
}

const ABNORMAL_OPENING_PCT_THRESHOLD = 100

/**
 * 建仓日收益率是否应当抑制为 "--"：
 * 1. 期初补录导致当日盈亏与日初基准均为 0 时（无有效日初市值分母）；
 * 2. 建仓日涨跌幅绝对值超过 100%（历史低价补录导致价差失真）。
 */
export function isOpeningPctSuppressed(input: DailyPnlDisplayInput): boolean {
  if (!input.isOpeningDay) return false
  const pnl = Number(input.dailyPnl ?? 0)
  const pct = Number(input.dailyPnlPct ?? 0)
  const prevMv = input.prevMarketValue
  if (pnl === 0 && (prevMv === 0 || pct === 0)) {
    return true
  }
  return Math.abs(pct) > ABNORMAL_OPENING_PCT_THRESHOLD
}

/**
 * 格式化当日盈亏率：异常建仓日返回 "--"，其余保留 2 位小数并带正负号
 */
export function formatDailyPnlPct(input: DailyPnlDisplayInput): string {
  if (isOpeningPctSuppressed(input)) {
    return '--'
  }
  const pct = Number(input.dailyPnlPct ?? 0)
  return `${pct > 0 ? '+' : ''}${pct.toFixed(2)}%`
}

/**
 * 生成建仓日提示文案
 */
export function openingDayTooltip(input: DailyPnlDisplayInput): string {
  if (!input.isOpeningDay) return ''
  const pnl = Number(input.dailyPnl ?? 0)
  const pct = Number(input.dailyPnlPct ?? 0)
  if (pnl === 0 && (input.prevMarketValue === 0 || pct === 0)) {
    return '期初持仓补录日：不将历史成本价差计入当日盈亏，下一交易日起按净值变动计算日收益'
  }
  if (Math.abs(pct) > ABNORMAL_OPENING_PCT_THRESHOLD) {
    return '建仓日收益率含建仓成本价差导致幅度异常；若为历史持仓补录，可在交易流水中编辑该笔买入并开启「期初持仓补录」'
  }
  return '首次建仓日，当日盈亏包含建仓成本与收盘净值之间的差额'
}

/**
 * 判定买入单价相对当前净值的偏离是否超过阈值（默认 20%）
 */
export function isOpeningPriceDeviation(
  price: number | null | undefined,
  netValue: number | null | undefined,
  threshold = 0.2,
): boolean {
  const p = Number(price ?? 0)
  const nv = Number(netValue ?? 0)
  if (!(p > 0) || !(nv > 0)) return false
  return Math.abs(p - nv) / nv > threshold
}
