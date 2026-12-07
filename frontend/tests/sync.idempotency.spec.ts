import { describe, it, expect, beforeEach, vi } from 'vitest'
import { initLocalDb, query, run, rowsFrom, resetLocalDb } from '@/db/local'
import { SyncEngine } from '@/sync/SyncEngine'
import { generateSyncIdempotencyKey } from '@/sync/idempotency'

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

import { dailyExpensesApi } from '@/api/daily_expenses'
import { accountsApi } from '@/api/accounts'
import { assetsApi } from '@/api/assets'
import { categoriesApi } from '@/api/categories'
import { tagsApi } from '@/api/tags'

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

describe('SyncEngine idempotency', () => {
  it('persists UUID idempotency_key on create and stores NULL on update/delete', () => {
    engine().enqueue('daily_expenses', 101, 'create', COMPLETE_EXPENSE)
    engine().enqueue('daily_expenses', 101, 'update', { ...COMPLETE_EXPENSE, amount: 20 })
    engine().enqueue('daily_expenses', 101, 'delete', {})

    const rows = rowsFrom(
      query('SELECT operation, idempotency_key FROM sync_queue ORDER BY id ASC'),
    )
    expect(rows.length).toBe(3)
    expect(String(rows[0].idempotency_key)).toMatch(/^sync:daily_expenses:[0-9a-f-]{36}$/)
    expect(rows[1].idempotency_key).toBeNull()
    expect(rows[2].idempotency_key).toBeNull()
  })

  it('generates distinct keys across resetLocalDb() even when queue id resets to 1', async () => {
    engine().enqueue('daily_expenses', 101, 'create', COMPLETE_EXPENSE)
    const firstKey = String(engine().getState().queue[0]?.idempotency_key)
    expect(firstKey).toMatch(/^sync:daily_expenses:[0-9a-f-]{36}$/)

    engine().reset()
    await initLocalDb()
    engine().init()
    engine().enqueue('daily_expenses', 102, 'create', COMPLETE_EXPENSE)
    const secondRow = rowsFrom(query('SELECT id, idempotency_key FROM sync_queue'))[0]
    expect(Number(secondRow?.id)).toBe(1)
    expect(String(secondRow?.idempotency_key)).toMatch(/^sync:daily_expenses:[0-9a-f-]{36}$/)
    expect(secondRow?.idempotency_key).not.toBe(firstKey)
  })

  it('reuses the exact same Idempotency-Key across 5xx retries', async () => {
    engine().enqueue('daily_expenses', 103, 'create', COMPLETE_EXPENSE)
    const queuedKey = String(engine().getState().queue[0]?.idempotency_key)

    ;(dailyExpensesApi.create as any)
      .mockRejectedValueOnce({
        response: { status: 503, data: { message: 'Service Unavailable' } },
      })
      .mockResolvedValueOnce({ id: 5001 })

    await engine().pushLocal()
    expect(engine().getState().queue.length).toBe(1)

    await engine().pushLocal()
    expect(engine().getState().queue.length).toBe(0)

    expect(dailyExpensesApi.create).toHaveBeenCalledTimes(2)
    expect((dailyExpensesApi.create as any).mock.calls[0]?.[1]?.headers?.['Idempotency-Key']).toBe(
      queuedKey,
    )
    expect((dailyExpensesApi.create as any).mock.calls[1]?.[1]?.headers?.['Idempotency-Key']).toBe(
      queuedKey,
    )
  })

  it('reuses the exact same Idempotency-Key across 1004 conflict retry resolution', async () => {
    engine().enqueue('daily_expenses', 104, 'create', COMPLETE_EXPENSE)
    const queueItem = engine().getState().queue[0]!
    const queuedKey = String(queueItem.idempotency_key)

    ;(dailyExpensesApi.create as any)
      .mockRejectedValueOnce({ response: { data: { code: 1004, message: 'Conflict' } } })
      .mockResolvedValueOnce({ id: 5002 })

    await engine().pushLocal()
    expect(engine().getConflicts().length).toBe(1)

    await engine().resolveConflict(queueItem.id, 'retry')
    expect(engine().getConflicts().length).toBe(0)
    expect(dailyExpensesApi.create).toHaveBeenCalledTimes(2)
    expect((dailyExpensesApi.create as any).mock.calls[1]?.[1]?.headers?.['Idempotency-Key']).toBe(
      queuedKey,
    )
  })

  it('backfills and persists idempotency_key for legacy NULL rows before sending', async () => {
    run(
      "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, idempotency_key) VALUES ('daily_expenses', 105, 'create', ?, ?, NULL)",
      [JSON.stringify(COMPLETE_EXPENSE), '2026-11-26T00:00:00Z'],
    )
    engine().init()

    ;(dailyExpensesApi.create as any)
      .mockRejectedValueOnce({ response: { status: 500, data: { message: 'Temporary Error' } } })
      .mockResolvedValueOnce({ id: 5003 })

    await engine().pushLocal()
    const rowAfterFirstFail = rowsFrom(
      query('SELECT idempotency_key FROM sync_queue WHERE record_id = 105'),
    )[0]
    const persistedKey = String(rowAfterFirstFail?.idempotency_key)
    expect(persistedKey).toMatch(/^sync:daily_expenses:[0-9a-f-]{36}$/)

    await engine().pushLocal()
    expect(dailyExpensesApi.create).toHaveBeenCalledTimes(2)
    expect((dailyExpensesApi.create as any).mock.calls[0]?.[1]?.headers?.['Idempotency-Key']).toBe(
      persistedKey,
    )
    expect((dailyExpensesApi.create as any).mock.calls[1]?.[1]?.headers?.['Idempotency-Key']).toBe(
      persistedKey,
    )
  })

  it('keeps generated keys strictly under backend 128-byte limit for all registered tables', () => {
    const tables = ['accounts', 'categories', 'tags', 'assets', 'transactions', 'daily_expenses']
    for (const table of tables) {
      const key = generateSyncIdempotencyKey(table)
      expect(key.startsWith(`sync:${table}:`)).toBe(true)
      expect(key.length).toBeLessThan(128)
    }
  })

  it('reuses the exact same Idempotency-Key across 5xx retries for entity tables', async () => {
    const cases: Array<{
      table: string
      api: { create: any }
      payload: Record<string, unknown>
    }> = [
      { table: 'accounts', api: accountsApi, payload: { name: '招行', institution: 'bank_card' } },
      {
        table: 'assets',
        api: assetsApi,
        payload: { name: '招行活期', category_id: 1, currency: 'CNY' },
      },
      {
        table: 'categories',
        api: categoriesApi,
        payload: { name: '自定义', type: 'expense', currency: 'CNY' },
      },
      { table: 'tags', api: tagsApi, payload: { name: '出差', color: '#3b82f6' } },
    ]

    for (let i = 0; i < cases.length; i++) {
      const { table, api, payload } = cases[i]!
      engine().enqueue(table, 200 + i, 'create', payload)
      const queuedKey = String(engine().getState().queue[0]?.idempotency_key)
      expect(queuedKey.startsWith(`sync:${table}:`)).toBe(true)

      api.create
        .mockRejectedValueOnce({
          response: { status: 503, data: { message: 'Service Unavailable' } },
        })
        .mockResolvedValueOnce({ id: 9000 + i })

      await engine().pushLocal()
      expect(engine().getState().queue.length).toBe(1)

      await engine().pushLocal()
      expect(engine().getState().queue.length).toBe(0)
      expect(api.create).toHaveBeenCalledTimes(2)
      expect(api.create.mock.calls[0]?.[1]?.headers?.['Idempotency-Key']).toBe(queuedKey)
      expect(api.create.mock.calls[1]?.[1]?.headers?.['Idempotency-Key']).toBe(queuedKey)
    }
  })
})
