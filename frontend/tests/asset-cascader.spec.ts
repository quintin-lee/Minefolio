import { describe, expect, it, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { defineComponent } from 'vue'
import { buildAssetCascaderOptions, formatAssetLeafBase } from '@/utils/asset-cascader'
import TransactionFormDialog from '@/components/transactions/TransactionFormDialog.vue'
import TransactionSheet from '@/components/mobile/TransactionSheet.vue'
import type { Asset, Category } from '@/types'

vi.mock('@/utils/offline-http', () => ({
  offlineApi: {
    post: vi.fn().mockResolvedValue({ id: 1 }),
    put: vi.fn().mockResolvedValue(undefined),
    delete: vi.fn().mockResolvedValue(undefined),
  },
}))

const CascaderStub = defineComponent({
  name: 'ElCascader',
  props: {
    modelValue: { type: [Number, String, Array, Object], default: null },
    options: { type: Array, default: () => [] },
    placeholder: { type: String, default: '' },
    filterable: { type: Boolean, default: false },
    clearable: { type: Boolean, default: false },
  },
  emits: ['update:modelValue'],
  template: `<div class="cascader-stub" :data-placeholder="placeholder" />`,
})

function makeAsset(overrides: Partial<Asset> & Pick<Asset, 'id' | 'name' | 'category_id'>): Asset {
  return {
    user_id: 1,
    current_value: 1000,
    currency: 'CNY',
    created_at: '2026-01-01',
    updated_at: '2026-01-01',
    ...overrides,
  }
}

function makeCategory(
  overrides: Partial<Category> & Pick<Category, 'id' | 'name' | 'type'>,
): Category {
  return {
    parent_id: null,
    currency: 'CNY',
    sort_order: 0,
    ...overrides,
  }
}

describe('asset-cascader utility', () => {
  const flatCategories: Category[] = [
    makeCategory({ id: 1, name: '现金与存款', type: 'asset', sort_order: 1 }),
    makeCategory({ id: 2, name: '活期存款', type: 'asset', parent_id: 1, sort_order: 1 }),
    makeCategory({ id: 3, name: '定期存款', type: 'asset', parent_id: 1, sort_order: 2 }),
    makeCategory({ id: 10, name: '投资理财', type: 'asset', sort_order: 2 }),
    makeCategory({ id: 11, name: 'A股', type: 'asset', parent_id: 10, sort_order: 1 }),
  ]

  it('builds 3+ level Account -> Parent Category -> Child Category -> Asset hierarchy from flat categories', () => {
    const assets: Asset[] = [
      makeAsset({
        id: 101,
        name: '活期',
        account_id: 1,
        account_name: '招商银行',
        category_id: 2,
        account_no: '6688',
      }),
      makeAsset({
        id: 102,
        name: '活期',
        account_id: 2,
        account_name: '工商银行',
        category_id: 2,
        account_no: '1122',
      }),
      makeAsset({
        id: 103,
        name: '活期',
        account_id: 1,
        account_name: '招商银行',
        category_id: 3,
      }),
    ]

    const options = buildAssetCascaderOptions({ assets, categories: flatCategories })
    expect(options).toHaveLength(2)
    expect(options.map((o) => o.label)).toEqual(['工商银行', '招商银行'])

    const cmb = options.find((o) => o.label === '招商银行')!
    expect(cmb.children).toHaveLength(1)
    expect(cmb.children![0]!.label).toBe('现金与存款')
    expect(cmb.children![0]!.children!.map((c) => c.label)).toEqual(['活期存款', '定期存款'])

    const demand = cmb.children![0]!.children![0]!
    expect(demand.children).toHaveLength(1)
    expect(demand.children![0]).toEqual({ value: 101, label: '活期 · 6688' })
    expect(demand.children![0]).not.toHaveProperty('children')

    const icbc = options.find((o) => o.label === '工商银行')!
    expect(icbc.children![0]!.value).not.toBe(cmb.children![0]!.value)
    expect(icbc.children![0]!.children![0]!.children![0]).toEqual({
      value: 102,
      label: '活期 · 1122',
    })
  })

  it('supports nested category trees and avoids duplicating symbol/account_no already in name', () => {
    const nestedCategories: Category[] = [
      makeCategory({
        id: 10,
        name: '投资',
        type: 'asset',
        sort_order: 1,
        children: [
          makeCategory({
            id: 11,
            name: '股票',
            type: 'asset',
            parent_id: 10,
            sort_order: 1,
          }),
        ],
      }),
    ]
    const assets: Asset[] = [
      makeAsset({
        id: 201,
        name: '贵州茅台',
        symbol: '600519.SH',
        account_id: 5,
        account_name: '华泰证券',
        category_id: 11,
      }),
      makeAsset({
        id: 202,
        name: '沪深300 [510300.SH]',
        symbol: '510300.SH',
        account_id: 5,
        account_name: '华泰证券',
        category_id: 11,
      }),
    ]

    expect(formatAssetLeafBase(assets[0]!)).toBe('贵州茅台 [600519.SH]')
    expect(formatAssetLeafBase(assets[1]!)).toBe('沪深300 [510300.SH]')

    const options = buildAssetCascaderOptions({ assets, categories: nestedCategories })
    expect(options[0]!.children![0]!.children![0]!.children!.map((n) => n.label)).toEqual([
      '贵州茅台 [600519.SH]',
      '沪深300 [510300.SH]',
    ])
  })

  it('handles missing account, missing categories, cyclic parent_id, and disabled leaves safely', () => {
    const cyclicCats: Category[] = [
      makeCategory({ id: 1, name: '环A', type: 'asset', parent_id: 2 }),
      makeCategory({ id: 2, name: '环B', type: 'asset', parent_id: 1 }),
    ]
    const assets: Asset[] = [
      makeAsset({
        id: 301,
        name: '现金A',
        category_id: 99,
        category_name: '钱包',
      }),
      makeAsset({
        id: 302,
        name: '现金B',
        category_id: 0,
      }),
      makeAsset({
        id: 303,
        name: '环资产',
        account_id: 9,
        account_name: '测试账户',
        category_id: 1,
        quantity: 0,
      }),
    ]

    const options = buildAssetCascaderOptions({
      assets,
      categories: cyclicCats,
      isAssetDisabled: (a) => a.id === 303,
    })

    expect(options.map((o) => o.label)).toEqual(['测试账户', '默认账户'])

    const defaultAcc = options.find((o) => o.label === '默认账户')!
    expect(defaultAcc.children!.map((c) => c.label)).toEqual(['钱包', '未分类'])

    const testAcc = options.find((o) => o.label === '测试账户')!
    const leaf = testAcc.children![0]!.children![0]!.children![0]!
    expect(leaf).toMatchObject({ value: 303, label: '环资产', disabled: true })
  })
})

describe('TransactionFormDialog & TransactionSheet asset cascader integration', () => {
  const categories: Category[] = [
    makeCategory({ id: 1, name: '现金', type: 'asset', sort_order: 1 }),
    makeCategory({ id: 2, name: '银行活期', type: 'asset', parent_id: 1, sort_order: 1 }),
    makeCategory({ id: 10, name: '权益', type: 'asset', sort_order: 2 }),
    makeCategory({ id: 11, name: '美股', type: 'asset', parent_id: 10, sort_order: 1 }),
  ]

  const assets: Asset[] = [
    makeAsset({
      id: 1,
      name: '活期',
      account_id: 1,
      account_name: '招商银行',
      category_id: 2,
      asset_type: 'cash',
      current_value: 5000,
    }),
    makeAsset({
      id: 2,
      name: '活期',
      account_id: 2,
      account_name: '工商银行',
      category_id: 2,
      asset_type: 'cash',
      current_value: 3000,
    }),
    makeAsset({
      id: 3,
      name: 'AAPL',
      symbol: 'AAPL',
      account_id: 3,
      account_name: '盈透证券',
      category_id: 11,
      asset_type: 'stock',
      quantity: 10,
      current_value: 2000,
      currency: 'USD',
    }),
  ]

  it('mounts el-cascader in TransactionFormDialog and emits numeric asset ids and null on clear', async () => {
    const emitted: Array<[string, unknown]> = []
    const wrapper = mount(TransactionFormDialog, {
      props: {
        visible: true,
        editingId: null,
        step: 1,
        saving: false,
        form: {
          asset_id: null,
          linked_asset_id: null,
          transaction_type: 'buy',
          amount: 100,
          quantity: 1,
          price_per_unit: 100,
          fee: 0,
          transaction_date: '2026-12-01 10:00:00',
          note: '',
          category_id: null,
          currency: 'USD',
          is_opening: false,
          _catPath: [],
        },
        rules: {},
        transactionTypes: [{ value: 'buy', label: '买入' }],
        currencyOptions: ['CNY', 'USD'],
        categoryTree: [],
        assetCategories: categories,
        quantityUnit: '股',
        selectableTargetAssets: [assets[2]!],
        selectableLinkedAssets: [assets[0]!, assets[1]!],
        linkedAccountLabel: '资金扣款账户 (可选)',
        isTradingType: () => true,
        targetAssetOptionLabel: (a) => a.name,
        'onUpdate-field': (field: string, value: unknown) => {
          emitted.push([field, value])
        },
      },
      global: {
        stubs: {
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
          'el-cascader': CascaderStub,
          'el-date-picker': { template: `<input />` },
          'el-checkbox': { template: `<input type="checkbox" />` },
          'el-divider': { template: `<hr />` },
          'el-alert': { template: `<div><slot name="title" /><slot /></div>` },
          'el-button': { template: `<button><slot /></button>` },
        },
      },
    })

    const cascaders = wrapper.findAllComponents(CascaderStub)
    expect(cascaders.length).toBeGreaterThanOrEqual(2)

    const targetCascader = cascaders[0]!
    const targetOpts = targetCascader.props('options') as Array<{
      label: string
      children: Array<{
        label: string
        children: Array<{ label: string; children: Array<{ value: number; label: string }> }>
      }>
    }>
    expect(targetOpts[0]!.label).toBe('盈透证券')
    expect(targetOpts[0]!.children[0]!.label).toBe('权益')
    expect(targetOpts[0]!.children[0]!.children[0]!.label).toBe('美股')
    expect(targetOpts[0]!.children[0]!.children[0]!.children[0]!.value).toBe(3)

    targetCascader.vm.$emit('update:modelValue', 3)
    targetCascader.vm.$emit('update:modelValue', undefined)
    await flushPromises()

    expect(emitted).toContainEqual(['asset_id', 3])
    expect(emitted).toContainEqual(['asset_id', null])

    const linkedCascader = cascaders[1]!
    linkedCascader.vm.$emit('update:modelValue', 2)
    linkedCascader.vm.$emit('update:modelValue', null)
    await flushPromises()

    expect(emitted).toContainEqual(['linked_asset_id', 2])
    expect(emitted).toContainEqual(['linked_asset_id', null])
  })

  it('mounts el-cascader in TransactionSheet with hierarchical account/category/asset options', async () => {
    const wrapper = mount(TransactionSheet, {
      props: {
        modelValue: true,
        record: null,
        assets,
        categories,
      },
      global: {
        stubs: {
          'el-drawer': {
            props: ['modelValue'],
            template: `<div v-if="modelValue"><slot /></div>`,
          },
          'el-form': { template: `<form><slot /></form>` },
          'el-form-item': { template: `<div><slot /></div>` },
          'el-select': { template: `<select><slot /></select>` },
          'el-option': { template: `<option />` },
          'el-cascader': CascaderStub,
          'el-input-number': { template: `<input />` },
          'el-input': { template: `<input />` },
          'el-date-picker': { template: `<input />` },
          'el-switch': { template: `<input type="checkbox" />` },
          'el-radio-group': { template: `<div><slot /></div>` },
          'el-radio-button': { template: `<button />` },
          'el-alert': { template: `<div><slot name="title" /><slot /></div>` },
          'el-button': { template: `<button><slot /></button>` },
        },
      },
    })

    const cascaders = wrapper.findAllComponents(CascaderStub)
    expect(cascaders).toHaveLength(2)

    const opts = cascaders[0]!.props('options') as Array<{ label: string }>
    expect(opts.map((o) => o.label)).toEqual(['工商银行', '盈透证券', '招商银行'])

    const vm = wrapper.vm as unknown as {
      form: { asset_id: number | null; linked_asset_id: number | null }
    }
    cascaders[0]!.vm.$emit('update:modelValue', 2)
    cascaders[1]!.vm.$emit('update:modelValue', 1)
    await flushPromises()
    expect(vm.form.asset_id).toBe(2)
    expect(vm.form.linked_asset_id).toBe(1)

    cascaders[1]!.vm.$emit('update:modelValue', undefined)
    await flushPromises()
    expect(vm.form.linked_asset_id).toBeNull()
  })
})
