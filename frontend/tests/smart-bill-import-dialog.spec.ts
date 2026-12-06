import { beforeEach, describe, expect, it, vi } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { flushPromises, mount } from '@vue/test-utils'
import SmartBillImportDialog from '@/components/import/SmartBillImportDialog.vue'

vi.mock('@/api/assets', () => ({
  assetsApi: {
    list: vi.fn().mockResolvedValue({
      list: [{ id: 10, name: '余额宝', account_name: '支付宝', currency: 'CNY', category_id: 1 }],
      total: 1,
    }),
  },
}))

vi.mock('@/api/categories', () => ({
  categoriesApi: {
    list: vi.fn().mockResolvedValue([{ id: 5, name: '餐饮美食', type: 'expense' }]),
  },
}))

vi.mock('@/api/billImport', () => ({
  billImportApi: {
    previewDedup: vi.fn().mockResolvedValue({
      total: 2,
      ready_count: 1,
      duplicate_count: 1,
      invalid_count: 0,
      matched_rules_count: 1,
      rows: [
        {
          row_index: 0,
          status: 'ready',
          idempotency_key: 'imp:alipay:ALP01',
          resolved_asset_id: 10,
          resolved_linked_asset_id: 0,
          resolved_category_id: 5,
          resolved_type: 'expense',
          matched_rule: true,
        },
        {
          row_index: 1,
          status: 'duplicate',
          duplicate_reason: 'database',
          existing_id: 88,
          idempotency_key: 'imp:alipay:ALP02',
          resolved_asset_id: 10,
          resolved_linked_asset_id: 0,
          resolved_category_id: 5,
          resolved_type: 'expense',
          matched_rule: false,
        },
      ],
    }),
    commit: vi.fn().mockResolvedValue({
      imported: 1,
      skipped_duplicates: 1,
      errors: 0,
      matched_rules: 1,
    }),
  },
}))

import { billImportApi } from '@/api/billImport'

const elStubs = {
  'el-dialog': {
    props: ['modelValue', 'title'],
    template: `<div v-if="modelValue" class="stub-dialog"><h3>{{ title }}</h3><slot /><slot name="footer" /></div>`,
  },
  'el-steps': {
    props: ['active'],
    template: `<div class="stub-steps" :data-active="active"><slot /></div>`,
  },
  'el-step': { props: ['title'], template: `<span>{{ title }}</span>` },
  'el-upload': {
    emits: ['change'],
    template: `<div class="stub-upload"><slot /><slot name="tip" /></div>`,
  },
  'el-select': {
    props: ['modelValue'],
    emits: ['update:modelValue', 'change'],
    template: `<select :value="modelValue" @change="$emit('update:modelValue', $event.target.value)"><slot /></select>`,
  },
  'el-option': {
    props: ['label', 'value'],
    template: `<option :value="value">{{ label }}</option>`,
  },
  'el-tag': { template: `<span class="stub-tag"><slot /></span>` },
  'el-alert': { props: ['title'], template: `<div class="stub-alert">{{ title }}</div>` },
  'el-switch': {
    props: ['modelValue'],
    emits: ['update:modelValue'],
    template: `<input type="checkbox" :checked="modelValue" @change="$emit('update:modelValue', $event.target.checked)" />`,
  },
  'el-button': {
    props: ['disabled', 'loading'],
    emits: ['click'],
    template: `<button :disabled="disabled" @click="$emit('click')"><slot /></button>`,
  },
  'el-table': {
    props: ['data'],
    template: `<div class="stub-table"><div v-for="r in data" :key="r.raw.row_index" class="stub-row">{{ r.raw.date }}</div></div>`,
  },
  'el-table-column': { template: `<div />` },
  'el-icon': { template: `<span />` },
  'el-input': { props: ['modelValue'], template: `<input :value="modelValue" />` },
}

describe('SmartBillImportDialog', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
  })

  it('auto-detects Alipay CSV, calls previewDedup on step 2, and commits idempotently', async () => {
    const csv = [
      '交易时间,交易分类,交易对方,商品说明,收/支,金额,收/付款方式,交易状态,交易订单号',
      '2026-12-01 12:00:00,餐饮美食,KFC,午餐,支出,35.50,余额宝,交易成功,ALP01',
      '2026-12-02 12:00:00,餐饮美食,麦当劳,午饭,支出,25.00,余额宝,交易成功,ALP02',
    ].join('\n')
    const file = new File([csv], 'alipay.csv', { type: 'text/csv' })

    const wrapper = mount(SmartBillImportDialog, {
      props: { visible: true, target: 'daily_expenses' },
      global: { stubs: elStubs },
    })
    await flushPromises()

    // 触发 el-upload change 事件
    wrapper.findComponent(elStubs['el-upload'] as any).vm.$emit('change', { raw: file })
    // 等待 FileReader.readAsArrayBuffer 完成
    await new Promise((resolve) => setTimeout(resolve, 40))
    await flushPromises()

    expect(wrapper.text()).toContain('已解析 2 条')

    const nextBtn = wrapper.findAll('button').find((b) => b.text().includes('下一步：核对与去重'))
    expect(nextBtn?.attributes('disabled')).toBeUndefined()
    await nextBtn!.trigger('click')
    await flushPromises()

    expect(billImportApi.previewDedup).toHaveBeenCalledWith(
      expect.objectContaining({
        target: 'daily_expenses',
        source: 'alipay',
        rows: expect.arrayContaining([
          expect.objectContaining({ external_id: 'ALP01', amount: '35.50' }),
        ]),
      }),
    )
    expect(wrapper.text()).toContain('就绪 1')
    expect(wrapper.text()).toContain('重复跳过 1')

    const commitBtn = wrapper.findAll('button').find((b) => b.text().includes('确认导入'))
    await commitBtn!.trigger('click')
    await flushPromises()

    expect(billImportApi.commit).toHaveBeenCalledWith(
      expect.objectContaining({
        target: 'daily_expenses',
        source: 'alipay',
        skip_duplicates: true,
      }),
    )
    expect(wrapper.text()).toContain('账单导入完成')
    expect(wrapper.emitted('imported')).toBeTruthy()
  })
})
