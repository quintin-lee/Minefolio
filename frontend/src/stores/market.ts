// frontend/src/stores/market.ts
import { defineStore } from 'pinia'
import { ref, computed } from 'vue'
import { marketApi } from '@/api/market'
import type {
  FxHistoryPoint,
  MultiCurrencySummary,
  GlobalIndexItem,
  MarketClockItem,
} from '@/types'
import { getSwrCache, setSwrCache } from '@/utils/swr-cache'

const BASE_CURRENCY_STORAGE_KEY = 'minefolio_base_currency'
const RATES_CACHE_KEY = 'minefolio_cached_rates'
const INDICES_CACHE_KEY = 'minefolio_cached_indices'
const CLOCKS_CACHE_KEY = 'minefolio_cached_clocks'

const DEFAULT_RATES: Record<string, number> = {
  CNY: 1.0,
  USD: 7.2345,
  EUR: 7.852,
  HKD: 0.9248,
  JPY: 0.04781,
  GBP: 9.382,
}

function getInitialRates(): Record<string, number> {
  try {
    const cached = localStorage.getItem(RATES_CACHE_KEY)
    return cached ? JSON.parse(cached) : { ...DEFAULT_RATES }
  } catch {
    return { ...DEFAULT_RATES }
  }
}

export const useMarketStore = defineStore('market', () => {
  const baseCurrency = ref<string>(localStorage.getItem(BASE_CURRENCY_STORAGE_KEY) || 'CNY')
  const rates = ref<Record<string, number>>(getInitialRates())
  const prevRates = ref<Record<string, number>>({})
  const fxDirections = ref<Record<string, 'up' | 'down' | 'same'>>({})
  const isLoadingRates = ref(false)

  const lastSyncAt = ref<string | null>(null)
  const isSyncing = ref(false)
  const selectedCurrency = ref<string>('USD')
  const historyDays = ref<number>(30)
  const historyPoints = ref<FxHistoryPoint[]>([])
  const isLoadingHistory = ref(false)
  const holdingsSummary = ref<MultiCurrencySummary | null>(null)
  const isLoadingHoldings = ref(false)

  // Request sequence guards against asynchronous out-of-order responses
  let ratesReqSeq = 0
  let historyReqSeq = 0
  let holdingsReqSeq = 0
  let syncReqSeq = 0

  function setBaseCurrency(currency: string) {
    baseCurrency.value = currency
    localStorage.setItem(BASE_CURRENCY_STORAGE_KEY, currency)
    fetchHoldingsSummary()
  }

  function setSelectedCurrency(currency: string) {
    if (selectedCurrency.value !== currency) {
      selectedCurrency.value = currency
      fetchHistory(currency, historyDays.value)
    }
  }

  function setHistoryDays(days: number) {
    historyDays.value = days
    fetchHistory(selectedCurrency.value, days)
  }

  function applyRatesData(data: Record<string, number>) {
    const nextRates: Record<string, number> = { ...data, CNY: 1.0 }
    const nextDirections: Record<string, 'up' | 'down' | 'same'> = {}
    for (const [cur, val] of Object.entries(nextRates)) {
      const oldVal = prevRates.value[cur]
      if (typeof oldVal === 'number' && oldVal > 0) {
        if (val > oldVal) nextDirections[cur] = 'up'
        else if (val < oldVal) nextDirections[cur] = 'down'
        else nextDirections[cur] = 'same'
      } else {
        nextDirections[cur] = 'same'
      }
    }
    fxDirections.value = nextDirections
    prevRates.value = { ...nextRates }
    rates.value = nextRates
    localStorage.setItem(RATES_CACHE_KEY, JSON.stringify(rates.value))
    lastSyncAt.value = new Date().toLocaleTimeString()
  }

  async function fetchRates() {
    const currentSeq = ++ratesReqSeq
    isLoadingRates.value = true
    try {
      const data = await marketApi.getExchangeRates()
      if (currentSeq === ratesReqSeq && data && typeof data === 'object') {
        applyRatesData(data)
      }
    } catch (err) {
      if (currentSeq === ratesReqSeq) {
        console.warn('Failed to fetch exchange rates, using cached rates:', err)
      }
    } finally {
      if (currentSeq === ratesReqSeq) {
        isLoadingRates.value = false
      }
    }
  }

  async function fetchHistory(currency = selectedCurrency.value, days = historyDays.value) {
    selectedCurrency.value = currency
    const currentSeq = ++historyReqSeq
    isLoadingHistory.value = true
    try {
      const pts = await marketApi.getFxHistory(currency, days)
      if (currentSeq === historyReqSeq && Array.isArray(pts)) {
        historyPoints.value = pts
      }
    } catch (err) {
      if (currentSeq === historyReqSeq) {
        historyPoints.value = []
        console.warn('Failed to fetch FX history:', err)
      }
    } finally {
      if (currentSeq === historyReqSeq) {
        isLoadingHistory.value = false
      }
    }
  }

  async function fetchHoldingsSummary() {
    const currentSeq = ++holdingsReqSeq
    isLoadingHoldings.value = true
    try {
      const res = await marketApi.getMultiCurrencySummary(baseCurrency.value)
      if (currentSeq === holdingsReqSeq) {
        holdingsSummary.value = res
      }
    } catch (err) {
      if (currentSeq === holdingsReqSeq) {
        console.warn('Failed to fetch multi-currency summary:', err)
      }
    } finally {
      if (currentSeq === holdingsReqSeq) {
        isLoadingHoldings.value = false
      }
    }
  }

  async function syncExchangeRates() {
    const currentSeq = ++ratesReqSeq
    try {
      const data = await marketApi.syncExchangeRates()
      if (currentSeq !== ratesReqSeq) return false
      if (data && typeof data === 'object') {
        applyRatesData(data)
        await Promise.allSettled([fetchHoldingsSummary(), fetchHistory()])
        return currentSeq === ratesReqSeq
      }
    } catch (err) {
      if (currentSeq === ratesReqSeq) {
        console.warn('Failed to sync exchange rates:', err)
      }
    }
    return false
  }

  async function syncAllQuotes() {
    const syncSeq = ++syncReqSeq
    isSyncing.value = true
    try {
      const [fxRes, quoteRes] = await Promise.allSettled([
        marketApi.syncExchangeRates(),
        marketApi.syncAll(),
      ])
      if (syncSeq !== syncReqSeq) return false

      await Promise.allSettled([
        fetchRates(),
        fetchHoldingsSummary(),
        fetchHistory(),
        fetchIndices(activeCategory.value, true),
      ])
      if (syncSeq !== syncReqSeq) return false
      lastSyncAt.value = new Date().toLocaleTimeString()

      const fxOk = fxRes.status === 'fulfilled'
      const quoteOk = quoteRes.status === 'fulfilled'
      if (!fxOk && !quoteOk) {
        console.error('Market sync failed: both FX and quotes sync failed', { fxRes, quoteRes })
        return false
      }
      return true
    } catch (err) {
      if (syncSeq === syncReqSeq) {
        console.error('Market sync failed:', err)
      }
      return false
    } finally {
      if (syncSeq === syncReqSeq) {
        isSyncing.value = false
      }
    }
  }

  async function updateRate(currency: string, rate: number) {
    await marketApi.updateExchangeRate(currency, rate)
    rates.value[currency] = rate
    localStorage.setItem(RATES_CACHE_KEY, JSON.stringify(rates.value))
  }

  const indices = ref<GlobalIndexItem[]>(getSwrCache<GlobalIndexItem[]>(INDICES_CACHE_KEY, []))
  const marketClocks = ref<MarketClockItem[]>(getSwrCache<MarketClockItem[]>(CLOCKS_CACHE_KEY, []))
  const indicesUpdatedAt = ref<string | null>(null)
  const isLoadingIndices = ref(false)
  const autoRefreshInterval = ref<number>(60)
  const activeCategory = ref<string>('all')
  const prevPrices = ref<Record<string, number>>({})
  const priceDirections = ref<Record<string, 'up' | 'down' | 'same'>>({})
  const selectedDrawerIndex = ref<GlobalIndexItem | null>(null)
  const isDrawerOpen = ref(false)

  const isAnyMarketActive = computed(() => {
    if (!marketClocks.value || marketClocks.value.length === 0) {
      return true
    }
    return marketClocks.value.some((c) => c.status === 'open' || c.status === 'pre')
  })

  let indicesReqSeq = 0

  function setAutoRefreshInterval(sec: number) {
    autoRefreshInterval.value = sec
  }

  function setActiveCategory(cat: string) {
    activeCategory.value = cat
    fetchIndices(cat)
  }

  function openIndexDrawer(item: GlobalIndexItem) {
    selectedDrawerIndex.value = item
    isDrawerOpen.value = true
  }

  function closeIndexDrawer() {
    isDrawerOpen.value = false
    selectedDrawerIndex.value = null
  }

  async function fetchIndices(category = activeCategory.value, silent = false) {
    const currentSeq = ++indicesReqSeq
    if (!silent) {
      isLoadingIndices.value = true
    }
    try {
      const data = await marketApi.getIndices(category === 'all' ? undefined : category)
      if (currentSeq === indicesReqSeq && data) {
        if (Array.isArray(data.indices)) {
          const nextDirections: Record<string, 'up' | 'down' | 'same'> = {}
          const nextPrices: Record<string, number> = {}

          const normalizedIndices: GlobalIndexItem[] = data.indices.map((rawItem) => {
            const rawSpark: unknown = rawItem.sparkline
            let sparkline: number[] = []
            if (Array.isArray(rawSpark)) {
              sparkline = rawSpark.map((v) => Number(v) || 0)
            } else if (typeof rawSpark === 'string') {
              try {
                const parsed = JSON.parse(rawSpark)
                sparkline = Array.isArray(parsed) ? parsed.map((v) => Number(v) || 0) : []
              } catch {
                sparkline = []
              }
            }

            const current_price = Number(rawItem.current_price) || 0
            const change_amount = Number(rawItem.change_amount) || 0
            const change_percent = Number(rawItem.change_percent) || 0
            const open_price = Number(rawItem.open_price) || 0
            const high_price = Number(rawItem.high_price) || 0
            const low_price = Number(rawItem.low_price) || 0
            const prev_close = Number(rawItem.prev_close) || 0

            return {
              ...rawItem,
              current_price,
              change_amount,
              change_percent,
              open_price,
              high_price,
              low_price,
              prev_close,
              sparkline,
            }
          })

          for (const item of normalizedIndices) {
            const oldPrice = prevPrices.value[item.symbol]
            if (oldPrice !== undefined && oldPrice !== null) {
              if (item.current_price > oldPrice) {
                nextDirections[item.symbol] = 'up'
              } else if (item.current_price < oldPrice) {
                nextDirections[item.symbol] = 'down'
              } else {
                nextDirections[item.symbol] = 'same'
              }
            } else {
              nextDirections[item.symbol] = 'same'
            }
            nextPrices[item.symbol] = item.current_price
          }

          priceDirections.value = nextDirections
          prevPrices.value = nextPrices
          indices.value = normalizedIndices
          if (category === 'all') {
            setSwrCache(INDICES_CACHE_KEY, normalizedIndices)
          }
        }

        if (Array.isArray(data.market_clocks)) {
          marketClocks.value = data.market_clocks
          setSwrCache(CLOCKS_CACHE_KEY, data.market_clocks)
        }
        indicesUpdatedAt.value = data.updated_at || new Date().toLocaleTimeString()
      }
    } catch (err) {
      console.warn('Failed to fetch indices:', err)
    } finally {
      if (currentSeq === indicesReqSeq) {
        isLoadingIndices.value = false
      }
    }
  }

  async function init() {
    await Promise.allSettled([fetchRates(), fetchHoldingsSummary(), fetchHistory()])
  }

  function reset() {
    ratesReqSeq++
    holdingsReqSeq++
    historyReqSeq++
    indicesReqSeq++
    syncReqSeq++
    isLoadingRates.value = false
    isLoadingHistory.value = false
    isLoadingHoldings.value = false
    isLoadingIndices.value = false
    isSyncing.value = false
    baseCurrency.value = 'CNY'
    rates.value = { ...DEFAULT_RATES }
    holdingsSummary.value = null
    historyPoints.value = []
    prevRates.value = {}
    fxDirections.value = {}
    prevPrices.value = {}
    priceDirections.value = {}
    indices.value = []
    marketClocks.value = []
    lastSyncAt.value = null
    indicesUpdatedAt.value = null
    selectedDrawerIndex.value = null
    isDrawerOpen.value = false
    if (typeof localStorage !== 'undefined') {
      localStorage.removeItem(BASE_CURRENCY_STORAGE_KEY)
      localStorage.removeItem(RATES_CACHE_KEY)
      localStorage.removeItem(INDICES_CACHE_KEY)
      localStorage.removeItem(CLOCKS_CACHE_KEY)
    }
  }

  return {
    baseCurrency,
    rates,
    fxDirections,
    isLoadingRates,
    lastSyncAt,
    isSyncing,
    selectedCurrency,
    historyDays,
    historyPoints,
    isLoadingHistory,
    holdingsSummary,
    isLoadingHoldings,
    indices,
    marketClocks,
    indicesUpdatedAt,
    isLoadingIndices,
    autoRefreshInterval,
    isAnyMarketActive,
    activeCategory,
    prevPrices,
    priceDirections,
    selectedDrawerIndex,
    isDrawerOpen,
    setBaseCurrency,
    setSelectedCurrency,
    setHistoryDays,
    fetchRates,
    fetchHistory,
    fetchHoldingsSummary,
    syncExchangeRates,
    syncAllQuotes,
    updateRate,
    setAutoRefreshInterval,
    setActiveCategory,
    openIndexDrawer,
    closeIndexDrawer,
    fetchIndices,
    init,
    reset,
  }
})
