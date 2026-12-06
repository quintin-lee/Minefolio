import { beforeEach, describe, expect, it, vi } from 'vitest'
import { flushPromises, mount } from '@vue/test-utils'
import AccountReconcileDialog from '@/components/assets/AccountReconcileDialog.vue'
import type { Account } from '@/types'

vi.mock('@/api/accounts', () => ({
  accountsApi: {
    previewReconcile: vi.fn(),
    commitReconcile: vi.fn(),
  },
}))

import { accountsApi } from '@/api/accounts'

const sampleAccounts: Account[] = [
  {
    id: 1,
    user_id: 1,
    ledger_id: 1,
    name: '招商银行',
    institution: 'bank_card',
    currency: 'CNY',
    sort_order: 1,
    archived: 0,
  },
]

const elStubs = {
  'el-dialog': {
    props: ['modelValue', 'title'],
    template: `<div v-if="modelValue" class="stub-dialog"><h3>{{ title }}</h3><slot /><slot name="footer" /></div>`,
  },
  'el-select': {
    props: ['modelValue'],
    emits: ['update:modelValue', 'change'],
    template: `<select :value="modelValue" @change="$emit('update:modelValue', Number($event.target.value))"><slot /></select>`,
  },
  'el-option': {
    props: ['label', 'value'],
    template: `<option :value="value">{{ label }}</option>`,
  },
  'el-date-picker': {
    props: ['modelValue'],
    emits: ['update:modelValue'],
    template: `<input :value="modelValue" @input="$emit('update:modelValue', $event.target.value)" />`,
  },
  'el-input': {
    props: ['modelValue', 'placeholder'],
    emits: ['update:modelValue'],
    template: `<input :placeholder="placeholder" :value="modelValue" @input="$emit('update:modelValue', $event.target.value)" />`,
  },
  'el-alert': { props: ['title'], template: `<div class="stub-alert">{{ title }}</div>` },
  'el-table': {
    props: ['data'],
    template: `<div class="stub-table"><div v-for="row in data" :key="row.asset_id" class="stub-row"><slot :row="row" />{{ row.asset_name }}</div></div>`,
  },
  'el-table-column': { template: `<div />` },
  'el-tag': { template: `<span class="stub-tag"><slot /></span>` },
  'el-button': {
    props: ['disabled', 'loading'],
    emits: ['click'],
    template: `<button :disabled="disabled" @click="$emit('click')"><slot /></button>`,
  },
}

describe('AccountReconcileDialog', () => {
  beforeEach(() => {
    vi.clearAllMocks()
    ;(accountsApi.previewReconcile as any).mockResolvedValue({
      account_id: 1,
      reconcile_date: '2026-12-06',
      needs_adjustment_count: 0,
      matched_count: 2,
      unsupported_count: 0,
      invalid_count: 0,
      items: [
        {
          asset_id: 11,
          asset_name: '招行一卡通',
          asset_type: 'cash',
          currency: 'CNY',
          reconcilable: true,
          is_liability: false,
          status: 'matched',
          tx_type: '',
          book_balance: '1000.00',
          statement_balance: '1000.00',
          delta: '0.00',
          abs_delta: '0.00',
        },
        {
          asset_id: 12,
          asset_name: '招行信用卡',
          asset_type: 'credit_card',
          currency: 'CNY',
          reconcilable: true,
          is_liability: true,
          status: 'matched',
          tx_type: '',
          book_balance: '2000.00',
          statement_balance: '2000.00',
          delta: '0.00',
          abs_delta: '0.00',
        },
      ],
    })
    ;(accountsApi.commitReconcile as any).mockResolvedValue({
      account_id: 1,
      reconcile_date: '2026-12-06',
      reconciled_count: 1,
      matched_count: 1,
      skipped_count: 0,
      tx_ids: [901],
      items: [],
    })
  })

  it('loads book snapshot on open and commits exact decimal statement balances', async () => {
    const wrapper = mount(AccountReconcileDialog, {
      props: { visible: false, account: sampleAccounts[0]!, accounts: sampleAccounts },
      global: { stubs: elStubs, directives: { loading: () => {} } },
    })

    await wrapper.setProps({ visible: true })
    await flushPromises()

    expect(accountsApi.previewReconcile).toHaveBeenCalledWith(1, {
      reconcile_date: expect.stringMatching(/^\d{4}-\d{2}-\d{2}$/),
    })

    // 修改第一项的输入余额
    const vm = wrapper.vm as unknown as {
      rows: Array<{ asset_id: number; statement_input: string }>
    }
    vm.rows[0]!.statement_input = '1125.50'
    await flushPromises()

    const commitBtn = wrapper
      .findAll('button')
      .find((b) => b.text().includes('确认生成校准分录 (1 项)'))
    expect(commitBtn).toBeTruthy()
    await commitBtn!.trigger('click')
    await flushPromises()

    expect(accountsApi.commitReconcile).toHaveBeenCalledWith(
      1,
      expect.objectContaining({
        batch_id: expect.stringMatching(/^rec_/),
        items: [
          { asset_id: 11, statement_balance: '1125.50' },
          { asset_id: 12, statement_balance: '2000.00' },
        ],
      }),
    )
    expect(wrapper.emitted('reconciled')).toBeTruthy()
  })
})
