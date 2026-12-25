import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import { initLocalDb, resetLocalDb, run } from '@/db/local'

const mockTransfersCreate = vi.fn()
const mockOfflinePost = vi.fn()
const mockOfflinePut = vi.fn()
const mockOfflineDelete = vi.fn()
const mockAssetsList = vi.fn()
const mockTransactionsList = vi.fn()
const mockTransactionsMonthly = vi.fn()
const mockMsgSuccess = vi.fn()
const mockMsgWarning = vi.fn()
const mockMsgError = vi.fn()
const mockConfirm = vi.fn()

vi.mock('@/api/transfers', () => ({
  transfersApi: {
    create: (...args: unknown[]) => mockTransfersCreate(...args),
  },
}))

vi.mock('@/api/assets', () => ({
  assetsApi: {
    list: (...args: unknown[]) => mockAssetsList(...args),
  },
}))

vi.mock('@/api/transactions', () => ({
  transactionsApi: {
    list: (...args: unknown[]) => mockTransactionsList(...args),
    monthly: (...args: unknown[]) => mockTransactionsMonthly(...args),
  },
}))

vi.mock('@/api/receipts', () => ({
  receiptsApi: { scan: vi.fn() },
}))

vi.mock('@/api/tags', () => ({
  tagsApi: { list: vi.fn().mockResolvedValue({ list: [], total: 0 }) },
}))

vi.mock('@/stores/category', () => ({
  useCategoryStore: () => ({
    incomeExpenseCategories: [{ id: 10, name: '餐饮', type: 'expense', parent_id: 0 }],
    loadCategories: vi.fn().mockResolvedValue(undefined),
  }),
}))

vi.mock('@/stores/ledger', () => ({
  useLedgerStore: () => ({
    currentLedgerId: 1,
  }),
}))

vi.mock('@/utils/offline-http', () => ({
  offlineApi: {
    post: (...args: unknown[]) => mockOfflinePost(...args),
    put: (...args: unknown[]) => mockOfflinePut(...args),
    delete: (...args: unknown[]) => mockOfflineDelete(...args),
    get: vi.fn(),
  },
}))

vi.mock('@iconify/vue', () => ({
  Icon: { template: '<span />' },
}))

vi.mock('element-plus', async (importOriginal) => {
  const actual = await importOriginal<typeof import('element-plus')>()
  return {
    ...actual,
    ElMessage: {
      success: (...args: unknown[]) => mockMsgSuccess(...args),
      warning: (...args: unknown[]) => mockMsgWarning(...args),
      error: (...args: unknown[]) => mockMsgError(...args),
    },
    ElMessageBox: {
      ...actual.ElMessageBox,
      confirm: (...args: unknown[]) => mockConfirm(...args),
    },
  }
})

import { submitMobileTransfer } from '@/utils/mobile-transfer'
import ExpenseQuickSheet from '@/views-mobile/ExpenseQuickSheet.vue'
import TransactionSheet from '@/components/mobile/TransactionSheet.vue'
import TransactionsMobile from '@/views-mobile/TransactionsMobile.vue'
import type { Asset, Category, DailyExpense, Transaction } from '@/types'

const radioGroupStub = {
  props: ['modelValue'],
  emits: ['update:modelValue'],
  template: '<div class="radio-group-stub"><slot /></div>',
}

const radioButtonStub = {
  props: ['value'],
  template: '<button type="button" class="radio-btn-stub" :data-value="value"><slot /></button>',
}

const selectStub = {
  props: ['modelValue', 'placeholder'],
  emits: ['update:modelValue'],
  template: '<div class="select-stub" :data-placeholder="placeholder"><slot /></div>',
}

const optionStub = {
  props: ['label', 'value', 'disabled'],
  template:
    '<div class="option-stub" :data-label="label" :data-value="value" :data-disabled="String(Boolean(disabled))" />',
}

const cascaderStub = {
  props: ['modelValue', 'options', 'placeholder'],
  emits: ['update:modelValue'],
  template: '<div class="cascader-stub" :data-placeholder="placeholder" />',
}

const modelInputStub = {
  props: ['modelValue', 'placeholder'],
  emits: ['update:modelValue'],
  template:
    '<input :value="modelValue" :placeholder="placeholder" @input="$emit(\'update:modelValue\', $event.target.value)" />',
}

const stubs = {
  Icon: true,
  'el-drawer': {
    props: ['modelValue'],
    template: '<div class="drawer-stub"><slot /></div>',
  },
  'el-form': { template: '<form><slot /></form>' },
  'el-form-item': {
    props: ['label'],
    template:
      '<div class="form-item-stub" :data-label="label"><label>{{ label }}</label><slot /></div>',
  },
  'el-radio-group': radioGroupStub,
  'el-radio-button': radioButtonStub,
  'el-select': selectStub,
  'el-option': optionStub,
  'el-cascader': cascaderStub,
  'el-input': modelInputStub,
  'el-input-number': modelInputStub,
  'el-date-picker': modelInputStub,
  'el-switch': { template: '<input type="checkbox" />' },
  'el-alert': { template: '<div class="alert-stub"><slot name="title" /><slot /></div>' },
  'el-tag': { template: '<span class="tag-stub"><slot /></span>' },
  'el-button': {
    emits: ['click'],
    template: '<button type="button" @click="$emit(\'click\')"><slot /></button>',
  },
  TagPicker: {
    template: '<div class="tag-picker-stub" />',
    methods: { reload: () => {} },
  },
  EmptyState: { template: '<div class="empty-state-stub"><slot /></div>' },
  CardGridSkeleton: { template: '<div class="skeleton-stub" />' },
}

const sampleAssets: Asset[] = [
  {
    id: 1,
    user_id: 1,
    category_id: 1,
    name: '招商储蓄卡',
    asset_type: 'bank',
    current_value: 5000,
    currency: 'CNY',
    created_at: '2026-01-01',
    updated_at: '2026-01-01',
  },
  {
    id: 2,
    user_id: 1,
    category_id: 1,
    name: '支付宝',
    asset_type: 'cash',
    current_value: 1000,
    currency: 'CNY',
    created_at: '2026-01-01',
    updated_at: '2026-01-01',
  },
  {
    id: 3,
    user_id: 1,
    category_id: 2,
    name: '沪深300ETF',
    asset_type: 'stock',
    current_value: 2000,
    quantity: 100,
    currency: 'CNY',
    created_at: '2026-01-01',
    updated_at: '2026-01-01',
  },
]

const sampleCategories: Category[] = [
  { id: 1, name: '银行现金', type: 'asset', asset_type: 'cash', currency: 'CNY', sort_order: 0 },
  { id: 2, name: '股票', type: 'asset', asset_type: 'stock', currency: 'CNY', sort_order: 1 },
] as Category[]

function setOnline(val: boolean) {
  Object.defineProperty(window.navigator, 'onLine', {
    value: val,
    configurable: true,
  })
}

beforeEach(async () => {
  vi.clearAllMocks()
  setActivePinia(createPinia())
  localStorage.clear()
  setOnline(true)
  resetLocalDb()
  await initLocalDb()
  mockTransfersCreate.mockResolvedValue(undefined)
  mockOfflinePost.mockResolvedValue({ offline: true, id: -101 })
  mockOfflineDelete.mockResolvedValue(undefined)
  mockAssetsList.mockResolvedValue({ list: sampleAssets, total: sampleAssets.length })
  mockTransactionsList.mockResolvedValue({ list: [], total: 0 })
  mockTransactionsMonthly.mockResolvedValue({
    total_volume: 0,
    inflows: 0,
    outflows: 0,
    count: 0,
  })
  mockConfirm.mockResolvedValue('confirm')
})

afterEach(() => {
  setOnline(true)
})

describe('submitMobileTransfer', () => {
  it('routes online transfer through offlineApi.post(/transfers) with normalized date for persistent idempotency', async () => {
    mockOfflinePost.mockResolvedValueOnce({ offline: false, id: 99 })
    const res = await submitMobileTransfer({
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 250,
      currency: 'CNY',
      transfer_date: '2026-12-21',
      note: '还信用卡',
      ledger_id: 1,
    })

    expect(res).toEqual({ offline: false })
    expect(mockTransfersCreate).not.toHaveBeenCalled()
    expect(mockOfflinePost).toHaveBeenCalledWith('/transfers', {
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 250,
      currency: 'CNY',
      transfer_date: '2026-12-21 12:00:00',
      note: '还信用卡',
      ledger_id: 1,
    })
  })

  it('delegates to offlineApi.post(/transfers) when navigator.onLine is false', async () => {
    setOnline(false)
    const res = await submitMobileTransfer({
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 100,
      currency: 'CNY',
      transfer_date: '2026-12-21 09:30:00',
      note: '离线转账',
      ledger_id: 1,
    })

    expect(res).toEqual({ offline: true })
    expect(mockTransfersCreate).not.toHaveBeenCalled()
    expect(mockOfflinePost).toHaveBeenCalledWith('/transfers', {
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 100,
      currency: 'CNY',
      transfer_date: '2026-12-21 09:30:00',
      note: '离线转账',
      ledger_id: 1,
    })
    expect(mockOfflinePost.mock.calls[0][1]).not.toHaveProperty('direction')
  })

  it('returns offline:true when offlineApi falls back to queue on network error', async () => {
    mockOfflinePost.mockResolvedValueOnce({ offline: true, id: -102 })

    const res = await submitMobileTransfer({
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 88,
      transfer_date: '2026-12-21 10:00:00',
    })

    expect(res).toEqual({ offline: true })
    expect(mockOfflinePost).toHaveBeenCalledTimes(1)
  })

  it('rethrows server 4xx/1002 validation error from offlineApi', async () => {
    const serverErr = {
      response: { status: 400, data: { code: 1002, message: '不支持投资资产划转' } },
    }
    mockOfflinePost.mockRejectedValueOnce(serverErr)

    await expect(
      submitMobileTransfer({
        from_asset_id: 1,
        to_asset_id: 3,
        amount: 88,
        transfer_date: '2026-12-21 10:00:00',
      }),
    ).rejects.toBe(serverErr)
    expect(mockOfflinePost).toHaveBeenCalledTimes(1)
  })
})

describe('ExpenseQuickSheet transfer mode', () => {
  it('shows transfer tab on create, hides it on edit, and respects initialType=transfer', async () => {
    const createWrapper = mount(ExpenseQuickSheet, {
      props: { modelValue: true, record: null, initialType: 'transfer' },
      global: { stubs },
    })
    await flushPromises()

    expect(createWrapper.find('.radio-btn-stub[data-value="transfer"]').exists()).toBe(true)
    expect(createWrapper.find('.ocr-btn').exists()).toBe(false)
    expect(createWrapper.find('.tag-picker-stub').exists()).toBe(false)
    expect(createWrapper.find('.form-item-stub[data-label="分类"]').exists()).toBe(false)
    expect(createWrapper.find('.form-item-stub[data-label="转出账户"]').exists()).toBe(true)
    expect(createWrapper.find('.form-item-stub[data-label="转入账户"]').exists()).toBe(true)

    const fromOptionLabels = createWrapper
      .find('.form-item-stub[data-label="转出账户"]')
      .findAll('.option-stub')
      .map((o) => o.attributes('data-label'))
    expect(fromOptionLabels.some((l) => l?.includes('沪深300ETF'))).toBe(false)
    expect(fromOptionLabels.some((l) => l?.includes('招商储蓄卡'))).toBe(true)

    const editRecord = {
      id: 9,
      user_id: 1,
      category_id: 10,
      asset_id: 1,
      expense_type: 'expense',
      amount: 20,
      currency: 'CNY',
      expense_date: '2026-12-21 10:00:00',
      created_at: '2026-12-21',
      updated_at: '2026-12-21',
    } as DailyExpense
    const editWrapper = mount(ExpenseQuickSheet, {
      props: { modelValue: true, record: editRecord },
      global: { stubs },
    })
    await flushPromises()
    expect(editWrapper.find('.radio-btn-stub[data-value="transfer"]').exists()).toBe(false)
  })

  it('validates same account, submits online via transfersApi, and falls back offline', async () => {
    const wrapper = mount(ExpenseQuickSheet, {
      props: { modelValue: true, record: null, initialType: 'transfer' },
      global: { stubs },
    })
    await flushPromises()

    const vm = wrapper.vm as unknown as {
      form: {
        expense_type: 'expense' | 'income' | 'transfer'
        asset_id: number | null
        target_asset_id: number | null
        amount: number | string
        expense_date: string
        note: string
      }
      save: () => Promise<void>
    }

    vm.form.amount = 300
    vm.form.asset_id = 1
    vm.form.target_asset_id = 1
    await flushPromises()
    // watcher resets target_asset_id when matching asset_id
    expect(vm.form.target_asset_id).toBeNull()

    await vm.save()
    expect(mockMsgWarning).toHaveBeenCalled()
    expect(mockTransfersCreate).not.toHaveBeenCalled()

    vm.form.target_asset_id = 2
    vm.form.expense_date = '2026-12-21 12:00:00'
    vm.form.note = ''
    await vm.save()

    expect(mockOfflinePost).toHaveBeenCalledWith('/transfers', {
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 300,
      currency: 'CNY',
      transfer_date: '2026-12-21 12:00:00',
      note: '账户间转账',
      ledger_id: 1,
    })
    expect(mockTransfersCreate).not.toHaveBeenCalled()
    expect(wrapper.emitted('saved')).toBeTruthy()

    mockOfflinePost.mockClear()
    setOnline(false)
    await wrapper.setProps({ modelValue: true })
    await flushPromises()
    vm.form.amount = 120
    vm.form.asset_id = 1
    vm.form.target_asset_id = 2
    await vm.save()

    expect(mockTransfersCreate).not.toHaveBeenCalled()
    expect(mockOfflinePost).toHaveBeenCalledWith(
      '/transfers',
      expect.objectContaining({
        from_asset_id: 1,
        to_asset_id: 2,
        amount: 120,
      }),
    )
  })
})

describe('TransactionSheet transfer handling', () => {
  it('excludes transfer_in on create, filters investment assets on transfer_out, validates target, and routes online/offline', async () => {
    const wrapper = mount(TransactionSheet, {
      props: {
        modelValue: true,
        record: null,
        assets: sampleAssets,
        categories: sampleCategories,
      },
      global: { stubs },
    })
    await flushPromises()

    const createOptionValues = wrapper
      .find('.form-item-stub[data-label="交易类型"]')
      .findAll('.option-stub')
      .map((o) => o.attributes('data-value'))
    expect(createOptionValues).not.toContain('transfer_in')
    expect(createOptionValues).toContain('transfer_out')

    const vm = wrapper.vm as unknown as {
      form: {
        transaction_type: string
        asset_id: number | null
        linked_asset_id: number | null
        amount: number
        transaction_date: string
        note: string
      }
      save: () => Promise<void>
    }

    vm.form.transaction_type = 'transfer_out'
    await flushPromises()

    expect(wrapper.find('.form-item-stub[data-label="转出账户"]').exists()).toBe(true)
    expect(wrapper.find('.form-item-stub[data-label="转入账户"]').exists()).toBe(true)

    const cascaders = wrapper.findAllComponents(cascaderStub)
    const fromTree = cascaders[0]!.props('options') as Array<{
      label: string
      children?: Array<{ label: string; children?: Array<{ label: string }> }>
    }>
    const flatLabels = JSON.stringify(fromTree)
    expect(flatLabels).toContain('招商储蓄卡')
    expect(flatLabels).not.toContain('沪深300ETF')

    vm.form.asset_id = 1
    vm.form.amount = 500
    vm.form.transaction_date = '2026-12-21 11:00:00'
    await vm.save()
    expect(mockMsgWarning).toHaveBeenCalledWith('请选择转入账户')

    vm.form.linked_asset_id = 1
    await vm.save()
    expect(mockMsgWarning).toHaveBeenCalledWith('转出账户和转入账户不能相同')

    vm.form.linked_asset_id = 2
    await vm.save()
    expect(mockOfflinePost).toHaveBeenCalledWith('/transfers', {
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 500,
      currency: 'CNY',
      transfer_date: '2026-12-21 11:00:00',
      note: '账户间转账',
    })
    expect(mockTransfersCreate).not.toHaveBeenCalled()

    mockOfflinePost.mockClear()
    setOnline(false)
    await wrapper.setProps({ modelValue: true })
    await flushPromises()
    vm.form.transaction_type = 'transfer_out'
    vm.form.asset_id = 1
    vm.form.linked_asset_id = 2
    vm.form.amount = 60
    vm.form.transaction_date = '2026-12-21 12:00:00'
    await vm.save()

    expect(mockOfflinePost).toHaveBeenCalledWith(
      '/transfers',
      expect.objectContaining({
        from_asset_id: 1,
        to_asset_id: 2,
        amount: 60,
      }),
    )
  })
})

describe('TransactionsMobile transfer UI and offline SQLite', () => {
  it('renders transfer button, transfer_in chip, route labels, hides edit, and confirms paired delete', async () => {
    const txs: Transaction[] = [
      {
        id: 201,
        user_id: 1,
        asset_id: 1,
        linked_asset_id: 2,
        asset_name: '招商储蓄卡',
        linked_asset_name: '支付宝',
        transaction_type: 'transfer_out',
        direction: 'out',
        amount: 500,
        currency: 'CNY',
        transaction_date: '2026-12-21 10:00:00',
        note: '零花钱',
        created_at: '2026-12-21',
        updated_at: '2026-12-21',
      },
      {
        id: 202,
        user_id: 1,
        asset_id: 2,
        linked_asset_id: 1,
        asset_name: '支付宝',
        linked_asset_name: '招商储蓄卡',
        transaction_type: 'transfer_in',
        direction: 'in',
        amount: 500,
        currency: 'CNY',
        transaction_date: '2026-12-21 10:00:00',
        created_at: '2026-12-21',
        updated_at: '2026-12-21',
      },
    ] as Transaction[]
    mockTransactionsList.mockResolvedValue({ list: txs, total: 2 })

    const wrapper = mount(TransactionsMobile, {
      global: { stubs, mocks: { $router: { push: vi.fn() } } },
    })
    await flushPromises()

    expect(wrapper.text()).toContain('账户转账')
    const transferInChip = wrapper.findAll('.filter-chip').find((b) => b.text() === '转入')
    expect(transferInChip).toBeDefined()

    const cards = wrapper.findAll('.tx-card')
    expect(cards).toHaveLength(2)
    expect(cards[0]!.text()).toContain('招商储蓄卡 → 支付宝')
    expect(cards[0]!.text()).toContain('零花钱')
    expect(cards[1]!.text()).toContain('招商储蓄卡 → 支付宝')
    expect(cards[0]!.text()).not.toContain('编辑')
    expect(cards[1]!.text()).not.toContain('编辑')

    const deleteBtn = cards[0]!.findAll('button').find((b) => b.text() === '删除')!
    await deleteBtn.trigger('click')
    await flushPromises()
    expect(mockConfirm).toHaveBeenCalledWith(
      '删除该转账记录将同时回滚转出与转入双方余额并清理配对记录，确认删除？',
      '确认删除',
      { type: 'warning' },
    )
    expect(mockOfflineDelete).toHaveBeenCalledWith('/transactions/201')

    // Offline SQLite join populates linked_asset_name for transfer routes
    run(
      'INSERT INTO assets (id, category_id, name, currency, current_value, ledger_id) VALUES (1, 1, "招商储蓄卡", "CNY", 5000, 1)',
    )
    run(
      'INSERT INTO assets (id, category_id, name, currency, current_value, ledger_id) VALUES (2, 1, "支付宝", "CNY", 1000, 1)',
    )
    run(
      'INSERT INTO transactions (id, asset_id, linked_asset_id, transaction_type, direction, amount, currency, transaction_date, note, ledger_id) VALUES (301, 1, 2, "transfer_out", "out", 220, "CNY", "2026-12-21 11:00:00", "离线路由", 1)',
    )
    const transferOutChip = wrapper.findAll('.filter-chip').find((b) => b.text() === '转出')!
    mockTransactionsList.mockRejectedValueOnce(new Error('offline'))
    await transferOutChip.trigger('click')
    await flushPromises()

    expect(wrapper.text()).toContain('招商储蓄卡 → 支付宝')
    expect(wrapper.text()).toContain('离线路由')
  })
})
