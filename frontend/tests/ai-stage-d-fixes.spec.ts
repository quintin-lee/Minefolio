import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import { createMemoryHistory, createRouter } from 'vue-router'
import { nextTick, ref } from 'vue'
import ElementPlus from 'element-plus'

const { confirmAiActionMock, confirmBatchActionsMock, assetsListMock } = vi.hoisted(() => ({
  confirmAiActionMock: vi.fn(),
  confirmBatchActionsMock: vi.fn(),
  assetsListMock: vi.fn().mockResolvedValue({ list: [] }),
}))

vi.mock('@/api/ai', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/ai')>()
  return {
    ...actual,
    confirmAiAction: confirmAiActionMock,
    confirmBatchActions: confirmBatchActionsMock,
  }
})

vi.mock('@/api/assets', () => ({
  assetsApi: {
    list: assetsListMock,
  },
}))

import ActionCard from '@/components/ActionCard.vue'
import BatchActionCard from '@/components/BatchActionCard.vue'
import WorkflowConfigCard from '@/components/WorkflowConfigCard.vue'
import CopilotSidebar from '@/components/copilot/CopilotSidebar.vue'
import { buildChatSegments } from '@/utils/chat-segments'
import { extractPanelItems } from '@/utils/chat-panel-extractor'
import { markMessageActionExecuted, markPanelItemsActionExecuted } from '@/utils/chat-action-state'
import { createChatSessionActions } from '@/composables/chat/useChatSessionActions'
import { useChatStore } from '@/stores/chat'
import { useCopilotStore } from '@/stores/copilot'
import { useCategoryStore } from '@/stores/category'
import type { PanelItem } from '@/types/chat-panel'

describe('Stage D AI frontend contract and state sync fixes', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
    const categoryStore = useCategoryStore()
    vi.spyOn(categoryStore, 'loadCategories').mockResolvedValue(undefined)
    vi.spyOn(categoryStore, 'invalidate').mockImplementation(() => {})
  })

  it('ActionCard fails when response has success: false without error field', async () => {
    confirmAiActionMock.mockResolvedValueOnce({
      success: false,
      message: '确认失败：账户不存在',
    })

    const wrapper = mount(ActionCard, {
      props: {
        actionData: {
          action_type: 'daily_expense',
          data: {
            amount: 35,
            type: 'expense',
            category_id: 1,
            asset_id: 2,
            date: '2026-12-01',
            draft_token: 'mf_v2.tok_fail',
          },
          status: 'pending',
        },
      },
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })

    await flushPromises()
    const confirmBtn = wrapper.findAll('button').find((b) => b.text().includes('确认'))
    expect(confirmBtn).toBeDefined()
    await confirmBtn!.trigger('click')
    await flushPromises()

    expect(wrapper.emitted('executed')).toBeUndefined()
  })

  it('BatchActionCard prefers draft_args_json and rejects success: false responses', async () => {
    confirmBatchActionsMock.mockResolvedValueOnce({
      success: false,
      message: '批量令牌校验失败',
    })

    const canonicalActions = [
      {
        action_type: 'daily_expense',
        amount: 42.5,
        type: 'expense',
        category_id: 11,
        asset_id: 22,
        date: '2026-12-01',
        note: 'canonical-note',
      },
    ]

    const wrapper = mount(BatchActionCard, {
      props: {
        draft_token: 'mf_batch_v1.test',
        draft_args_json: JSON.stringify({ actions: canonicalActions }),
        actions: [
          {
            action_type: 'daily_expense',
            data: {
              amount: 999,
              type: 'expense',
              category_id: 11,
              asset_id: 22,
              date: '2026-12-01',
              note: 'fallback-should-not-win',
            },
          },
        ],
        status: 'pending',
      },
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })

    const confirmBtn = wrapper.findAll('button').find((b) => b.text().includes('确认'))
    expect(confirmBtn).toBeDefined()
    await confirmBtn!.trigger('click')
    await flushPromises()

    expect(confirmBatchActionsMock).toHaveBeenCalledTimes(1)
    expect(confirmBatchActionsMock.mock.calls[0]?.[0]?.actions).toEqual(canonicalActions)
    expect(wrapper.emitted('executed')).toBeUndefined()
  })

  it('aligns tool fallback IDs between chat-segments and chat-panel-extractor and forwards draft_args_json', () => {
    const singleToolCalls = [
      {
        id: 'tc_42',
        name: 'propose_daily_expense',
        result: JSON.stringify({
          propose_success: true,
          draft_token: 'tok_42',
          amount: 18,
          note: 'Coffee',
        }),
      },
    ]

    const segments = buildChatSegments('请确认', {
      isStreaming: false,
      useStreamingBuffer: false,
      executedTokens: new Set(),
      toolCalls: singleToolCalls,
      renderMarkdown: (md) => md || '',
    })
    const panel = extractPanelItems(1, '请确认', undefined, undefined, singleToolCalls)

    const segAct = segments.find((s) => s.type === 'action')
    expect(segAct?.id).toBe('act-tool-tc_42')
    expect(panel.panelItems[0]?.segmentId).toBe('act-tool-tc_42')

    const batchSegments = buildChatSegments('批量草案', {
      isStreaming: false,
      useStreamingBuffer: false,
      executedTokens: new Set(),
      toolCalls: [
        {
          id: 'tc_batch',
          name: 'propose_batch_actions',
          result: JSON.stringify({
            draft_token: 'mf_batch_v1.abc',
            draft_args_json: '{"actions":[{"action_type":"daily_expense","amount":12}]}',
            status: 'executed',
            actions: [{ action_type: 'daily_expense', amount: 12 }],
          }),
        },
      ],
      renderMarkdown: (md) => md || '',
    })

    const batchSeg = batchSegments.find((s) => s.type === 'batch-action')
    expect(batchSeg?.id).toBe('batch-act-tool-tc_batch')
    expect(batchSeg?.batchActionData?.draft_args_json).toBe(
      '{"actions":[{"action_type":"daily_expense","amount":12}]}',
    )
    expect(batchSeg?.batchActionData?.status).toBe('executed')
  })

  it('markMessageActionExecuted updates only the matching token block and panel item', () => {
    const msg = {
      content:
        '```action\n{"action_type":"daily_expense","draft_token":"tok_1","status":"pending"}\n```\n' +
        '```action\n{"action_type":"daily_expense","draft_token":"tok_2","status":"pending"}\n```',
      tool_calls: [
        {
          id: '1',
          name: 'propose_daily_expense',
          result: JSON.stringify({ draft_token: 'tok_1', status: 'pending' }),
        },
        {
          id: '2',
          name: 'propose_daily_expense',
          result: JSON.stringify({ draft_token: 'tok_2', status: 'pending' }),
        },
      ],
    }

    const panelItems: PanelItem[] = [
      {
        id: 'p1',
        label: 'A1',
        icon: 'ph:check',
        type: 'action',
        content: '',
        messageId: 7,
        createdAt: 1,
        actionData: {
          action_type: 'daily_expense',
          data: { draft_token: 'tok_1' },
          status: 'pending',
        },
      },
      {
        id: 'p2',
        label: 'A2',
        icon: 'ph:check',
        type: 'action',
        content: '',
        messageId: 7,
        createdAt: 1,
        actionData: {
          action_type: 'daily_expense',
          data: { draft_token: 'tok_2' },
          status: 'pending',
        },
      },
    ]

    expect(markMessageActionExecuted(msg, 'tok_1')).toBe(true)
    expect(markPanelItemsActionExecuted(panelItems, 'tok_1', 7)).toBe(true)

    expect(msg.content).toContain('"draft_token": "tok_1"')
    expect(msg.content).toContain('"status": "executed"')
    expect(msg.content).toContain('"draft_token":"tok_2","status":"pending"')
    expect(JSON.parse(msg.tool_calls[0]!.result).status).toBe('executed')
    expect(JSON.parse(msg.tool_calls[1]!.result).status).toBe('pending')
    expect(panelItems[0]?.actionData?.status).toBe('executed')
    expect(panelItems[1]?.actionData?.status).toBe('pending')
  })

  it('WorkflowConfigCard supports wf_debt_payoff and initialParams hydration', async () => {
    const chat = useChatStore()
    const startSpy = vi.spyOn(chat, 'startStagedWorkflow').mockResolvedValue(undefined)

    const wrapper = mount(WorkflowConfigCard, {
      props: {
        messageId: 99,
        config: {
          workflow_id: 'wf_debt_payoff',
          title: '债务加速偿还规划',
          icon: 'ph:credit-card',
          description: '债务模拟',
          initialParams: { monthly_payment: 6500 },
        },
      },
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })

    expect(wrapper.text()).toContain('每月还款预算')
    const startBtn = wrapper.findAll('button').find((b) => b.text().includes('立即启动流水线'))
    expect(startBtn).toBeDefined()
    await startBtn!.trigger('click')

    expect(startSpy).toHaveBeenCalledWith(99, { monthly_payment: 6500 })
  })

  it('CopilotSidebar retries only last assistant error and marks executed tokens cleanly', async () => {
    const router = createRouter({
      history: createMemoryHistory(),
      routes: [{ path: '/dashboard', component: { template: '<div />' } }],
    })
    await router.push('/dashboard')
    await router.isReady()

    const copilot = useCopilotStore()
    const chat = useChatStore()
    vi.spyOn(chat, 'fetchModels').mockRejectedValue(new Error('network'))
    vi.spyOn(chat, 'fetchSessions').mockResolvedValue(undefined)
    vi.spyOn(chat, 'fetchSettings').mockResolvedValue(undefined)

    chat.messages = [
      {
        id: 1,
        session_id: 1,
        role: 'assistant',
        content: '',
        error: 'older error',
        created_at: '',
      },
      {
        id: 2,
        session_id: 1,
        role: 'assistant',
        content: '',
        error: 'latest error',
        created_at: '',
      },
    ]

    copilot.open()
    const wrapper = mount(CopilotSidebar, {
      global: {
        plugins: [ElementPlus, router],
        stubs: {
          Icon: true,
          CopilotContextBar: true,
          CopilotComposer: true,
          ChatMessageContent: { template: '<div />' },
          AiMemoryManager: true,
        },
      },
    })

    await flushPromises()
    await nextTick()

    const retryButtons = wrapper.findAll('button').filter((b) => b.text().trim() === '重试')
    expect(retryButtons).toHaveLength(1)
  })

  it('clearMessages resets pagination state and clears messages', () => {
    const messages = ref([
      { id: 1, session_id: 1, role: 'user' as const, content: 'old', created_at: '' },
    ])
    const messageTotal = ref(10)
    const loadedMessagePage = ref(2)
    const loadingMoreMessages = ref(true)
    const abortCurrentStream = vi.fn()

    const sessionActions = createChatSessionActions({
      sessions: ref([]),
      currentSessionId: ref(1),
      messages,
      messageTotal,
      loadedMessagePage,
      loadingMoreMessages,
      availableModels: ref([]),
      currentModel: ref('m'),
      currentProvider: ref('p'),
      settings: ref(null),
      isStreaming: ref(false),
      activeWorkflow: ref(null),
      workflows: ref([]),
      pinnedWorkflowIds: ref([]),
      defaultPinnedWorkflowIds: [],
      enableTypewriterBuffer: ref(true),
      pinnedSessionIds: ref([]),
      pinnedSessionsStorageKey: 'test_pins',
      parsePrivacyMode: () => 'standard',
      setServerPrivacyMode: vi.fn(),
      abortCurrentStream,
    })

    sessionActions.clearMessages()
    expect(abortCurrentStream).toHaveBeenCalledTimes(1)
    expect(messages.value).toEqual([])
    expect(messageTotal.value).toBe(0)
    expect(loadedMessagePage.value).toBe(1)
    expect(loadingMoreMessages.value).toBe(false)
  })
})
