import { describe, it, expect, vi, beforeEach } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus, { ElMessageBox } from 'element-plus'

const mockPush = vi.fn()
vi.mock('vue-router', () => ({
  useRouter: () => ({ push: mockPush }),
}))

vi.mock('@/stores/ledger', () => ({
  useLedgerStore: () => ({
    currentLedgerId: 1,
    ledgers: [{ id: 1, name: '家庭账本' }],
  }),
}))

vi.mock('@/stores/auth', () => ({
  useAuthStore: () => ({
    isAdmin: true,
    user: { role: 'admin' },
  }),
}))

vi.mock('@/stores/category', () => ({
  useCategoryStore: () => ({
    loaded: true,
    allNodes: [],
    expenseCategories: [{ id: 10, name: '餐饮' }],
    loadCategories: vi.fn().mockResolvedValue([]),
  }),
}))

const listMemoriesMock = vi.fn()
const listBudgetsMock = vi.fn()
const updateMemoryMock = vi.fn()
const createMemoryMock = vi.fn()
const deleteMemoryMock = vi.fn()
const approveMemoryMock = vi.fn()
const restoreMemoryMock = vi.fn()
const batchMemoriesMock = vi.fn()
const checkStaleMemoriesMock = vi.fn()
const getVectorStatusMock = vi.fn()
const triggerVectorReindexMock = vi.fn()
const retryFailedVectorOutboxMock = vi.fn()
const resetVectorCollectionMock = vi.fn()

vi.mock('@/api/ai-memory', () => ({
  aiMemoryApi: {
    listMemories: (...args: unknown[]) => listMemoriesMock(...args),
    listBudgets: (...args: unknown[]) => listBudgetsMock(...args),
    updateMemory: (...args: unknown[]) => updateMemoryMock(...args),
    createMemory: (...args: unknown[]) => createMemoryMock(...args),
    deleteMemory: (...args: unknown[]) => deleteMemoryMock(...args),
    approveMemory: (...args: unknown[]) => approveMemoryMock(...args),
    restoreMemory: (...args: unknown[]) => restoreMemoryMock(...args),
    batchMemories: (...args: unknown[]) => batchMemoriesMock(...args),
    checkStaleMemories: (...args: unknown[]) => checkStaleMemoriesMock(...args),
    getVectorStatus: (...args: unknown[]) => getVectorStatusMock(...args),
    triggerVectorReindex: (...args: unknown[]) => triggerVectorReindexMock(...args),
    retryFailedVectorOutbox: (...args: unknown[]) => retryFailedVectorOutboxMock(...args),
    resetVectorCollection: (...args: unknown[]) => resetVectorCollectionMock(...args),
  },
}))

import { parseMemoryRefs, mapRawMessages } from '@/composables/chat/useChatSessionActions'
import MessageMemoryBanner from '@/components/chat/MessageMemoryBanner.vue'
import AiMemoryManager from '@/components/settings/AiMemoryManager.vue'

describe('AI long-term memory Stage 5/6 lifecycle', () => {
  beforeEach(() => {
    vi.clearAllMocks()
    listBudgetsMock.mockResolvedValue({ budgets: [] })
    deleteMemoryMock.mockResolvedValue({ deleted: 21 })
    getVectorStatusMock.mockResolvedValue({
      enabled: true,
      driver: 'qdrant',
      collection: 'minefolio_memories',
      healthy: true,
      health_error: '',
      embedding_configured: true,
      embedding_is_local: false,
      embedding_model: 'text-embedding-3-small',
      active_memories: 3,
      indexed_memories: 2,
      pending_outbox: 0,
      failed_outbox: 2,
      privacy_blocked: true,
      dimension_mismatch: true,
      collection_dim: 1536,
      expected_dim: 1024,
      stale_model_count: 2,
    })
    triggerVectorReindexMock.mockResolvedValue({ queued: 3 })
    retryFailedVectorOutboxMock.mockResolvedValue({ retried: 2 })
    resetVectorCollectionMock.mockResolvedValue({ reset: true, queued: 5 })
  })

  it('parseMemoryRefs & mapRawMessages parse both JSON strings and arrays', () => {
    const jsonStr = JSON.stringify([
      {
        id: 11,
        ledger_id: 2,
        kind: 'rule',
        memory_key: 'budget_rule',
        title: '月预算规则',
        pinned: true,
        match_mode: 'hybrid',
      },
    ])
    const parsedFromStr = parseMemoryRefs(jsonStr)
    expect(parsedFromStr).toHaveLength(1)
    expect(parsedFromStr![0]).toMatchObject({
      id: 11,
      ledger_id: 2,
      kind: 'rule',
      memory_key: 'budget_rule',
      pinned: true,
      match_mode: 'hybrid',
    })

    const msgs = mapRawMessages([
      {
        id: 5,
        session_id: 1,
        role: 'assistant',
        content: '你好',
        memory_refs: jsonStr,
        created_at: '2026-01-01',
      },
    ])
    expect(msgs[0]!.memory_refs).toHaveLength(1)
    expect(parseMemoryRefs('invalid-json')).toBeUndefined()
  })

  it('MessageMemoryBanner supports inline ref disable/lock, delete undo, and similar merge', async () => {
    updateMemoryMock.mockResolvedValue({})
    createMemoryMock.mockResolvedValue({ id: 99 })

    const wrapper = mount(MessageMemoryBanner, {
      props: {
        messageId: 101,
        memoryRefs: [
          {
            id: 7,
            ledger_id: 1,
            kind: 'preference',
            memory_key: 'risk_pref',
            title: '低波动偏好',
            pinned: false,
            match_mode: 'vector',
          },
        ],
        toolCalls: [
          {
            id: 'tc_save',
            name: 'save_user_memory',
            result: JSON.stringify({
              memory_saved: true,
              id: 21,
              action: 'created',
              title: '新定投习惯',
              content: '每月定投指数基金 2000',
              similar_memories: [{ id: 8, title: '旧定投习惯', memory_key: 'dca_habit' }],
            }),
          },
          {
            id: 'tc_del',
            name: 'delete_user_memory',
            result: JSON.stringify({
              deleted: true,
              deleted_id: 33,
              previous: {
                kind: 'fact',
                memory_key: 'salary_day',
                title: '发薪日',
                content: '每月15号发薪',
                pinned: false,
                enabled: true,
              },
            }),
          },
        ],
      },
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })

    await wrapper.find('.memory-refs-trigger').trigger('click')
    await flushPromises()
    expect(wrapper.text()).toContain('低波动偏好')

    const disableBtn = wrapper.findAll('button').find((b) => b.text().trim() === '停用')!
    await disableBtn.trigger('click')
    await flushPromises()
    expect(updateMemoryMock).toHaveBeenCalledWith(7, { enabled: false })

    const lockBtn = wrapper.findAll('button').find((b) => b.text().trim() === '锁定')!
    await lockBtn.trigger('click')
    await flushPromises()
    expect(updateMemoryMock).toHaveBeenCalledWith(7, { locked: true })

    const undoDeleteBtn = wrapper.findAll('button').find((b) => b.text().includes('撤销恢复'))!
    await undoDeleteBtn.trigger('click')
    await flushPromises()
    expect(createMemoryMock).toHaveBeenCalledWith(
      expect.objectContaining({
        kind: 'fact',
        memory_key: 'salary_day',
        content: '每月15号发薪',
      }),
    )

    const mergeBtn = wrapper.findAll('button').find((b) => b.text().includes('合并覆盖'))!
    await mergeBtn.trigger('click')
    await flushPromises()
    expect(updateMemoryMock).toHaveBeenCalledWith(8, { content: '每月定投指数基金 2000' })
    expect(deleteMemoryMock).toHaveBeenCalledWith(21)
  })

  it('AiMemoryManager shows vector alerts, lifecycle tabs, batch actions, and stale check', async () => {
    listMemoriesMock.mockResolvedValue({
      total: 1,
      counts: { active: 2, candidate: 3, archived: 1 },
      memories: [
        {
          id: 41,
          user_id: 1,
          ledger_id: 1,
          kind: 'preference',
          memory_key: 'cand_1',
          title: '候选偏好',
          content: '稳健投资为主',
          source: 'ai',
          status: 'candidate',
          pinned: 0,
          enabled: 1,
          locked: 0,
          created_at: '2026-01-01',
          updated_at: '2026-01-01',
        },
      ],
    })
    approveMemoryMock.mockResolvedValue({ id: 41, status: 'active' })
    checkStaleMemoriesMock.mockResolvedValue({
      checked_count: 2,
      stale_count: 1,
      stale_memories: [
        {
          id: 41,
          title: '候选偏好',
          linked_entity_type: 'account',
          linked_entity_id: 10,
          stale_reason: '关联账户已归档',
        },
      ],
      cold_count: 1,
      cold_memory_ids: [41],
      cold_memories: [{ id: 41, title: '旧事实', age_days: 150 }],
    })
    batchMemoriesMock.mockResolvedValue({
      action: 'archive',
      succeeded: 1,
      failed: 0,
      failed_ids: [],
    })

    const wrapper = mount(AiMemoryManager, {
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })
    await flushPromises()

    // Vector alerts rendered
    expect(wrapper.text()).toContain('维度不匹配')
    expect(wrapper.text()).toContain('失败 2 条')
    expect(wrapper.text()).toContain('模型变更待重算 2 条')
    expect(wrapper.text()).toContain('禁用外置向量')
    expect(wrapper.text()).toContain('待审核 (3)')
    expect(wrapper.text()).toContain('重试失败队列')
    expect(wrapper.text()).toContain('重建集合')

    // Retry failed vector outbox button works
    const retryBtn = wrapper.findAll('button').find((b) => b.text().includes('重试失败队列'))!
    await retryBtn.trigger('click')
    await flushPromises()
    expect(retryFailedVectorOutboxMock).toHaveBeenCalledTimes(1)

    // Reset vector collection button (admin-only on dimension mismatch) confirms & invokes API
    const confirmSpy = vi
      .spyOn(ElMessageBox, 'confirm')
      .mockResolvedValue('confirm' as unknown as Awaited<ReturnType<typeof ElMessageBox.confirm>>)
    const resetBtn = wrapper.findAll('button').find((b) => b.text().includes('重建集合'))!
    await resetBtn.trigger('click')
    await flushPromises()
    expect(confirmSpy).toHaveBeenCalledTimes(1)
    expect(resetVectorCollectionMock).toHaveBeenCalledTimes(1)
    confirmSpy.mockRestore()

    // Approve button works
    const approveBtn = wrapper.findAll('button').find((b) => b.text().includes('采纳'))!
    await approveBtn.trigger('click')
    await flushPromises()
    expect(approveMemoryMock).toHaveBeenCalledWith(41)

    // Health check + archive cold facts
    const staleBtn = wrapper.findAll('button').find((b) => b.text().includes('健康检查'))!
    await staleBtn.trigger('click')
    await flushPromises()
    expect(wrapper.text()).toContain('失效关联 1 条')
    const archiveColdBtn = wrapper
      .findAll('button')
      .find((b) => b.text().includes('一键归档冷事实'))!
    await archiveColdBtn.trigger('click')
    await flushPromises()
    expect(batchMemoriesMock).toHaveBeenCalledWith([41], 'archive')
  })
})
