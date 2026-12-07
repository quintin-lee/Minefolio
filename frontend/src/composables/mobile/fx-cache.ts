/**
 * @file 移动端离线本地报表汇率读取与本位币折算工具
 */

import { calcCrossRate } from '@/utils/fx'
import { loadViewCache } from './useViewCache'

const RATES_STORAGE_KEY = 'minefolio_cached_rates'

const FALLBACK_RATES: Record<string, number> = {
  CNY: 1.0,
  USD: 7.2,
  EUR: 7.85,
  HKD: 0.92,
  JPY: 0.048,
  GBP: 9.25,
}

export function loadOfflineRates(): Record<string, number> {
  const cached = loadViewCache<Record<string, number>>('exchange_rates')?.data
  if (cached && typeof cached === 'object') {
    return { ...FALLBACK_RATES, ...cached, CNY: 1.0 }
  }
  if (typeof localStorage !== 'undefined') {
    try {
      const raw = localStorage.getItem(RATES_STORAGE_KEY)
      if (raw) {
        const parsed = JSON.parse(raw) as Record<string, number>
        if (parsed && typeof parsed === 'object') {
          return { ...FALLBACK_RATES, ...parsed, CNY: 1.0 }
        }
      }
    } catch {
      // ignore invalid cached JSON
    }
  }
  return { ...FALLBACK_RATES }
}

/** 按缓存汇率将原币金额折算为 CNY（保留正负号，支持盈亏数值） */
export function convertOfflineToCny(
  amount: number,
  currency: string | null | undefined,
  rates: Record<string, number> = loadOfflineRates(),
): number {
  if (!Number.isFinite(amount) || amount === 0) return 0
  const cur = (currency || 'CNY').trim().toUpperCase() || 'CNY'
  if (cur === 'CNY' || cur === 'RMB') return amount
  return amount * calcCrossRate(cur, 'CNY', rates)
}
