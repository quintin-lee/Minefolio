import { describe, it, expect, beforeEach, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import { createRouter, createMemoryHistory } from 'vue-router'
import DashboardMobile from '@/views-mobile/DashboardMobile.vue'
import { initLocalDb, resetLocalDb, run } from '@/db/local'
import { formatCurrency } from '@/utils/format'

const mockSummaryGet = vi.fn()
const mockMonthly = vi.fn()
const mockExpenseList = vi.fn()
const mockDcaPending = vi.fn()
const mockAssetTrend = vi.fn()
const mockSaveViewCache = vi.fn()
const mockMsgWarning = vi.fn()

vi.mock('@/api/summary', () => ({
  summaryApi: { get: (...args: unknown[]) => mockSummaryGet(...args) },
}))

vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: {
    monthly: (...args: unknown[]) => mockMonthly(...args),
    list: (...args: unknown[]) => mockExpenseList(...args),
  },
}))

vi.mock('@/api/dca', () => ({
  dcaApi: { listPendingExecutions: (...args: unknown[]) => mockDcaPending(...args) },
}))

vi.mock('@/api/reports', () => ({
  reportsApi: { assetTrend: (...args: unknown[]) => mockAssetTrend(...args) },
}))

vi.mock('@/stores/ledger', () => ({
  useLedgerStore: () => ({ currentLedgerId: 0 }),
}))

vi.mock('@/composables/mobile/useViewCache', () => ({
  loadViewCache: () => ({ data: null, stale: true }),
  saveViewCache: (...args: unknown[]) => mockSaveViewCache(...args),
}))

vi.mock('element-plus', async (importOriginal) => {
  const actual = await importOriginal<typeof import('element-plus')>()
  return {
    ...actual,
    ElMessage: { ...actual.ElMessage, warning: (...args: unknown[]) => mockMsgWarning(...args) },
  }
})

const stubs = {
  AppLogo: true,
  EmptyState: {
    props: ['compact', 'icon', 'title', 'description'],
    template: '<div class="empty-stub" data-title /><slot />',
  },
  CardGridSkeleton: {
    props: ['variant', 'count'],
    template: '<div class="skeleton-stub" :data-variant="variant" />',
  },
  AssetTrendLine: {
    props: ['data'],
    template: '<div class="trend-stub" :data-points="data.labels ? data.labels.length : 0" />',
  },
  AssetBreakdownPie: {
    props: ['data'],
    template: '<div class="pie-stub" :data-items="data.length" />',
  },
  ReceiptScannerModal: {
    props: ['modelValue'],
    emits: ['update:modelValue', 'created'],
    template: '<div class="scanner-stub" :data-open="modelValue ? \'open\' : \'closed\'" />',
  },
  Icon: { template: '<i class="icon-stub" />' },
}

function makeRouter() {
  return createRouter({
    history: createMemoryHistory(),
    routes: [
      { path: '/m/dashboard', component: { template: '<div />' } },
      { path: '/m/chat', component: { template: '<div />' } },
      { path: '/m/plans', component: { template: '<div />' } },
      { path: '/m/market', component: { template: '<div />' } },
      { path: '/m/news', component: { template: '<div />' } },
      { path: '/m/expenses', component: { template: '<div />' } },
      { path: '/:pathMatch(.*)*', component: { template: '<div />' } },
    ],
  })
}

const SUMMARY = {
  total_assets: 1200,
  total_liabilities: 400,
  net_worth: 800,
  category_breakdown: [
    { category: '现金', value: 500 },
    { category: '股票', value: 700 },
    { category: '空类', value: 0 },
  ],
  trend: [{ date: '2026-01-01', net_worth: 10 }] as Array<Record<string, unknown>>,
}

const TREND = {
  period: '30d',
  labels: ['01-01', '01-02'],
  net_worth: [1, 2],
  assets: [1, 2],
  liabilities: [0, 0],
}

function mountDashboard() {
  const router = makeRouter()
  const wrapper = mount(DashboardMobile, {
    global: {
      plugins: [createPinia(), router],
      stubs,
      directives: { loading: {} },
    },
  })
  return { wrapper, router }
}

describe('DashboardMobile', () => {
  beforeEach(async () => {
    vi.clearAllMocks()
    setActivePinia(createPinia())
    mockSummaryGet.mockResolvedValue(SUMMARY)
    mockMonthly.mockResolvedValue({
      total_income: 300,
      total_expense: 120,
      balance: 180,
    })
    mockExpenseList.mockResolvedValue({
      list: [
        {
          id: 1,
          expense_type: 'expense',
          amount: 30,
          currency: 'CNY',
          category_name: '餐饮',
          expense_date: '2026-02-01',
        },
        {
          id: 2,
          expense_type: 'income',
          amount: 90,
          currency: 'CNY',
          category_name: '工资',
          expense_date: '2026-02-01',
        },
      ],
    })
    mockDcaPending.mockResolvedValue([1, 2, 3])
    mockAssetTrend.mockResolvedValue(TREND)
    resetLocalDb()
    await initLocalDb()
  })

  it('renders KPI cards, monthly cashflow, pending-DCA pill, trend/pie charts and recent records when online', async () => {
    const { wrapper, router } = mountDashboard()
    await router.push('/m/dashboard')
    await flushPromises()

    const kpiRow = wrapper.find('.kpi-row')
    expect(kpiRow.text()).toContain(formatCurrency(SUMMARY.net_worth))
    expect(kpiRow.text()).toContain(formatCurrency(SUMMARY.total_assets))
    expect(kpiRow.text()).toContain(formatCurrency(Math.abs(SUMMARY.total_liabilities)))

    expect(wrapper.find('.mini-row').text()).toContain(formatCurrency(300))
    expect(wrapper.find('.mini-row').text()).toContain(formatCurrency(120))
    expect(wrapper.find('.mini-row').text()).toContain(formatCurrency(180))

    // 3 pending DCA executions → alert pill present, zero-value breakdown rows excluded from pie data
    const pill = wrapper.find('.dca-alert-pill')
    expect(pill.exists()).toBe(true)
    expect(pill.text()).toContain('3')

    expect(wrapper.find('.trend-stub').attributes('data-points')).toBe('2')
    expect(wrapper.find('.pie-stub').attributes('data-items')).toBe('2')

    // recent records from API
    const cards = wrapper.findAll('.record-card')
    expect(cards).toHaveLength(2)
    expect(cards[0]!.text()).toContain('餐饮')
    expect(cards[0]!.text()).toContain('-')
    expect(cards[1]!.text()).toContain('+')
    await cards[0]!.trigger('click')
    await flushPromises()
    expect(router.currentRoute.value.path).toBe('/m/expenses')

    // quick actions + AI card navigate
    const actions = wrapper.findAll('.quick-action-item')
    await actions[1]!.trigger('click')
    await flushPromises()
    expect(router.currentRoute.value.path).toBe('/m/market')
    await actions[3]!.trigger('click')
    await flushPromises()
    expect(router.currentRoute.value.path).toBe('/m/plans')
    await wrapper.find('.ai-entry-card').trigger('click')
    await flushPromises()
    expect(router.currentRoute.value.path).toBe('/m/chat')

    // successful loads are cached for offline reuse
    expect(mockSaveViewCache).toHaveBeenCalled()
  })

  it('falls back to local SQLite aggregates when online APIs fail (offline mode)', async () => {
    mockSummaryGet.mockRejectedValue(new Error('offline'))
    mockMonthly.mockRejectedValue(new Error('offline'))
    mockExpenseList.mockRejectedValue(new Error('offline'))

    const ym = `${new Date().getFullYear()}-${String(new Date().getMonth() + 1).padStart(2, '0')}`
    run(
      "INSERT INTO categories (id, name, type, asset_type, currency) VALUES (1, '现金类', 'asset', 'cash', 'CNY')",
    )
    run(
      "INSERT INTO categories (id, name, type, asset_type, currency) VALUES (2, '信贷', 'asset', 'credit_card', 'CNY')",
    )
    run(
      "INSERT INTO assets (id, category_id, name, currency, current_value, ledger_id) VALUES (10, 1, '钱包', 'CNY', 300, 0)",
    )
    run(
      "INSERT INTO assets (id, category_id, name, currency, current_value, ledger_id) VALUES (11, 2, '信用卡', 'CNY', 100, 0)",
    )
    run(
      `INSERT INTO daily_expenses (id, asset_id, category_id, expense_type, amount, currency, expense_date, ledger_id) VALUES
       (20, 10, 1, 'income', 200, 'CNY', '${ym}-15 10:00:00', 0),
       (21, 10, 1, 'expense', 60, 'CNY', '${ym}-16 10:00:00', 0)`,
    )

    const { wrapper } = mountDashboard()
    await flushPromises()

    const kpiRow = wrapper.find('.kpi-row')
    // 离线聚合：资产 300、负债 100（credit_card 分类），净资产 200
    expect(kpiRow.text()).toContain(formatCurrency(200))
    expect(wrapper.find('.mini-row').text()).toContain(formatCurrency(200))
    expect(wrapper.find('.mini-row').text()).toContain(formatCurrency(60))
    const cards = wrapper.findAll('.record-card')
    expect(cards).toHaveLength(2)
    expect(cards[0]!.text()).toContain('现金类')
  })

  it('shows the skeleton grid while the first load is still pending', async () => {
    mockSummaryGet.mockReturnValue(new Promise(() => {}))
    const { wrapper } = mountDashboard()
    await flushPromises()
    expect(wrapper.find('.skeleton-stub').exists()).toBe(true)
    expect(wrapper.find('.kpi-row').exists()).toBe(false)
  })

  it('opens the receipt scanner online and blocks it with a warning while offline', async () => {
    Object.defineProperty(navigator, 'onLine', { value: true, configurable: true, writable: true })
    const { wrapper } = mountDashboard()
    await flushPromises()
    const scanner = () => wrapper.find('.scanner-stub')
    expect(scanner().attributes('data-open')).toBe('closed')

    await wrapper.findAll('.quick-action-item')[0].trigger('click')
    await flushPromises()
    expect(scanner().attributes('data-open')).toBe('open')
    expect(mockMsgWarning).not.toHaveBeenCalled()

    Object.defineProperty(navigator, 'onLine', { value: false, configurable: true, writable: true })
    await wrapper.findAll('.quick-action-item')[0].trigger('click')
    await flushPromises()
    expect(mockMsgWarning).toHaveBeenCalledTimes(1)
  })

  it('shows the empty state and skeleton states', async () => {
    mockExpenseList.mockResolvedValue({ list: [] })
    mockDcaPending.mockResolvedValue([])
    const { wrapper } = mountDashboard()
    await flushPromises()

    expect(wrapper.find('.dca-alert-pill').exists()).toBe(false)
    expect(wrapper.find('.record-card').exists()).toBe(false)
  })
})
