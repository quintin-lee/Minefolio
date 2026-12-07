import { describe, it, expect, beforeEach, vi } from 'vitest'
import { mount } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import type { PortfolioRebalanceReport } from '@/api/reports'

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

import ReportsRebalanceTab from '@/components/reports/ReportsRebalanceTab.vue'

function makeSampleRebalance(
  overrides?: Partial<PortfolioRebalanceReport>,
): PortfolioRebalanceReport {
  return {
    dimension: 'asset_class',
    base_currency: 'CNY',
    has_data: true,
    summary: {
      total_value: 100000,
      projected_total_value: 100000,
      additional_cash: 0,
      drift_threshold_pct: 5,
      target_weight_sum_pct: 100,
      max_abs_drift_pct: 20,
      total_buy_amount: 20000,
      total_sell_amount: 20000,
      turnover_amount: 20000,
      needs_rebalance_count: 2,
      has_targets: true,
    },
    buckets: [
      {
        bucket_key: 'stock',
        label: '股票',
        current_value: 70000,
        current_weight_pct: 70,
        target_weight_pct: 50,
        drift_pct: 20,
        target_value: 50000,
        delta_amount: -20000,
        action: 'sell',
        needs_rebalance: true,
        asset_count: 2,
      },
      {
        bucket_key: 'cash',
        label: '现金与固收',
        current_value: 30000,
        current_weight_pct: 30,
        target_weight_pct: 50,
        drift_pct: -20,
        target_value: 50000,
        delta_amount: 20000,
        action: 'buy',
        needs_rebalance: true,
        asset_count: 1,
      },
    ],
    preset_buckets: [
      { bucket_key: 'stock', label: '股票' },
      { bucket_key: 'bond', label: '债券' },
      { bucket_key: 'cash', label: '现金与固收' },
    ],
    ...overrides,
  }
}

const elementStubs = {
  Icon: true,
  EmptyState: {
    props: ['title', 'description'],
    template: '<div class="empty-stub">{{ title }}<slot /></div>',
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
  'el-input-number': {
    props: ['modelValue'],
    emits: ['update:model-value'],
    template:
      '<input type="number" class="num-stub" :value="modelValue" @input="$emit(\'update:model-value\', Number($event.target.value))" />',
  },
  'el-select': {
    props: ['modelValue'],
    emits: ['update:model-value', 'change'],
    template: '<select class="select-stub"><slot /></select>',
  },
  'el-option': {
    props: ['label', 'value'],
    template: '<option :value="value">{{ label }}</option>',
  },
  'el-tag': {
    props: ['type'],
    template: '<span class="tag-stub" :data-type="type"><slot /></span>',
  },
  'el-button': {
    props: ['disabled', 'loading'],
    template:
      '<button class="btn-stub" :disabled="disabled" @click="$emit(\'click\')"><slot /></button>',
  },
  'el-table': {
    props: ['data'],
    template: '<div class="table-stub"><slot /></div>',
  },
  'el-table-column': {
    props: ['prop', 'label'],
    template: '<div class="col-stub" />',
  },
}

describe('ReportsRebalanceTab', () => {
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
      get: () => 260,
    })
    globalThis.ResizeObserver = class {
      observe() {}
      unobserve() {}
      disconnect() {}
    } as any
  })

  it('renders empty state when portfolio has no assets or targets', () => {
    const wrapper = mount(ReportsRebalanceTab, {
      props: {
        report: makeSampleRebalance({ has_data: false, buckets: [] }),
        loading: false,
        saving: false,
        dimension: 'asset_class',
        threshold: 5,
        additionalCash: 0,
      },
      global: { stubs: elementStubs, directives: { loading: () => {} } },
    })

    expect(wrapper.find('.empty-stub').text()).toContain('暂无资产配置数据')
    expect(mocks.init).not.toHaveBeenCalled()
  })

  it('renders rebalance KPIs, bar chart, and emits save payload', async () => {
    const wrapper = mount(ReportsRebalanceTab, {
      props: {
        report: makeSampleRebalance(),
        loading: false,
        saving: false,
        dimension: 'asset_class',
        threshold: 5,
        additionalCash: 0,
      },
      global: { stubs: elementStubs, directives: { loading: () => {} } },
    })

    const text = wrapper.text()
    expect(text).toContain('20.00%')
    expect(text).toContain('2 项')
    expect(text).toContain('合计 100.0%')
    expect(mocks.init).toHaveBeenCalledTimes(1)
    expect(mocks.setOption).toHaveBeenCalledTimes(1)

    const saveBtn = wrapper
      .findAll('button.btn-stub')
      .find((b) => b.text().includes('保存目标配置'))
    expect(saveBtn).toBeTruthy()
    await saveBtn!.trigger('click')

    expect(wrapper.emitted('save')?.[0]?.[0]).toEqual([
      { bucket_key: 'stock', target_weight_pct: 50 },
      { bucket_key: 'cash', target_weight_pct: 50 },
    ])

    wrapper.unmount()
    expect(mocks.dispose).toHaveBeenCalledTimes(1)
  })
})
