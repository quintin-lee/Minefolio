import { describe, it, expect, beforeEach, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import { initLocalDb, resetLocalDb, run } from '@/db/local'
import TagPicker, { type PickedTag } from '@/components/TagPicker.vue'
import ExpenseQuickSheet from '@/views-mobile/ExpenseQuickSheet.vue'
import { tagsApi } from '@/api/tags'
import { assetsApi } from '@/api/assets'
import { offlineApi } from '@/utils/offline-http'
import type { DailyExpense } from '@/types'

vi.mock('@/api/tags', () => ({
  tagsApi: {
    list: vi.fn(),
    suggestions: vi.fn(),
  },
}))

vi.mock('@/api/assets', () => ({
  assetsApi: {
    list: vi.fn().mockResolvedValue({
      list: [{ id: 1, name: '现金', currency: 'CNY', account_name: '默认账户' }],
      total: 1,
    }),
  },
}))

vi.mock('@/api/receipts', () => ({
  receiptsApi: { scan: vi.fn() },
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
    post: vi.fn().mockResolvedValue({ id: 101 }),
    put: vi.fn().mockResolvedValue({ id: 101 }),
    delete: vi.fn(),
    get: vi.fn(),
  },
}))

vi.mock('@iconify/vue', () => ({
  Icon: { template: '<span />' },
}))

vi.mock('element-plus', async (importOriginal) => {
  const actual = (await importOriginal()) as any
  return {
    ...actual,
    ElMessage: { success: vi.fn(), warning: vi.fn(), error: vi.fn() },
  }
})

const elInputStub = {
  props: ['modelValue', 'placeholder', 'size'],
  emits: ['update:modelValue', 'focus', 'keydown'],
  template: `
    <div class="el-input-stub">
      <input
        :value="modelValue"
        :placeholder="placeholder"
        @input="$emit('update:modelValue', $event.target.value)"
        @focus="$emit('focus', $event)"
        @keydown="$emit('keydown', $event)"
      />
      <slot name="append" />
    </div>
  `,
}

const elTagStub = {
  props: { color: String, closable: Boolean },
  emits: ['close'],
  template: `
    <span class="el-tag-stub">
      <slot />
      <button v-if="closable" type="button" class="tag-close" @click="$emit('close')">x</button>
    </span>
  `,
}

const modelStub = {
  props: ['modelValue'],
  emits: ['update:modelValue'],
  template:
    '<input :value="modelValue" @input="$emit(\'update:modelValue\', $event.target.value)" />',
}

const stubs = {
  'el-drawer': { template: '<div><slot /></div>' },
  'el-form': { template: '<div><slot /></div>' },
  'el-form-item': {
    props: ['label'],
    template: '<div class="form-item"><label>{{ label }}</label><slot /></div>',
  },
  'el-button': { template: '<button type="button" @click="$emit(\'click\')"><slot /></button>' },
  'el-input': elInputStub,
  'el-tag': elTagStub,
  'el-cascader': modelStub,
  'el-select': modelStub,
  'el-option': { template: '<div />' },
  'el-date-picker': modelStub,
  'el-radio-group': modelStub,
  'el-radio-button': { template: '<div><slot /></div>' },
}

beforeEach(async () => {
  vi.clearAllMocks()
  setActivePinia(createPinia())
  localStorage.clear()
  resetLocalDb()
  await initLocalDb()
  ;(assetsApi.list as any).mockResolvedValue({
    list: [{ id: 1, name: '现金', currency: 'CNY', account_name: '默认账户' }],
    total: 1,
  })
})

describe('TagPicker', () => {
  it('loads all tags from paginated tagsApi.list online', async () => {
    ;(tagsApi.list as any).mockResolvedValueOnce({
      list: [
        { id: 1, name: '餐饮', color: '#ef4444' },
        { id: 2, name: '交通', color: '#3b82f6' },
      ],
      total: 2,
    })

    const wrapper = mount(TagPicker, {
      props: { modelValue: [] as PickedTag[] },
      global: { stubs },
    })
    await flushPromises()

    expect(tagsApi.list).toHaveBeenCalledWith({ page: 1, page_size: 500 })
    const items = wrapper.findAll('.suggestion-item')
    expect(items.map((i) => i.text().trim())).toEqual(['餐饮', '交通'])
  })

  it('falls back to local SQLite tags when offline', async () => {
    run("INSERT INTO tags (id, name, color, __deleted) VALUES (11, '本地标签', '#10b981', 0)")
    ;(tagsApi.list as any).mockRejectedValueOnce(new Error('Network Error'))

    const wrapper = mount(TagPicker, {
      props: { modelValue: [] as PickedTag[] },
      global: { stubs },
    })
    await flushPromises()

    const items = wrapper.findAll('.suggestion-item')
    expect(items.map((i) => i.text().trim())).toEqual(['本地标签'])
  })

  it('filters suggestions, toggles selection, avoids duplicate custom tags, and matches existing tag metadata', async () => {
    ;(tagsApi.list as any).mockResolvedValueOnce({
      list: [
        { id: 1, name: '餐饮', color: '#ef4444' },
        { id: 2, name: '交通', color: '#3b82f6' },
      ],
      total: 2,
    })

    const selected = [] as PickedTag[]
    const wrapper = mount(TagPicker, {
      props: {
        modelValue: selected,
        'onUpdate:modelValue': (val: PickedTag[]) => wrapper.setProps({ modelValue: val }),
      },
      global: { stubs },
    })
    await flushPromises()

    // Filter suggestions
    const input = wrapper.find('.tag-picker__input-wrapper input')
    await input.setValue('交')
    expect(wrapper.findAll('.suggestion-item').map((i) => i.text().trim())).toEqual(['交通'])

    // Toggle chip selection on and off
    await wrapper.find('.suggestion-item').trigger('click')
    expect(wrapper.props('modelValue')).toEqual([{ id: 2, name: '交通', color: '#3b82f6' }])
    expect(wrapper.find('.suggestion-item').classes()).toContain('is-selected')

    await wrapper.find('.suggestion-item').trigger('click')
    expect(wrapper.props('modelValue')).toEqual([])

    // Clear filter and add existing tag by exact name -> preserves real id & color
    await input.setValue('餐饮')
    await input.trigger('keydown.enter')
    expect(wrapper.props('modelValue')).toEqual([{ id: 1, name: '餐饮', color: '#ef4444' }])

    // Duplicate exact name should be ignored
    await input.setValue('餐饮')
    await wrapper.find('.add-btn').trigger('click')
    expect(wrapper.props('modelValue')).toHaveLength(1)

    // Add brand new custom tag via button click
    await input.setValue('出差报销')
    await wrapper.find('.add-btn').trigger('click')
    const current = wrapper.props('modelValue') as PickedTag[]
    expect(current).toHaveLength(2)
    expect(current[1].name).toBe('出差报销')
    expect(current[1].id).toBeLessThan(0)
  })
})

describe('ExpenseQuickSheet tags flow', () => {
  it('loads online tags even when local SQLite is empty, adds custom tag, and submits object tag payload', async () => {
    ;(tagsApi.list as any).mockResolvedValue({
      list: [{ id: 5, name: '外卖', color: '#f97316' }],
      total: 1,
    })

    const wrapper = mount(ExpenseQuickSheet, {
      props: { modelValue: true, record: null },
      global: { stubs },
    })
    await flushPromises()

    // Tag loaded online is visible despite empty local SQLite tags table
    const chip = wrapper.findAll('.suggestion-item').find((item) => item.text().trim() === '外卖')
    expect(chip).toBeDefined()
    await chip!.trigger('click')

    // Add a new custom tag
    const tagInput = wrapper.find('.tag-picker__input-wrapper input')
    await tagInput.setValue('周末聚餐')
    await wrapper.find('.add-btn').trigger('click')

    // Fill required amount, category, asset
    await wrapper.find('input.amount-field').setValue('48.5')
    const selects = wrapper.findAll('.form-item input')
    // 0: category cascader, 1: asset select
    await selects[0].setValue(10 as any)
    await selects[1].setValue(1 as any)

    const saveBtn = wrapper.findAll('button').find((b) => b.text().trim() === '保存')!
    await saveBtn.trigger('click')
    await flushPromises()

    expect(offlineApi.post).toHaveBeenCalledTimes(1)
    const [url, payload] = (offlineApi.post as any).mock.calls[0]
    expect(url).toBe('/daily-expenses')
    expect(payload.tags).toEqual([{ id: 5, name: '外卖', color: '#f97316' }, { name: '周末聚餐' }])
  })

  it('normalizes JSON-string tags on edit, sends empty tags array when cleared, and reloads tags on reopen', async () => {
    ;(tagsApi.list as any)
      .mockResolvedValueOnce({ list: [{ id: 5, name: '外卖', color: '#f97316' }], total: 1 })
      .mockResolvedValueOnce({
        list: [
          { id: 5, name: '外卖', color: '#f97316' },
          { id: 8, name: '咖啡', color: '#8b5cf6' },
        ],
        total: 2,
      })

    const record = {
      id: 99,
      user_id: 1,
      category_id: 10,
      asset_id: 1,
      expense_type: 'expense',
      amount: 30,
      currency: 'CNY',
      expense_date: '2026-11-29',
      note: '测试',
      tags: JSON.stringify([{ id: 5, name: '外卖', color: '#f97316' }]) as any,
      created_at: '2026-11-29',
      updated_at: '2026-11-29',
    } as DailyExpense

    const wrapper = mount(ExpenseQuickSheet, {
      props: { modelValue: true, record },
      global: { stubs },
    })
    await flushPromises()

    // Existing JSON-string tag is rendered and removable
    expect(wrapper.find('.tag-picker__selected').text()).toContain('外卖')
    await wrapper.find('.tag-close').trigger('click')
    expect(wrapper.find('.tag-picker__selected').text()).toContain('未添加标签')

    const saveBtn = wrapper.findAll('button').find((b) => b.text().trim() === '保存')!
    await saveBtn.trigger('click')
    await flushPromises()

    expect(offlineApi.put).toHaveBeenCalledWith(
      '/daily-expenses/99',
      expect.objectContaining({ tags: [] }),
    )

    // Reopen sheet -> tags reload
    await wrapper.setProps({ modelValue: false })
    await wrapper.setProps({ modelValue: true, record: null })
    await flushPromises()

    expect(wrapper.findAll('.suggestion-item').map((i) => i.text().trim())).toEqual([
      '外卖',
      '咖啡',
    ])
  })
})
