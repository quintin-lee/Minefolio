import { beforeEach, describe, expect, it, vi } from 'vitest'
import initSqlJs from 'sql.js'
import { getDb, initLocalDb, migrateColumns, query, resetLocalDb, rowsFrom } from '@/db/local'
import { SyncEngine } from '@/sync/SyncEngine'
import { SYNC_OWNER_KEY } from '@/sync/types'
import { pullRemoteTables } from '@/sync/pull'
import { buildTransactionRequestPayload } from '@/utils/transaction-payload'
import { computeOfflineSummaryFromRows } from '@/utils/mobile-offline-summary'

vi.mock('@/api/accounts', () => ({
  accountsApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue({ list: [] }),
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
vi.mock('@/api/assets', () => ({
  assetsApi: {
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
vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue({ list: [] }),
  },
}))
vi.mock('@/api/sync', () => ({
  syncApi: { listTombstones: vi.fn() },
}))

import { accountsApi } from '@/api/accounts'
import { assetsApi } from '@/api/assets'
import { syncApi } from '@/api/sync'
import { STORAGE_KEY_SERVER_URL } from '@/utils/server-url'

beforeEach(async () => {
  vi.clearAllMocks()
  localStorage.clear()
  resetLocalDb()
  await initLocalDb()
  SyncEngine.getInstance().reset()
  await initLocalDb()
  SyncEngine.getInstance().init()
})

describe('Phase 4 offline sync, multi-server isolation, PUT clear & offline summary', () => {
  it('defers child asset create while parent account temp create is pending and remaps on retry', async () => {
    const engine = SyncEngine.getInstance()
    ;(accountsApi.create as ReturnType<typeof vi.fn>)
      .mockRejectedValueOnce({ response: { status: 500, data: { message: 'temp error' } } })
      .mockResolvedValueOnce({ id: 501 })
    ;(assetsApi.create as ReturnType<typeof vi.fn>).mockResolvedValueOnce({ id: 601 })

    engine.enqueue('accounts', -10, 'create', { name: 'Offline Acct', currency: 'CNY' }, 1)
    engine.enqueue(
      'assets',
      -20,
      'create',
      { name: 'Child Asset', account_id: -10, category_id: 1, current_value: 100, currency: 'CNY' },
      1,
    )

    await engine.syncNow()

    // Parent failed transiently -> child MUST NOT be pushed (nor permanently rejected with 400/422)
    expect(assetsApi.create).not.toHaveBeenCalled()
    expect(engine.getState().queue).toHaveLength(2)
    expect(engine.getState().queue.every((q) => q.conflict === 0 && q.synced === 0)).toBe(true)

    await engine.syncNow()

    expect(assetsApi.create).toHaveBeenCalledTimes(1)
    expect(assetsApi.create).toHaveBeenCalledWith(
      expect.objectContaining({ account_id: 501 }),
      expect.any(Object),
    )
    expect(engine.getState().queue).toHaveLength(0)
  })

  it('scopes adoptOwner by serverUrl::userId, preserves legacy origin owner, and supports abortInFlight', async () => {
    const engine = SyncEngine.getInstance()
    localStorage.setItem(STORAGE_KEY_SERVER_URL, 'https://a.example')
    engine.adoptOwner(1)
    engine.enqueue('accounts', -1, 'create', { name: 'ServerA Acct', currency: 'CNY' }, 1)
    expect(engine.getState().queue).toHaveLength(1)

    // Same user ID on a different server must wipe ServerA's offline DB
    localStorage.setItem(STORAGE_KEY_SERVER_URL, 'https://b.example')
    engine.adoptOwner(1)
    expect(engine.getState().queue).toHaveLength(0)

    // Legacy numeric owner key on default 'origin' preserves existing queue
    localStorage.removeItem(STORAGE_KEY_SERVER_URL)
    localStorage.setItem(SYNC_OWNER_KEY, '42')
    await initLocalDb()
    engine.enqueue('accounts', -2, 'create', { name: 'Legacy', currency: 'CNY' }, 1)
    engine.adoptOwner(42)
    expect(engine.getState().queue).toHaveLength(1)

    // abortInFlight resets syncing flag safely
    engine.abortInFlight()
    expect(engine.getState().syncing).toBe(false)
  })

  it('migrates legacy tables missing updated_at column without dropping rows', async () => {
    const SQL = await initSqlJs()
    const legacy = new SQL.Database()
    legacy.run(
      'CREATE TABLE assets (id INTEGER PRIMARY KEY, user_id INTEGER, category_id INTEGER, name TEXT, current_value REAL)',
    )
    legacy.run("INSERT INTO assets VALUES (1, 1, 10, 'Legacy Cash', 250)")
    migrateColumns(legacy)

    const legacyCols = rowsFrom(legacy.exec('PRAGMA table_info(assets)')).map((c) => String(c.name))
    expect(legacyCols).toContain('updated_at')
    const saved = rowsFrom(legacy.exec('SELECT id, name, current_value FROM assets'))
    expect(saved).toEqual([{ id: 1, name: 'Legacy Cash', current_value: 250 }])
    legacy.close()

    for (const tbl of [
      'accounts',
      'assets',
      'transactions',
      'daily_expenses',
      'categories',
      'tags',
    ]) {
      const cols = rowsFrom(query(`PRAGMA table_info(${tbl})`)).map((c) => String(c.name))
      expect(cols).toContain('updated_at')
    }
    expect(getDb()).not.toBeNull()
  })

  it('captures server_time from full-pull list response without calling listTombstones', async () => {
    ;(accountsApi.list as ReturnType<typeof vi.fn>).mockResolvedValueOnce({
      list: [],
      total: 0,
      server_time: '2026-12-16 09:30:00',
    })
    let capturedCursor: string | undefined
    const ok = await pullRemoteTables({
      tables: ['accounts'],
      getApi: () => accountsApi as never,
      isEpochCurrent: () => true,
      getActiveLedgerId: () => 1,
      markPendingResync: vi.fn(),
      markConflict: vi.fn(),
      listTombstones: syncApi.listTombstones as never,
      onCursorCandidate: (serverTime) => {
        capturedCursor = serverTime
      },
    })
    expect(ok).toBe(true)
    expect(syncApi.listTombstones).not.toHaveBeenCalled()
    expect(capturedCursor).toBe('2026-12-16 09:30:00')
  })

  it('sends explicit 0 and empty string for cleared transaction fields on edit only', () => {
    const clearedForm = {
      asset_id: 10,
      linked_asset_id: null,
      transaction_type: 'buy' as const,
      amount: 100,
      quantity: 0,
      price_per_unit: 0,
      fee: 0,
      transaction_date: '2026-12-16',
      note: '',
      category_id: 1,
      currency: 'CNY',
      is_opening: false,
    }

    const editPayload = buildTransactionRequestPayload(clearedForm, true)
    expect(editPayload.linked_asset_id).toBe(0)
    expect(editPayload.quantity).toBe(0)
    expect(editPayload.price_per_unit).toBe(0)
    expect(editPayload.fee).toBe(0)
    expect(editPayload.note).toBe('')

    const createPayload = buildTransactionRequestPayload(clearedForm, false)
    expect('linked_asset_id' in createPayload).toBe(false)
    expect('quantity' in createPayload).toBe(false)
    expect('price_per_unit' in createPayload).toBe(false)
    expect('fee' in createPayload).toBe(false)
    expect('note' in createPayload).toBe(false)
  })

  it('computes mobile offline summary from local asset and liability rows cleanly', () => {
    const res = computeOfflineSummaryFromRows(
      [
        { current_value: 1200.5, asset_type: 'cash', category_name: '现金' },
        { current_value: 800, asset_type: 'stock', category_name: '股票' },
        { current_value: 350.25, asset_type: 'loan', category_name: '房贷' },
      ],
      [{ date: '2026-12-15', net_worth: 1650 }],
    )
    expect(res.total_assets).toBe(2000.5)
    expect(res.total_liabilities).toBe(350.25)
    expect(res.net_worth).toBe(1650.25)
    expect(res.category_breakdown).toEqual([
      { category: '现金', value: 1200.5 },
      { category: '股票', value: 800 },
    ])
    expect(res.trend).toEqual([{ date: '2026-12-15', net_worth: 1650 }])
  })
})
