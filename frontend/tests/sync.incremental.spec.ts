import { describe, it, expect, beforeEach, vi } from 'vitest'
import { initLocalDb, query, rowsFrom, run, resetLocalDb } from '@/db/local'
import { SyncEngine } from '@/sync/SyncEngine'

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
  assetsApi: { create: vi.fn(), update: vi.fn(), delete: vi.fn(), list: vi.fn() },
}))
vi.mock('@/api/accounts', () => ({
  accountsApi: { create: vi.fn(), update: vi.fn(), delete: vi.fn(), list: vi.fn() },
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

function mockAllListsEmpty() {
  ;(accountsApi.list as any).mockResolvedValue({ list: [], total: 0 })
  ;(categoriesApi.list as any).mockResolvedValue({ list: [], total: 0 })
  ;(tagsApi.list as any).mockResolvedValue({ list: [], total: 0 })
  ;(assetsApi.list as any).mockResolvedValue({ list: [], total: 0 })
  ;(transactionsApi.list as any).mockResolvedValue({ list: [], total: 0 })
  ;(dailyExpensesApi.list as any).mockResolvedValue({ list: [], total: 0 })
}

beforeEach(async () => {
  vi.resetAllMocks()
  localStorage.clear()
  resetLocalDb()
  const engine = SyncEngine.getInstance()
  engine.setAuthFailHandler(null)
  engine.reset()
  await initLocalDb()
  engine.init()
})

describe('SyncEngine incremental pull, tombstones & If-Match', () => {
  it('runs full pull on initial sync without updated_since or listTombstones and persists ledger cursor', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '7')
    mockAllListsEmpty()

    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    expect(syncApi.listTombstones).not.toHaveBeenCalled()
    expect(accountsApi.list).toHaveBeenCalledWith(
      { page: 1, page_size: 500, include_archived: 1 },
      { headers: { 'X-Ledger-Id': '7' } },
    )
    expect(dailyExpensesApi.list).toHaveBeenCalledWith(
      { page: 1, page_size: 500 },
      { headers: { 'X-Ledger-Id': '7' } },
    )
    expect(engine.getState().lastSyncAt).toBeTruthy()
    const ledgerMeta = rowsFrom(
      query("SELECT value FROM sync_meta WHERE key = 'last_sync_ledger_id'"),
    )[0]
    expect(ledgerMeta?.value).toBe('7')
  })

  it('uses updated_since, preserves untouched rows, applies tombstones while skipping pending queue items, and advances cursor to server_time', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '3')
    mockAllListsEmpty()
    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    // 预置本地数据：1 保留不变、2 被墓碑删除、3 有本地未推送变更、10 支出被墓碑删除含关联 expense_tags
    run(
      "INSERT INTO accounts (id, ledger_id, name, currency, updated_at, __deleted) VALUES (1, 3, '保留账户', 'CNY', '2026-12-01 00:00:00', 0)",
    )
    run(
      "INSERT INTO accounts (id, ledger_id, name, currency, updated_at, __deleted) VALUES (2, 3, '待删账户', 'CNY', '2026-12-01 00:00:00', 0)",
    )
    run(
      "INSERT INTO accounts (id, ledger_id, name, currency, updated_at, __deleted) VALUES (3, 3, '离线编辑中', 'CNY', '2026-12-01 00:00:00', 0)",
    )
    run(
      "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, synced, conflict, ledger_id) VALUES ('accounts', 3, 'update', '{}', '2026-12-07T00:00:00Z', 0, 1, 3)",
    )
    run(
      "INSERT INTO daily_expenses (id, ledger_id, category_id, asset_id, expense_type, amount, currency, expense_date, updated_at, __deleted) VALUES (10, 3, 1, 1, 'expense', 50, 'CNY', '2026-12-01', '2026-12-01 00:00:00', 0)",
    )
    run('INSERT INTO expense_tags (expense_id, tag_id, __deleted) VALUES (10, 99, 0)')

    const prevSince = engine.getState().lastSyncAt!
    vi.clearAllMocks()
    mockAllListsEmpty()
    ;(accountsApi.list as any).mockResolvedValue({
      list: [
        {
          id: 4,
          ledger_id: 3,
          name: '增量新增',
          currency: 'USD',
          updated_at: '2026-12-07 05:00:00',
        },
      ],
      total: 1,
    })
    ;(syncApi.listTombstones as any).mockResolvedValue({
      server_time: '2026-12-07 06:15:00',
      tombstones: [
        { table_name: 'accounts', record_id: 2, deleted_at: '2026-12-07 06:00:00' },
        { table_name: 'accounts', record_id: 3, deleted_at: '2026-12-07 06:00:00' },
        { table_name: 'daily_expenses', record_id: 10, deleted_at: '2026-12-07 06:00:00' },
      ],
    })

    await engine.syncNow()

    expect(syncApi.listTombstones).toHaveBeenCalledWith(
      { since: prevSince },
      { headers: { 'X-Ledger-Id': '3' } },
    )
    for (const api of [
      accountsApi,
      categoriesApi,
      tagsApi,
      assetsApi,
      transactionsApi,
      dailyExpensesApi,
    ]) {
      expect(api.list).toHaveBeenCalledWith(expect.objectContaining({ updated_since: prevSince }), {
        headers: { 'X-Ledger-Id': '3' },
      })
    }

    const remainingAccounts = rowsFrom(query('SELECT id, name FROM accounts ORDER BY id ASC'))
    expect(remainingAccounts.map((r) => Number(r.id))).toEqual([1, 3, 4])
    expect(rowsFrom(query('SELECT id FROM daily_expenses WHERE id = 10'))).toHaveLength(0)
    expect(rowsFrom(query('SELECT tag_id FROM expense_tags WHERE expense_id = 10'))).toHaveLength(0)
    expect(engine.getState().lastSyncAt).toBe('2026-12-07 06:15:00')
  })

  it('falls back to full pull when active ledger changes and reconciles deletions for new ledger', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '1')
    mockAllListsEmpty()
    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    // 切到账本 2，本地残留一条账本 2 已删旧数据
    localStorage.setItem('minefolio_active_ledger_id', '2')
    run(
      "INSERT INTO accounts (id, ledger_id, name, currency, __deleted) VALUES (88, 2, '已删账户', 'CNY', 0)",
    )
    vi.clearAllMocks()
    mockAllListsEmpty()

    await engine.syncNow()

    expect(syncApi.listTombstones).not.toHaveBeenCalled()
    expect(accountsApi.list).toHaveBeenCalledWith(
      { page: 1, page_size: 500, include_archived: 1 },
      { headers: { 'X-Ledger-Id': '2' } },
    )
    const callParams = (accountsApi.list as any).mock.calls[0][0]
    expect(callParams.updated_since).toBeUndefined()
    expect(rowsFrom(query('SELECT id FROM accounts WHERE id = 88'))).toHaveLength(0)
    const ledgerMeta = rowsFrom(
      query("SELECT value FROM sync_meta WHERE key = 'last_sync_ledger_id'"),
    )[0]
    expect(ledgerMeta?.value).toBe('2')
  })

  it('falls back to full pull on non-auth tombstone error and rethrows/notifies on code 1001', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '5')
    mockAllListsEmpty()
    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    // 非 1001 错误降级全量
    vi.clearAllMocks()
    mockAllListsEmpty()
    ;(syncApi.listTombstones as any).mockRejectedValue(new Error('network timeout'))
    const ok = await engine.pullRemote()
    expect(ok).toBe(true)
    expect((accountsApi.list as any).mock.calls[0][0].updated_since).toBeUndefined()

    // 1001 鉴权失败直接抛出并触发 authFailHandler
    const onAuthFail = vi.fn()
    engine.setAuthFailHandler(onAuthFail)
    ;(syncApi.listTombstones as any).mockRejectedValue({ response: { data: { code: 1001 } } })
    await expect(engine.pullRemote()).rejects.toBeTruthy()
    await engine.syncNow()
    expect(onAuthFail).toHaveBeenCalledTimes(1)
  })

  it('captures base_version on update/delete enqueue and sends If-Match header on pushLocal', async () => {
    run(
      "INSERT INTO accounts (id, ledger_id, name, currency, updated_at, __deleted) VALUES (15, 2, '原账户', 'CNY', '2026-12-07 01:02:03', 0)",
    )
    run(
      "INSERT INTO tags (id, name, created_at, __deleted) VALUES (21, '旧标签', '2026-12-06 10:00:00', 0)",
    )
    const engine = SyncEngine.getInstance()
    engine.enqueue('accounts', 15, 'update', { name: '新账户' }, 2)
    engine.enqueue('tags', 21, 'delete', {}, 2)

    expect(engine.getState().queue.map((q) => q.base_version)).toEqual([
      '2026-12-07 01:02:03',
      '2026-12-06 10:00:00',
    ])
    ;(accountsApi.update as any).mockResolvedValue(undefined)
    ;(tagsApi.delete as any).mockResolvedValue(undefined)
    await engine.pushLocal()

    expect(accountsApi.update).toHaveBeenCalledWith(
      15,
      { name: '新账户', ledger_id: 2 },
      { headers: { 'X-Ledger-Id': '2', 'If-Match': '2026-12-07 01:02:03' } },
    )
    expect(tagsApi.delete).toHaveBeenCalledWith(21, {
      headers: { 'X-Ledger-Id': '2', 'If-Match': '2026-12-06 10:00:00' },
    })
  })

  it('extracts data.remote_payload on 1004 conflict and clears base_version on retry or restores remote on discard', async () => {
    run(
      "INSERT INTO accounts (id, ledger_id, name, currency, updated_at, __deleted) VALUES (31, 4, '本地旧值', 'CNY', '2026-12-07 02:00:00', 0)",
    )
    const engine = SyncEngine.getInstance()
    engine.enqueue('accounts', 31, 'update', { name: '本地修改' }, 4)
    const queueId = engine.getState().queue[0]!.id

    const remoteRecord = {
      id: 31,
      ledger_id: 4,
      name: '远端最新',
      currency: 'CNY',
      updated_at: '2026-12-07 03:00:00',
    }
    ;(accountsApi.update as any).mockRejectedValueOnce({
      response: {
        status: 200,
        data: {
          code: 1004,
          data: { remote_payload: remoteRecord, server_updated_at: '2026-12-07 03:00:00' },
        },
      },
    })

    await engine.pushLocal()
    const conflicts = engine.getConflicts()
    expect(conflicts).toHaveLength(1)
    expect(conflicts[0]!.remote_payload).toEqual(remoteRecord)

    // retry 应清空 base_version 并重推，不再携带过期 If-Match
    ;(accountsApi.update as any).mockResolvedValueOnce(undefined)
    mockAllListsEmpty()
    ;(syncApi.listTombstones as any).mockResolvedValue({
      server_time: '2026-12-07 04:00:00',
      tombstones: [],
    })
    await engine.resolveConflict(queueId, 'retry')
    expect(accountsApi.update).toHaveBeenLastCalledWith(
      31,
      { name: '本地修改', ledger_id: 4 },
      { headers: { 'X-Ledger-Id': '4' } },
    )

    // 再造一次 1004 冲突并验证 discard 使用 remote_payload 覆盖本地
    run(
      "INSERT OR REPLACE INTO accounts (id, ledger_id, name, currency, updated_at, __deleted) VALUES (32, 4, '待丢弃本地', 'CNY', '2026-12-07 02:00:00', 0)",
    )
    engine.enqueue('accounts', 32, 'update', { name: '本地冲突版' }, 4)
    const q2 = engine.getState().queue[0]!.id
    const remote32 = {
      id: 32,
      ledger_id: 4,
      name: '服务端覆盖版',
      currency: 'CNY',
      updated_at: '2026-12-07 05:00:00',
    }
    ;(accountsApi.update as any).mockRejectedValueOnce({
      response: { data: { code: 1004, data: { remote_payload: remote32 } } },
    })
    await engine.pushLocal()
    await engine.resolveConflict(q2, 'discard')

    const row32 = rowsFrom(query('SELECT name, updated_at FROM accounts WHERE id = 32'))[0]
    expect(row32?.name).toBe('服务端覆盖版')
    expect(row32?.updated_at).toBe('2026-12-07 05:00:00')
  })

  it('clears base_version when remapping temp create ID to server ID before queued update', async () => {
    const engine = SyncEngine.getInstance()
    engine.enqueue('accounts', -101, 'create', { name: '新建账户', currency: 'CNY' }, 1)
    // 人工模拟客户端本地行曾带临时 updated_at 后入队 update
    run("UPDATE accounts SET updated_at = '2026-12-07T00:00:00.000Z' WHERE id = -101")
    engine.enqueue('accounts', -101, 'update', { name: '新建并改名' }, 1)

    ;(accountsApi.create as any).mockResolvedValue({ id: 501 })
    ;(accountsApi.update as any).mockResolvedValue(undefined)

    await engine.pushLocal()

    expect(accountsApi.update).toHaveBeenCalledWith(
      501,
      { name: '新建并改名', ledger_id: 1 },
      { headers: { 'X-Ledger-Id': '1' } },
    )
  })

  it('falls back to full pull and reconciles deletions when listTombstones reports truncated: true', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '6')
    mockAllListsEmpty()
    const engine = SyncEngine.getInstance()
    await engine.syncNow()

    run(
      "INSERT INTO accounts (id, ledger_id, name, currency, updated_at, __deleted) VALUES (77, 6, '超期已删账户', 'CNY', '2026-01-01 00:00:00', 0)",
    )
    vi.clearAllMocks()
    mockAllListsEmpty()
    ;(syncApi.listTombstones as any).mockResolvedValue({
      server_time: '2026-12-07 08:00:00',
      tombstones: [],
      truncated: true,
      retention_cutoff: '2026-09-08 08:00:00',
    })

    await engine.syncNow()

    expect(syncApi.listTombstones).toHaveBeenCalledTimes(1)
    expect((accountsApi.list as any).mock.calls[0][0].updated_since).toBeUndefined()
    expect(rowsFrom(query('SELECT id FROM accounts WHERE id = 77'))).toHaveLength(0)
    expect(engine.getState().lastSyncAt).toBe('2026-12-07 08:00:00')
  })
})
