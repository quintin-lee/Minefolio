import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { describe, expect, it, vi, beforeEach } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { computeBuyOverdraftPreview } from '@/utils/transaction-overdraft'
import { buildTransactionRequestPayload } from '@/utils/transaction-payload'
import TransactionFormDialog from '@/components/transactions/TransactionFormDialog.vue'
import TransactionSheet from '@/components/mobile/TransactionSheet.vue'
import type { Asset } from '@/types'

const { confirmMock, postMock, putMock } = vi.hoisted(() => ({
  confirmMock: vi.fn(),
  postMock: vi.fn().mockResolvedValue({ id: 1 }),
  putMock: vi.fn().mockResolvedValue(undefined),
}))

vi.mock('element-plus', async (importOriginal) => {
  const actual = await importOriginal<typeof import('element-plus')>()
  return {
    ...actual,
    ElMessageBox: {
      ...actual.ElMessageBox,
      confirm: confirmMock,
    },
  }
})

vi.mock('@/utils/offline-http', () => ({
  offlineApi: {
    post: postMock,
    put: putMock,
  },
}))

const bankAsset: Asset = {
  id: 1,
  user_id: 1,
  category_id: 1,
  name: '招商银行',
  asset_type: 'bank',
  current_value: 9965,
  currency: 'CNY',
  created_at: '2026-01-01',
  updated_at: '2026-01-01',
}

const creditCardAsset: Asset = {
  id: 2,
  user_id: 1,
  category_id: 2,
  name: '信用卡',
  asset_type: 'credit_card',
  current_value: 0,
  currency: 'CNY',
  created_at: '2026-01-01',
  updated_at: '2026-01-01',
}

const stockAsset: Asset = {
  id: 3,
  user_id: 1,
  category_id: 3,
  name: '贵州茅台',
  asset_type: 'stock',
  current_value: 0,
  quantity: 0,
  net_value: 1450,
  currency: 'CNY',
  created_at: '2026-01-01',
  updated_at: '2026-01-01',
}

const dialogStubs = {
  'el-dialog': {
    props: ['modelValue'],
    template: `<div v-if="modelValue"><slot /><slot name="footer" /></div>`,
  },
  'el-form': { template: `<form><slot /></form>` },
  'el-form-item': { template: `<div><slot /></div>` },
  'el-steps': { template: `<div />` },
  'el-step': { template: `<div />` },
  'el-row': { template: `<div><slot /></div>` },
  'el-col': { template: `<div><slot /></div>` },
  'el-select': { template: `<select><slot /></select>` },
  'el-option': { template: `<option />` },
  'el-input-number': { template: `<input />` },
  'el-input': { template: `<input />` },
  'el-cascader': { template: `<input />` },
  'el-date-picker': { template: `<input />` },
  'el-checkbox': { template: `<input type="checkbox" />` },
  'el-divider': { template: `<hr />` },
  'el-alert': {
    template: `<div class="stub-alert"><slot name="title" /><slot /></div>`,
  },
  'el-button': { template: `<button><slot /></button>` },
}

const sheetStubs = {
  'el-drawer': {
    props: ['modelValue'],
    template: `<div v-if="modelValue"><slot /></div>`,
  },
  'el-form': { template: `<form><slot /></form>` },
  'el-form-item': { template: `<div><slot /></div>` },
  'el-select': { template: `<select><slot /></select>` },
  'el-cascader': { template: `<input />` },
  'el-option': { template: `<option />` },
  'el-input-number': { template: `<input />` },
  'el-input': { template: `<input />` },
  'el-date-picker': { template: `<input />` },
  'el-switch': { template: `<input type="checkbox" />` },
  'el-radio-group': { template: `<div><slot /></div>` },
  'el-radio-button': { template: `<button />` },
  'el-alert': {
    template: `<div class="stub-alert"><slot name="title" /><slot /></div>`,
  },
  'el-button': {
    emits: ['click'],
    template: `<button class="stub-btn" @click="$emit('click')"><slot /></button>`,
  },
}

describe('buy overdraft guard and dashboard breakdown', () => {
  beforeEach(() => {
    confirmMock.mockReset()
    postMock.mockClear()
    putMock.mockClear()
  })

  it('computes overdraft preview including fee, cross-currency, liability skip, and edit restore', () => {
    const sufficient = computeBuyOverdraftPreview({
      transactionType: 'buy',
      linkedAsset: bankAsset,
      amount: 5000,
      fee: 5,
      currency: 'CNY',
    })
    expect(sufficient?.willOverdraft).toBe(false)
    expect(sufficient?.projectedBalance).toBe(4960)

    const over = computeBuyOverdraftPreview({
      transactionType: 'buy',
      linkedAsset: bankAsset,
      amount: 14500,
      fee: 5,
      currency: 'CNY',
    })
    expect(over?.willOverdraft).toBe(true)
    expect(over?.requiredDebit).toBe(14505)
    expect(over?.projectedBalance).toBe(-4540)

    const fxOver = computeBuyOverdraftPreview({
      transactionType: 'buy',
      linkedAsset: bankAsset,
      amount: 1500,
      fee: 0,
      currency: 'USD',
      rates: { USD: 7.2 },
    })
    expect(fxOver?.willOverdraft).toBe(true)
    expect(fxOver?.requiredDebit).toBeCloseTo(10800, 2)

    expect(
      computeBuyOverdraftPreview({
        transactionType: 'buy',
        linkedAsset: creditCardAsset,
        amount: 20000,
        currency: 'CNY',
      }),
    ).toBeNull()

    const editRestore = computeBuyOverdraftPreview({
      transactionType: 'buy',
      linkedAsset: { ...bankAsset, current_value: 1000 },
      amount: 9000,
      fee: 5,
      currency: 'CNY',
      editingRecord: {
        transaction_type: 'buy',
        linked_asset_id: bankAsset.id,
        amount: 8500,
        fee: 5,
        currency: 'CNY',
      },
    })
    expect(editRestore?.willOverdraft).toBe(false)
    expect(editRestore?.currentBalance).toBe(9505)
    expect(editRestore?.projectedBalance).toBe(500)
  })

  it('sets allow_overdraft only when confirmed on buy transactions', () => {
    const baseForm = {
      asset_id: 3,
      linked_asset_id: 1,
      transaction_type: 'buy' as const,
      amount: 14500,
      quantity: 10,
      price_per_unit: 1450,
      fee: 5,
      transaction_date: '2026-12-01 10:00:00',
      note: '',
      category_id: null,
      currency: 'CNY',
      is_opening: false,
    }
    expect(buildTransactionRequestPayload(baseForm, false).allow_overdraft).toBeUndefined()
    expect(buildTransactionRequestPayload(baseForm, false, true).allow_overdraft).toBe(true)
    expect(
      buildTransactionRequestPayload({ ...baseForm, transaction_type: 'sell' }, false, true)
        .allow_overdraft,
    ).toBeUndefined()
  })

  it('renders inline overdraft alert in TransactionFormDialog', () => {
    const wrapper = mount(TransactionFormDialog, {
      props: {
        visible: true,
        editingId: null,
        step: 1,
        saving: false,
        form: {
          asset_id: 3,
          linked_asset_id: 1,
          transaction_type: 'buy',
          amount: 14500,
          quantity: 10,
          price_per_unit: 1450,
          fee: 5,
          transaction_date: '2026-12-01 10:00:00',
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
        quantityUnit: '股',
        selectableTargetAssets: [stockAsset],
        selectableLinkedAssets: [bankAsset, creditCardAsset],
        linkedAccountLabel: '资金账户',
        isTradingType: () => true,
        targetAssetOptionLabel: (a) => a.name,
      },
      global: { stubs: dialogStubs },
    })

    const alert = wrapper.find('.overdraft-alert')
    expect(alert.exists()).toBe(true)
    expect(alert.text()).toContain('招商银行')
    expect(alert.text()).toContain('4,540')
  })

  it('prompts confirmation before saving overdrafting buy in TransactionSheet', async () => {
    const wrapper = mount(TransactionSheet, {
      props: {
        modelValue: true,
        record: null,
        assets: [bankAsset, stockAsset],
        categories: [],
      },
      global: { stubs: sheetStubs },
    })

    const vm = wrapper.vm as unknown as {
      form: {
        asset_id: number
        linked_asset_id: number
        transaction_type: string
        amount: number
        fee: number
        price_per_unit: number
        quantity: number
        currency: string
      }
      save: () => Promise<void>
    }
    vm.form.asset_id = 3
    vm.form.linked_asset_id = 1
    vm.form.transaction_type = 'buy'
    vm.form.amount = 14500
    vm.form.fee = 5
    vm.form.price_per_unit = 1450
    vm.form.quantity = 10
    vm.form.currency = 'CNY'
    await flushPromises()

    expect(wrapper.find('.overdraft-alert').exists()).toBe(true)

    confirmMock.mockRejectedValueOnce('cancel')
    await vm.save()
    expect(confirmMock).toHaveBeenCalledTimes(1)
    expect(postMock).not.toHaveBeenCalled()

    confirmMock.mockResolvedValueOnce('confirm')
    await vm.save()
    expect(confirmMock).toHaveBeenCalledTimes(2)
    expect(postMock).toHaveBeenCalledTimes(1)
    expect(postMock.mock.calls[0]?.[1]).toMatchObject({
      transaction_type: 'buy',
      allow_overdraft: true,
    })
  })

  it('filters out non-positive categories in desktop useDashboardData assetBreakdownData', () => {
    const code = readFileSync(resolve(process.cwd(), 'src/composables/useDashboardData.ts'), 'utf8')
    expect(code).toContain('.filter((r) => Number(r.value) > 0)')
  })
})
