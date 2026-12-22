import { describe, it, expect, beforeEach, vi } from 'vitest'
import { initLocalDb, query, rowsFrom, resetLocalDb } from '@/db/local'
import { SyncEngine } from '@/sync/SyncEngine'
import { offlineApi } from '@/utils/offline-http'

const mockTransfersCreate = vi.fn()

vi.mock('@/api/transfers', () => ({
  // transfers 服务端仅暴露 POST /api/transfers：create-only，无 list/update/delete
  transfersApi: {
    create: (...args: unknown[]) => mockTransfersCreate(...args),
  },
}))
vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: {
    create: vi.fn(),
    update: vi.fn(),
    delete: vi.fn(),
    list: vi.fn().mockResolvedValue([]),
  },
}))
vi.mock('@/api/transactions', () => ({
  transactionsApi: {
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
    list: vi.fn().mockResolvedValue([]),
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

function engine(): SyncEngine {
  return SyncEngine.getInstance()
}

beforeEach(async () => {
  vi.clearAllMocks()
  localStorage.clear()
  resetLocalDb()
  await initLocalDb()
  engine().init()
  engine().clearPushErrors()
})

describe('offline transfers via sync registry', () => {
  it('queues a transfers create with a stable sync:transfers idempotency key', async () => {
    Object.defineProperty(navigator, 'onLine', { value: false, configurable: true })
    const res = await offlineApi.post('/transfers', {
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 100,
      currency: 'CNY',
      transfer_date: '2026-02-01 10:00:00',
      note: '离线转账',
    })
    expect(res.offline).toBe(true)
    expect(typeof res.id).toBe('number')
    expect(res.id as number).toBeLessThan(0)

    const rows = rowsFrom(query('SELECT * FROM transfers WHERE id = ?', [res.id as number]))
    expect(rows).toHaveLength(1)
    expect(rows[0]).toMatchObject({
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 100,
      currency: 'CNY',
      note: '离线转账',
      __deleted: 0,
    })
    const q = rowsFrom(query('SELECT * FROM sync_queue WHERE synced = 0'))
    expect(q).toHaveLength(1)
    expect(q[0]).toMatchObject({ table_name: 'transfers', operation: 'create', record_id: res.id })
    expect(String(q[0].idempotency_key)).toMatch(/^sync:transfers:/)
  })

  it('pushes the queued transfer with Idempotency-Key and remaps the local row to the server id', async () => {
    mockTransfersCreate.mockResolvedValue({ id: 42 })
    engine().enqueue(
      'transfers',
      -7,
      'create',
      {
        from_asset_id: 1,
        to_asset_id: 2,
        amount: 100,
        currency: 'CNY',
        transfer_date: '2026-02-01',
      },
      3,
    )
    await engine().pushLocal()

    expect(mockTransfersCreate).toHaveBeenCalledTimes(1)
    const [payload, config] = mockTransfersCreate.mock.calls[0] as [
      Record<string, unknown>,
      { headers: Record<string, string> },
    ]
    expect(payload).toMatchObject({ from_asset_id: 1, to_asset_id: 2, amount: 100 })
    expect(config.headers['Idempotency-Key']).toMatch(/^sync:transfers:/)
    expect(config.headers['X-Ledger-Id']).toBe('3')
    expect(engine().getState().queue.length).toBe(0)
    // 临时 ID 重映射为服务端真实 ID
    expect(rowsFrom(query('SELECT id FROM transfers WHERE id = 42'))).toHaveLength(1)
    expect(rowsFrom(query('SELECT id FROM transfers WHERE id = -7'))).toHaveLength(0)
  })

  it('skips pull for transfers (no list endpoint) without failing the sync cycle', async () => {
    engine().enqueue('transfers', -8, 'create', {
      from_asset_id: 1,
      to_asset_id: 2,
      amount: 50,
      currency: 'CNY',
      transfer_date: '2026-02-01',
    })
    mockTransfersCreate.mockResolvedValue({ id: 99 })
    await engine().pushLocal()
    const ok = await engine().pullRemote()
    expect(ok).toBe(true)
    expect(mockTransfersCreate).toHaveBeenCalledTimes(1)
  })

  it('keeps queued transfer items when unsupported update/delete operations are pushed', async () => {
    engine().enqueue('transfers', 77, 'update', {
      amount: 55,
      currency: 'CNY',
      transfer_date: '2026-02-01',
    })
    await engine().pushLocal()
    // create-only 适配器的 update 拒绝推送：队列项保留待下轮（不静默丢弃）
    const q = engine().getState().queue
    expect(q).toHaveLength(1)
    expect(q[0]).toMatchObject({ table_name: 'transfers', operation: 'update', record_id: 77 })
  })
})
