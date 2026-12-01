import { describe, it, expect, beforeEach, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import {
  formatDailyPnlPct,
  isOpeningPctSuppressed,
  isOpeningPriceDeviation,
  openingDayTooltip,
} from '@/utils/daily-pnl-display'

const mocks = vi.hoisted(() => ({
  chartSetOption: vi.fn(),
  chartResize: vi.fn(),
  chartDispose: vi.fn(),
  chartOn: vi.fn(),
  holdingsDailyPnl: vi.fn(),
}))

vi.mock('@/api/reports', () => ({
  reportsApi: {
    holdingsDailyPnl: mocks.holdingsDailyPnl,
  },
}))

vi.mock('@/api/market', () => ({
  marketApi: {
    backfillHistorySingle: vi.fn(),
    backfillHistoryAll: vi.fn(),
  },
}))

vi.mock('@/utils/echarts', () => ({
  default: {
    init: vi.fn(() => ({
      setOption: mocks.chartSetOption,
      resize: mocks.chartResize,
      dispose: mocks.chartDispose,
      on: mocks.chartOn,
    })),
  },
}))

vi.mock('@/utils/echarts-theme', () => ({
  resolveChartPalette: () => ({
    surfaceCard: '#fff',
    border: '#ccc',
    borderSubtle: '#eee',
    textMain: '#111',
    textMuted: '#666',
    gain: '#e11d48',
    loss: '#059669',
  }),
  useChartThemeSync: vi.fn(),
}))

import HoldingsDailyPnlPanel from '@/components/HoldingsDailyPnlPanel.vue'
import TransactionFormDialog from '@/components/transactions/TransactionFormDialog.vue'
import { localThisMonth } from '@/utils/format'

describe('Opening Position Daily PnL Guards & UI', () => {
  beforeEach(() => {
    vi.clearAllMocks()
    setActivePinia(createPinia())
    Object.defineProperty(HTMLElement.prototype, 'clientWidth', {
      configurable: true,
      value: 400,
    })
    Object.defineProperty(HTMLElement.prototype, 'clientHeight', {
      configurable: true,
      value: 220,
    })
  })

  it('suppresses abnormal or zero opening-day percentage and detects >20% price deviation', () => {
    expect(
      isOpeningPctSuppressed({
        dailyPnl: 13852.5,
        dailyPnlPct: 1378.36,
        isOpeningDay: true,
      }),
    ).toBe(true)
    expect(
      formatDailyPnlPct({
        dailyPnl: 13852.5,
        dailyPnlPct: 1378.36,
        isOpeningDay: true,
      }),
    ).toBe('--')
    expect(
      formatDailyPnlPct({
        dailyPnl: 0,
        dailyPnlPct: 0,
        isOpeningDay: true,
        prevMarketValue: 0,
      }),
    ).toBe('--')
    expect(
      formatDailyPnlPct({
        dailyPnl: 142.5,
        dailyPnlPct: 0.96,
        isOpeningDay: false,
      }),
    ).toBe('+0.96%')

    expect(
      openingDayTooltip({
        dailyPnl: 0,
        dailyPnlPct: 0,
        isOpeningDay: true,
        prevMarketValue: 0,
      }),
    ).toContain('期初持仓补录日')
    expect(
      openingDayTooltip({
        dailyPnl: 13852.5,
        dailyPnlPct: 1378.36,
        isOpeningDay: true,
      }),
    ).toContain('期初持仓补录')

    expect(isOpeningPriceDeviation(100, 1485.75)).toBe(true)
    expect(isOpeningPriceDeviation(1400, 1485.75)).toBe(false)
  })

  it('HoldingsDailyPnlPanel displays opening badges, suppresses outlier %, and toggles excludeOpeningDays', async () => {
    const ym = localThisMonth()
    mocks.holdingsDailyPnl.mockResolvedValue({
      start_date: `${ym}-01`,
      end_date: `${ym}-30`,
      base_currency: 'CNY',
      period_pnl: 13995.0,
      win_days: 2,
      loss_days: 0,
      flat_days: 0,
      max_gain_day: { date: `${ym}-10`, daily_pnl: 13852.5 },
      max_loss_day: null,
      latest_pnl_date: `${ym}-11`,
      days: [
        {
          date: `${ym}-10`,
          daily_pnl: 13852.5,
          daily_pnl_pct: 1378.36,
          market_value: 14857.5,
          prev_market_value: 1005,
          is_estimated: false,
          is_opening_day: true,
          items: [
            {
              asset_id: 1,
              name: '黄金ETF',
              symbol: 'sh518880',
              asset_type: 'fund',
              currency: 'CNY',
              quantity: 10,
              prev_net_value: 1460.21,
              net_value: 1485.75,
              daily_pnl: 13852.5,
              daily_pnl_pct: 1378.36,
              daily_pnl_base: 13852.5,
              is_estimated: false,
              is_opening_day: true,
            },
          ],
        },
        {
          date: `${ym}-11`,
          daily_pnl: 142.5,
          daily_pnl_pct: 0.96,
          market_value: 15000,
          prev_market_value: 14857.5,
          is_estimated: false,
          is_opening_day: false,
          items: [
            {
              asset_id: 1,
              name: '黄金ETF',
              symbol: 'sh518880',
              asset_type: 'fund',
              currency: 'CNY',
              quantity: 10,
              prev_net_value: 1485.75,
              net_value: 1500,
              daily_pnl: 142.5,
              daily_pnl_pct: 0.96,
              daily_pnl_base: 142.5,
              is_estimated: false,
              is_opening_day: false,
            },
          ],
        },
      ],
    })

    const wrapper = mount(HoldingsDailyPnlPanel, {
      global: {
        stubs: {
          'el-button': { template: '<button @click="$emit(\'click\')"><slot /></button>' },
          'el-tooltip': { template: '<span><slot /></span>' },
          'el-empty': { template: '<div />' },
        },
        directives: { loading: () => undefined },
      },
    })
    await flushPromises()

    expect(wrapper.text()).toContain('建仓')
    const openingCell = wrapper.findAll('.cal-cell').find((c) => c.text().includes('建仓'))
    expect(openingCell).toBeTruthy()
    await openingCell!.trigger('click')
    await flushPromises()
    expect(wrapper.find('.day-detail-box').text()).toContain('(--)')
    expect(wrapper.find('.day-detail-box').text()).not.toContain('1378.36%')

    // Switch to bar mode and toggle "排除建仓日"
    await wrapper.findAll('.switch-btn')[1]!.trigger('click')
    await flushPromises()

    const excludeBtn = wrapper.find('.opening-filter-btn')
    expect(excludeBtn.exists()).toBe(true)
    await excludeBtn.trigger('click')
    await flushPromises()

    const lastOption = mocks.chartSetOption.mock.calls.at(-1)?.[0]
    expect(lastOption.xAxis.data).toEqual([`${ym.slice(5)}-11`])
  })

  it('TransactionFormDialog shows is_opening toggle and price-deviation quick action', async () => {
    const emittedFields: Array<[string, unknown]> = []
    const wrapper = mount(TransactionFormDialog, {
      props: {
        visible: true,
        editingId: 1,
        step: 1,
        saving: false,
        form: {
          asset_id: 9,
          linked_asset_id: null,
          transaction_type: 'buy',
          amount: 1000,
          quantity: 10,
          price_per_unit: 100,
          fee: 5,
          transaction_date: '2026-11-20',
          note: '',
          category_id: null,
          currency: 'CNY',
          is_opening: false,
          _catPath: [],
        },
        rules: {},
        transactionTypes: [{ value: 'buy', label: '买入' }],
        currencyOptions: ['CNY'],
        categoryTree: [],
        quantityUnit: '份',
        selectableTargetAssets: [
          {
            id: 9,
            name: '黄金',
            category_id: 1,
            currency: 'CNY',
            current_value: 14857.5,
            net_value: 1485.75,
            quantity: 10,
          } as any,
        ],
        selectableLinkedAssets: [],
        linkedAccountLabel: '资金扣款账户 (可选)',
        isTradingType: (t: string) => t === 'buy' || t === 'sell',
        targetAssetOptionLabel: (a: any) => a.name,
      },
      global: {
        stubs: {
          'el-dialog': { template: '<div><slot /><slot name="footer" /></div>' },
          'el-form': { template: '<form><slot /></form>' },
          'el-form-item': { template: '<div><slot /></div>' },
          'el-steps': { template: '<div />' },
          'el-step': { template: '<div />' },
          'el-row': { template: '<div><slot /></div>' },
          'el-col': { template: '<div><slot /></div>' },
          'el-divider': { template: '<hr />' },
          'el-alert': {
            template: '<div class="alert-stub"><slot name="title" /><slot /></div>',
          },
          'el-select': { template: '<div />' },
          'el-option': { template: '<div />' },
          'el-input-number': { template: '<input />' },
          'el-cascader': { template: '<div />' },
          'el-date-picker': { template: '<input />' },
          'el-input': { template: '<input />' },
          'el-checkbox': {
            props: ['modelValue'],
            emits: ['update:modelValue'],
            template:
              '<label class="opening-checkbox"><input type="checkbox" :checked="modelValue" @change="$emit(\'update:modelValue\', $event.target.checked)" /><slot /></label>',
          },
          'el-button': {
            emits: ['click'],
            template: '<button type="button" @click="$emit(\'click\')"><slot /></button>',
          },
        },
      },
      attrs: {
        'onUpdate-field': (f: string, v: unknown) => emittedFields.push([f, v]),
      },
    })

    expect(wrapper.text()).toContain('期初持仓补录')
    expect(wrapper.text()).toContain('偏差超过 20%')

    const quickBtn = wrapper.findAll('button').find((b) => b.text().includes('设为期初补录'))!
    await quickBtn.trigger('click')
    expect(emittedFields).toContainEqual(['is_opening', true])
  })
})
