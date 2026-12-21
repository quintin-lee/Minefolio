// @vitest-environment jsdom
import { defineComponent, h, inject, nextTick, provide } from 'vue'
import { createPinia, setActivePinia } from 'pinia'
import { flushPromises, mount } from '@vue/test-utils'
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import AssetDetail from '@/views/AssetDetail.vue'
import { setLocale, useI18n } from '@/composables/useI18n'
import { getTransactionTypeLabel, getTransactionTypeTagType } from '@/utils/transaction-types'

const detailMock = vi.fn()
const priceHistoryMock = vi.fn().mockResolvedValue([])

vi.mock('vue-router', () => ({
  useRoute: () => ({ params: { id: '43' }, path: '/assets/43', query: {} }),
  useRouter: () => ({ push: vi.fn(), back: vi.fn() }),
}))

vi.mock('@/api/assets', () => ({
  assetsApi: { detail: (...args: unknown[]) => detailMock(...args) },
}))

vi.mock('@/api/market', () => ({
  marketApi: { priceHistory: (...args: unknown[]) => priceHistoryMock(...args) },
}))

const TABLE_DATA_KEY = Symbol('tableData')

const ElTableStub = defineComponent({
  name: 'ElTable',
  props: { data: { type: Array, default: () => [] } },
  setup(props, { slots }) {
    provide(TABLE_DATA_KEY, () => props.data as Array<Record<string, unknown>>)
    return () => h('table', { class: 'el-table-stub' }, [slots.default?.()])
  },
})

const ElTableColumnStub = defineComponent({
  name: 'ElTableColumn',
  props: { prop: { type: String, default: '' }, label: { type: String, default: '' } },
  setup(props, { slots }) {
    const getRows = inject<() => Array<Record<string, unknown>>>(TABLE_DATA_KEY, () => [])
    return () =>
      h(
        'div',
        { class: 'el-table-col-stub', 'data-prop': props.prop },
        getRows().map((row, idx) =>
          h(
            'div',
            { class: 'el-table-cell-stub', 'data-prop': props.prop, 'data-row': String(idx) },
            slots.default ? slots.default({ row, $index: idx }) : String(row[props.prop] ?? ''),
          ),
        ),
      )
  },
})

const ElTagStub = defineComponent({
  name: 'ElTag',
  props: { type: { type: String, default: '' } },
  setup(props, { slots }) {
    return () => h('span', { class: 'el-tag-stub', 'data-type': props.type }, slots.default?.())
  },
})

describe('transaction type localization helpers', () => {
  afterEach(() => {
    setLocale('zh-CN')
  })

  it('maps core and extra backend transaction types in zh-CN and en-US', () => {
    const { t } = useI18n()

    setLocale('zh-CN')
    expect(getTransactionTypeLabel('buy', t)).toBe('买入')
    expect(getTransactionTypeLabel('fee', t)).toBe('手续费')
    expect(getTransactionTypeLabel('sell', t)).toBe('卖出')
    expect(getTransactionTypeLabel('drip', t)).toBe('分红再投')
    expect(getTransactionTypeLabel('dividend', t)).toBe('分红')
    expect(getTransactionTypeLabel('tax', t)).toBe('税金')
    expect(getTransactionTypeLabel('expense', t)).toBe('支出')
    expect(getTransactionTypeLabel('withdraw', t)).toBe('取出')
    expect(getTransactionTypeLabel('adjustment', t)).toBe('调整')

    setLocale('en-US')
    expect(getTransactionTypeLabel('buy', t)).toBe('Buy')
    expect(getTransactionTypeLabel('fee', t)).toBe('Fee')
    expect(getTransactionTypeLabel('sell', t)).toBe('Sell')
    expect(getTransactionTypeLabel('drip', t)).toBe('DRIP')
    expect(getTransactionTypeLabel('dividend', t)).toBe('Dividend')
    expect(getTransactionTypeLabel('tax', t)).toBe('Tax')
    expect(getTransactionTypeLabel('expense', t)).toBe('Expense')
    expect(getTransactionTypeLabel('withdraw', t)).toBe('Withdrawal')
    expect(getTransactionTypeLabel('adjustment', t)).toBe('Adjustment')
  })

  it('returns raw code and info tag for unknown types', () => {
    const translate = vi.fn((k: string) => k)
    expect(getTransactionTypeLabel('custom_unknown', translate)).toBe('custom_unknown')
    expect(translate).not.toHaveBeenCalled()
    expect(getTransactionTypeTagType('custom_unknown')).toBe('info')
    expect(getTransactionTypeTagType('buy')).toBe('primary')
    expect(getTransactionTypeTagType('fee')).toBe('info')
    expect(getTransactionTypeTagType('dividend')).toBe('success')
  })
})

describe('AssetDetail.vue transaction type column', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    setLocale('zh-CN')
    detailMock.mockReset()
    priceHistoryMock.mockReset()
    priceHistoryMock.mockResolvedValue([])
  })

  afterEach(() => {
    setLocale('zh-CN')
  })

  it('renders localized labels and tags instead of raw enum codes', async () => {
    detailMock.mockResolvedValue({
      id: 43,
      name: 'Test Fund',
      currency: 'CNY',
      current_value: 1000,
      cost_basis: 900,
      quantity: 100,
      net_value: 10,
      portfolio_weight: 0.25,
      transactions: [
        {
          id: 1,
          transaction_date: '2026-12-01',
          transaction_type: 'buy',
          is_opening: true,
          quantity: 100,
          price_per_unit: 9,
          amount: 900,
          currency: 'CNY',
          note: 'initial',
        },
        {
          id: 2,
          transaction_date: '2026-12-02',
          transaction_type: 'fee',
          amount: 5,
          currency: 'CNY',
          note: 'commission',
        },
        {
          id: 3,
          transaction_date: '2026-12-03',
          transaction_type: 'dividend',
          amount: 20,
          currency: 'CNY',
          note: 'cash div',
        },
      ],
    })

    const wrapper = mount(AssetDetail, {
      global: {
        mocks: {
          $router: { push: vi.fn(), back: vi.fn() },
        },
        directives: {
          loading: () => {},
        },
        stubs: {
          Icon: true,
          PageHeader: true,
          EmptyState: true,
          CardGridSkeleton: true,
          AssetPriceLine: true,
          IntervalReturnTabs: true,
          HoldingsDailyPnlPanel: true,
          'el-button': true,
          'el-tooltip': true,
          'el-alert': true,
          'el-table': ElTableStub,
          'el-table-column': ElTableColumnStub,
          'el-tag': ElTagStub,
        },
      },
    })

    await flushPromises()

    const typeCells = wrapper.findAll('.el-table-cell-stub[data-prop="transaction_type"]')
    expect(typeCells).toHaveLength(3)

    expect(typeCells[0].text()).toContain('买入')
    expect(typeCells[0].text()).toContain('期初')
    expect(typeCells[0].text()).not.toContain('buy')
    expect(typeCells[0].find('.el-tag-stub').attributes('data-type')).toBe('primary')

    expect(typeCells[1].text()).toContain('手续费')
    expect(typeCells[1].text()).not.toContain('fee')
    expect(typeCells[1].find('.el-tag-stub').attributes('data-type')).toBe('info')

    expect(typeCells[2].text()).toContain('分红')
    expect(typeCells[2].text()).not.toContain('dividend')
    expect(typeCells[2].find('.el-tag-stub').attributes('data-type')).toBe('success')

    setLocale('en-US')
    await nextTick()

    const enCells = wrapper.findAll('.el-table-cell-stub[data-prop="transaction_type"]')
    expect(enCells[0].text()).toContain('Buy')
    expect(enCells[1].text()).toContain('Fee')
    expect(enCells[2].text()).toContain('Dividend')
  })
})
