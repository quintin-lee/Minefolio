import { describe, it, expect, beforeEach, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'

const mockHttpPost = vi.fn()
const mockHttpGet = vi.fn()
const mockTransfersCreate = vi.fn()
const mockTransactionsCreate = vi.fn()
const mockAssetsList = vi.fn()
const mockMsgWarning = vi.fn()
const mockMsgSuccess = vi.fn()
const mockMsgError = vi.fn()

vi.mock('@/utils/http', () => ({
  default: {
    get: (...args: unknown[]) => mockHttpGet(...args),
    post: (...args: unknown[]) => mockHttpPost(...args),
  },
}))

vi.mock('@/api/assets', () => ({
  assetsApi: {
    list: (...args: unknown[]) => mockAssetsList(...args),
  },
}))

vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: {
    create: vi.fn(),
  },
}))

vi.mock('@/api/transactions', () => ({
  transactionsApi: {
    create: (...args: unknown[]) => mockTransactionsCreate(...args),
  },
}))

vi.mock('@/api/transfers', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/transfers')>()
  return {
    ...actual,
    transfersApi: {
      ...actual.transfersApi,
      create: (...args: unknown[]) => {
        mockTransfersCreate(...args)
        return actual.transfersApi.create(
          ...(args as Parameters<typeof actual.transfersApi.create>),
        )
      },
    },
  }
})

vi.mock('element-plus', async (importOriginal) => {
  const actual = await importOriginal<typeof import('element-plus')>()
  return {
    ...actual,
    ElMessage: {
      warning: (...args: unknown[]) => mockMsgWarning(...args),
      success: (...args: unknown[]) => mockMsgSuccess(...args),
      error: (...args: unknown[]) => mockMsgError(...args),
    },
  }
})

import { transfersApi } from '@/api/transfers'
import QuickRecordDialog from '@/components/QuickRecordDialog.vue'

describe('transfersApi & QuickRecordDialog transfer contract', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
    mockHttpGet.mockResolvedValue({ list: [], total: 0 })
    mockHttpPost.mockResolvedValue(undefined)
    mockAssetsList.mockResolvedValue({
      list: [
        { id: 10, name: '招商储蓄卡', currency: 'CNY', current_value: 5000 },
        { id: 20, name: '支付宝', currency: 'USD', current_value: 200 },
      ],
    })
  })

  function mountQuickRecordDialog() {
    return mount(QuickRecordDialog, {
      props: { modelValue: true },
      global: {
        stubs: {
          ElDialog: { template: '<div><slot /><slot name="footer" /></div>' },
          ElForm: {
            template: '<form><slot /></form>',
            methods: {
              validate: (cb: (valid: boolean) => void) => cb(true),
              resetFields: () => {},
            },
          },
          ElFormItem: { template: '<div><slot /></div>' },
          ElRadioGroup: { template: '<div><slot /></div>' },
          ElRadioButton: { template: '<button />' },
          ElInputNumber: { template: '<input />' },
          ElSelect: { template: '<div><slot /></div>' },
          ElOption: { template: '<div />' },
          ElCascader: { template: '<div />' },
          ElDatePicker: { template: '<input />' },
          ElInput: { template: '<textarea />' },
          ElButton: { template: '<button />' },
        },
      },
    })
  }

  it('posts create payload to /transfers', async () => {
    await transfersApi.create({
      from_asset_id: 10,
      to_asset_id: 20,
      amount: 120.5,
      currency: 'CNY',
      transfer_date: '2026-12-16 12:00:00',
      note: '测试转账',
    })

    expect(mockHttpPost).toHaveBeenCalledWith(
      '/transfers',
      {
        from_asset_id: 10,
        to_asset_id: 20,
        amount: 120.5,
        currency: 'CNY',
        transfer_date: '2026-12-16 12:00:00',
        note: '测试转账',
      },
      undefined,
    )
  })

  it('submits QuickRecordDialog transfer via transfersApi.create instead of transactionsApi', async () => {
    const wrapper = mountQuickRecordDialog()
    await flushPromises()

    const vm = wrapper.vm as unknown as {
      form: {
        recordType: 'expense' | 'income' | 'transfer'
        asset_id?: number
        target_asset_id?: number
        amount?: number
        date: string
        note: string
      }
      handleSubmit: () => Promise<void>
    }
    vm.form.recordType = 'transfer'
    vm.form.asset_id = 10
    vm.form.target_asset_id = 20
    vm.form.amount = 300
    vm.form.date = '2026-12-16'
    vm.form.note = ''

    await vm.handleSubmit()

    expect(mockTransactionsCreate).not.toHaveBeenCalled()
    expect(mockTransfersCreate).toHaveBeenCalledTimes(1)
    expect(mockHttpPost).toHaveBeenCalledWith(
      '/transfers',
      {
        from_asset_id: 10,
        to_asset_id: 20,
        amount: 300,
        transfer_date: '2026-12-16 12:00:00',
        currency: 'CNY',
        note: '账户间转账',
      },
      undefined,
    )
    expect(mockMsgSuccess).toHaveBeenCalled()
  })

  it('blocks identical source and target asset before calling transfersApi', async () => {
    const wrapper = mountQuickRecordDialog()
    await flushPromises()

    const vm = wrapper.vm as unknown as {
      form: {
        recordType: 'expense' | 'income' | 'transfer'
        asset_id?: number
        target_asset_id?: number
        amount?: number
        date: string
      }
      handleSubmit: () => Promise<void>
    }
    vm.form.recordType = 'transfer'
    vm.form.asset_id = 10
    vm.form.target_asset_id = 10
    vm.form.amount = 50
    vm.form.date = '2026-12-16 09:00:00'

    await vm.handleSubmit()

    expect(mockTransfersCreate).not.toHaveBeenCalled()
    expect(mockMsgWarning).toHaveBeenCalledWith('转出账户和转入账户不能相同')
  })
})
