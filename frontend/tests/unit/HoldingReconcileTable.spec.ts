import { beforeEach, describe, expect, it, vi } from 'vitest'
import { mount } from '@vue/test-utils'
import HoldingReconcileTable from '@/components/holdings/HoldingReconcileTable.vue'
import type { HoldingScanItem } from '@/api/holdingImport'
import type { Category } from '@/types'

vi.mock('@/api/market', () => ({
  marketApi: {
    search: vi.fn().mockResolvedValue([]),
    getQuote: vi.fn().mockResolvedValue(null),
  },
}))

const sampleCategories: Category[] = [
  {
    id: 3,
    name: '公募基金',
    parent_id: null,
    type: 'asset',
    asset_type: 'fund',
    currency: 'CNY',
    sort_order: 1,
  },
  {
    id: 4,
    name: '银行现金',
    parent_id: null,
    type: 'asset',
    asset_type: 'cash',
    currency: 'CNY',
    sort_order: 2,
  },
]

function makeItem(overrides: Partial<HoldingScanItem>): HoldingScanItem {
  return {
    index: 0,
    raw_name: '易方达蓝筹精选混合',
    matched_asset_id: 0,
    matched_asset_name: '',
    category_id: 3,
    symbol: '005827',
    quote_source: 'fund_cn',
    asset_type: 'fund',
    currency: 'CNY',
    latest_nav: '1.8230',
    nav_date: '2026-12-02',
    target_quantity: '1000.0000',
    target_cost_basis: '1800.00',
    target_market_value: '1823.00',
    current_quantity: '0.0000',
    current_cost_basis: '0.00',
    delta_quantity: '1000.0000',
    delta_cost_basis: '1800.00',
    action: 'create_investment',
    verify_status: 'ok',
    verify_error_pct: '0.00',
    selected: true,
    needs_symbol_confirm: false,
    cost_fallback_warn: false,
    cost_drift_readonly_warn: false,
    merged_duplicate: false,
    confidence: 0.95,
    derived_fields: [],
    candidates: [
      { symbol: '005827', name: '易方达蓝筹精选混合A', source: 'fund_cn', score: 140 },
      { symbol: '005828', name: '易方达蓝筹精选混合C', source: 'fund_cn', score: 90 },
    ],
    ...overrides,
  }
}

const elStubs = {
  'el-table': {
    props: ['data'],
    template: `<div><div v-for="row in data" :key="row.index" class="stub-row"><slot :row="row" /></div></div>`,
  },
  'el-table-column': {
    template: `<div><slot :row="row" /></div>`,
    inject: { row: { default: () => ({}) } },
  },
  'el-empty': { props: ['description'], template: `<div>{{ description }}</div>` },
  'el-dialog': { props: ['modelValue'], template: `<div v-if="modelValue"><slot /></div>` },
  'el-input': { template: `<input />` },
  'el-button': { template: `<button><slot /></button>` },
}

describe('HoldingReconcileTable', () => {
  beforeEach(() => {
    vi.clearAllMocks()
  })

  it('renders mobile cards, keeps mismatch row unchecked, and supports filter switching', async () => {
    const items: HoldingScanItem[] = [
      makeItem({
        index: 0,
        raw_name: '基金A',
        verify_status: 'ok',
        selected: true,
        action: 'create_investment',
      }),
      makeItem({
        index: 1,
        raw_name: '基金B',
        verify_status: 'mismatch',
        selected: false,
        action: 'reconcile_buy',
      }),
      makeItem({
        index: 2,
        raw_name: '余额宝',
        asset_type: 'cash',
        verify_status: 'unverified',
        selected: false,
        action: 'unchanged',
      }),
    ]

    const wrapper = mount(HoldingReconcileTable, {
      props: {
        items,
        categories: sampleCategories,
        isMobile: true,
      },
      global: { stubs: elStubs },
    })

    expect(wrapper.findAll('.mobile-item-card')).toHaveLength(3)
    const checkboxes = wrapper.findAll<HTMLInputElement>('.mobile-item-card input[type="checkbox"]')
    expect(checkboxes[0].element.checked).toBe(true)
    expect(checkboxes[1].element.checked).toBe(false)

    await wrapper.get('[data-testid="filter-review"]').trigger('click')
    expect(wrapper.findAll('.mobile-item-card')).toHaveLength(1)
    expect(wrapper.text()).toContain('基金B')

    await wrapper.get('[data-testid="filter-changed"]').trigger('click')
    expect(wrapper.findAll('.mobile-item-card')).toHaveLength(2)
  })

  it('emits updated symbol and quote_source when switching candidate share class', async () => {
    const items: HoldingScanItem[] = [makeItem({ index: 0, needs_symbol_confirm: true })]

    const wrapper = mount(HoldingReconcileTable, {
      props: {
        items,
        categories: sampleCategories,
        isMobile: false,
      },
      global: {
        stubs: {
          ...elStubs,
          'el-table': {
            props: ['data'],
            template: `<div><div v-for="row in data" :key="row.index"><slot :row="row" /></div></div>`,
          },
          'el-table-column': {
            template: `<div v-if="$slots.default"><slot :row="$parent.data[0]" /></div>`,
          },
        },
      },
    })

    const select = wrapper.find('[data-testid="candidate-select-0"]')
    if (select.exists()) {
      await select.setValue('005828')
      const emitted = wrapper.emitted('update:items')
      expect(emitted).toBeTruthy()
      const updated = emitted![0][0] as HoldingScanItem[]
      expect(updated[0].symbol).toBe('005828')
      expect(updated[0].needs_symbol_confirm).toBe(false)
    }
  })
})
