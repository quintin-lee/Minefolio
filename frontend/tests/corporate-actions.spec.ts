import { describe, expect, it } from 'vitest'
import { mount } from '@vue/test-utils'
import TransactionFormDialog from '@/components/transactions/TransactionFormDialog.vue'
import {
  TRANSACTION_TYPES,
  allowsZeroAmountType,
  isCorporateActionType,
  isInvestmentPositionType,
  isTradingType,
} from '@/utils/transaction-types'
import type { Asset } from '@/types'

const sampleAssets: Asset[] = [
  {
    id: 10,
    user_id: 1,
    category_id: 2,
    name: 'AAPL',
    asset_type: 'stock',
    current_value: 15000,
    quantity: 100,
    net_value: 150,
    currency: 'USD',
    created_at: '2026-01-01',
    updated_at: '2026-01-01',
  },
  {
    id: 11,
    user_id: 1,
    category_id: 1,
    name: 'USD Cash',
    asset_type: 'cash',
    current_value: 5000,
    currency: 'USD',
    created_at: '2026-01-01',
    updated_at: '2026-01-01',
  },
]

const elStubs = {
  'el-dialog': {
    props: ['modelValue', 'title'],
    template: `<div v-if="modelValue" class="stub-dialog"><slot /><slot name="footer" /></div>`,
  },
  'el-form': { template: `<form><slot /></form>` },
  'el-form-item': {
    props: ['label'],
    template: `<div class="stub-form-item" :data-label="label"><label>{{ label }}</label><slot /></div>`,
  },
  'el-steps': { template: `<div class="stub-steps"><slot /></div>` },
  'el-step': { template: `<div />` },
  'el-row': { template: `<div class="stub-row"><slot /></div>` },
  'el-col': { template: `<div class="stub-col"><slot /></div>` },
  'el-select': {
    props: ['modelValue'],
    template: `<select><slot /></select>`,
  },
  'el-option': {
    props: ['label', 'value'],
    template: `<option :value="value">{{ label }}</option>`,
  },
  'el-input-number': {
    props: ['modelValue', 'placeholder'],
    template: `<input class="stub-num" :placeholder="placeholder" :value="modelValue" />`,
  },
  'el-input': { template: `<input />` },
  'el-cascader': { template: `<input />` },
  'el-date-picker': { template: `<input />` },
  'el-checkbox': { template: `<input type="checkbox" />` },
  'el-divider': { template: `<hr />` },
  'el-alert': { template: `<div class="stub-alert"><slot /></div>` },
  'el-button': { template: `<button><slot /></button>` },
}

function mountDialog(txType: string, step = 0) {
  return mount(TransactionFormDialog, {
    props: {
      visible: true,
      editingId: null,
      step,
      saving: false,
      form: {
        asset_id: 10,
        linked_asset_id: null,
        transaction_type: txType as any,
        amount: 0,
        quantity: 2,
        price_per_unit: 0,
        fee: 0,
        transaction_date: '2026-05-01 10:00:00',
        note: '',
        category_id: null,
        currency: 'USD',
        is_opening: false,
        _catPath: [],
      },
      rules: {},
      transactionTypes: TRANSACTION_TYPES.map(({ value, label }) => ({ value, label })),
      currencyOptions: ['CNY', 'USD'],
      categoryTree: [],
      quantityUnit: '股',
      selectableTargetAssets: [sampleAssets[0]!],
      selectableLinkedAssets: [sampleAssets[1]!],
      linkedAccountLabel: '资金扣款账户 (可选)',
      isTradingType,
      targetAssetOptionLabel: (a: Asset) => a.name,
    },
    global: {
      stubs: elStubs,
    },
  })
}

describe('corporate actions types & TransactionFormDialog', () => {
  it('registers all four corporate action types and classification predicates', () => {
    const values = TRANSACTION_TYPES.map((t) => t.value)
    expect(values).toContain('split')
    expect(values).toContain('reverse_split')
    expect(values).toContain('stock_dividend')
    expect(values).toContain('drip')

    for (const ca of ['split', 'reverse_split', 'stock_dividend', 'drip']) {
      expect(isCorporateActionType(ca)).toBe(true)
      expect(isInvestmentPositionType(ca)).toBe(true)
      expect(isTradingType(ca)).toBe(false)
    }

    expect(allowsZeroAmountType('split')).toBe(true)
    expect(allowsZeroAmountType('reverse_split')).toBe(true)
    expect(allowsZeroAmountType('stock_dividend')).toBe(true)
    expect(allowsZeroAmountType('drip')).toBe(false)
  })

  it('renders ratio input for split and reverse_split', () => {
    const splitWrapper = mountDialog('split', 0)
    expect(splitWrapper.text()).toContain('拆分比例')
    expect(splitWrapper.text()).toContain('净值同比例除权下调')

    const revWrapper = mountDialog('reverse_split', 0)
    expect(revWrapper.text()).toContain('合并比例')
    expect(revWrapper.text()).toContain('净值同比例上调')
  })

  it('renders bonus shares input for stock_dividend', () => {
    const wrapper = mountDialog('stock_dividend', 0)
    expect(wrapper.text()).toContain('获配新增股数')
    expect(wrapper.text()).toContain('零新增成本')
  })

  it('renders drip price/quantity fields and hides linked_asset_id on step 1', () => {
    const step0 = mountDialog('drip', 0)
    expect(step0.text()).toContain('再投单价')
    expect(step0.text()).toContain('再投股数')
    expect(step0.text()).toContain('不扣减外部资金账户余额')

    const step1Corp = mountDialog('drip', 1)
    expect(step1Corp.text()).toContain('投资标的资产')
    expect(step1Corp.text()).not.toContain('资金扣款账户')

    const step1Buy = mountDialog('buy', 1)
    expect(step1Buy.text()).toContain('资金扣款账户')
  })
})
