import { describe, it, expect, vi, beforeEach } from 'vitest'

const { getMock, postMock, putMock, deleteMock } = vi.hoisted(() => ({
  getMock: vi.fn(),
  postMock: vi.fn(),
  putMock: vi.fn(),
  deleteMock: vi.fn(),
}))

vi.mock('@/utils/http', () => ({
  default: {
    get: (...args: unknown[]) => getMock(...args),
    post: (...args: unknown[]) => postMock(...args),
    put: (...args: unknown[]) => putMock(...args),
    delete: (...args: unknown[]) => deleteMock(...args),
  },
}))

vi.mock('@/api/tasks', () => ({
  resolveMaybeAsync: async (v: unknown) => v,
}))

import { aiMemoryApi } from '@/api/ai-memory'
import { marketApi } from '@/api/market'
import { reportsApi } from '@/api/reports'
import {
  listMcpServers,
  getMcpServer,
  createMcpServer,
  updateMcpServer,
  deleteMcpServer,
  getMcpServerTools,
  testMcpServer,
  refreshMcpServer,
  uploadMcpScript,
  listMcpScripts,
  deleteMcpScript,
} from '@/api/ai-mcp'
import {
  listSkills,
  getSkill,
  createSkill,
  updateSkill,
  deleteSkill,
  toggleSkill,
  testSkill,
  importSkillMarkdown,
  exportSkillMarkdown,
  resetDefaultSkills,
} from '@/api/skills'
import {
  parseNotificationIsRead,
  normalizeNotificationItem,
  listNotifications,
  getUnreadCount,
  markNotificationRead,
  markAllNotificationsRead,
  deleteNotification,
  clearReadNotifications,
} from '@/api/notifications'

beforeEach(() => {
  vi.clearAllMocks()
  getMock.mockResolvedValue({})
  postMock.mockResolvedValue({})
  putMock.mockResolvedValue({})
  deleteMock.mockResolvedValue({})
})

describe('aiMemoryApi', () => {
  it('invokes memory CRUD, batch, vector, and budget endpoints', async () => {
    await aiMemoryApi.listMemories({
      ledger_id: 2,
      kind: 'rule',
      source: 'user',
      status: 'active',
      include_disabled: true,
      include_expired: false,
    })
    await aiMemoryApi.listMemories()
    await aiMemoryApi.createMemory({ kind: 'fact', content: 'test' })
    await aiMemoryApi.updateMemory(1, { enabled: false })
    await aiMemoryApi.deleteMemory(1)
    await aiMemoryApi.approveMemory(2)
    await aiMemoryApi.restoreMemory(3)
    await aiMemoryApi.batchMemories([1, 2], 'archive')
    await aiMemoryApi.exportMemoriesJson()
    await aiMemoryApi.exportMemoriesMarkdown()
    await aiMemoryApi.importMemories([{ content: 'a' }])
    await aiMemoryApi.distillSession(9)
    await aiMemoryApi.checkStaleMemories()
    await aiMemoryApi.consolidateMemories(true)
    await aiMemoryApi.getVectorStatus()
    await aiMemoryApi.triggerVectorReindex()
    await aiMemoryApi.retryFailedVectorOutbox()
    await aiMemoryApi.resetVectorCollection()
    await aiMemoryApi.testVectorConnection({ enabled: true })
    await aiMemoryApi.testVectorConnection()
    await aiMemoryApi.listBudgets(3)
    await aiMemoryApi.listBudgets()
    await aiMemoryApi.upsertBudget({ category_id: 1, monthly_limit: 500 })
    await aiMemoryApi.deleteBudget(4)

    expect(getMock).toHaveBeenCalledWith('/ai/memories', {
      params: {
        ledger_id: 2,
        kind: 'rule',
        source: 'user',
        status: 'active',
        include_disabled: 1,
        include_expired: 0,
      },
    })
    expect(getMock).toHaveBeenCalledWith('/budgets', {
      params: { ledger_id: 3 },
      headers: { 'X-Ledger-Id': '3' },
    })
    expect(postMock).toHaveBeenCalledWith('/ai/memories/vector/reset-collection', {})
    expect(putMock).toHaveBeenCalledWith('/budgets', { category_id: 1, monthly_limit: 500 })
    expect(deleteMock).toHaveBeenCalledWith('/budgets/4')
  })
})

describe('marketApi & reportsApi', () => {
  it('invokes all marketApi endpoints', async () => {
    await marketApi.search('AAPL')
    await marketApi.getQuote('AAPL', 'yahoo')
    await marketApi.syncAll()
    await marketApi.syncSingle(10)
    await marketApi.getHistory(10, 30)
    await marketApi.getSettings()
    await marketApi.updateSettings({ auto_sync_interval_minutes: 30 } as any)
    await marketApi.testProxy({ market_proxy: 'http://127.0.0.1:7890' })
    await marketApi.getExchangeRates()
    await marketApi.syncExchangeRates()
    await marketApi.updateExchangeRate('USD', 7.2)
    await marketApi.getMultiCurrencySummary('CNY')
    await marketApi.getFxHistory('USD', 7)
    await marketApi.getIndices('us')
    await marketApi.priceHistory(10, 180)
    await marketApi.backfillHistoryAll()
    await marketApi.backfillHistorySingle(10)
    await marketApi.correctHistorySingle(10)

    expect(getMock).toHaveBeenCalledWith('/market/search', { params: { keyword: 'AAPL' } })
    expect(postMock).toHaveBeenCalledWith('/market/exchange-rates', { currency: 'USD', rate: 7.2 })
    expect(postMock).toHaveBeenCalledWith('/market/history/10/correct', {})
  })

  it('invokes all reportsApi endpoints', async () => {
    await reportsApi.expenseMonthly(2026, 12)
    await reportsApi.expenseTrend(6)
    await reportsApi.expenseYearly(2026)
    await reportsApi.expenseCategory(2026, 12)
    await reportsApi.expenseTag(2026, 12)
    await reportsApi.assetTrend('30d')
    await reportsApi.assetBreakdown()
    await reportsApi.transactionPerformance()
    await reportsApi.assetSummary()
    await reportsApi.holdings()
    await reportsApi.fxPnl('USD')
    await reportsApi.positionOverview()
    await reportsApi.holdingsDailyPnl({ days: 30 })
    await reportsApi.portfolioAnalytics({ period: '90d' })
    await reportsApi.portfolioRebalance({ dimension: 'currency' })
    await reportsApi.saveTargetAllocations({ dimension: 'currency', items: [] })

    expect(getMock).toHaveBeenCalledWith('/reports/holdings')
    expect(putMock).toHaveBeenCalledWith('/reports/portfolio/target-allocations', {
      dimension: 'currency',
      items: [],
    })
  })
})

describe('ai-mcp & skills & notifications', () => {
  it('handles array and paginated responses in listMcpServers and script upload', async () => {
    getMock.mockResolvedValueOnce([{ id: 1 }])
    const arrRes = await listMcpServers({ page: 1, page_size: 10 })
    expect(arrRes.total).toBe(1)

    getMock.mockResolvedValueOnce({ list: [{ id: 2 }], total: 5, page: 2, page_size: 10 })
    const pageRes = await listMcpServers(
      { page: 2, page_size: 10 },
      { signal: new AbortController().signal },
    )
    expect(pageRes.total).toBe(5)

    getMock.mockResolvedValueOnce(null)
    expect(await getMcpServer(1)).toBeNull()
    await createMcpServer({ name: 'm1' } as any)
    await updateMcpServer(1, { name: 'm2' } as any)
    await deleteMcpServer(1)
    getMock.mockResolvedValueOnce([{ name: 'tool1' }])
    expect(await getMcpServerTools(1)).toHaveLength(1)
    postMock.mockResolvedValueOnce({ status: 'ok', tools: [{}] })
    expect((await testMcpServer(1)).tool_count).toBe(1)
    postMock.mockResolvedValueOnce({ tool_count: 3 })
    expect((await refreshMcpServer(1)).tool_count).toBe(3)

    const file = new File(['console.log(1)'], 'test.mjs', { type: 'text/javascript' })
    postMock.mockResolvedValueOnce(null)
    const up = await uploadMcpScript(file)
    expect(up.filename).toBe('test.mjs')
    getMock.mockResolvedValueOnce([])
    expect(await listMcpScripts()).toEqual([])
    await deleteMcpScript('a b.mjs')
    expect(deleteMock).toHaveBeenCalledWith('/ai/mcp/scripts/a%20b.mjs')
  })

  it('invokes all skills helpers', async () => {
    getMock.mockResolvedValueOnce([{ id: 1 }])
    expect((await listSkills()).list).toHaveLength(1)
    getMock.mockResolvedValueOnce({ list: [], total: 0, page: 1, page_size: 20 })
    expect(
      (await listSkills({ category: 'finance' }, { signal: new AbortController().signal })).total,
    ).toBe(0)
    await getSkill(1)
    await createSkill({ name: 's1' } as any)
    await updateSkill(1, { name: 's2' } as any)
    await deleteSkill(1)
    await toggleSkill(1, true)
    await testSkill(1, 'arg')
    await importSkillMarkdown('# Skill')
    await exportSkillMarkdown(1)
    await resetDefaultSkills()
    expect(postMock).toHaveBeenCalledWith('/ai/skills/reset-defaults')
  })

  it('parses and normalizes notifications and calls all endpoints', async () => {
    expect(parseNotificationIsRead(true)).toBe(1)
    expect(parseNotificationIsRead(false)).toBe(0)
    expect(parseNotificationIsRead(2)).toBe(1)
    expect(parseNotificationIsRead('true')).toBe(1)
    expect(parseNotificationIsRead('false')).toBe(0)
    expect(parseNotificationIsRead('5')).toBe(1)
    expect(parseNotificationIsRead(null)).toBe(0)

    const item = normalizeNotificationItem({ id: '9', is_read: '1', category: 'budget' })
    expect(item.id).toBe(9)
    expect(item.is_read).toBe(1)
    expect(item.category).toBe('budget')

    getMock.mockResolvedValueOnce({ list: [{ id: 1, is_read: 0 }], unread_count: 1 })
    const res = await listNotifications({ unreadOnly: true, category: 'system', ledgerId: 2 })
    expect(res.list).toHaveLength(1)
    getMock.mockResolvedValueOnce({ unread_count: 4 })
    expect((await getUnreadCount(2)).unread_count).toBe(4)
    await markNotificationRead(1)
    await markAllNotificationsRead({ category: 'system', ledgerId: 2 })
    await deleteNotification(1)
    await clearReadNotifications({ category: 'system', ledgerId: 2 })
    expect(deleteMock).toHaveBeenCalledWith('/notifications/read', {
      params: { category: 'system', ledger_id: 2 },
    })
  })
})
