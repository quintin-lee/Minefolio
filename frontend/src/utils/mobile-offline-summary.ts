import type { Summary } from '@/types'
import { convertOfflineToCny, loadOfflineRates } from '@/composables/mobile/fx-cache'

const LIABILITY_TYPES = new Set(['loan', 'credit_card', 'other_liability'])

export interface OfflineAssetSummaryRow {
  current_value?: unknown
  currency?: unknown
  asset_type?: unknown
  category_name?: unknown
}

/**
 * 基于本地 SQLite `assets` + `categories` 明细推算离线总览摘要：
 * - 负债类 (`loan` / `credit_card` / `other_liability`) 计入 total_liabilities
 * - 其余资产计入 total_assets，并按分类聚合 category_breakdown
 * - 历史走势沿用最近一次缓存的 trend
 */
export function computeOfflineSummaryFromRows(
  rows: OfflineAssetSummaryRow[],
  cachedTrend: Summary['trend'] = [],
  rates: Record<string, number> = loadOfflineRates(),
): Summary {
  let totalAssets = 0
  let totalLiabilities = 0
  const categoryTotals = new Map<string, number>()

  for (const row of rows) {
    const rawVal = Number(row.current_value) || 0
    const cur = typeof row.currency === 'string' ? row.currency : 'CNY'
    const val = convertOfflineToCny(rawVal, cur, rates)
    const atype = typeof row.asset_type === 'string' ? row.asset_type.trim() : ''
    if (LIABILITY_TYPES.has(atype)) {
      totalLiabilities += Math.abs(val)
    } else {
      totalAssets += val
      const cat =
        typeof row.category_name === 'string' && row.category_name.trim()
          ? row.category_name.trim()
          : '未分类'
      categoryTotals.set(cat, (categoryTotals.get(cat) ?? 0) + val)
    }
  }

  const category_breakdown = Array.from(categoryTotals.entries()).map(([category, value]) => ({
    category,
    value: Math.round(value * 100) / 100,
  }))
  const roundedAssets = Math.round(totalAssets * 100) / 100
  const roundedLiab = Math.round(totalLiabilities * 100) / 100

  return {
    total_assets: roundedAssets,
    total_liabilities: roundedLiab,
    net_worth: Math.round((roundedAssets - roundedLiab) * 100) / 100,
    category_breakdown,
    trend: Array.isArray(cachedTrend) ? cachedTrend : [],
  }
}
