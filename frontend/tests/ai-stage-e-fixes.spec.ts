import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import { nextTick } from 'vue'
import ElementPlus, { ElMessage, ElMessageBox } from 'element-plus'

const {
  getMcpServerToolsMock,
  refreshMcpServerMock,
  listLogsMock,
  listNewsReportsMock,
  listMemoriesMock,
  listBudgetsMock,
  deleteMemoryMock,
  deleteBudgetMock,
} = vi.hoisted(() => ({
  getMcpServerToolsMock: vi.fn(),
  refreshMcpServerMock: vi.fn(),
  listLogsMock: vi.fn(),
  listNewsReportsMock: vi.fn(),
  listMemoriesMock: vi.fn(),
  listBudgetsMock: vi.fn(),
  deleteMemoryMock: vi.fn(),
  deleteBudgetMock: vi.fn(),
}))

vi.mock('@/api/ai-mcp', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/ai-mcp')>()
  return {
    ...actual,
    getMcpServerTools: getMcpServerToolsMock,
    refreshMcpServer: refreshMcpServerMock,
  }
})

vi.mock('@/api/scheduler', () => ({
  schedulerApi: {
    listLogs: listLogsMock,
  },
}))

vi.mock('@/api/ai-news', () => ({
  listNewsReports: listNewsReportsMock,
  triggerNewsAnalysis: vi.fn(),
  getNewsReportByDate: vi.fn(),
  deleteNewsReport: vi.fn(),
}))

vi.mock('@/api/ai-memory', () => ({
  aiMemoryApi: {
    listMemories: listMemoriesMock,
    createMemory: vi.fn(),
    updateMemory: vi.fn(),
    deleteMemory: deleteMemoryMock,
    listBudgets: listBudgetsMock,
    upsertBudget: vi.fn(),
    deleteBudget: deleteBudgetMock,
  },
}))

import McpToolsDrawer from '@/components/mcp/McpToolsDrawer.vue'
import JobLogDrawer from '@/components/scheduler/JobLogDrawer.vue'
import NewsPulse from '@/views/NewsPulse.vue'
import AiMemoryManager from '@/components/settings/AiMemoryManager.vue'
import { useLedgerStore } from '@/stores/ledger'
import { useCategoryStore } from '@/stores/category'
import { useChatAttachments } from '@/composables/chat/useChatAttachments'
import type { McpServer } from '@/types'

describe('Stage E AI drawer abort/reqSeq, ledger sync, and chat attachment cleanup', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
  })

  it('McpToolsDrawer aborts superseded request and ignores stale response without error toast', async () => {
    const errSpy = vi.spyOn(ElMessage, 'error').mockImplementation(() => ({}) as any)
    let rejectFirst!: (err: unknown) => void
    const signals: AbortSignal[] = []

    getMcpServerToolsMock
      .mockImplementationOnce(
        (_id: number, opts?: { signal?: AbortSignal }) =>
          new Promise((_, reject) => {
            if (opts?.signal) signals.push(opts.signal)
            rejectFirst = reject
          }),
      )
      .mockImplementationOnce(async (_id: number, opts?: { signal?: AbortSignal }) => {
        if (opts?.signal) signals.push(opts.signal)
        return [{ tool_name: 'tool-server-2', description: 'fresh' }]
      })

    const wrapper = mount(McpToolsDrawer, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })

    const vm = wrapper.vm as unknown as { open: (srv: McpServer) => Promise<void> }
    const p1 = vm.open({ id: 1, name: 's1', transport: 'http', enabled: 1 } as McpServer)
    const p2 = vm.open({ id: 2, name: 's2', transport: 'http', enabled: 1 } as McpServer)

    expect(signals[0]?.aborted).toBe(true)
    expect(signals[1]?.aborted).toBe(false)

    rejectFirst(Object.assign(new Error('canceled'), { name: 'CanceledError' }))
    await Promise.allSettled([p1, p2])
    await flushPromises()

    expect(wrapper.text()).toContain('tool-server-2')
    expect(errSpy).not.toHaveBeenCalled()
    wrapper.unmount()
  })

  it('JobLogDrawer aborts prior log fetch on reopen and unmount', async () => {
    const signals: AbortSignal[] = []
    listLogsMock.mockImplementation(
      (_id: number, _page: number, _pageSize: number, opts?: { signal?: AbortSignal }) =>
        new Promise(() => {
          if (opts?.signal) signals.push(opts.signal)
        }),
    )

    const wrapper = mount(JobLogDrawer, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })

    const vm = wrapper.vm as unknown as {
      open: (job?: { id: number; name: string }) => void
    }
    vm.open({ id: 10, name: 'job-a' })
    vm.open({ id: 20, name: 'job-b' })

    expect(signals).toHaveLength(2)
    expect(signals[0]?.aborted).toBe(true)
    expect(signals[1]?.aborted).toBe(false)

    wrapper.unmount()
    expect(signals[1]?.aborted).toBe(true)
  })

  it('NewsPulse reloads reports when ledgerStore.currentLedgerId changes', async () => {
    listNewsReportsMock.mockResolvedValue({
      list: [],
      total: 0,
      page: 1,
      page_size: 10,
      has_more: false,
    })

    const ledgerStore = useLedgerStore()
    ledgerStore.currentLedgerId = 1

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()
    expect(listNewsReportsMock).toHaveBeenCalledTimes(1)

    ledgerStore.currentLedgerId = 2
    await nextTick()
    await flushPromises()

    expect(listNewsReportsMock).toHaveBeenCalledTimes(2)
    wrapper.unmount()
  })

  it('AiMemoryManager reloads on ledger switch and surfaces delete API errors', async () => {
    const categoryStore = useCategoryStore()
    categoryStore.loaded = true
    vi.spyOn(categoryStore, 'loadCategories').mockResolvedValue(undefined)

    const ledgerStore = useLedgerStore()
    ledgerStore.currentLedgerId = 1

    listMemoriesMock.mockResolvedValue({
      memories: [
        {
          id: 9,
          user_id: 1,
          ledger_id: 1,
          kind: 'fact',
          title: '房贷备注',
          content: '利率 3.6%',
          pinned: false,
          enabled: true,
        },
      ],
    })
    listBudgetsMock.mockResolvedValue({ budgets: [] })
    deleteMemoryMock.mockRejectedValueOnce(new Error('server error'))

    vi.spyOn(ElMessageBox, 'confirm').mockResolvedValue('confirm' as any)
    const errSpy = vi.spyOn(ElMessage, 'error').mockImplementation(() => ({}) as any)

    const wrapper = mount(AiMemoryManager, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()
    expect(listMemoriesMock).toHaveBeenCalledTimes(1)
    expect(listBudgetsMock).toHaveBeenCalledTimes(1)

    ledgerStore.currentLedgerId = 2
    await nextTick()
    await flushPromises()
    expect(listMemoriesMock).toHaveBeenCalledTimes(2)
    expect(listBudgetsMock).toHaveBeenCalledTimes(2)

    const deleteBtn = wrapper.findAll('button').find((b) => b.text().includes('删除'))
    if (deleteBtn) {
      await deleteBtn.trigger('click')
      await flushPromises()
      expect(deleteMemoryMock).toHaveBeenCalledWith(9)
      expect(errSpy).toHaveBeenCalledWith('删除记忆失败')
    }
    wrapper.unmount()
  })

  it('useChatAttachments aborts in-flight receipt scan when attachment is removed', async () => {
    let capturedSignal: AbortSignal | undefined
    const scanMock = vi.fn().mockImplementation(
      (_payload: { image: string }, opts?: { signal?: AbortSignal }) =>
        new Promise((_, reject) => {
          capturedSignal = opts?.signal
          opts?.signal?.addEventListener('abort', () => {
            reject(Object.assign(new Error('aborted'), { name: 'AbortError' }))
          })
        }),
    )

    const attachments = useChatAttachments({
      scanReceipt: scanMock,
    })

    const scanPromise = attachments.scanReceiptAttachment(
      {
        file: new File(['x'], 'receipt.png', { type: 'image/png' }),
        dataUrl: 'data:image/png;base64,abc',
        name: 'receipt.png',
        sizeText: '1 B',
      },
      '原始文本',
    )

    expect(attachments.isScanningReceipt.value).toBe(true)
    expect(capturedSignal?.aborted).toBe(false)

    attachments.removeAttachment()
    expect(capturedSignal?.aborted).toBe(true)
    expect(attachments.isScanningReceipt.value).toBe(false)

    const resolved = await scanPromise
    expect(resolved).toBe('原始文本')
  })
})
