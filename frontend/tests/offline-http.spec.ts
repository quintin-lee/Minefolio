import { describe, it, expect, beforeEach, vi } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'
import { initLocalDb, query, run, rowsFrom, resetLocalDb } from '@/db/local'
import { useSyncStore } from '@/stores/sync'
import { SyncEngine } from '@/sync/SyncEngine'
import { offlineApi, nextLocalId, isTempId } from '@/utils/offline-http'

vi.mock('@/utils/http', async (importOriginal) => {
  const actual = (await importOriginal()) as any
  return {
    ...actual,
    default: {
      ...actual.default,
      request: vi.fn(),
      post: vi.fn(),
    },
  }
})
import http from '@/utils/http'

beforeEach(async () => {
  setActivePinia(createPinia())
  vi.clearAllMocks()
  resetLocalDb()
  await initLocalDb()
  await useSyncStore().init()
})

describe('offline-http', () => {
  it('writes to local db and queues when http fails', async () => {
    ;(http.request as any).mockRejectedValue(new Error('Network Error'))
    const res = await offlineApi.post('/daily-expenses', {
      amount: 50,
      expense_type: 'expense',
      category_id: 1,
      asset_id: 1,
      currency: 'CNY',
      expense_date: '2026-08-13',
    })
    expect(res.offline).toBe(true)
    const rows = rowsFrom(query('SELECT * FROM daily_expenses WHERE amount = 50'))
    expect(rows.length).toBe(1)
    expect(rows[0].__deleted).toBe(0)
    const q = rowsFrom(query('SELECT * FROM sync_queue WHERE synced = 0'))
    expect(q.length).toBe(1)
  })

  it('keeps local row id identical to the queued record id on offline create', async () => {
    ;(http.request as any).mockRejectedValue(new Error('Network Error'))
    const res = await offlineApi.post('/daily-expenses', {
      amount: 50,
      expense_type: 'expense',
      category_id: 1,
      asset_id: 1,
      currency: 'CNY',
      expense_date: '2026-08-13',
    })
    expect(res.offline).toBe(true)
    expect(typeof res.id).toBe('number')
    expect(res.id as number).toBeLessThan(0)
    expect(isTempId(res.id)).toBe(true)
    // 本地行必须带上与同步队列一致的显式 id，否则同步重映射会失配
    const rows = rowsFrom(query('SELECT * FROM daily_expenses WHERE id = ?', [res.id as number]))
    expect(rows.length).toBe(1)
    const q = rowsFrom(query('SELECT * FROM sync_queue WHERE synced = 0'))
    expect(q.length).toBe(1)
    expect(Number(q[0].record_id)).toBe(res.id)
    // 队列载荷不应把客户端占位 id 发给服务端
    expect(JSON.parse(String(q[0].payload))).not.toHaveProperty('id')
  })

  it('updates the existing row on offline edit without duplicating it', async () => {
    ;(http.request as any).mockRejectedValue(new Error('Network Error'))
    const res = await offlineApi.post('/daily-expenses', {
      amount: 50,
      expense_type: 'expense',
      category_id: 1,
      asset_id: 1,
      currency: 'CNY',
      expense_date: '2026-08-13',
    })
    await offlineApi.put(`/daily-expenses/${res.id}`, {
      amount: 99,
      expense_type: 'expense',
      category_id: 1,
      asset_id: 1,
      currency: 'CNY',
      expense_date: '2026-08-13',
    })
    const rows = rowsFrom(query('SELECT * FROM daily_expenses'))
    expect(rows.length).toBe(1) // 编辑不能产生重复行
    expect(rows[0].amount).toBe(99)
    expect(rows[0].__deleted).toBe(0)
    const q = rowsFrom(query('SELECT * FROM sync_queue WHERE synced = 0 ORDER BY id ASC'))
    expect(q.length).toBe(2) // create + update 两条待推送
    expect(Number(q[0].record_id)).toBe(res.id)
    expect(Number(q[1].record_id)).toBe(res.id)
  })

  it('soft-deletes locally on delete failure', async () => {
    ;(http.request as any).mockRejectedValue(new Error('Network Error'))
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?)',
      [7, 1, 1, 'expense', 5, 'CNY', '2026-08-13'],
    )
    await offlineApi.delete('/daily-expenses/7')
    const rows = rowsFrom(query('SELECT * FROM daily_expenses WHERE id = 7'))
    expect(rows[0].__deleted).toBe(1)
  })

  it('strips unknown API fields against TABLE_COLUMNS during offline write while preserving queue payload', async () => {
    ;(http.request as any).mockRejectedValue(new Error('Network Error'))
    const res = await offlineApi.post('/daily-expenses', {
      amount: 66,
      expense_type: 'expense',
      category_id: 1,
      asset_id: 1,
      currency: 'CNY',
      expense_date: '2026-08-13',
      tags: [1, 2],
      nonexistent_col: 'should_not_fail_sqlite',
    })
    expect(res.offline).toBe(true)
    const rows = rowsFrom(query('SELECT * FROM daily_expenses WHERE id = ?', [res.id as number]))
    expect(rows.length).toBe(1)
    expect(rows[0].amount).toBe(66)
    const q = rowsFrom(query('SELECT * FROM sync_queue WHERE synced = 0'))
    expect(JSON.parse(String(q[0].payload)).tags).toEqual([1, 2])
  })

  it('offline-writes categories and tags through registered paths', async () => {
    ;(http.request as any).mockRejectedValue(new Error('Network Error'))
    const categoryRes = await offlineApi.post('/categories', {
      name: '离线分类',
      type: 'expense',
      currency: 'CNY',
    })
    const tagRes = await offlineApi.post('/tags', { name: '离线标签' })
    expect(categoryRes.offline).toBe(true)
    expect(tagRes.offline).toBe(true)
    expect(rowsFrom(query('SELECT * FROM categories WHERE name = ?', ['离线分类'])).length).toBe(1)
    expect(rowsFrom(query('SELECT * FROM tags WHERE name = ?', ['离线标签'])).length).toBe(1)
    const queued = rowsFrom(
      query('SELECT table_name FROM sync_queue WHERE synced = 0 ORDER BY id ASC'),
    )
    expect(queued.map((q) => q.table_name)).toEqual(['categories', 'tags'])
  })

  it('rethrows HTTP 4xx/5xx and business errors instead of falling back to offline writes', async () => {
    ;(http.request as any).mockRejectedValue({
      response: { status: 403, data: { code: 1004, message: 'Forbidden' } },
    })
    await expect(
      offlineApi.post('/daily-expenses', {
        amount: 88,
        expense_type: 'expense',
        category_id: 1,
        asset_id: 1,
        currency: 'CNY',
        expense_date: '2026-08-13',
      }),
    ).rejects.toMatchObject({ response: { status: 403 } })

    expect(rowsFrom(query('SELECT * FROM daily_expenses')).length).toBe(0)
    expect(rowsFrom(query('SELECT * FROM sync_queue')).length).toBe(0)
  })

  it('preserves the exact Idempotency-Key from initial POST attempt through offline queue and pushLocal retry', async () => {
    ;(http.request as any).mockRejectedValueOnce(new Error('Network Error'))
    const res = await offlineApi.post('/daily-expenses', {
      amount: 77,
      expense_type: 'expense',
      category_id: 1,
      asset_id: 1,
      currency: 'CNY',
      expense_date: '2026-08-13',
    })
    expect(res.offline).toBe(true)

    const initialCall = (http.request as any).mock.calls[0]?.[0]
    const initialKey = initialCall?.headers?.['Idempotency-Key']
    expect(initialKey).toMatch(/^sync:daily_expenses:[0-9a-f-]{36}$/)

    const q = rowsFrom(query('SELECT idempotency_key FROM sync_queue WHERE synced = 0'))
    expect(q.length).toBe(1)
    expect(q[0]?.idempotency_key).toBe(initialKey)

    ;(http.post as any).mockResolvedValueOnce({ id: 901 })
    await SyncEngine.getInstance().pushLocal()

    const pushConfig = (http.post as any).mock.calls[0]?.[2]
    expect(pushConfig?.headers?.['Idempotency-Key']).toBe(initialKey)
  })

  it('does not attach Idempotency-Key header on offline PUT or DELETE requests', async () => {
    ;(http.request as any).mockRejectedValue(new Error('Network Error'))
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?)',
      [15, 1, 1, 'expense', 25, 'CNY', '2026-08-13'],
    )
    await offlineApi.put('/daily-expenses/15', {
      amount: 30,
      expense_type: 'expense',
      category_id: 1,
      asset_id: 1,
      currency: 'CNY',
      expense_date: '2026-08-13',
    })
    await offlineApi.delete('/daily-expenses/15')

    const putCall = (http.request as any).mock.calls[0]?.[0]
    const deleteCall = (http.request as any).mock.calls[1]?.[0]
    expect(putCall?.headers).toBeUndefined()
    expect(deleteCall?.headers).toBeUndefined()
    const q = rowsFrom(query('SELECT operation, idempotency_key FROM sync_queue ORDER BY id ASC'))
    expect(q).toEqual([
      { operation: 'update', idempotency_key: null },
      { operation: 'delete', idempotency_key: null },
    ])
  })

  it('short-circuits writes immediately when navigator.onLine is false without awaiting http timeout', async () => {
    const spy = vi.spyOn(navigator, 'onLine', 'get').mockReturnValue(false)
    try {
      const res = await offlineApi.post('/daily-expenses', {
        amount: 42,
        expense_type: 'expense',
        category_id: 1,
        asset_id: 1,
        currency: 'CNY',
        expense_date: '2026-08-13',
      })
      expect(res.offline).toBe(true)
      expect(http.request).not.toHaveBeenCalled()
      const q = rowsFrom(query('SELECT idempotency_key FROM sync_queue WHERE synced = 0'))
      expect(q.length).toBe(1)
      expect(q[0]?.idempotency_key).toMatch(/^sync:daily_expenses:[0-9a-f-]{36}$/)
    } finally {
      spy.mockRestore()
    }
  })

  it('generates collision-free negative temp IDs via nextLocalId', () => {
    const spy = vi.spyOn(Date, 'now').mockReturnValue(1_752_300_000_000)
    try {
      run(
        'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?)',
        [-1_752_300_000_000, 1, 1, 'expense', 10, 'CNY', '2026-08-13'],
      )
      run(
        "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, synced, conflict) VALUES ('assets', ?, 'create', '{}', '2026-08-13T00:00:00Z', 0, 0)",
        [-1_752_300_000_001],
      )
      const generated = nextLocalId('daily_expenses')
      expect(generated).toBe(-1_752_300_000_002)
      expect(isTempId(generated)).toBe(true)
    } finally {
      spy.mockRestore()
    }
  })

  it.each([
    ['AbortError DOMException', Object.assign(new Error('Aborted'), { name: 'AbortError' })],
    [
      'CanceledError',
      Object.assign(new Error('canceled'), { name: 'CanceledError', code: 'ERR_CANCELED' }),
    ],
    ['JSON SyntaxError', new SyntaxError('Unexpected token < in JSON')],
    ['crypto error', Object.assign(new Error('Operation failed'), { name: 'OperationError' })],
    ['crypto_failed marker', Object.assign(new Error('encrypt failed'), { crypto_failed: true })],
    ['generic local Error', new Error('unexpected null pointer in hook')],
  ])(
    'does not enqueue cancelled, crypto, JSON, or generic local errors (%s)',
    async (_label, err) => {
      ;(http.request as any).mockRejectedValueOnce(err)
      await expect(
        offlineApi.post('/daily-expenses', {
          amount: 55,
          expense_type: 'expense',
          category_id: 1,
          asset_id: 1,
          currency: 'CNY',
          expense_date: '2026-08-13',
        }),
      ).rejects.toThrow()
      expect(rowsFrom(query('SELECT * FROM daily_expenses'))).toHaveLength(0)
      expect(rowsFrom(query('SELECT * FROM sync_queue'))).toHaveLength(0)
    },
  )

  it('does not enqueue PUT or DELETE on AbortError / ERR_CANCELED cancellation', async () => {
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?)',
      [21, 1, 1, 'expense', 40, 'CNY', '2026-08-13'],
    )
    ;(http.request as any)
      .mockRejectedValueOnce(new DOMException('Aborted', 'AbortError'))
      .mockRejectedValueOnce(
        Object.assign(new Error('canceled'), { name: 'CanceledError', code: 'ERR_CANCELED' }),
      )

    await expect(offlineApi.put('/daily-expenses/21', { amount: 999 })).rejects.toThrow()
    await expect(offlineApi.delete('/daily-expenses/21')).rejects.toThrow()

    expect(rowsFrom(query('SELECT amount, __deleted FROM daily_expenses WHERE id = 21'))).toEqual([
      { amount: 40, __deleted: 0 },
    ])
    expect(rowsFrom(query('SELECT * FROM sync_queue'))).toHaveLength(0)
  })

  it('does not route sub-action endpoints like /daily-expenses/import into offline SQLite writes', async () => {
    vi.mocked(http.request).mockRejectedValueOnce(new Error('Network Error'))
    await expect(offlineApi.post('/daily-expenses/import', { csv: 'a,b' })).rejects.toThrow(
      'Network Error',
    )
    expect(rowsFrom(query('SELECT * FROM daily_expenses'))).toHaveLength(0)
    expect(rowsFrom(query('SELECT * FROM sync_queue'))).toHaveLength(0)
  })
})
