import { beforeEach, afterEach, describe, expect, it, vi } from 'vitest'
import { flushPromises, mount } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import ElementPlus, { ElMessage } from 'element-plus'
import i18n from '@/composables/useI18n'
import type { ImPendingActionItem } from '@/api/im'

const mocks = vi.hoisted(() => ({
  getBindings: vi.fn(),
  listInstances: vi.fn(),
  generateBindToken: vi.fn(),
  setBindingCapability: vi.fn(),
  listPendingActions: vi.fn(),
  confirmPendingAction: vi.fn(),
  cancelPendingAction: vi.fn(),
  assetsList: vi.fn(),
  loadCategories: vi.fn(),
  routeQuery: { tab: 'im', confirm: 'K9M4P2TX' } as Record<string, string>,
  categoryNodes: [
    { id: 10, name: '餐饮美食', type: 'expense', icon: '', parent_id: null, sort_order: 1 },
    { id: 11, name: '工资奖金', type: 'income', icon: '', parent_id: null, sort_order: 2 },
  ],
}))

vi.mock('vue-router', () => ({
  useRoute: () => ({ query: mocks.routeQuery }),
  useRouter: () => ({ push: vi.fn(), replace: vi.fn() }),
}))

vi.mock('@/stores/auth', () => ({
  useAuthStore: () => ({ isAdmin: false }),
}))

vi.mock('@/api/im', () => ({
  imApi: {
    getBindings: mocks.getBindings,
    listInstances: mocks.listInstances,
    generateBindToken: mocks.generateBindToken,
    setBindingCapability: mocks.setBindingCapability,
    listPendingActions: mocks.listPendingActions,
    confirmPendingAction: mocks.confirmPendingAction,
    cancelPendingAction: mocks.cancelPendingAction,
    getInstance: vi.fn(),
    createInstance: vi.fn(),
    reloginInstance: vi.fn(),
    verifyInstanceCode: vi.fn(),
    enableInstance: vi.fn(),
    disableInstance: vi.fn(),
    setInstanceCapability: vi.fn(),
    deleteInstance: vi.fn(),
    unbind: vi.fn(),
  },
  renderQrContentToImage: vi.fn().mockResolvedValue(''),
}))

vi.mock('@/api/assets', () => ({
  assetsApi: {
    list: mocks.assetsList,
  },
}))

vi.mock('@/stores/category', () => ({
  useCategoryStore: () => ({
    allNodes: mocks.categoryNodes,
    loadCategories: mocks.loadCategories,
  }),
}))

import ImBotSettings from '@/components/settings/ImBotSettings.vue'
import ImPendingActionsPanel from '@/components/settings/ImPendingActionsPanel.vue'
import Settings from '@/views/Settings.vue'
import { DATA_UPDATED_EVENT } from '@/utils/data-events'

const PopconfirmStub = {
  props: ['title'],
  emits: ['confirm'],
  template:
    '<div class="popconfirm-stub"><slot name="reference" /><button type="button" class="popconfirm-confirm-btn" @click="$emit(\'confirm\')">confirm</button></div>',
}

const DrawerStub = {
  props: ['modelValue', 'title'],
  emits: ['update:modelValue'],
  template:
    '<div v-if="modelValue" class="drawer-stub"><div class="drawer-title">{{ title }}</div><slot /><slot name="footer" /></div>',
}

function makeSampleActions(): ImPendingActionItem[] {
  const futureExp = Math.floor(Date.now() / 1000) + 500
  return [
    {
      code: 'K9M4P2TX',
      action_type: 'daily_expense',
      source: 'receipt_ocr',
      status: 'pending',
      platform: 'qq',
      im_user_id: '10001',
      ledger_id: 1,
      session_id: 2,
      expires_at: futureExp,
      created_at: futureExp - 100,
      args: {
        type: 'expense',
        amount: '68.50',
        date: '2026-12-16',
        category_id: 10,
        asset_id: 5,
        note: '星巴克',
      },
      summary: {
        amount: '68.50',
        currency: 'CNY',
        category_name: '餐饮美食',
        asset_name: '招行储蓄卡',
        date: '2026-12-16',
        note: '星巴克',
      },
    },
    {
      code: 'TR78ABCD',
      action_type: 'transfer',
      source: 'chat',
      status: 'pending',
      platform: 'wechat',
      im_user_id: 'wx-1',
      ledger_id: 1,
      session_id: 3,
      expires_at: futureExp,
      created_at: futureExp - 80,
      args: {
        amount: '500.00',
        from_asset_id: 5,
        to_asset_id: 6,
        date: '2026-12-16',
      },
      summary: {
        amount: '500.00',
        currency: 'CNY',
        from_asset_name: '招行储蓄卡',
        to_asset_name: '现金钱包',
        date: '2026-12-16',
      },
    },
    {
      code: 'TX22AAPL',
      action_type: 'transaction',
      source: 'chat',
      status: 'pending',
      platform: 'qq',
      im_user_id: '10001',
      ledger_id: 1,
      session_id: 4,
      expires_at: futureExp,
      created_at: futureExp - 50,
      args: {
        transaction_type: 'buy',
        asset_id: 7,
        quantity: '100',
        price: '225.50',
        amount: '22550.00',
        fee: '1.50',
        date: '2026-12-16',
      },
      summary: {
        transaction_type: 'buy',
        asset_name: 'AAPL',
        quantity: '100',
        amount: '22550.00',
        currency: 'USD',
        date: '2026-12-16',
      },
    },
  ]
}

describe('IM pending actions UI & capability toggle', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
    vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as never)
    vi.spyOn(ElMessage, 'error').mockImplementation(() => ({}) as never)
    vi.spyOn(ElMessage, 'warning').mockImplementation(() => ({}) as never)
    mocks.routeQuery = { tab: 'im', confirm: 'K9M4P2TX' }
    mocks.getBindings.mockResolvedValue({
      list: [
        {
          platform: 'qq',
          im_user_id: '10001',
          scope: 'readonly',
          enabled: 1,
          created_at: '2026-12-16T00:00:00Z',
        },
        {
          platform: 'wechat',
          im_user_id: 'wx-1',
          scope: 'query+confirm',
          enabled: 1,
          created_at: '2026-12-16T00:00:00Z',
        },
      ],
      total: 2,
      page: 1,
      page_size: 20,
    })
    mocks.listInstances.mockResolvedValue({ list: [], total: 0, page: 1, page_size: 20 })
    mocks.listPendingActions.mockResolvedValue({ list: makeSampleActions() })
    mocks.confirmPendingAction.mockResolvedValue({ reply: '已记账', record_id: 901 })
    mocks.cancelPendingAction.mockResolvedValue({ code: 'TR78ABCD', status: 'cancelled' })
    mocks.setBindingCapability.mockResolvedValue({
      platform: 'qq',
      im_user_id: '10001',
      scope: 'query+confirm',
    })
    mocks.assetsList.mockResolvedValue({
      list: [
        { id: 5, name: '招行储蓄卡', currency: 'CNY' },
        { id: 6, name: '现金钱包', currency: 'CNY' },
        { id: 7, name: 'AAPL', currency: 'USD' },
      ],
    })
    mocks.loadCategories.mockResolvedValue([])
  })

  afterEach(() => {
    vi.restoreAllMocks()
  })

  it('toggles binding capability between readonly and query+confirm in ImBotSettings.vue', async () => {
    const wrapper = mount(ImBotSettings, {
      global: {
        plugins: [ElementPlus, i18n],
        stubs: {
          Icon: true,
          'el-popconfirm': PopconfirmStub,
          'el-drawer': DrawerStub,
        },
      },
    })
    await flushPromises()

    expect(wrapper.text()).toContain('K9M4P2TX')

    // Enable bookkeeping for first binding (qq readonly -> query+confirm)
    const enableConfirmBtn = wrapper.find('.bindings-table .popconfirm-confirm-btn')
    await enableConfirmBtn.trigger('click')
    await flushPromises()
    expect(mocks.setBindingCapability).toHaveBeenCalledWith('qq', '10001', 'query+confirm')

    // Disable bookkeeping for second binding (wechat query+confirm -> readonly)
    const disableBtn = wrapper
      .findAll('.bindings-table .scope-cell button')
      .find((b) => b.text().includes('切回只读') || b.text().includes('Set Read-Only'))
    expect(disableBtn).toBeDefined()
    await disableBtn!.trigger('click')
    await flushPromises()
    expect(mocks.setBindingCapability).toHaveBeenCalledWith('wechat', 'wx-1', 'readonly')

    wrapper.unmount()
  })

  it('supports direct confirm + data event dispatch and cancel in ImPendingActionsPanel.vue', async () => {
    const events: unknown[] = []
    const onUpdated = (e: Event) => {
      events.push((e as CustomEvent).detail)
    }
    window.addEventListener(DATA_UPDATED_EVENT, onUpdated)

    const wrapper = mount(ImPendingActionsPanel, {
      global: {
        plugins: [ElementPlus, i18n],
        stubs: {
          Icon: true,
          'el-popconfirm': PopconfirmStub,
          'el-drawer': DrawerStub,
        },
      },
    })
    await flushPromises()

    expect(wrapper.findAll('.pending-card')).toHaveLength(3)
    expect(wrapper.text()).toContain('K9M4P2TX')
    expect(wrapper.text()).toContain('TR78ABCD')
    expect(wrapper.text()).toContain('TX22AAPL')

    // Direct confirm on first card
    const firstCardConfirm = wrapper.find('.pending-card .pending-actions-row button')
    await firstCardConfirm.trigger('click')
    await flushPromises()

    expect(mocks.confirmPendingAction).toHaveBeenCalledWith('K9M4P2TX', undefined)
    expect(events.length).toBeGreaterThanOrEqual(1)
    expect(events[0]).toEqual({
      domains: ['expenses', 'assets', 'reports'],
      source: 'system',
    })

    // Cancel remaining card via popconfirm confirm stub
    const cancelConfirm = wrapper.find('.pending-card .popconfirm-confirm-btn')
    await cancelConfirm.trigger('click')
    await flushPromises()
    expect(mocks.cancelPendingAction).toHaveBeenCalledTimes(1)

    window.removeEventListener(DATA_UPDATED_EVENT, onUpdated)
    wrapper.unmount()
  })

  it('auto-opens edit drawer for highlightCode deep link and submits decimal overrides', async () => {
    const wrapper = mount(ImPendingActionsPanel, {
      props: { highlightCode: 'K9M4P2TX' },
      global: {
        plugins: [ElementPlus, i18n],
        stubs: {
          Icon: true,
          'el-popconfirm': PopconfirmStub,
          'el-drawer': DrawerStub,
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.drawer-stub').exists()).toBe(true)
    const amountInput = wrapper.find('.drawer-stub input[inputmode="decimal"]')
    expect(amountInput.exists()).toBe(true)
    await amountInput.setValue('72.25')

    const submitBtn = wrapper.find('.drawer-footer button.el-button--primary')
    await submitBtn.trigger('click')
    await flushPromises()

    expect(mocks.confirmPendingAction).toHaveBeenCalledWith('K9M4P2TX', {
      amount: '72.25',
      date: '2026-12-16',
      note: '星巴克',
      type: 'expense',
      category_id: 10,
      asset_id: 5,
    })

    wrapper.unmount()
  })

  it('shows warning alert when deep-linked pending code is not found', async () => {
    mocks.listPendingActions.mockResolvedValue({ list: [] })

    const wrapper = mount(ImPendingActionsPanel, {
      props: { highlightCode: 'MISSING1' },
      global: {
        plugins: [ElementPlus, i18n],
        stubs: {
          Icon: true,
          'el-popconfirm': PopconfirmStub,
          'el-drawer': DrawerStub,
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.el-alert').exists()).toBe(true)
    expect(wrapper.text()).toContain('MISSING1')
    wrapper.unmount()
  })

  it('maps ?tab=im&confirm=<code> in Settings.vue to im-bot tab and passes highlightCode', async () => {
    const wrapper = mount(Settings, {
      global: {
        plugins: [ElementPlus, i18n],
        stubs: {
          Icon: true,
          UserHeroCard: true,
          PasswordSettings: true,
          TwoFactorSettings: true,
          DataExport: true,
          ImportRulesManager: true,
          AiProviderManager: true,
          AiMemoryManager: true,
          MarketSyncSettings: true,
          DatabaseBackup: true,
          UserManagement: true,
          AppearanceSettings: true,
          'el-popconfirm': PopconfirmStub,
          'el-drawer': DrawerStub,
        },
      },
    })
    await flushPromises()

    const imPanel = wrapper.findComponent(ImBotSettings)
    expect(imPanel.exists()).toBe(true)
    expect(imPanel.props('highlightCode')).toBe('K9M4P2TX')
    wrapper.unmount()
  })
})
