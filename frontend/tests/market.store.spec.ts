import { describe, it, expect, beforeEach, vi } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'
import { useMarketStore } from '@/stores/market'

vi.mock('@/api/market', () => ({
  marketApi: {
    getExchangeRates: vi.fn(),
    getFxHistory: vi.fn(),
    getMultiCurrencySummary: vi.fn(),
    getFxDirections: vi.fn(),
    syncAll: vi.fn(),
    syncExchangeRates: vi.fn(),
    updateExchangeRate: vi.fn(),
    getIndices: vi.fn(),
  },
}))

import { marketApi } from '@/api/market'

describe('market store', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('guards stale fetchHoldingsSummary responses and resets cleanly', async () => {
    let resolveSlow!: (val: any) => void
    const slow = new Promise((r) => {
      resolveSlow = r
    })
    vi.mocked(marketApi.getMultiCurrencySummary)
      .mockReturnValueOnce(slow as any)
      .mockResolvedValueOnce({
        base_currency: 'USD',
        total_in_base: 500,
        currencies: [
          {
            currency: 'USD',
            original_total: 500,
            fx_rate: 1,
            converted_total: 500,
            asset_count: 1,
            weight_pct: 100,
          },
        ],
      })

    const store = useMarketStore()
    const pSlow = store.fetchHoldingsSummary('CNY')
    const pFast = store.fetchHoldingsSummary('USD')
    await pFast
    expect(store.holdingsSummary?.base_currency).toBe('USD')

    resolveSlow({
      base_currency: 'CNY',
      total_in_base: 3600,
      currencies: [],
    })
    await pSlow
    expect(store.holdingsSummary?.base_currency).toBe('USD')

    store.reset()
    expect(store.holdingsSummary).toBeNull()
    expect(store.historyPoints).toEqual([])
  })
})
