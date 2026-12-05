import { describe, it, expect, vi, beforeEach } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'
import { defineComponent } from 'vue'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus from 'element-plus'

const { listMemoriesMock, listBudgetsMock, testMcpServerMock, testSkillMock } = vi.hoisted(() => ({
  listMemoriesMock: vi.fn().mockResolvedValue({ total: 0, memories: [] }),
  listBudgetsMock: vi.fn().mockResolvedValue({ ledger_id: 1, budgets: [] }),
  testMcpServerMock: vi.fn(),
  testSkillMock: vi.fn(),
}))

vi.mock('@/api/ai-memory', () => ({
  aiMemoryApi: {
    listMemories: listMemoriesMock,
    createMemory: vi.fn(),
    updateMemory: vi.fn(),
    deleteMemory: vi.fn(),
    listBudgets: listBudgetsMock,
    upsertBudget: vi.fn(),
    deleteBudget: vi.fn(),
  },
}))

vi.mock('@/api/ai-mcp', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/ai-mcp')>()
  return {
    ...actual,
    testMcpServer: testMcpServerMock,
  }
})

vi.mock('@/api/skills', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/skills')>()
  return {
    ...actual,
    testSkill: testSkillMock,
  }
})

vi.mock('@/utils/http', () => ({
  default: {
    get: vi.fn().mockResolvedValue({ id: 1, title: '会话' }),
    post: vi
      .fn()
      .mockResolvedValue({ id: 42, title: '新会话', created_at: '2026-12-02T00:00:00Z' }),
    put: vi.fn(),
    delete: vi.fn(),
  },
  getCookie: vi.fn(() => ''),
  buildApiUrl: vi.fn((p: string) => `/api${p}`),
  handleAuthError: vi.fn(),
}))

import { ACTION_UI_META, normalizeActionCard } from '@/utils/normalize-action'
import { extractPanelItems } from '@/utils/chat-panel-extractor'
import { useChatStore } from '@/stores/chat'
import { useAuthStore } from '@/stores/auth'
import { useLedgerStore } from '@/stores/ledger'
import { useChatScrollController } from '@/composables/chat/useChatScrollController'
import ActionCard from '@/components/ActionCard.vue'
import AnalysisPanel from '@/components/AnalysisPanel.vue'
import AiMemoryManager from '@/components/settings/AiMemoryManager.vue'
import McpDialog from '@/components/mcp/McpDialog.vue'
import SkillDialog from '@/components/skills/SkillDialog.vue'

describe('AI Audit Round 2 Frontend Regressions', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('doRunWorkflow includes content in POST /ai/workflows/run payload', async () => {
    const fetchSpy = vi.fn().mockResolvedValue({
      status: 200,
      ok: true,
      headers: new Headers({ 'content-type': 'text/event-stream' }),
      body: new ReadableStream<Uint8Array>({
        start(controller) {
          controller.enqueue(new TextEncoder().encode('event: workflow_complete\ndata: {}\n\n'))
          controller.close()
        },
      }),
    })
    global.fetch = fetchSpy as any

    const chat = useChatStore()
    chat.workflows = [
      { id: 'wf_budget_guard', title: '预算超支预警', description: '', steps: [] },
    ] as any
    await chat.runWorkflow('wf_budget_guard', { month: '2026-11' })

    const workflowCall = fetchSpy.mock.calls.find(([url]) =>
      String(url).includes('/ai/workflows/run'),
    )
    expect(workflowCall).toBeDefined()
    const init = workflowCall![1] as RequestInit
    const body = JSON.parse(String(init.body))
    expect(body.workflow_id).toBe('wf_budget_guard')
    expect(body.content).toContain('预算超支预警')
  })

  it('ACTION_UI_META drives toggle_dca_plan and marks execute_l3_skill as danger in ActionCard', () => {
    expect(ACTION_UI_META.toggle_dca_plan.confirmLabel).toBe('确认变更状态')
    expect(ACTION_UI_META.execute_l3_skill.danger).toBe(true)

    const action = normalizeActionCard({
      action_type: 'execute_l3_skill',
      draft_token: 'tok-l3',
      skill_name: 'tax-calc',
      status: 'pending',
    })
    const wrapper = mount(ActionCard, {
      props: { actionData: action },
      global: { plugins: [ElementPlus] },
    })
    expect(wrapper.find('.action-card').classes()).toContain('is-danger')
    expect(wrapper.find('.confirm-btn').classes()).toContain('el-button--danger')
    wrapper.unmount()
  })

  it('extractPanelItems supports batch-action fenced blocks & propose_batch_actions and AnalysisPanel renders BatchActionCard', () => {
    const resTool = extractPanelItems(10, '已准备批量账单', undefined, undefined, [
      {
        id: 'tc-batch-1',
        name: 'propose_batch_actions',
        result: JSON.stringify({
          draft_token: 'tok-b1',
          actions: [
            { action_type: 'daily_expense', type: 'expense', amount: 35.5, category_name: '餐饮' },
          ],
        }),
      },
    ])
    const item = resTool.panelItems.find((i) => i.type === 'batch-action')
    expect(item).toBeDefined()
    expect(item?.batchActionData?.draft_token).toBe('tok-b1')
    expect(resTool.extractedSegmentIds.has('batch-act-tool-tc-batch-1')).toBe(true)

    const resFenced = extractPanelItems(
      11,
      '```batch-action\n{"draft_token":"tok-b2","actions":[{"action_type":"transfer","amount":100}]}\n```',
    )
    expect(resFenced.panelItems.some((i) => i.type === 'batch-action')).toBe(true)

    const panel = mount(AnalysisPanel, {
      props: {
        visible: true,
        items: [item!],
        activeTabId: item!.id,
      },
      global: {
        plugins: [ElementPlus],
        stubs: { RouterLink: true },
      },
    })
    expect(panel.find('.batch-action-card').exists()).toBe(true)
    panel.unmount()
  })

  it('auth.logout clears AI privacy/thinking localStorage and resets chat prefs', async () => {
    localStorage.setItem('minefolio_ai_privacy_mode', 'ratio_only')
    localStorage.setItem('minefolio_chat_enable_thinking', 'false')

    const auth = useAuthStore()
    const chat = useChatStore()
    chat.setPrivacyMode('ratio_only')
    chat.enableThinking = false

    await auth.logout({ skipServer: true })

    expect(localStorage.getItem('minefolio_ai_privacy_mode')).toBeNull()
    expect(localStorage.getItem('minefolio_chat_enable_thinking')).toBeNull()
    expect(chat.privacyMode).toBe('full')
    expect(chat.enableThinking).toBe(true)
  })

  it('AiMemoryManager scopes listMemories by active ledger_id', async () => {
    const ledger = useLedgerStore()
    ledger.currentLedgerId = 7
    const wrapper = mount(AiMemoryManager, {
      global: { plugins: [ElementPlus] },
    })
    await flushPromises()
    expect(listMemoriesMock).toHaveBeenCalledWith(expect.objectContaining({ ledger_id: 7 }))
    wrapper.unmount()
  })

  it('McpDialog & SkillDialog abort in-flight tests and useChatScrollController cancels rAF on unmount', async () => {
    let mcpSignal: AbortSignal | undefined
    testMcpServerMock.mockImplementation((_id: number, opts?: { signal?: AbortSignal }) => {
      mcpSignal = opts?.signal
      return new Promise(() => {})
    })
    const mcpDlg = mount(McpDialog, { global: { plugins: [ElementPlus] } })
    ;(mcpDlg.vm as any).openEdit({
      id: 9,
      name: 's1',
      transport: 'http',
      url: 'https://example.com',
      enabled: 1,
    })
    ;(mcpDlg.vm as any).activeTab = 'test'
    await flushPromises()
    void (mcpDlg.vm as any).handleRunTest()
    expect(mcpSignal?.aborted).toBe(false)
    mcpDlg.unmount()
    expect(mcpSignal?.aborted).toBe(true)

    let skillSignal: AbortSignal | undefined
    testSkillMock.mockImplementation(
      (_id: number, _args?: string, opts?: { signal?: AbortSignal }) => {
        skillSignal = opts?.signal
        return new Promise(() => {})
      },
    )
    const skillDlg = mount(SkillDialog, { global: { plugins: [ElementPlus] } })
    ;(skillDlg.vm as any).openEdit({
      id: 3,
      name: 'demo-skill',
      description: 'desc',
      category: 'finance',
      enabled: 1,
    })
    await flushPromises()
    void (skillDlg.vm as any).handleRunTest()
    expect(skillSignal?.aborted).toBe(false)
    skillDlg.unmount()
    expect(skillSignal?.aborted).toBe(true)

    const cancelSpy = vi.spyOn(window, 'cancelAnimationFrame')
    let rafId = 400
    vi.spyOn(window, 'requestAnimationFrame').mockImplementation(() => ++rafId)
    const Host = defineComponent({
      setup() {
        return useChatScrollController({
          chat: {
            messages: [],
            loadingMoreMessages: false,
            loadedMessagePage: 1,
            loadMoreMessages: () => {},
          },
          closePopover: () => {},
        })
      },
      template: '<div />',
    })
    const host = mount(Host)
    ;(host.vm as any).handleScroll()
    host.unmount()
    expect(cancelSpy).toHaveBeenCalled()
  })
})
