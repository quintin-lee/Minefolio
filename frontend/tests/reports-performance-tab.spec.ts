import { describe, it, expect, beforeEach, vi } from 'vitest'
import { mount } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import type { PortfolioAnalyticsReport } from '@/api/reports'

const mocks = vi.hoisted(() => ({
  init: vi.fn(),
  setOption: vi.fn(),
  resize: vi.fn(),
  dispose: vi.fn(),
  askWithContext: vi.fn(),
}))

vi.mock('@/utils/echarts', () => ({
  default: {
    init: mocks.init,
  },
}))

vi.mock('@/utils/echarts-theme', () => ({
  resolveChartPalette: () => ({
    primary: '#3b82f6',
    primaryLight: '#dbeafe',
    primaryBorder: '#93c5fd',
    warning: '#f59e0b',
    danger: '#dc2626',
    surfaceCard: '#ffffff',
    border: '#e5e7eb',
    textMain: '#111827',
    textMuted: '#6b7280',
  }),
  useChartThemeSync: vi.fn(),
  withAlpha: (color: string, alpha: number) => `${color}@${alpha}`,
}))

vi.mock('@/stores/copilot', () => ({
  useCopilotStore: () => ({
    askWithContext: mocks.askWithContext,
  }),
}))

import ReportsPerformanceTab from '@/components/reports/ReportsPerformanceTab.vue'

function makeSampleReport(overrides?: Partial<PortfolioAnalyticsReport>): PortfolioAnalyticsReport {
  return {
    period: '90d',
    base_currency: 'CNY',
    start_date: '2026-09-09',
    end_date: '2026-12-07',
    has_data: true,
    metrics: {
      twrr_pct: 12.34,
      twrr_annualized_pct: 45.67,
      annualized_valid: true,
      xirr_pct: 14.2,
      xirr_valid: true,
      max_drawdown_pct: 4.56,
      max_drawdown_peak_date: '2026-10-15',
      max_drawdown_trough_date: '2026-10-28',
      annualized_volatility_pct: 15.8,
      sharpe_ratio: 1.42,
      trading_days: 65,
      start_market_value: 100000,
      end_market_value: 125000,
      net_inflow: 12000,
    },
    benchmark: {
      symbol: 'sh000300',
      name: '沪深300',
      has_data: true,
      cumulative_pct: 5.12,
      excess_pct: 7.22,
    },
    series: [
      {
        date: '2026-09-09',
        nav_index: 100,
        cumulative_pct: 0,
        daily_return_pct: 0,
        drawdown_pct: 0,
        market_value: 100000,
        benchmark_nav_index: 100,
        benchmark_pct: 0,
        excess_pct: 0,
      },
      {
        date: '2026-12-07',
        nav_index: 112.34,
        cumulative_pct: 12.34,
        daily_return_pct: 0.45,
        drawdown_pct: -1.2,
        market_value: 125000,
        benchmark_nav_index: 105.12,
        benchmark_pct: 5.12,
        excess_pct: 7.22,
      },
    ],
    available_benchmarks: [
      { symbol: 'sh000300', name: '沪深300' },
      { symbol: '^GSPC', name: '标普 500' },
    ],
    ...overrides,
  }
}

const elementStubs = {
  Icon: true,
  EmptyState: {
    props: ['title', 'description'],
    template: '<div class="empty-stub">{{ title }}</div>',
  },
  'el-radio-group': {
    props: ['modelValue'],
    emits: ['update:model-value'],
    template: '<div class="radio-group-stub"><slot /></div>',
  },
  'el-radio-button': {
    props: ['value'],
    template: '<button class="radio-btn-stub" :data-val="value"><slot /></button>',
  },
  'el-select': {
    props: ['modelValue'],
    emits: ['update:model-value'],
    template:
      '<select class="select-stub" :value="modelValue" @change="$emit(\'update:model-value\', $event.target.value)"><slot /></select>',
  },
  'el-option': {
    props: ['label', 'value'],
    template: '<option :value="value">{{ label }}</option>',
  },
  'el-button': {
    props: ['disabled'],
    template:
      '<button class="btn-stub" :disabled="disabled" @click="$emit(\'click\')"><slot /></button>',
  },
}

describe('ReportsPerformanceTab', () => {
  beforeEach(() => {
    vi.clearAllMocks()
    setActivePinia(createPinia())
    mocks.init.mockImplementation(() => ({
      setOption: mocks.setOption,
      resize: mocks.resize,
      dispose: mocks.dispose,
    }))
    Object.defineProperty(HTMLElement.prototype, 'clientWidth', {
      configurable: true,
      get: () => 800,
    })
    Object.defineProperty(HTMLElement.prototype, 'clientHeight', {
      configurable: true,
      get: () => 300,
    })
    globalThis.ResizeObserver = class {
      observe() {}
      unobserve() {}
      disconnect() {}
    } as any
  })

  it('renders empty state when analytics has no data', () => {
    const wrapper = mount(ReportsPerformanceTab, {
      props: {
        analytics: makeSampleReport({ has_data: false, series: [] }),
        loading: false,
        period: '90d',
        benchmark: 'sh000300',
      },
      global: { stubs: elementStubs, directives: { loading: () => {} } },
    })

    expect(wrapper.find('.empty-stub').text()).toContain('暂无投资绩效历史数据')
    expect(mocks.init).not.toHaveBeenCalled()
  })

  it('renders KPI cards and initializes TWRR + benchmark and drawdown charts', () => {
    const wrapper = mount(ReportsPerformanceTab, {
      props: {
        analytics: makeSampleReport(),
        loading: false,
        period: '90d',
        benchmark: 'sh000300',
      },
      global: { stubs: elementStubs, directives: { loading: () => {} } },
    })

    const text = wrapper.text()
    expect(text).toContain('+12.34%')
    expect(text).toContain('+14.20%')
    expect(text).toContain('+7.22%')
    expect(text).toContain('-4.56%')
    expect(text).toContain('15.80%')
    expect(text).toContain('1.42')
    expect(text).toContain('沪深300: +5.12%')

    expect(mocks.init).toHaveBeenCalledTimes(2)
    expect(mocks.setOption).toHaveBeenCalledTimes(2)
    const curveOption = mocks.setOption.mock.calls[0]?.[0]
    expect(curveOption.series).toHaveLength(2)
    expect(curveOption.series[0].name).toBe('我的组合')
    expect(curveOption.series[1].name).toBe('沪深300')
  })

  it('emits benchmark updates and disposes charts on unmount', async () => {
    const wrapper = mount(ReportsPerformanceTab, {
      props: {
        analytics: makeSampleReport(),
        loading: false,
        period: '90d',
        benchmark: 'sh000300',
      },
      global: { stubs: elementStubs, directives: { loading: () => {} } },
    })

    await wrapper.find('.select-stub').setValue('^GSPC')
    expect(wrapper.emitted('update:benchmark')?.[0]).toEqual(['^GSPC'])

    wrapper.unmount()
    expect(mocks.dispose).toHaveBeenCalledTimes(2)
  })
})
