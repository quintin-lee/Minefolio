import { describe, it, expect, beforeEach, vi } from 'vitest'
import { initLocalDb, query, run, rowsFrom, resetLocalDb } from '@/db/local'
import { SyncEngine } from '@/sync/SyncEngine'

vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue({ list: [] }),
  },
}))
vi.mock('@/api/transactions', () => ({
  transactionsApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue({ list: [] }),
  },
}))
vi.mock('@/api/assets', () => ({
  assetsApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue({ list: [] }),
  },
}))
vi.mock('@/api/accounts', () => ({
  accountsApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue([]),
  },
}))
vi.mock('@/api/categories', () => ({
  categoriesApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue([]),
  },
}))
vi.mock('@/api/tags', () => ({
  tagsApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue([]),
  },
}))

import { assetsApi } from '@/api/assets'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { categoriesApi } from '@/api/categories'
import { tagsApi } from '@/api/tags'
import { transactionsApi } from '@/api/transactions'

const COMPLETE_EXPENSE = {
  category_id: 1,
  asset_id: 1,
  expense_type: 'expense',
  amount: 10,
  currency: 'CNY',
  expense_date: '2026-08-13',
}

beforeEach(async () => {
  vi.clearAllMocks()
  localStorage.clear()
  resetLocalDb()
  await initLocalDb()
  const engine = SyncEngine.getInstance()
  engine.init()
  engine.clearPushErrors()
})

function engine(): SyncEngine {
  return SyncEngine.getInstance()
}

describe('SyncEngine', () => {
  it('is a singleton and shares one queue', () => {
    expect(SyncEngine.getInstance()).toBe(SyncEngine.getInstance())
  })

  it('throws on unregistered table without leaving an orphan local row', () => {
    expect(() => engine().enqueue('unknown_table', 1, 'create', {})).toThrow(/未注册/)
    expect(engine().getState().queue.length).toBe(0)
    expect(
      rowsFrom(
        query("SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'unknown_table'"),
      ).length,
    ).toBe(0)
  })

  it('restores pre-existing sync_queue rows from the local SQLite db', () => {
    run(
      'INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version) VALUES (?,?,?,?,?)',
      ['daily_expenses', 777, 'create', '{}', '2026-11-26T00:00:00Z'],
    )
    engine().init()
    expect(engine().getState().queue.length).toBe(1)
    expect(engine().getState().queue[0].record_id).toBe(777)
  })

  it('marks code:1004 as conflict and keeps the queue item', async () => {
    ;(dailyExpensesApi.create as any).mockRejectedValueOnce({
      response: { data: { code: 1004, message: '冲突' } },
    })
    engine().enqueue('daily_expenses', 101, 'create', COMPLETE_EXPENSE)
    await engine().syncNow()
    expect(engine().getConflicts().length).toBe(1)
    expect(engine().getState().queue.length).toBe(1)
    expect(engine().getPushErrors()).toEqual([])
  })

  it('treats validation codes as permanent failures: drops queue item and records pushErrors', async () => {
    ;(dailyExpensesApi.create as any).mockRejectedValueOnce({
      response: { data: { code: 1003, message: '资源不存在' } },
    })
    engine().enqueue('daily_expenses', 102, 'create', COMPLETE_EXPENSE)
    await engine().syncNow()
    expect(engine().getState().queue.length).toBe(0)
    expect(engine().getConflicts().length).toBe(0)
    expect(engine().getPushErrors()).toEqual([
      expect.objectContaining({ table: 'daily_expenses', message: '资源不存在' }),
    ])
  })

  it('persists remote_payload across a fresh init and conflict resolution', () => {
    engine().enqueue('daily_expenses', 103, 'create', COMPLETE_EXPENSE)
    const id = engine().getState().queue[0].id
    run('UPDATE sync_queue SET conflict = 1, remote_payload = ? WHERE id = ?', [
      JSON.stringify({ amount: 99 }),
      id,
    ])

    engine().init()
    const conflict = engine().getConflicts()[0]
    expect(conflict?.remote_payload).toEqual({ amount: 99 })

    void engine().resolveConflict(id, 'discard')
    expect(engine().getConflicts().length).toBe(0)
  })

  it('sends X-Ledger-Id from the queued snapshot even after active ledger changes', async () => {
    localStorage.setItem('minefolio_active_ledger_id', '99')
    engine().enqueue('daily_expenses', 104, 'create', COMPLETE_EXPENSE, 2)
    localStorage.setItem('minefolio_active_ledger_id', '77')
    ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 104 })
    await engine().syncNow()
    expect(dailyExpensesApi.create).toHaveBeenCalledWith(expect.objectContaining({ amount: 10 }), {
      headers: {
        'X-Ledger-Id': '2',
        'Idempotency-Key': expect.stringMatching(/^sync:daily_expenses:[0-9a-f-]{36}$/),
      },
    })
  })

  it('guards against concurrent syncNow calls', async () => {
    let resolveCreate!: (v: unknown) => void
    ;(dailyExpensesApi.create as any).mockImplementationOnce(
      () =>
        new Promise((r) => {
          resolveCreate = r
        }),
    )
    engine().enqueue('daily_expenses', 105, 'create', COMPLETE_EXPENSE)
    const first = engine().syncNow()
    const second = engine().syncNow()
    expect(dailyExpensesApi.create).toHaveBeenCalledTimes(1)
    resolveCreate({ id: 105 })
    await Promise.all([first, second])
  })

  it('remaps only queue items after the created asset (three-arg handler)', async () => {
    const localAssetId = 1_752_120_000_000
    // 早于资产 create 的冲突项：不会被 afterQueueId 过滤掉，但应保持不变
    run(
      "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, synced, conflict) VALUES ('daily_expenses', 1, 'create', ?, ?, 0, 1)",
      [JSON.stringify({ ...COMPLETE_EXPENSE, asset_id: localAssetId }), '2026-11-26T00:00:00Z'],
    )
    run('INSERT INTO assets (id, category_id, name, currency) VALUES (?,?,?,?)', [
      localAssetId,
      1,
      '占位资产',
      'CNY',
    ])
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?)',
      [9001, 1, localAssetId, 'expense', 10, 'CNY', '2026-08-13'],
    )
    engine().init()

    engine().enqueue('assets', localAssetId, 'create', {
      name: '占位资产',
      category_id: 1,
      currency: 'CNY',
    })
    engine().enqueue('daily_expenses', 9001, 'create', {
      ...COMPLETE_EXPENSE,
      asset_id: localAssetId,
    })
    ;(assetsApi.create as any).mockResolvedValueOnce({ id: 88 })
    ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 9002 })

    await engine().syncNow()

    expect(rowsFrom(query('SELECT id FROM assets WHERE id = 88')).length).toBe(1)
    expect(rowsFrom(query('SELECT id FROM daily_expenses WHERE asset_id = 88')).length).toBe(1)
    expect(dailyExpensesApi.create).toHaveBeenCalledWith(
      expect.objectContaining({ asset_id: 88 }),
      {
        headers: {
          'Idempotency-Key': expect.stringMatching(/^sync:daily_expenses:[0-9a-f-]{36}$/),
        },
      },
    )
    const earlier = rowsFrom(
      query('SELECT payload FROM sync_queue WHERE conflict = 1 AND record_id = 1'),
    )
    expect(JSON.parse(String(earlier[0].payload)).asset_id).toBe(localAssetId)
  })

  it('remaps category placeholders in parent_id and dependent rows', async () => {
    const localCatId = 1_752_130_000_000
    run('INSERT INTO categories (id, name, type, currency) VALUES (?,?,?,?)', [
      localCatId,
      '父分类',
      'expense',
      'CNY',
    ])
    run('INSERT INTO categories (id, name, type, currency, parent_id) VALUES (?,?,?,?,?)', [
      9001,
      '子分类',
      'expense',
      'CNY',
      localCatId,
    ])
    run('INSERT INTO assets (id, category_id, name, currency) VALUES (?,?,?,?)', [
      9002,
      localCatId,
      '资产',
      'CNY',
    ])
    // 早于当前 create 的冲突项不应被重映射
    run(
      "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, synced, conflict) VALUES ('assets', 1, 'create', ?, ?, 0, 1)",
      [JSON.stringify({ category_id: localCatId }), '2026-11-26T00:00:00Z'],
    )
    engine().init()
    engine().enqueue('categories', localCatId, 'create', {
      name: '父分类',
      type: 'expense',
      currency: 'CNY',
    })
    engine().enqueue('assets', 9002, 'create', {
      name: '资产',
      category_id: localCatId,
      currency: 'CNY',
    })
    ;(categoriesApi.create as any).mockResolvedValueOnce({ id: 123 })
    ;(assetsApi.create as any).mockResolvedValueOnce({ id: 9003 })

    // 直接测 pushLocal，避免随后 pullRemote 的空远端列表清理本地子分类行
    await engine().pushLocal()

    expect(rowsFrom(query('SELECT id FROM categories WHERE id = 123')).length).toBe(1)
    expect(rowsFrom(query('SELECT parent_id FROM categories WHERE id = 9001'))[0].parent_id).toBe(
      123,
    )
    expect(rowsFrom(query('SELECT category_id FROM assets WHERE id = 9003'))[0].category_id).toBe(
      123,
    )
    expect(assetsApi.create).toHaveBeenCalledWith(expect.objectContaining({ category_id: 123 }), {
      headers: {
        'Idempotency-Key': expect.stringMatching(/^sync:assets:[0-9a-f-]{36}$/),
      },
    })
    const earlier = rowsFrom(
      query('SELECT payload FROM sync_queue WHERE conflict = 1 AND record_id = 1'),
    )
    expect(JSON.parse(String(earlier[0].payload)).category_id).toBe(localCatId)
  })

  it('remaps tag placeholders in queued daily_expenses payload.tags', async () => {
    const localTagId = 1_752_140_000_000
    engine().enqueue('tags', localTagId, 'create', { name: '离线标签', color: '#fff' })
    engine().enqueue('daily_expenses', 9101, 'create', {
      ...COMPLETE_EXPENSE,
      tags: [localTagId, 7],
    })
    ;(tagsApi.create as any).mockResolvedValueOnce({ id: 456 })
    ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 9102 })

    await engine().syncNow()

    expect(dailyExpensesApi.create).toHaveBeenCalledWith(
      expect.objectContaining({ tags: [456, 7] }),
      {
        headers: {
          'Idempotency-Key': expect.stringMatching(/^sync:daily_expenses:[0-9a-f-]{36}$/),
        },
      },
    )
    expect(rowsFrom(query('SELECT id FROM tags WHERE id = 456')).length).toBe(1)
  })

  it('remaps expense_tags.tag_id for a locally created tag', async () => {
    const localTagId = 1_752_150_000_000
    run('INSERT INTO expense_tags (expense_id, tag_id, __deleted) VALUES (?,?,0)', [
      9201,
      localTagId,
    ])
    engine().enqueue('tags', localTagId, 'create', { name: '离线标签' })
    ;(tagsApi.create as any).mockResolvedValueOnce({ id: 789 })

    await engine().syncNow()

    expect(
      rowsFrom(query('SELECT tag_id FROM expense_tags WHERE expense_id = 9201'))[0].tag_id,
    ).toBe(789)
  })

  it('remaps object-shaped tag items in queued daily_expenses payload.tags', async () => {
    const localTagId = 1_752_160_000_000
    engine().enqueue('tags', localTagId, 'create', { name: '离线对象标签', color: '#22c55e' })
    engine().enqueue('daily_expenses', 9301, 'create', {
      ...COMPLETE_EXPENSE,
      tags: [
        { id: localTagId, name: '离线对象标签', color: '#22c55e' },
        { id: 7, name: '已有标签', color: '#3b82f6' },
      ],
    })
    ;(tagsApi.create as any).mockResolvedValueOnce({ id: 654 })
    ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 9302 })

    await engine().syncNow()

    expect(dailyExpensesApi.create).toHaveBeenCalledWith(
      expect.objectContaining({
        tags: [
          { id: 654, name: '离线对象标签', color: '#22c55e' },
          { id: 7, name: '已有标签', color: '#3b82f6' },
        ],
      }),
      {
        headers: {
          'Idempotency-Key': expect.stringMatching(/^sync:daily_expenses:[0-9a-f-]{36}$/),
        },
      },
    )
  })

  it('deletes synced rows from sync_queue after push and prunes legacy synced=1 rows on init()', async () => {
    run(
      "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, synced, conflict) VALUES ('daily_expenses', 701, 'create', '{}', '2026-11-26T00:00:00Z', 1, 0)",
    )
    engine().init()
    expect(rowsFrom(query('SELECT * FROM sync_queue WHERE record_id = 701')).length).toBe(0)

    engine().enqueue('daily_expenses', 702, 'create', COMPLETE_EXPENSE)
    ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 702 })
    await engine().pushLocal()
    expect(rowsFrom(query('SELECT * FROM sync_queue WHERE record_id = 702')).length).toBe(0)
  })

  it('remaps parent_tx_id in local transactions and queued child transactions', async () => {
    const localParentId = 1_752_170_000_000
    const localChildId = 1_752_170_000_001
    run(
      'INSERT INTO transactions (id, asset_id, transaction_type, amount, transaction_date) VALUES (?,?,?,?,?)',
      [localParentId, 1, 'transfer', 100, '2026-11-26'],
    )
    run(
      'INSERT INTO transactions (id, asset_id, parent_tx_id, transaction_type, amount, transaction_date) VALUES (?,?,?,?,?,?)',
      [localChildId, 2, localParentId, 'fee', 5, '2026-11-26'],
    )

    engine().enqueue('transactions', localParentId, 'create', {
      asset_id: 1,
      transaction_type: 'transfer',
      amount: 100,
      transaction_date: '2026-11-26',
    })
    engine().enqueue('transactions', localChildId, 'create', {
      asset_id: 2,
      parent_tx_id: localParentId,
      transaction_type: 'fee',
      amount: 5,
      transaction_date: '2026-11-26',
    })
    ;(transactionsApi.create as any)
      .mockResolvedValueOnce({ id: 501 })
      .mockResolvedValueOnce({ id: 502 })

    await engine().pushLocal()

    expect(
      rowsFrom(query('SELECT parent_tx_id FROM transactions WHERE id = 502'))[0]?.parent_tx_id,
    ).toBe(501)
    expect(transactionsApi.create).toHaveBeenNthCalledWith(
      2,
      expect.objectContaining({ parent_tx_id: 501 }),
      expect.any(Object),
    )
  })
})
