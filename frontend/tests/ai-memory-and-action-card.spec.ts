import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import { createMemoryHistory, createRouter } from 'vue-router'
import ElementPlus, { ElMessageBox } from 'element-plus'

const {
  confirmActionMock,
  confirmBatchActionsMock,
  assetsListMock,
  listMemoriesMock,
  createMemoryMock,
  updateMemoryMock,
  deleteMemoryMock,
  listBudgetsMock,
  upsertBudgetMock,
  deleteBudgetMock,
  getVectorStatusMock,
  triggerVectorReindexMock,
  consolidateMemoriesMock,
} = vi.hoisted(() => ({
  confirmActionMock: vi.fn(),
  confirmBatchActionsMock: vi.fn(),
  assetsListMock: vi.fn(),
  listMemoriesMock: vi.fn(),
  createMemoryMock: vi.fn(),
  updateMemoryMock: vi.fn(),
  deleteMemoryMock: vi.fn(),
  listBudgetsMock: vi.fn(),
  upsertBudgetMock: vi.fn(),
  deleteBudgetMock: vi.fn(),
  getVectorStatusMock: vi.fn(),
  triggerVectorReindexMock: vi.fn(),
  consolidateMemoriesMock: vi.fn(),
}))

vi.mock('@/api/ai', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/ai')>()
  return {
    ...actual,
    confirmAction: confirmActionMock,
    confirmBatchActions: confirmBatchActionsMock,
  }
})

vi.mock('@/api/assets', () => ({
  assetsApi: {
    list: assetsListMock,
  },
}))

vi.mock('@/api/ai-memory', () => ({
  aiMemoryApi: {
    listMemories: listMemoriesMock,
    createMemory: createMemoryMock,
    updateMemory: updateMemoryMock,
    deleteMemory: deleteMemoryMock,
    listBudgets: listBudgetsMock,
    upsertBudget: upsertBudgetMock,
    deleteBudget: deleteBudgetMock,
    getVectorStatus: getVectorStatusMock,
    triggerVectorReindex: triggerVectorReindexMock,
    consolidateMemories: consolidateMemoriesMock,
  },
}))

import ActionCard from '@/components/ActionCard.vue'
import BatchActionCard from '@/components/BatchActionCard.vue'
import ChatMessageContent from '@/components/ChatMessageContent.vue'
import AiMemoryCard from '@/components/settings/AiMemoryCard.vue'
import AiMemoryManager from '@/components/settings/AiMemoryManager.vue'
import {
  SUPPORTED_ACTION_TYPES,
  PROPOSE_TOOL_ACTION_MAP,
  isSupportedActionType,
  normalizeActionCard,
} from '@/utils/normalize-action'
import { mapActionTypeToDomains } from '@/utils/data-events'
import { extractPanelItems } from '@/utils/chat-panel-extractor'
import { useCategoryStore } from '@/stores/category'
import { useLedgerStore } from '@/stores/ledger'
import { useChatStore } from '@/stores/chat'

const baseCardStubs = {
  Icon: true,
}

describe('normalize-action, data-events & chat-panel-extractor extensions', () => {
  it('supports all 21 action types and maps propose tool names', () => {
    expect(SUPPORTED_ACTION_TYPES).toHaveLength(21)
    expect(Object.keys(PROPOSE_TOOL_ACTION_MAP)).toHaveLength(21)
    expect(isSupportedActionType('update_daily_expense')).toBe(true)
    expect(isSupportedActionType('delete_dca_plan')).toBe(true)
    expect(isSupportedActionType('execute_l3_skill')).toBe(true)
    expect(PROPOSE_TOOL_ACTION_MAP.use_skill).toBe('execute_l3_skill')
    expect(isSupportedActionType('unknown_op')).toBe(false)

    const normalized = normalizeActionCard({
      action_type: 'update_daily_expense',
      expense_id: 18,
      amount: 150,
      diff: [
        { field: 'amount', label: '金额', before: '120.00', after: '150.00', is_amount: true },
      ],
      draft_token: 'tok_upd_exp',
    })
    expect(normalized.action_type).toBe('update_daily_expense')
    expect(normalized.data.expense_id).toBe(18)
    expect(normalized.data.diff).toHaveLength(1)
  })

  it('maps new action types to refreshed UI domains', () => {
    expect(mapActionTypeToDomains('delete_daily_expense')).toEqual([
      'expenses',
      'assets',
      'reports',
    ])
    expect(mapActionTypeToDomains('set_budget')).toEqual(['expenses', 'reports'])
    expect(mapActionTypeToDomains('create_dca_plan')).toEqual(['plans'])
    expect(mapActionTypeToDomains('delete_asset')).toEqual(['assets', 'accounts', 'reports'])
  })

  it('extracts new write tools from action blocks and toolCalls fallback', () => {
    const fromBlock = extractPanelItems(
      201,
      '请确认修改：\n```action\n{"action_type":"update_daily_expense","expense_id":5,"amount":99,"draft_token":"t1"}\n```',
    )
    expect(fromBlock.panelItems).toHaveLength(1)
    expect(fromBlock.panelItems[0].actionData?.action_type).toBe('update_daily_expense')
    expect(fromBlock.panelItems[0].label).toBe('拟修改日常收支')

    const fromTool = extractPanelItems(202, '已为您准备预算草案，请确认。', undefined, undefined, [
      {
        name: 'propose_set_budget',
        result: JSON.stringify({
          propose_success: true,
          action_type: 'set_budget',
          category_id: 0,
          monthly_limit: 5000,
          draft_token: 'tok_budget',
        }),
      },
    ])
    expect(fromTool.panelItems).toHaveLength(1)
    expect(fromTool.panelItems[0].actionData?.action_type).toBe('set_budget')
    expect(fromTool.panelItems[0].label).toBe('拟设置月度预算')
  })
})

describe('ActionCard.vue Diff & Danger rendering + canonical submit', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
    assetsListMock.mockResolvedValue([])
    confirmActionMock.mockResolvedValue({ success: true })
    const catStore = useCategoryStore()
    vi.spyOn(catStore, 'loadCategories').mockResolvedValue(undefined)
    const ledgerStore = useLedgerStore()
    ledgerStore.ledgers = [
      {
        id: 1,
        name: '家庭主账本',
        owner_id: 1,
        currency: 'CNY',
        is_default: 1,
        my_role: 'owner',
      } as any,
    ]
    getVectorStatusMock.mockResolvedValue({
      enabled: true,
      driver: 'qdrant',
      collection: 'minefolio_memories',
      healthy: true,
      health_error: '',
      embedding_configured: true,
      embedding_is_local: true,
      embedding_model: 'bge-m3',
      active_memories: 1,
      indexed_memories: 1,
      pending_outbox: 0,
    })
    vi.spyOn(catStore, 'invalidate').mockImplementation(() => {})
    const chatStore = useChatStore()
    chatStore.currentSessionId = 99
  })

  it('renders before/after diff table for update_daily_expense', async () => {
    const wrapper = mount(ActionCard, {
      props: {
        actionData: {
          action_type: 'update_daily_expense',
          data: {
            expense_id: 12,
            target_summary: '2026-11-28 · 餐饮美食 · ¥120.00',
            diff: [
              {
                field: 'amount',
                label: '金额',
                before: '¥120.00',
                after: '¥150.00',
                is_amount: true,
              },
              { field: 'note', label: '备注', before: '午饭', after: '团队聚餐' },
            ],
            draft_token: 'tok_diff_1',
            draft_args_json: JSON.stringify({ expense_id: 12, amount: 150, note: '团队聚餐' }),
          },
        },
      },
      global: { plugins: [ElementPlus], stubs: baseCardStubs },
    })
    await flushPromises()

    expect(wrapper.find('.action-card').classes()).not.toContain('is-danger')
    expect(wrapper.find('.diff-table').exists()).toBe(true)
    const rows = wrapper.findAll('.diff-row')
    expect(rows).toHaveLength(2)
    expect(rows[0].find('.diff-before').text()).toBe('¥120.00')
    expect(rows[0].find('.diff-after').text()).toBe('¥150.00')
  })

  it('renders danger banner and red confirm button for delete actions, and submits canonical draft_args_json', async () => {
    const draftArgs = { expense_id: 88, ledger_id: 1 }
    const wrapper = mount(ActionCard, {
      props: {
        actionData: {
          action_type: 'delete_daily_expense',
          data: {
            operation: 'delete',
            danger_warning: '删除后将永久移除该流水并回滚账户余额',
            target_summary: '2026-11-28 · 日常购物 · ¥360.00',
            target_details: [{ label: '金额', value: '¥360.00', is_amount: true }],
            draft_token: 'tok_del_88',
            draft_args_json: JSON.stringify(draftArgs),
          },
        },
      },
      global: { plugins: [ElementPlus], stubs: baseCardStubs },
    })
    await flushPromises()

    expect(wrapper.find('.action-card').classes()).toContain('is-danger')
    expect(wrapper.find('.danger-warning-box').text()).toContain(
      '删除后将永久移除该流水并回滚账户余额',
    )
    expect(wrapper.find('.danger-warning-box').text()).toContain('日常购物')

    const confirmBtn = wrapper.find('.confirm-btn')
    expect(confirmBtn.classes()).toContain('el-button--danger')
    await confirmBtn.trigger('click')
    await flushPromises()

    expect(confirmActionMock).toHaveBeenCalledWith({
      expense_id: 88,
      ledger_id: 1,
      action_type: 'delete_daily_expense',
      draft_token: 'tok_del_88',
      session_id: 99,
    })
    expect(wrapper.find('.card-success-banner').exists()).toBe(true)
  })

  it('keeps signed daily_expense and transfer cards readonly and submits canonical draft_args_json', async () => {
    const draftTransferArgs = {
      amount: 300,
      from_asset_id: 101,
      to_asset_id: 102,
      date: '2026-11-28',
      note: '',
    }
    const wrapper = mount(ActionCard, {
      props: {
        actionData: {
          action_type: 'transfer',
          data: {
            ...draftTransferArgs,
            from_asset_name: '招商储蓄卡',
            to_asset_name: '微信零钱',
            draft_token: 'tok_tf_1',
            draft_args_json: JSON.stringify(draftTransferArgs),
          },
        },
      },
      global: { plugins: [ElementPlus], stubs: baseCardStubs },
    })
    await flushPromises()

    expect(wrapper.find('.confirm-btn').exists()).toBe(true)
    await wrapper.find('.confirm-btn').trigger('click')
    await flushPromises()

    expect(confirmActionMock).toHaveBeenCalledWith({
      ...draftTransferArgs,
      action_type: 'transfer',
      draft_token: 'tok_tf_1',
      session_id: 99,
    })
  })

  it('submits exact normalized actions in BatchActionCard without stripping name fields', async () => {
    confirmBatchActionsMock.mockResolvedValue({ success: true })
    const rawExpense = {
      action_type: 'daily_expense',
      amount: 35,
      type: 'expense',
      category_id: 10,
      category_name: '餐饮美食',
      asset_id: 101,
      asset_name: '招商储蓄卡',
      date: '2026-11-28',
      note: '',
    }
    const rawTransfer = {
      action_type: 'transfer',
      amount: 200,
      from_asset_id: 101,
      from_asset_name: '招商储蓄卡',
      to_asset_id: 102,
      to_asset_name: '微信零钱',
      date: '2026-11-28',
      note: '',
    }
    const wrapper = mount(BatchActionCard, {
      props: {
        draft_token: 'mf_batch_v1.test',
        actions: [
          { action_type: 'daily_expense', data: rawExpense as any, raw: rawExpense },
          { action_type: 'transfer', data: rawTransfer as any, raw: rawTransfer },
        ],
      },
      global: { plugins: [ElementPlus], stubs: baseCardStubs },
    })
    await flushPromises()

    await wrapper.find('.confirm-btn').trigger('click')
    await flushPromises()

    expect(confirmBatchActionsMock).toHaveBeenCalledWith({
      draft_token: 'mf_batch_v1.test',
      session_id: 99,
      actions: [rawExpense, rawTransfer],
    })
    expect(wrapper.find('.card-success-banner').exists()).toBe(true)
  })
})

describe('ChatMessageContent.vue memory-saved undo pill', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
    deleteMemoryMock.mockResolvedValue({ deleted: 42 })
  })

  it('renders memory-saved pill and allows one-click undo via aiMemoryApi.deleteMemory', async () => {
    const router = createRouter({
      history: createMemoryHistory(),
      routes: [{ path: '/', component: { template: '<div />' } }],
    })
    await router.push('/')
    await router.isReady()

    const wrapper = mount(ChatMessageContent, {
      props: {
        messageId: 10,
        content: '好的，我记住了餐饮默认用招商卡。',
        toolCalls: [
          {
            id: 'tc_mem_1',
            name: 'save_user_memory',
            args: '{"title":"默认餐饮账户","content":"餐饮默认招商银行"}',
            result: JSON.stringify({
              success: true,
              memory_saved: true,
              id: 42,
              title: '默认餐饮账户',
              content: '餐饮默认招商银行',
            }),
          },
        ],
        isStreaming: false,
      },
      global: {
        plugins: [ElementPlus, router],
        stubs: {
          MermaidBlock: true,
          CodeBlock: true,
          ActionCard: true,
          WorkflowConfigCard: true,
          WorkflowProgressCard: true,
          BatchActionCard: true,
          Icon: true,
        },
      },
    })

    const pill = wrapper.find('.memory-saved-pill')
    expect(pill.exists()).toBe(true)
    expect(pill.text()).toContain('已记住：默认餐饮账户')

    const undoBtn = pill.find('button')
    expect(undoBtn.exists()).toBe(true)
    await undoBtn.trigger('click')
    await flushPromises()

    expect(deleteMemoryMock).toHaveBeenCalledWith(42)
    expect(pill.classes()).toContain('is-undone')
    expect(pill.text()).toContain('已撤销记忆：默认餐饮账户')
  })

  it('restores previous snapshot when undoing an updated memory and renders memoryRefs provenance', async () => {
    updateMemoryMock.mockResolvedValue({ id: 42 })
    const router = createRouter({
      history: createMemoryHistory(),
      routes: [{ path: '/', component: { template: '<div />' } }],
    })
    await router.push('/')
    await router.isReady()

    const wrapper = mount(ChatMessageContent, {
      props: {
        messageId: 11,
        content: '已为您更新餐饮偏好。',
        memoryRefs: [
          {
            id: 42,
            kind: 'preference',
            title: '默认餐饮账户',
            memory_key: 'default_food',
            ledger_id: 0,
            pinned: false,
            match_mode: 'hybrid',
          },
        ],
        toolCalls: [
          {
            id: 'tc_mem_2',
            name: 'save_user_memory',
            result: JSON.stringify({
              success: true,
              memory_saved: true,
              action: 'updated',
              id: 42,
              title: '默认餐饮账户',
              content: '改用微信零钱',
              previous: {
                kind: 'preference',
                title: '默认餐饮账户',
                content: '优先招商卡',
                pinned: true,
                enabled: true,
                expires_at: '',
              },
            }),
          },
        ],
        isStreaming: false,
      },
      global: {
        plugins: [ElementPlus, router],
        stubs: {
          MermaidBlock: true,
          CodeBlock: true,
          ActionCard: true,
          WorkflowConfigCard: true,
          WorkflowProgressCard: true,
          BatchActionCard: true,
          Icon: true,
        },
      },
    })

    const refsTrigger = wrapper.find('.memory-refs-trigger')
    expect(refsTrigger.exists()).toBe(true)
    expect(refsTrigger.text()).toContain('本轮参考了 1 条长期记忆')
    await refsTrigger.trigger('click')
    expect(wrapper.find('.memory-refs-list').text()).toContain('语义混合')

    const pill = wrapper.find('.memory-saved-pill')
    expect(pill.text()).toContain('已更新记忆：默认餐饮账户')
    await pill.find('button').trigger('click')
    await flushPromises()

    expect(updateMemoryMock).toHaveBeenCalledWith(42, {
      kind: 'preference',
      title: '默认餐饮账户',
      content: '优先招商卡',
      pinned: true,
      enabled: true,
      expires_at: null,
    })
    expect(deleteMemoryMock).not.toHaveBeenCalled()
  })
})

describe('AiMemoryManager.vue memory & budget management', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()

    const catStore = useCategoryStore()
    vi.spyOn(catStore, 'loadCategories').mockResolvedValue(undefined)
    const ledgerStore = useLedgerStore()
    ledgerStore.ledgers = [
      {
        id: 1,
        name: '家庭主账本',
        owner_id: 1,
        currency: 'CNY',
        is_default: 1,
        my_role: 'owner',
      } as any,
    ]
    getVectorStatusMock.mockResolvedValue({
      enabled: true,
      driver: 'qdrant',
      collection: 'minefolio_memories',
      healthy: true,
      health_error: '',
      embedding_configured: true,
      embedding_is_local: true,
      embedding_model: 'bge-m3',
      active_memories: 1,
      indexed_memories: 1,
      pending_outbox: 0,
    })

    listMemoriesMock.mockResolvedValue({
      total: 1,
      memories: [
        {
          id: 7,
          user_id: 1,
          ledger_id: 0,
          kind: 'preference',
          memory_key: 'default_dining_account',
          title: '餐饮默认账户',
          content: '日常餐饮优先招商卡',
          source: 'ai',
          pinned: 0,
          enabled: 1,
          created_at: '2026-11-29 10:00:00',
          updated_at: '2026-11-29 10:00:00',
        },
      ],
    })
    listBudgetsMock.mockResolvedValue({
      ledger_id: 1,
      budgets: [
        {
          id: 3,
          user_id: 1,
          ledger_id: 1,
          category_id: 0,
          category_name: '',
          monthly_limit: 6000,
          alert_threshold_pct: 80,
          note: '月度总控',
          created_at: '2026-11-29 10:00:00',
          updated_at: '2026-11-29 10:00:00',
        },
      ],
    })
    updateMemoryMock.mockResolvedValue({})
    createMemoryMock.mockResolvedValue({ id: 8 })
    deleteMemoryMock.mockResolvedValue({ deleted: 7 })
    consolidateMemoriesMock.mockResolvedValue({
      checked_count: 10,
      decayed_count: 2,
      candidate_expired_count: 1,
      merged_clusters: 1,
      merged_archived_count: 3,
      archived_ids: [11, 12, 13],
      merges: [],
    })
  })

  it('loads memories/budgets and handles toggle, create, and delete actions', async () => {
    const confirmSpy = vi.spyOn(ElMessageBox, 'confirm').mockResolvedValue('confirm' as any)

    const wrapper = mount(AiMemoryManager, {
      global: {
        plugins: [ElementPlus],
        stubs: {
          Icon: true,
          ElDialog: {
            props: ['modelValue'],
            template:
              '<div v-if="modelValue" class="el-dialog-stub"><slot /><slot name="footer" /></div>',
          },
        },
      },
    })
    await flushPromises()

    expect(listMemoriesMock).toHaveBeenCalledTimes(1)
    expect(listBudgetsMock).toHaveBeenCalledTimes(1)
    expect(wrapper.text()).toContain('餐饮默认账户')

    // Toggle pin
    const actionButtons = wrapper.findAll('.memory-actions button')
    await actionButtons[0].trigger('click')
    await flushPromises()
    expect(updateMemoryMock).toHaveBeenCalledWith(7, { pinned: true })

    // Create memory via modal
    const addBtn = wrapper.findAll('button').find((b) => b.text().includes('新增记忆'))!
    await addBtn.trigger('click')
    await flushPromises()
    const textarea = wrapper.find('.el-dialog-stub textarea')
    await textarea.setValue('股票定投每月不超过 3000 元')
    const saveBtn = wrapper
      .findAll('.el-dialog-stub button')
      .find((b) => b.text().includes('保存'))!
    await saveBtn.trigger('click')
    await flushPromises()
    expect(createMemoryMock).toHaveBeenCalledWith(
      expect.objectContaining({
        kind: 'preference',
        content: '股票定投每月不超过 3000 元',
      }),
    )

    // Delete memory
    const deleteBtn = wrapper.findAll('.memory-actions button')[2]
    await deleteBtn.trigger('click')
    await flushPromises()
    expect(confirmSpy).toHaveBeenCalled()
    expect(deleteMemoryMock).toHaveBeenCalledWith(7)
    expect(wrapper.text()).toContain('Qdrant 混合检索在线')

    // Lock toggle
    const lockBtn = wrapper.find('.lock-chip-btn')
    await lockBtn.trigger('click')
    await flushPromises()
    expect(updateMemoryMock).toHaveBeenCalledWith(7, { locked: true })
  })

  it('triggers memory consolidation and renders banner summary', async () => {
    const wrapper = mount(AiMemoryManager, {
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })
    await flushPromises()
    const beforeCalls = listMemoriesMock.mock.calls.length

    const consolidateBtn = wrapper.findAll('button').find((b) => b.text().includes('记忆整理'))
    expect(consolidateBtn).toBeDefined()
    await consolidateBtn!.trigger('click')
    await flushPromises()

    expect(consolidateMemoriesMock).toHaveBeenCalledTimes(1)
    expect(wrapper.text()).toContain('衰减归档 2 条，超龄候选 1 条，合并归档 3 条')
    expect(listMemoriesMock.mock.calls.length).toBeGreaterThan(beforeCalls)
  })

  it('renders archive reason badges on archived AiMemoryCard items', () => {
    const baseMem = {
      id: 1,
      user_id: 1,
      ledger_id: 0,
      kind: 'fact' as const,
      memory_key: 'k1',
      title: '测试记忆',
      content: '内容',
      source: 'ai' as const,
      pinned: 0,
      enabled: 1,
      status: 'archived',
      created_at: '2026-01-01 00:00:00',
      updated_at: '2026-01-01 00:00:00',
    }

    const wDecay = mount(AiMemoryCard, {
      props: {
        memory: { ...baseMem, archive_reason: 'decay_unused' },
        selected: false,
        ledgerLabel: '全局',
      },
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    expect(wDecay.text()).toContain('长期未命中自动衰减')

    const wMerged = mount(AiMemoryCard, {
      props: {
        memory: { ...baseMem, archive_reason: 'merged_llm', merged_into_id: 42 },
        selected: false,
        ledgerLabel: '全局',
      },
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    expect(wMerged.text()).toContain('已合并至 #42')

    const wCand = mount(AiMemoryCard, {
      props: {
        memory: { ...baseMem, archive_reason: 'candidate_expired' },
        selected: false,
        ledgerLabel: '全局',
      },
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    expect(wCand.text()).toContain('待审核超时归档')
  })
})
