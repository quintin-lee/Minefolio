import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { nextTick } from 'vue'
import { setActivePinia, createPinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import { useDisplaySettingsStore, maskAmountText } from '@/stores/display-settings'
import SummaryCard from '@/components/SummaryCard.vue'
import DashboardBentoSummary from '@/components/dashboard/DashboardBentoSummary.vue'
import PromptStarters from '@/components/PromptStarters.vue'
import { summaryApi } from '@/api/summary'
import { readGlobalCss } from './support/styles'

vi.mock('@/api/summary', () => ({
  summaryApi: {
    get: vi.fn(),
  },
}))

function readSrc(relPath: string): string {
  return readFileSync(resolve(process.cwd(), relPath), 'utf8')
}

describe('global amount masking', () => {
  beforeEach(() => {
    localStorage.clear()
    document.documentElement.removeAttribute('data-amount-masked')
    vi.clearAllMocks()
  })

  afterEach(() => {
    const pinia = createPinia()
    setActivePinia(pinia)
    useDisplaySettingsStore().set(true)
    document.body.innerHTML = ''
  })

  it('maskAmountText falls back to raw text when Pinia is not active and masks reactively when active', () => {
    // No active Pinia (isolated component tests)
    setActivePinia(undefined)
    expect(maskAmountText('¥123.45')).toBe('¥123.45')

    setActivePinia(createPinia())
    const store = useDisplaySettingsStore()
    expect(store.showAmount).toBe(true)
    expect(store.maskText('¥123.45')).toBe('¥123.45')
    expect(maskAmountText('¥123.45')).toBe('¥123.45')

    store.set(false)
    expect(document.documentElement.getAttribute('data-amount-masked')).toBe('true')
    expect(store.maskText('¥123.45')).toBe('****')
    expect(store.maskText('¥123.45', '***')).toBe('***')
    expect(maskAmountText('¥123.45')).toBe('****')
    expect(maskAmountText('¥123.45', '---')).toBe('---')

    store.set(true)
    expect(document.documentElement.getAttribute('data-amount-masked')).toBeNull()
    expect(maskAmountText('¥123.45')).toBe('¥123.45')
  })

  it('SummaryCard redacts real digits in DOM and restores them when unmasked', async () => {
    const pinia = createPinia()
    setActivePinia(pinia)
    const store = useDisplaySettingsStore()
    store.set(true)

    const defaultCard = mount(SummaryCard, {
      props: { label: '总资产', value: '¥1,000.00', type: 'asset' },
      global: { plugins: [pinia] },
    })
    const countCard = mount(SummaryCard, {
      props: { label: '本月交易笔数', value: '12 笔', type: 'highlight', maskable: false },
      global: { plugins: [pinia] },
    })

    expect(defaultCard.find('.summary-value').classes()).toContain('mf-amount-mask')
    expect(defaultCard.find('.summary-value').text()).toBe('¥1,000.00')
    expect(countCard.find('.summary-value').classes()).not.toContain('mf-amount-mask')
    expect(countCard.find('.summary-value').text()).toBe('12 笔')

    store.set(false)
    await nextTick()

    const maskedVal = defaultCard.find('.summary-value')
    expect(maskedVal.text()).toBe('****')
    expect(maskedVal.text()).not.toContain('1,000')
    expect(maskedVal.attributes('data-amount-redacted')).toBe('vue')
    expect(maskedVal.attributes('aria-label')).toBe('已隐藏金额')
    expect(countCard.find('.summary-value').text()).toBe('12 笔')

    store.set(true)
    await nextTick()

    expect(defaultCard.find('.summary-value').text()).toBe('¥1,000.00')
    expect(defaultCard.find('.summary-value').attributes('data-amount-redacted')).toBeUndefined()
    expect(defaultCard.find('.summary-value').attributes('aria-label')).toBeUndefined()
  })

  it('DashboardBentoSummary hides currency symbol and redacts hero net worth text', async () => {
    const pinia = createPinia()
    setActivePinia(pinia)
    const store = useDisplaySettingsStore()
    store.set(true)

    const wrapper = mount(DashboardBentoSummary, {
      props: {
        selectedCurrency: 'CNY',
        multiCurrency: null,
        displayNetWorth: -4540.5,
        displayTotalAssets: 9965,
        displayTotalLiabilities: 14505.5,
        debtRatio: '145.6%',
        currentMonthBalance: -1200,
        dailyPnl: 350,
        netWorthChange: null,
      },
      global: {
        plugins: [pinia],
        stubs: {
          Icon: true,
          'el-row': { template: '<div><slot /></div>' },
          'el-col': { template: '<div><slot /></div>' },
          'el-button': { template: '<button><slot /></button>' },
        },
      },
    })

    expect(wrapper.find('.currency-symbol').exists()).toBe(true)
    expect(wrapper.find('.hero-main-val').text()).toContain('4,540.50')

    store.set(false)
    await nextTick()

    expect(wrapper.find('.currency-symbol').exists()).toBe(false)
    expect(wrapper.find('.hero-main-val').text()).toBe('****')
    expect(wrapper.find('.hero-main-val').text()).not.toContain('4,540')
    expect(wrapper.find('.hero-main-val').attributes('data-amount-redacted')).toBe('vue')

    store.set(true)
    await nextTick()

    expect(wrapper.find('.currency-symbol').exists()).toBe(true)
    expect(wrapper.find('.currency-symbol').text()).toBe('-¥')
    expect(wrapper.find('.hero-main-val').text()).toContain('4,540.50')
  })

  it('redacts DOM text nodes, scrubs title, tracks mutations, and restores losslessly', async () => {
    const pinia = createPinia()
    setActivePinia(pinia)
    const store = useDisplaySettingsStore()

    const host = document.createElement('div')
    host.innerHTML = [
      '<span id="amt" class="mf-amount-mask" title="¥159,500.00">¥159,500.00</span>',
      '<span id="multi" class="mf-amount-mask"></span>',
      '<span id="dash" class="mf-amount-mask">—</span>',
      '<span id="pill" class="mf-amount-pill">¥12,345.00</span>',
      '<span id="pct" class="mf-amount-unmasked">12.5%</span>',
      '<span id="latency" class="metric-value">42 ms</span>',
    ].join('')
    document.body.appendChild(host)

    const multiEl = host.querySelector('#multi')!
    multiEl.appendChild(document.createTextNode('+'))
    multiEl.appendChild(document.createTextNode('¥35.00'))

    store.set(false)

    const amtEl = host.querySelector('#amt')!
    const dashEl = host.querySelector('#dash')!
    const pillEl = host.querySelector('#pill')!
    const pctEl = host.querySelector('#pct')!
    const latencyEl = host.querySelector('#latency')!

    expect(amtEl.textContent).toBe('****')
    expect(amtEl.hasAttribute('title')).toBe(false)
    expect(amtEl.getAttribute('aria-label')).toBe('已隐藏金额')
    expect(amtEl.getAttribute('data-amount-redacted')).toBe('true')
    expect(multiEl.textContent).toBe('****')
    expect(dashEl.textContent).toBe('—')
    expect(pillEl.textContent).toBe('****')
    expect(pctEl.textContent).toBe('12.5%')
    expect(latencyEl.textContent).toBe('42 ms')
    expect(host.textContent).not.toContain('159,500')
    expect(host.textContent).not.toContain('35.00')
    expect(host.textContent).not.toContain('12,345')

    // Dynamic insertion while masked
    const dynamicEl = document.createElement('span')
    dynamicEl.id = 'dyn'
    dynamicEl.className = 'mf-amount-mask'
    dynamicEl.textContent = '$999.99'
    host.appendChild(dynamicEl)

    // Existing redacted text node updated externally (e.g. Vue reactivity)
    amtEl.firstChild!.nodeValue = '¥200,000.00'

    await nextTick()
    await Promise.resolve()

    expect(dynamicEl.textContent).toBe('****')
    expect(amtEl.textContent).toBe('****')
    expect(host.textContent).not.toContain('999.99')
    expect(host.textContent).not.toContain('200,000')

    // Restore reveals exact latest values and original attributes
    store.set(true)

    expect(amtEl.textContent).toBe('¥200,000.00')
    expect(amtEl.getAttribute('title')).toBe('¥159,500.00')
    expect(amtEl.hasAttribute('data-amount-redacted')).toBe(false)
    expect(amtEl.hasAttribute('aria-label')).toBe(false)
    expect(multiEl.textContent).toBe('+¥35.00')
    expect(pillEl.textContent).toBe('¥12,345.00')
    expect(dynamicEl.textContent).toBe('$999.99')
    expect(dashEl.textContent).toBe('—')
    expect(pctEl.textContent).toBe('12.5%')
    expect(latencyEl.textContent).toBe('42 ms')
  })

  it('PromptStarters masks starter card descriptions when showAmount is false while keeping AI prompt unmasked', async () => {
    const pinia = createPinia()
    setActivePinia(pinia)
    const store = useDisplaySettingsStore()
    store.set(false)

    vi.mocked(summaryApi.get).mockResolvedValueOnce({
      total_assets: 200000,
      total_liabilities: 50000,
      net_worth: 150000,
      category_breakdown: [],
      trend: [],
    } as any)

    const wrapper = mount(PromptStarters, {
      global: {
        plugins: [pinia],
        stubs: { Icon: true },
      },
    })
    await flushPromises()

    const cards = wrapper.findAll('.starter-card')
    const debtCard = cards.find((c) => c.text().includes('负债健康度'))
    const healthCard = cards.find((c) => c.text().includes('全景资产配置'))
    expect(debtCard?.text()).toContain('****')
    expect(debtCard?.text()).not.toContain('50,000')
    expect(healthCard?.text()).toContain('****')
    expect(healthCard?.text()).not.toContain('150,000')

    await debtCard!.trigger('click')
    const emitted = wrapper.emitted('select')
    expect(emitted).toBeTruthy()
    expect(emitted![0]![0]).toContain('50,000')
    expect(emitted![0]![0]).toContain('150,000')
  })

  it('initializes display settings in App.vue and registers canonical mask selectors in index.css', () => {
    const appSrc = readSrc('src/App.vue')
    expect(appSrc).toContain('useDisplaySettingsStore()')

    const css = readGlobalCss()
    expect(css).toMatch(/\[data-amount-masked=['"]true['"]\] \.mf-amount-mask/)
    expect(css).toMatch(/\[data-amount-masked=['"]true['"]\] \.mf-amount-pill/)
    expect(css).toMatch(/\[data-amount-masked=['"]true['"]\] \.mf-amount-unmasked/)
  })

  it('avoids double masking in AssetBreakdownPie and keeps count cards unmasked', () => {
    const pieSrc = readSrc('src/components/AssetBreakdownPie.vue')
    expect(pieSrc).toContain('center-val mf-amount-mask')
    expect(pieSrc).not.toMatch(/center-val[^>]*\?\s*formatCurrency/)

    const txSrc = readSrc('src/views/Transactions.vue')
    expect(txSrc).toContain(':label="t(\'transactions.monthlyCount\')"')
    expect(txSrc).toMatch(
      /<SummaryCard[\s\S]*?:label="t\('transactions\.monthlyCount'\)"[\s\S]*?:maskable="false"/,
    )

    const plansSrc = readSrc('src/views/Plans.vue')
    expect(plansSrc).toMatch(
      /<SummaryCard(?:(?!<\/?SummaryCard)[\s\S])*viewsPortfolio\.plans\.activePlanCountLabel(?:(?!<\/?SummaryCard)[\s\S])*:maskable="false"/,
    )
  })

  it('covers all audited desktop views, mobile views, and shared components with masking classes or maskAmountText', () => {
    const cssMaskedFiles = [
      'src/views/Dashboard.vue',
      'src/views/Assets.vue',
      'src/views/Holdings.vue',
      'src/views/Transactions.vue',
      'src/components/expenses/DailyExpenseFormDialog.vue',
      'src/views/Reports.vue',
      'src/views/Plans.vue',
      'src/views/AssetDetail.vue',
      'src/views/AuditLogs.vue',
      'src/views-mobile/DashboardMobile.vue',
      'src/views-mobile/AssetsMobile.vue',
      'src/views-mobile/HoldingsMobile.vue',
      'src/views-mobile/DailyExpensesMobile.vue',
      'src/views-mobile/PlansMobile.vue',
      'src/components/CashflowCalendar.vue',
      'src/components/market/FxHoldingsSummary.vue',
      'src/components/FinancialEntityPopover.vue',
      'src/components/BatchActionCard.vue',
      'src/components/chat/ActionCardParamsEditor.vue',
      'src/components/chat/ActionCardDiffSection.vue',
    ]
    for (const file of cssMaskedFiles) {
      expect(readSrc(file), `${file} should use mf-amount-mask`).toContain('mf-amount-mask')
    }

    const textMaskedFiles = [
      'src/components/PromptStarters.vue',
      'src/components/chat/ActionCardParamsEditor.vue',
      'src/utils/chat-tool-meta.ts',
      'src/components/AssetMentionMenu.vue',
      'src/components/QuickRecordDialog.vue',
      'src/components/DcaPlanDialog.vue',
      'src/components/CashflowScheduleDialog.vue',
      'src/components/transactions/TransactionFormDialog.vue',
      'src/composables/useTransactionsPage.ts',
      'src/components/expenses/DailyExpenseFormDialog.vue',
    ]
    for (const file of textMaskedFiles) {
      expect(readSrc(file), `${file} should use maskAmountText`).toContain('maskAmountText')
    }
  })

  it('displaySettings toggles data-amount-masked attribute for charts and views', () => {
    const store = useDisplaySettingsStore()
    expect(store.showAmount).toBe(true)
    expect(document.documentElement.getAttribute('data-amount-masked')).toBeNull()

    store.set(false)
    expect(store.showAmount).toBe(false)
    expect(document.documentElement.getAttribute('data-amount-masked')).toBe('true')

    store.set(true)
    expect(store.showAmount).toBe(true)
    expect(document.documentElement.getAttribute('data-amount-masked')).toBeNull()
  })
})
