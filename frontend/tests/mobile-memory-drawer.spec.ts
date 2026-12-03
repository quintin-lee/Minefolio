import { describe, it, expect, vi, beforeEach } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus, { ElMessageBox } from 'element-plus'

const {
  listMemoriesMock,
  createMemoryMock,
  approveMemoryMock,
  restoreMemoryMock,
  updateMemoryMock,
  deleteMemoryMock,
  distillSessionMock,
  batchMemoriesMock,
  checkStaleMemoriesMock,
  getVectorStatusMock,
  triggerVectorReindexMock,
  retryFailedVectorOutboxMock,
  resetVectorCollectionMock,
} = vi.hoisted(() => ({
  listMemoriesMock: vi.fn(),
  createMemoryMock: vi.fn(),
  approveMemoryMock: vi.fn(),
  restoreMemoryMock: vi.fn(),
  updateMemoryMock: vi.fn(),
  deleteMemoryMock: vi.fn(),
  distillSessionMock: vi.fn(),
  batchMemoriesMock: vi.fn(),
  checkStaleMemoriesMock: vi.fn(),
  getVectorStatusMock: vi.fn(),
  triggerVectorReindexMock: vi.fn(),
  retryFailedVectorOutboxMock: vi.fn(),
  resetVectorCollectionMock: vi.fn(),
}))

vi.mock('@/stores/auth', () => ({
  useAuthStore: () => ({
    isAdmin: true,
    user: { role: 'admin' },
  }),
}))

vi.mock('@/api/ai-memory', () => ({
  aiMemoryApi: {
    listMemories: (...args: unknown[]) => listMemoriesMock(...args),
    createMemory: (...args: unknown[]) => createMemoryMock(...args),
    approveMemory: (...args: unknown[]) => approveMemoryMock(...args),
    restoreMemory: (...args: unknown[]) => restoreMemoryMock(...args),
    updateMemory: (...args: unknown[]) => updateMemoryMock(...args),
    deleteMemory: (...args: unknown[]) => deleteMemoryMock(...args),
    distillSession: (...args: unknown[]) => distillSessionMock(...args),
    batchMemories: (...args: unknown[]) => batchMemoriesMock(...args),
    checkStaleMemories: (...args: unknown[]) => checkStaleMemoriesMock(...args),
    getVectorStatus: (...args: unknown[]) => getVectorStatusMock(...args),
    triggerVectorReindex: (...args: unknown[]) => triggerVectorReindexMock(...args),
    retryFailedVectorOutbox: (...args: unknown[]) => retryFailedVectorOutboxMock(...args),
    resetVectorCollection: (...args: unknown[]) => resetVectorCollectionMock(...args),
  },
}))

import MobileMemoryDrawer from '@/components/mobile/MobileMemoryDrawer.vue'

describe('MobileMemoryDrawer.vue', () => {
  beforeEach(() => {
    vi.clearAllMocks()
    getVectorStatusMock.mockResolvedValue({
      enabled: true,
      driver: 'qdrant',
      collection: 'minefolio_memories',
      healthy: true,
      health_error: '',
      embedding_configured: true,
      embedding_is_local: false,
      embedding_model: 'bge-m3',
      active_memories: 4,
      indexed_memories: 2,
      pending_outbox: 1,
      failed_outbox: 2,
      privacy_blocked: false,
      dimension_mismatch: true,
      collection_dim: 1536,
      expected_dim: 1024,
      stale_model_count: 2,
    })
    triggerVectorReindexMock.mockResolvedValue({ queued: 4 })
    retryFailedVectorOutboxMock.mockResolvedValue({ retried: 2 })
    resetVectorCollectionMock.mockResolvedValue({ reset: true, queued: 4 })
    checkStaleMemoriesMock.mockResolvedValue({
      checked_count: 3,
      stale_count: 1,
      stale_memories: [
        {
          id: 41,
          title: '招行卡规则',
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
    restoreMemoryMock.mockResolvedValue({ id: 52, status: 'active' })
  })

  it('renders vector recovery controls, stale check actions, and archived restore', async () => {
    listMemoriesMock
      .mockResolvedValueOnce({
        total: 1,
        counts: { active: 2, candidate: 1, archived: 1 },
        memories: [
          {
            id: 41,
            user_id: 1,
            ledger_id: 1,
            kind: 'rule',
            memory_key: 'cmb_rule',
            title: '招行卡规则',
            content: '每月定投使用招行卡',
            source: 'user',
            status: 'active',
            pinned: 0,
            enabled: 1,
            locked: 0,
            stale_reason: '关联账户已归档',
            created_at: '2026-01-01',
            updated_at: '2026-01-01',
          },
        ],
      })
      .mockResolvedValue({
        total: 1,
        counts: { active: 1, candidate: 1, archived: 2 },
        memories: [
          {
            id: 52,
            user_id: 1,
            ledger_id: 1,
            kind: 'fact',
            memory_key: 'old_fact',
            title: '已归档事实',
            content: '旧贷款已结清',
            source: 'ai',
            status: 'archived',
            pinned: 0,
            enabled: 1,
            locked: 0,
            created_at: '2025-10-01',
            updated_at: '2025-10-01',
          },
        ],
      })

    const wrapper = mount(MobileMemoryDrawer, {
      props: { modelValue: false, sessionId: 7 },
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })

    await wrapper.setProps({ modelValue: true })
    await flushPromises()

    expect(wrapper.text()).toContain('模型变更待重算 2 条')
    expect(wrapper.text()).toContain('失败 2 条')
    expect(wrapper.text()).toContain('维度不匹配')
    expect(wrapper.text()).toContain('已归档 (1)')

    const retryBtn = wrapper.findAll('button').find((b) => b.text().includes('重试失败队列'))!
    await retryBtn.trigger('click')
    await flushPromises()
    expect(retryFailedVectorOutboxMock).toHaveBeenCalledTimes(1)

    const confirmSpy = vi
      .spyOn(ElMessageBox, 'confirm')
      .mockResolvedValue('confirm' as unknown as Awaited<ReturnType<typeof ElMessageBox.confirm>>)
    const resetBtn = wrapper.findAll('button').find((b) => b.text().includes('重建集合'))!
    await resetBtn.trigger('click')
    await flushPromises()
    expect(confirmSpy).toHaveBeenCalledTimes(1)
    expect(resetVectorCollectionMock).toHaveBeenCalledTimes(1)
    confirmSpy.mockRestore()

    const staleBtn = wrapper.findAll('button').find((b) => b.text().includes('健康检查'))!
    await staleBtn.trigger('click')
    await flushPromises()
    expect(wrapper.text()).toContain('失效关联 1 条')
    expect(wrapper.text()).toContain('冷事实 1 条')

    const archiveColdBtn = wrapper
      .findAll('button')
      .find((b) => b.text().includes('一键归档冷事实'))!
    await archiveColdBtn.trigger('click')
    await flushPromises()
    expect(batchMemoriesMock).toHaveBeenCalledWith([41], 'archive')

    const archivedRadio = wrapper
      .findAll('input[type="radio"]')
      .find((i) => (i.element as HTMLInputElement).value === 'archived')!
    await archivedRadio.setValue()
    await flushPromises()

    const restoreBtn = wrapper.findAll('button').find((b) => b.text().includes('恢复'))!
    await restoreBtn.trigger('click')
    await flushPromises()
    expect(restoreMemoryMock).toHaveBeenCalledWith(52)

    wrapper.unmount()
  })

  async function openDrawer() {
    listMemoriesMock.mockResolvedValue({
      total: 0,
      counts: { active: 0, candidate: 0, archived: 0 },
      memories: [],
    })
    const wrapper = mount(MobileMemoryDrawer, {
      props: { modelValue: false, sessionId: 7 },
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await wrapper.setProps({ modelValue: true })
    await flushPromises()
    return wrapper
  }

  function archiveButton(wrapper: ReturnType<typeof mount>) {
    return wrapper.findAll('button').find((b) => b.text().includes('一键归档冷事实'))
  }

  it('does not offer cold-fact archive before a health check', async () => {
    const wrapper = await openDrawer()
    expect(archiveButton(wrapper)).toBeUndefined()
    expect(batchMemoriesMock).not.toHaveBeenCalled()
    wrapper.unmount()
  })

  it('does not archive when the health check reports no cold-fact ids', async () => {
    checkStaleMemoriesMock.mockResolvedValueOnce({
      checked_count: 2,
      stale_count: 0,
      stale_memories: [],
      cold_count: 0,
      cold_memory_ids: [],
      cold_memories: [],
    })
    const wrapper = await openDrawer()
    await wrapper
      .findAll('button')
      .find((b) => b.text().includes('健康检查'))!
      .trigger('click')
    await flushPromises()
    expect(archiveButton(wrapper)).toBeUndefined()
    expect(batchMemoriesMock).not.toHaveBeenCalled()
    wrapper.unmount()
  })

  it('ignores repeated archive clicks while an archive is in flight', async () => {
    let resolveBatch!: (value: unknown) => void
    batchMemoriesMock.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          resolveBatch = resolve
        }),
    )
    const wrapper = await openDrawer()
    await wrapper
      .findAll('button')
      .find((b) => b.text().includes('健康检查'))!
      .trigger('click')
    await flushPromises()
    const button = archiveButton(wrapper)!
    await button.trigger('click')
    await button.trigger('click')
    expect(batchMemoriesMock).toHaveBeenCalledTimes(1)
    expect(batchMemoriesMock).toHaveBeenCalledWith([41], 'archive')
    resolveBatch({ action: 'archive', succeeded: 1, failed: 0, failed_ids: [] })
    await flushPromises()
    wrapper.unmount()
  })
})
