import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { defineComponent, h } from 'vue'
import { createPinia, setActivePinia } from 'pinia'
import { flushPromises, mount } from '@vue/test-utils'
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import SummaryCard from '@/components/SummaryCard.vue'
import { setSwrCache } from '@/utils/swr-cache'
import { useDashboardData } from '@/composables/useDashboardData'
import { useReportsPage } from '@/composables/useReportsPage'

const summaryGetMock = vi.fn()
const expenseYearlyMock = vi.fn().mockResolvedValue({ labels: [], income: [], expense: [] })
const expenseMonthlyMock = vi.fn().mockResolvedValue({
  year: 2026,
  month: 12,
  total_income: 100,
  total_expense: 35,
  balance: 65,
  by_category: [],
  by_tag: [],
  daily_breakdown: [],
})
const expenseTrendMock = vi.fn().mockResolvedValue({ labels: [], income: [], expense: [] })
const assetTrendMock = vi
  .fn()
  .mockResolvedValue({ period: '30d', labels: [], net_worth: [], assets: [], liabilities: [] })
const assetBreakdownMock = vi.fn().mockResolvedValue({
  assets: [],
  liabilities: [],
  total_assets: 0,
  total_liabilities: 0,
  net_worth: 0,
})
const expenseTagMock = vi.fn().mockResolvedValue({ period: '2026-12', items: [] })
const txPerfMock = vi.fn().mockResolvedValue({
  total_trades: 0,
  total_gain: 0,
  total_loss: 0,
  net_gain: 0,
  trades: [],
})
const fxPnlMock = vi.fn().mockResolvedValue({
  total_foreign_market_base: 0,
  total_foreign_cost_base: 0,
  total_asset_pnl_base: 0,
  total_fx_pnl_base: 0,
  total_combined_pnl_base: 0,
  assets: [],
})
const portfolioAnalyticsMock = vi.fn().mockResolvedValue({})
const portfolioRebalanceMock = vi.fn().mockResolvedValue({})
const positionOverviewMock = vi.fn().mockResolvedValue(null)
const dcaPendingMock = vi.fn().mockResolvedValue([])
const dailyMonthlyMock = vi
  .fn()
  .mockResolvedValue({ total_income: 0, total_expense: 0, balance: 0 })
const dailyListMock = vi.fn().mockResolvedValue({ list: [], total: 0 })
const multiCurrencyMock = vi.fn().mockResolvedValue(null)

vi.mock('vue-router', () => ({
  useRouter: () => ({ push: vi.fn(), back: vi.fn() }),
  useRoute: () => ({ path: '/dashboard', query: {} }),
}))

vi.mock('@/api/summary', () => ({
  summaryApi: { get: (...args: unknown[]) => summaryGetMock(...args) },
}))

vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: {
    monthly: (...args: unknown[]) => dailyMonthlyMock(...args),
    list: (...args: unknown[]) => dailyListMock(...args),
  },
}))

vi.mock('@/api/dca', () => ({
  dcaApi: { listPendingExecutions: (...args: unknown[]) => dcaPendingMock(...args) },
}))

vi.mock('@/api/market', () => ({
  marketApi: { getMultiCurrencySummary: (...args: unknown[]) => multiCurrencyMock(...args) },
}))

vi.mock('@/api/reports', () => ({
  reportsApi: {
    expenseYearly: (...args: unknown[]) => expenseYearlyMock(...args),
    expenseMonthly: (...args: unknown[]) => expenseMonthlyMock(...args),
    expenseTrend: (...args: unknown[]) => expenseTrendMock(...args),
    assetTrend: (...args: unknown[]) => assetTrendMock(...args),
    assetBreakdown: (...args: unknown[]) => assetBreakdownMock(...args),
    expenseTag: (...args: unknown[]) => expenseTagMock(...args),
    transactionPerformance: (...args: unknown[]) => txPerfMock(...args),
    fxPnl: (...args: unknown[]) => fxPnlMock(...args),
    portfolioAnalytics: (...args: unknown[]) => portfolioAnalyticsMock(...args),
    portfolioRebalance: (...args: unknown[]) => portfolioRebalanceMock(...args),
    positionOverview: (...args: unknown[]) => positionOverviewMock(...args),
    saveTargetAllocations: vi.fn().mockResolvedValue(undefined),
  },
}))

describe('loading skeletons, no stale cache flash, and lazy report tabs', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  afterEach(() => {
    vi.unstubAllGlobals()
  })

  it('SummaryCard shows skeleton while loading and exact final figure immediately without count-up flash', () => {
    vi.stubGlobal('matchMedia', () => ({ matches: false }))
    vi.stubGlobal('requestAnimationFrame', () => 1)
    vi.stubGlobal('cancelAnimationFrame', () => {})

    const loadingWrapper = mount(SummaryCard, {
      props: {
        label: '持仓总市值',
        value: '¥159,500.00',
        badge: '+5.00%',
        subtext: '已更新',
        loading: true,
      },
    })
    expect(loadingWrapper.find('.mf-skeleton-block').exists()).toBe(true)
    expect(loadingWrapper.find('.summary-value').exists()).toBe(false)
    expect(loadingWrapper.find('.trend-badge').exists()).toBe(false)
    expect(loadingWrapper.find('.summary-subtext').exists()).toBe(false)

    const loadedWrapper = mount(SummaryCard, {
      props: {
        label: '持仓总市值',
        value: '¥159,500.00',
        loading: false,
      },
    })
    expect(loadedWrapper.find('.summary-value').text()).toBe('¥159,500.00')
  })

  it('useDashboardData starts in skeleton loading even with stale SWR cache and fetches in parallel', async () => {
    setSwrCache('minefolio_cache_dashboard_summary_default', {
      total_assets: 67951.05,
      total_liabilities: 0,
      net_worth: 67951.05,
      category_breakdown: [],
      trend: [],
    })

    let resolveSummary!: (v: unknown) => void
    summaryGetMock.mockReturnValueOnce(
      new Promise((resolve) => {
        resolveSummary = resolve
      }),
    )

    let state!: ReturnType<typeof useDashboardData>
    mount(
      defineComponent({
        setup() {
          state = useDashboardData()
          return () => h('div')
        },
      }),
    )

    expect(state.loading.value).toBe(true)
    expect(state.isFirstLoad.value).toBe(true)
    expect(state.summary.value.net_worth).toBe(0)
    // Parallel dispatch: secondary APIs fired before summary resolves
    expect(summaryGetMock).toHaveBeenCalledTimes(1)
    expect(expenseYearlyMock).toHaveBeenCalledTimes(1)
    expect(dailyMonthlyMock).toHaveBeenCalledTimes(1)
    expect(dailyListMock).toHaveBeenCalledTimes(1)
    expect(positionOverviewMock).toHaveBeenCalledTimes(1)

    resolveSummary({
      total_assets: 159500,
      total_liabilities: 0,
      net_worth: 159500,
      category_breakdown: [],
      trend: [],
    })
    await flushPromises()

    expect(state.loading.value).toBe(false)
    expect(state.isFirstLoad.value).toBe(false)
    expect(state.summary.value.net_worth).toBe(159500)
  })

  it('useReportsPage lazily fetches portfolioAnalytics and portfolioRebalance only when tabs activate', async () => {
    let state!: ReturnType<typeof useReportsPage>
    mount(
      defineComponent({
        setup() {
          state = useReportsPage()
          return () => h('div')
        },
      }),
    )
    await flushPromises()

    expect(expenseMonthlyMock).toHaveBeenCalledTimes(1)
    expect(portfolioAnalyticsMock).not.toHaveBeenCalled()
    expect(portfolioRebalanceMock).not.toHaveBeenCalled()

    state.activeTab.value = 'performance'
    await flushPromises()
    expect(portfolioAnalyticsMock).toHaveBeenCalledTimes(1)
    expect(portfolioRebalanceMock).not.toHaveBeenCalled()

    state.activeTab.value = 'rebalance'
    await flushPromises()
    expect(portfolioRebalanceMock).toHaveBeenCalledTimes(1)
  })

  it('router guard does not block NotFound or authenticated cold start on checkSystemStatus', () => {
    const code = readFileSync(resolve(process.cwd(), 'src/router/index.ts'), 'utf8')
    expect(code).toContain("if (to.name === 'NotFound')")
    expect(code).toContain('if (auth.token)')
    expect(code).toContain('void auth.checkSystemStatus({ timeout: 3000 })')
  })
})
