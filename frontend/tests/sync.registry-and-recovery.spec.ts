import { describe, it, expect, beforeEach, vi } from 'vitest'
import { getDb, initLocalDb, query, resetLocalDb, rowsFrom, run } from '@/db/local'
import { SyncEngine, type SyncTableDef } from '@/sync/SyncEngine'
import {
  SYNC_META_LAST_SYNC_AT,
  SYNC_META_PENDING_DISCARD_REPAIRS,
  SYNC_META_TABLE_CURSORS,
} from '@/sync/types'

vi.mock('@/api/sync', () => ({
  syncApi: { listTombstones: vi.fn() },
}))
vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: { create: vi.fn(), update: vi.fn(), delete: vi.fn(), list: vi.fn() },
}))
vi.mock('@/api/transactions', () => ({
  transactionsApi: { create: vi.fn(), update: vi.fn(), delete: vi.fn(), list: vi.fn() },
}))
vi.mock('@/api/assets', () => ({
  assetsApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn(),
    detail: vi.fn(),
  },
}))
vi.mock('@/api/accounts', () => ({
  accountsApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn(),
    get: vi.fn(),
  },
}))
vi.mock('@/api/categories', () => ({
  categoriesApi: { create: vi.fn(), update: vi.fn(), delete: vi.fn(), list: vi.fn() },
}))
vi.mock('@/api/tags', () => ({
  tagsApi: { create: vi.fn(), update: vi.fn(), delete: vi.fn(), list: vi.fn() },
}))

import { syncApi } from '@/api/sync'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { transactionsApi } from '@/api/transactions'
import { assetsApi } from '@/api/assets'
import { accountsApi } from '@/api/accounts'
import { categoriesApi } from '@/api/categories'
import { tagsApi } from '@/api/tags'

const COMPLETE_EXPENSE = {
  category_id: 1,
  asset_id: 1,
  expense_type: 'expense',
  amount: 10,
  currency: 'CNY',
  expense_date: '2026-12-20',
}

function mockAllListsEmpty() {
  vi.mocked(accountsApi.list).mockResolvedValue({ list: [], total: 0 } as never)
  vi.mocked(categoriesApi.list).mockResolvedValue({ list: [], total: 0 } as never)
  vi.mocked(tagsApi.list).mockResolvedValue({ list: [], total: 0 } as never)
  vi.mocked(assetsApi.list).mockResolvedValue({ list: [], total: 0 } as never)
  vi.mocked(transactionsApi.list).mockResolvedValue({ list: [], total: 0 } as never)
  vi.mocked(dailyExpensesApi.list).mockResolvedValue({ list: [], total: 0 } as never)
}

function readMetaJson<T>(key: string): T | null {
  const raw = rowsFrom(query('SELECT value FROM sync_meta WHERE key = ?', [key]))[0]?.value
  if (typeof raw !== 'string') return null
  return JSON.parse(raw) as T
}

beforeEach(async () => {
  vi.resetAllMocks()
  localStorage.clear()
  resetLocalDb()
  const engine = SyncEngine.getInstance()
  engine.unregisterTable('custom_items')
  engine.registerDefaultTables()
  engine.setAuthFailHandler(null)
  engine.reset()
  await initLocalDb()
  engine.init()
})

describe('SyncEngine registry, per-table cursors, and targeted discard recovery', () => {
  it('uses O(1) single-record get/detail when discarding account/asset update conflicts without remote_payload', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '2')
    run(
      "INSERT INTO accounts (id, ledger_id, name, institution, currency, updated_at, __deleted) VALUES (41, 2, '本地改名', 'bank', 'CNY', '2026-12-20T10:00:00Z', 0)",
    )
    run(
      "INSERT INTO assets (id, ledger_id, category_id, name, currency, updated_at, __deleted) VALUES (51, 2, 1, '本地资产', 'CNY', '2026-12-20T10:00:00Z', 0)",
    )
    const engine = SyncEngine.getInstance()
    engine.enqueue('accounts', 41, 'update', { name: '本地改名' }, 2)
    engine.enqueue('assets', 51, 'update', { name: '本地资产' }, 2)
    const qAcct = engine.getState().queue[0]!.id
    const qAsset = engine.getState().queue[1]!.id
    run('UPDATE sync_queue SET conflict = 1, remote_payload = NULL WHERE id IN (?, ?)', [
      qAcct,
      qAsset,
    ])
    engine.init()

    vi.mocked(accountsApi.get).mockResolvedValueOnce({
      id: 41,
      ledger_id: 2,
      name: '远端账户',
      institution: 'bank',
      currency: 'CNY',
      updated_at: '2026-12-20T12:00:00Z',
    } as never)
    await engine.resolveConflict(qAcct, 'discard')

    expect(accountsApi.get).toHaveBeenCalledWith(41, { headers: { 'X-Ledger-Id': '2' } })
    expect(accountsApi.list).not.toHaveBeenCalled()
    expect(rowsFrom(query('SELECT name, updated_at FROM accounts WHERE id = 41'))[0]).toEqual({
      name: '远端账户',
      updated_at: '2026-12-20T12:00:00Z',
    })
    expect(readMetaJson(SYNC_META_PENDING_DISCARD_REPAIRS)).toEqual([])

    vi.mocked(assetsApi.detail).mockRejectedValueOnce({ response: { status: 404 } })
    await engine.resolveConflict(qAsset, 'discard')

    expect(assetsApi.detail).toHaveBeenCalledWith(51, { headers: { 'X-Ledger-Id': '2' } })
    expect(assetsApi.list).not.toHaveBeenCalled()
    expect(rowsFrom(query('SELECT id FROM assets WHERE id = 51'))).toHaveLength(0)
    expect(readMetaJson(SYNC_META_PENDING_DISCARD_REPAIRS)).toEqual([])
  })

  it('recovers daily_expenses discard incrementally on that table only and commits its cursor', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '3')
    mockAllListsEmpty()
    vi.mocked(dailyExpensesApi.list).mockResolvedValueOnce({
      list: [],
      total: 0,
      server_time: '2026-12-20 08:00:00',
    } as never)
    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    run(
      "INSERT INTO daily_expenses (id, ledger_id, category_id, asset_id, expense_type, amount, currency, expense_date, note, updated_at, __deleted) VALUES (601, 3, 1, 1, 'expense', 99, 'CNY', '2026-12-20', '本地', '2026-12-20 07:00:00', 0)",
    )
    engine.enqueue('daily_expenses', 601, 'update', { ...COMPLETE_EXPENSE, amount: 99 }, 3)
    const queueId = engine.getState().queue[0]!.id
    run('UPDATE sync_queue SET conflict = 1, remote_payload = NULL WHERE id = ?', [queueId])
    engine.init()

    vi.clearAllMocks()
    vi.mocked(syncApi.listTombstones).mockResolvedValue({
      server_time: '2026-12-20 09:30:00',
      tombstones: [],
    } as never)
    vi.mocked(dailyExpensesApi.list).mockResolvedValueOnce({
      list: [
        {
          id: 601,
          ledger_id: 3,
          ...COMPLETE_EXPENSE,
          amount: 42,
          note: '增量恢复',
          updated_at: '2026-12-20 09:00:00',
        },
      ],
      total: 1,
      server_time: '2026-12-20 09:30:00',
    } as never)

    await engine.resolveConflict(queueId, 'discard')

    expect(dailyExpensesApi.list).toHaveBeenCalledTimes(1)
    expect(dailyExpensesApi.list).toHaveBeenCalledWith(
      { page: 1, page_size: 500, updated_since: '2026-12-20 08:00:00' },
      { headers: { 'X-Ledger-Id': '3' } },
    )
    expect(accountsApi.list).not.toHaveBeenCalled()
    expect(categoriesApi.list).not.toHaveBeenCalled()
    expect(tagsApi.list).not.toHaveBeenCalled()
    expect(assetsApi.list).not.toHaveBeenCalled()
    expect(transactionsApi.list).not.toHaveBeenCalled()
    expect(rowsFrom(query('SELECT amount, note FROM daily_expenses WHERE id = 601'))[0]).toEqual({
      amount: 42,
      note: '增量恢复',
    })
    const cursors =
      readMetaJson<Record<string, { serverTime: string; ledgerId: number }>>(
        SYNC_META_TABLE_CURSORS,
      )
    expect(cursors?.daily_expenses).toEqual({ serverTime: '2026-12-20 09:30:00', ledgerId: 3 })
    expect(readMetaJson(SYNC_META_PENDING_DISCARD_REPAIRS)).toEqual([])
  })

  it('falls back to single-table full pull only for the discarded table when remote row predates cursor', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '4')
    mockAllListsEmpty()
    vi.mocked(dailyExpensesApi.list).mockResolvedValueOnce({
      list: [],
      total: 0,
      server_time: '2026-12-20 10:00:00',
    } as never)
    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    run(
      "INSERT INTO daily_expenses (id, ledger_id, category_id, asset_id, expense_type, amount, currency, expense_date, note, updated_at, __deleted) VALUES (602, 4, 1, 1, 'expense', 88, 'CNY', '2026-12-20', '本地', '2026-12-20 09:00:00', 0)",
    )
    engine.enqueue('daily_expenses', 602, 'update', { ...COMPLETE_EXPENSE, amount: 88 }, 4)
    const queueId = engine.getState().queue[0]!.id
    run('UPDATE sync_queue SET conflict = 1, remote_payload = NULL WHERE id = ?', [queueId])
    engine.init()

    vi.clearAllMocks()
    vi.mocked(syncApi.listTombstones).mockResolvedValue({
      server_time: '2026-12-20 11:00:00',
      tombstones: [],
    } as never)
    vi.mocked(dailyExpensesApi.list)
      .mockResolvedValueOnce({
        list: [],
        total: 0,
        server_time: '2026-12-20 11:00:00',
      } as never)
      .mockResolvedValueOnce({
        list: [
          {
            id: 602,
            ledger_id: 4,
            ...COMPLETE_EXPENSE,
            amount: 15,
            note: '旧远端值',
            updated_at: '2026-12-19 08:00:00',
          },
        ],
        total: 1,
        server_time: '2026-12-20 11:05:00',
      } as never)

    await engine.resolveConflict(queueId, 'discard')

    expect(dailyExpensesApi.list).toHaveBeenCalledTimes(2)
    expect(dailyExpensesApi.list).toHaveBeenNthCalledWith(
      1,
      { page: 1, page_size: 500, updated_since: '2026-12-20 10:00:00' },
      { headers: { 'X-Ledger-Id': '4' } },
    )
    expect(dailyExpensesApi.list).toHaveBeenNthCalledWith(
      2,
      { page: 1, page_size: 500 },
      { headers: { 'X-Ledger-Id': '4' } },
    )
    expect(accountsApi.list).not.toHaveBeenCalled()
    expect(categoriesApi.list).not.toHaveBeenCalled()
    expect(rowsFrom(query('SELECT amount, note FROM daily_expenses WHERE id = 602'))[0]).toEqual({
      amount: 15,
      note: '旧远端值',
    })
    const cursors =
      readMetaJson<Record<string, { serverTime: string; ledgerId: number }>>(
        SYNC_META_TABLE_CURSORS,
      )
    expect(cursors?.daily_expenses).toEqual({ serverTime: '2026-12-20 11:05:00', ledgerId: 4 })
  })

  it('persists offline discard repairs across init() and drains them on next syncNow()', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '5')
    mockAllListsEmpty()
    vi.mocked(accountsApi.list).mockResolvedValueOnce({
      list: [],
      total: 0,
      server_time: '2026-12-20 10:00:00',
    } as never)
    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    run(
      "INSERT INTO daily_expenses (id, ledger_id, category_id, asset_id, expense_type, amount, currency, expense_date, updated_at, __deleted) VALUES (701, 5, 1, 1, 'expense', 77, 'CNY', '2026-12-20', '2026-12-20 09:00:00', 0)",
    )
    run(
      "INSERT INTO daily_expenses (id, ledger_id, category_id, asset_id, expense_type, amount, currency, expense_date, updated_at, __deleted) VALUES (702, 5, 1, 1, 'expense', 88, 'CNY', '2026-12-20', '2026-12-20 09:00:00', 0)",
    )
    engine.enqueue('daily_expenses', 701, 'update', { ...COMPLETE_EXPENSE, amount: 77 }, 5)
    engine.enqueue('daily_expenses', 702, 'update', { ...COMPLETE_EXPENSE, amount: 88 }, 5)
    const q1 = engine.getState().queue[0]!.id
    const q2 = engine.getState().queue[1]!.id
    run('UPDATE sync_queue SET conflict = 1, remote_payload = NULL WHERE id IN (?, ?)', [q1, q2])
    engine.init()

    vi.clearAllMocks()
    vi.mocked(syncApi.listTombstones).mockRejectedValue(new Error('offline'))
    vi.mocked(dailyExpensesApi.list).mockRejectedValue(new Error('offline'))

    await engine.resolveConflict(q1, 'discard')
    await engine.resolveConflict(q2, 'discard')

    // 模拟重启应用后从 SQLite 恢复待修复队列
    engine.init()
    expect(readMetaJson(SYNC_META_PENDING_DISCARD_REPAIRS)).toEqual([
      { table: 'daily_expenses', recordId: 701, ledgerId: 5 },
      { table: 'daily_expenses', recordId: 702, ledgerId: 5 },
    ])

    // 恢复联网：701 在主增量拉取中被恢复（无需额外请求）；702 早于游标，仅单表全量拉取 daily_expenses
    vi.clearAllMocks()
    mockAllListsEmpty()
    vi.mocked(syncApi.listTombstones).mockResolvedValue({
      server_time: '2026-12-20 12:00:00',
      tombstones: [],
    } as never)
    vi.mocked(dailyExpensesApi.list)
      .mockResolvedValueOnce({
        list: [
          {
            id: 701,
            ledger_id: 5,
            ...COMPLETE_EXPENSE,
            amount: 21,
            updated_at: '2026-12-20 11:00:00',
          },
        ],
        total: 1,
        server_time: '2026-12-20 12:00:00',
      } as never)
      .mockResolvedValueOnce({
        list: [
          {
            id: 701,
            ledger_id: 5,
            ...COMPLETE_EXPENSE,
            amount: 21,
            updated_at: '2026-12-20 11:00:00',
          },
          {
            id: 702,
            ledger_id: 5,
            ...COMPLETE_EXPENSE,
            amount: 22,
            updated_at: '2026-12-19 08:00:00',
          },
        ],
        total: 2,
        server_time: '2026-12-20 12:01:00',
      } as never)

    await engine.syncNow()

    expect(accountsApi.list).toHaveBeenCalledTimes(1)
    expect(accountsApi.list).toHaveBeenCalledWith(
      expect.objectContaining({ updated_since: '2026-12-20 10:00:00' }),
      { headers: { 'X-Ledger-Id': '5' } },
    )
    expect(dailyExpensesApi.list).toHaveBeenCalledTimes(2)
    expect(
      rowsFrom(query('SELECT id, amount FROM daily_expenses WHERE id IN (701, 702) ORDER BY id')),
    ).toEqual([
      { id: 701, amount: 21 },
      { id: 702, amount: 22 },
    ])
    expect(readMetaJson(SYNC_META_PENDING_DISCARD_REPAIRS)).toEqual([])
  })

  it('preserves per-table cursors on partial pull failure so only the failed table pulls full next time', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '6')
    mockAllListsEmpty()
    vi.mocked(accountsApi.list).mockResolvedValueOnce({
      list: [],
      total: 0,
      server_time: '2026-12-20 10:00:00',
    } as never)
    vi.mocked(transactionsApi.list).mockRejectedValueOnce(new Error('503 temporary'))

    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    // 整体 last_sync_at 仍为空，但成功的 5 张表已写入各自游标
    expect(
      rowsFrom(query('SELECT value FROM sync_meta WHERE key = ?', [SYNC_META_LAST_SYNC_AT])),
    ).toHaveLength(0)
    const cursors =
      readMetaJson<Record<string, { serverTime: string; ledgerId: number }>>(
        SYNC_META_TABLE_CURSORS,
      )
    expect(Object.keys(cursors ?? {}).sort()).toEqual([
      'accounts',
      'assets',
      'categories',
      'daily_expenses',
      'tags',
    ])
    expect(cursors?.transactions).toBeUndefined()

    // 下一轮同步：5 张表走增量 updated_since，仅 transactions 全量拉取
    vi.clearAllMocks()
    mockAllListsEmpty()
    vi.mocked(syncApi.listTombstones).mockResolvedValue({
      server_time: '2026-12-20 11:00:00',
      tombstones: [],
    } as never)
    await engine.syncNow()

    for (const api of [accountsApi, categoriesApi, tagsApi, assetsApi, dailyExpensesApi]) {
      expect(api.list).toHaveBeenCalledWith(
        expect.objectContaining({ updated_since: '2026-12-20 10:00:00' }),
        { headers: { 'X-Ledger-Id': '6' } },
      )
    }
    const txParams = vi.mocked(transactionsApi.list).mock.calls[0]?.[0] as Record<string, unknown>
    expect(txParams.updated_since).toBeUndefined()
  })

  it('supports declarative custom table registration for remap, conflict cascade, pending parent guard, and pull', async () => {
    getDb().run(`
      CREATE TABLE IF NOT EXISTS custom_items (
        id INTEGER PRIMARY KEY,
        custom_parent_id INTEGER,
        name TEXT,
        updated_at TEXT,
        __deleted INTEGER DEFAULT 0
      );
      CREATE TABLE IF NOT EXISTS custom_item_links (
        owner_id INTEGER NOT NULL,
        target_id INTEGER NOT NULL,
        __deleted INTEGER DEFAULT 0,
        PRIMARY KEY (owner_id, target_id)
      );
    `)

    const customApi = {
      create: vi.fn(),
      update: vi.fn(),
      delete: vi.fn(),
      list: vi.fn().mockResolvedValue({ list: [], total: 0 }),
    }
    const customDef: SyncTableDef = {
      table: 'custom_items',
      api: customApi,
      ledgerScoped: false,
      references: [
        { kind: 'scalar', table: 'custom_items', column: 'custom_parent_id' },
        { kind: 'join', joinTable: 'custom_item_links', column: 'owner_id' },
        {
          kind: 'join',
          joinTable: 'custom_item_links',
          column: 'target_id',
          queueTable: 'custom_items',
          queueArrayKey: 'custom_links',
        },
      ],
      childJoins: [{ joinTable: 'custom_item_links', ownerColumn: 'owner_id' }],
    }

    const engine = SyncEngine.getInstance()
    engine.registerTable(customDef)

    // 1. 临时父项创建后自动 remap 子项标量外键、关联表和队列数组字段
    const parentTempId = -901
    const childTempId = -902
    run('INSERT INTO custom_item_links (owner_id, target_id, __deleted) VALUES (?, ?, 0)', [
      childTempId,
      parentTempId,
    ])
    engine.enqueue('custom_items', parentTempId, 'create', { name: 'Parent' })
    engine.enqueue('custom_items', childTempId, 'create', {
      name: 'Child',
      custom_parent_id: parentTempId,
      custom_links: [parentTempId, { id: parentTempId, label: 'ref' }],
    })
    // custom_items 不在内置 TABLE_COLUMNS 中，payload.custom_links 非 SQL 列，手动补齐本地镜像行以验证 SQL remap
    run(
      'INSERT OR REPLACE INTO custom_items (id, name, custom_parent_id, __deleted) VALUES (?, ?, ?, 0)',
      [childTempId, 'Child', parentTempId],
    )

    // 父项瞬时失败时，依赖它的子项必须被暂缓推送（不触发第 2 次 create）
    customApi.create.mockRejectedValueOnce({ response: { status: 500 } })
    await engine.pushLocal()
    expect(customApi.create).toHaveBeenCalledTimes(1)
    expect(engine.getState().queue).toHaveLength(2)

    customApi.create.mockResolvedValueOnce({ id: 1001 }).mockResolvedValueOnce({ id: 1002 })
    await engine.pushLocal()

    expect(customApi.create).toHaveBeenNthCalledWith(
      3,
      expect.objectContaining({
        custom_parent_id: 1001,
        custom_links: [1001, { id: 1001, label: 'ref' }],
      }),
      expect.any(Object),
    )
    expect(rowsFrom(query('SELECT custom_parent_id FROM custom_items WHERE id = 1002'))[0]).toEqual(
      { custom_parent_id: 1001 },
    )
    expect(
      rowsFrom(query('SELECT owner_id, target_id FROM custom_item_links WHERE __deleted = 0')),
    ).toEqual([{ owner_id: 1002, target_id: 1001 }])

    // 2. 父项 1002 失败时级联标记依赖子项为冲突，并连带清理父项 childJoins
    const badParentId = -903
    const depChildId = -904
    run('INSERT INTO custom_item_links (owner_id, target_id, __deleted) VALUES (?, ?, 0)', [
      badParentId,
      1001,
    ])
    engine.enqueue('custom_items', badParentId, 'create', { name: 'BadParent' })
    engine.enqueue('custom_items', depChildId, 'create', {
      name: 'DepChild',
      custom_parent_id: badParentId,
    })
    customApi.create.mockRejectedValueOnce({
      response: { data: { code: 1002, message: 'invalid' } },
    })

    await engine.pushLocal()

    expect(
      rowsFrom(query('SELECT * FROM custom_item_links WHERE owner_id = ?', [badParentId])),
    ).toHaveLength(0)
    expect(engine.getConflicts().map((c) => c.record_id)).toEqual([depChildId])

    // 3. 注册表参与 pullRemote
    customApi.list.mockResolvedValueOnce({
      list: [{ id: 1005, name: 'RemoteItem', updated_at: '2026-12-20 12:00:00' }],
      total: 1,
    })
    await engine.pullRemote()
    expect(rowsFrom(query('SELECT id, name FROM custom_items WHERE id = 1005'))[0]).toEqual({
      id: 1005,
      name: 'RemoteItem',
    })
  })
})
