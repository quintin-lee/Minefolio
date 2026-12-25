import { describe, it, expect, beforeEach, vi } from 'vitest'
import { initLocalDb, query, resetLocalDb, rowsFrom, run } from '@/db/local'
import { SyncEngine } from '@/sync/SyncEngine'
import { isTempId } from '@/sync/helpers'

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
import { categoriesApi } from '@/api/categories'
import { dailyExpensesApi } from '@/api/daily_expenses'

const COMPLETE_EXPENSE = {
  category_id: 1,
  asset_id: 1,
  expense_type: 'expense',
  amount: 10,
  currency: 'CNY',
  expense_date: '2026-11-26',
}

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
  engine().setAuthFailHandler(null)
})

describe('SyncEngine failure semantics', () => {
  it('retrying a conflict re-pushes the item and clears it on success', async () => {
    ;(dailyExpensesApi.create as any)
      .mockRejectedValueOnce({ response: { data: { code: 1004, message: '冲突' } } })
      .mockResolvedValueOnce({ id: 201 })
    engine().enqueue('daily_expenses', 201, 'create', COMPLETE_EXPENSE)
    await engine().syncNow()
    expect(engine().getConflicts().length).toBe(1)

    await engine().resolveConflict(engine().getConflicts()[0].id, 'retry')

    expect(engine().getConflicts().length).toBe(0)
    expect(engine().getState().queue.length).toBe(0)
  })

  it('invokes the auth-fail handler on code 1001 and keeps the queued item', async () => {
    const onAuthFail = vi.fn()
    engine().setAuthFailHandler(onAuthFail)
    ;(dailyExpensesApi.create as any).mockRejectedValueOnce({
      response: { data: { code: 1001, message: '登录失效' } },
    })
    engine().enqueue('daily_expenses', 202, 'create', COMPLETE_EXPENSE)

    await engine().syncNow()

    expect(onAuthFail).toHaveBeenCalled()
    expect(engine().getState().queue.length).toBe(1)
  })

  it.each([429, 500])(
    'keeps the item unsynced on HTTP %i and retries it on the next cycle',
    async (status) => {
      ;(dailyExpensesApi.create as any)
        .mockRejectedValueOnce({ response: { status, data: { message: 'transient' } } })
        .mockResolvedValueOnce({ id: 203 })
      engine().enqueue('daily_expenses', 203, 'create', COMPLETE_EXPENSE)

      await engine().syncNow()
      const item = engine().getState().queue[0]
      expect(item.synced).toBe(0)
      expect(item.conflict).toBe(0)

      await engine().syncNow()
      expect(engine().getState().queue.length).toBe(0)
    },
  )

  it('keeps rapid consecutive enqueues distinct and drains both in one cycle', async () => {
    engine().enqueue('daily_expenses', 301, 'create', COMPLETE_EXPENSE)
    engine().enqueue('daily_expenses', 302, 'create', COMPLETE_EXPENSE)

    const queue = engine().getState().queue
    expect(queue.length).toBe(2)
    expect(new Set(queue.map((q) => q.id)).size).toBe(2)

    ;(dailyExpensesApi.create as any)
      .mockResolvedValueOnce({ id: 999 })
      .mockResolvedValueOnce({ id: 1000 })
    await engine().syncNow()
    expect(engine().getState().queue.length).toBe(0)
  })

  it.each([429, 500])(
    'breaks pushLocal on parent HTTP %i so dependent child stays queued and remaps after parent retry succeeds',
    async (status) => {
      const parentTempId = -1752100000001
      const childTempId = -1752100000002

      engine().enqueue('assets', parentTempId, 'create', {
        name: '离线新钱包',
        category_id: 1,
        currency: 'CNY',
      })
      engine().enqueue('daily_expenses', childTempId, 'create', {
        ...COMPLETE_EXPENSE,
        asset_id: parentTempId,
      })

      ;(assetsApi.create as any)
        .mockRejectedValueOnce({ response: { status, data: { message: 'temporary failure' } } })
        .mockResolvedValueOnce({ id: 801 })
      ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 901 })

      // 第一轮：父项 500/429，pushLocal 立即 break，子项不被推送且双方占位行保留
      await engine().pushLocal()
      expect(assetsApi.create).toHaveBeenCalledTimes(1)
      expect(dailyExpensesApi.create).not.toHaveBeenCalled()
      expect(engine().getState().queue.length).toBe(2)
      expect(engine().getConflicts().length).toBe(0)
      expect(rowsFrom(query('SELECT id FROM assets WHERE id = ?', [parentTempId])).length).toBe(1)
      expect(
        rowsFrom(query('SELECT id, asset_id FROM daily_expenses WHERE id = ?', [childTempId])),
      ).toEqual([{ id: childTempId, asset_id: parentTempId }])

      // 第二轮：父项成功获得 801，子项 remap 后成功以 asset_id=801 推送
      await engine().pushLocal()
      expect(engine().getState().queue.length).toBe(0)
      expect(dailyExpensesApi.create).toHaveBeenCalledWith(
        expect.objectContaining({ asset_id: 801 }),
        expect.any(Object),
      )
      expect(rowsFrom(query('SELECT id FROM assets WHERE id = 801')).length).toBe(1)
      expect(rowsFrom(query('SELECT id, asset_id FROM daily_expenses WHERE id = 901'))).toEqual([
        { id: 901, asset_id: 801 },
      ])
    },
  )

  it('does not delete child row on 400/422 if parent temp dependency is still pending', async () => {
    const parentTempId = -1752100000010
    const childTempId = -1752100000011
    engine().enqueue('assets', parentTempId, 'create', {
      name: 'Pending Parent',
      category_id: 1,
      currency: 'CNY',
    })
    engine().enqueue('daily_expenses', childTempId, 'create', {
      ...COMPLETE_EXPENSE,
      asset_id: parentTempId,
    })
    const parentQid = engine().getState().queue[0].id
    // 先暂时标为 conflict=0 & synced=1 模拟并发场景下的在途状态变化，进入 dailyExpensesApi.create 后父项仍处于 synced=0
    run('UPDATE sync_queue SET synced = 1 WHERE id = ?', [parentQid])
    ;(dailyExpensesApi.create as any).mockImplementationOnce(async () => {
      run('UPDATE sync_queue SET synced = 0 WHERE id = ?', [parentQid])
      throw { response: { status: 422, data: { message: 'parent asset missing' } } }
    })

    await engine().pushLocal()

    expect(
      rowsFrom(query('SELECT id FROM daily_expenses WHERE id = ?', [childTempId])).length,
    ).toBe(1)
    expect(
      rowsFrom(query('SELECT id, conflict FROM sync_queue WHERE record_id = ?', [childTempId])),
    ).toEqual([{ id: expect.any(Number), conflict: 1 }])
    expect(isTempId(parentTempId)).toBe(true)
    expect(isTempId(1_752_100_000_001)).toBe(true)
    expect(isTempId(801)).toBe(false)
  })

  it('migrates legacy positive temp IDs (>= 1e12) to negative IDs during init()', () => {
    const legacyParentId = 1_752_200_000_001
    const legacyChildId = 1_752_200_000_002
    run('INSERT INTO assets (id, category_id, name, currency) VALUES (?,?,?,?)', [
      legacyParentId,
      1,
      '历史正临时资产',
      'CNY',
    ])
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?)',
      [legacyChildId, 1, legacyParentId, 'expense', 30, 'CNY', '2026-11-26'],
    )
    run(
      "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, synced, conflict) VALUES ('assets', ?, 'create', ?, '2026-11-26T00:00:00Z', 0, 0)",
      [legacyParentId, JSON.stringify({ name: '历史正临时资产', category_id: 1, currency: 'CNY' })],
    )
    run(
      "INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, synced, conflict) VALUES ('daily_expenses', ?, 'create', ?, '2026-11-26T00:00:00Z', 0, 0)",
      [legacyChildId, JSON.stringify({ ...COMPLETE_EXPENSE, asset_id: legacyParentId })],
    )

    engine().init()

    const q = engine().getState().queue
    expect(q.length).toBe(2)
    expect(q[0].record_id).toBeLessThan(0)
    expect(q[1].record_id).toBeLessThan(0)
    expect(JSON.parse(q[1].payload).asset_id).toBe(q[0].record_id)
    expect(rowsFrom(query('SELECT id FROM assets WHERE id = ?', [q[0].record_id])).length).toBe(1)
    expect(
      rowsFrom(query('SELECT asset_id FROM daily_expenses WHERE id = ?', [q[1].record_id]))[0]
        ?.asset_id,
    ).toBe(q[0].record_id)
  })

  it.each([
    ['ECONNABORTED timeout', { code: 'ECONNABORTED', message: 'timeout of 5000ms exceeded' }],
    ['Network Error', new Error('Network Error')],
  ])(
    'breaks pushLocal on parent transient error (%s) and keeps dependent child queued',
    async (_label, err) => {
      const parentTempId = -1752300000001
      const childTempId = -1752300000002

      engine().enqueue('assets', parentTempId, 'create', {
        name: '超时钱包',
        category_id: 1,
        currency: 'CNY',
      })
      engine().enqueue('daily_expenses', childTempId, 'create', {
        ...COMPLETE_EXPENSE,
        asset_id: parentTempId,
      })

      ;(assetsApi.create as any).mockRejectedValueOnce(err)

      await engine().pushLocal()
      expect(assetsApi.create).toHaveBeenCalledTimes(1)
      expect(dailyExpensesApi.create).not.toHaveBeenCalled()
      expect(engine().getState().queue.length).toBe(2)
      expect(engine().getConflicts().length).toBe(0)
    },
  )

  it('preserves child local row on HTTP 400 when parent temp dependency is still pending', async () => {
    const parentTempId = -1752300000010
    const childTempId = -1752300000011
    engine().enqueue('assets', parentTempId, 'create', {
      name: 'Pending Asset 400',
      category_id: 1,
      currency: 'CNY',
    })
    engine().enqueue('daily_expenses', childTempId, 'create', {
      ...COMPLETE_EXPENSE,
      asset_id: parentTempId,
    })
    const parentQid = engine().getState().queue[0].id
    run('UPDATE sync_queue SET synced = 1 WHERE id = ?', [parentQid])
    ;(dailyExpensesApi.create as any).mockImplementationOnce(async () => {
      run('UPDATE sync_queue SET synced = 0 WHERE id = ?', [parentQid])
      throw { response: { status: 400, data: { message: 'invalid parent ref' } } }
    })

    await engine().pushLocal()

    expect(
      rowsFrom(query('SELECT id FROM daily_expenses WHERE id = ?', [childTempId])).length,
    ).toBe(1)
    expect(
      rowsFrom(query('SELECT conflict FROM sync_queue WHERE record_id = ?', [childTempId])),
    ).toEqual([{ conflict: 1 }])
  })

  it('remaps multiple parent temp IDs (category + asset) into dependent expense on pushLocal', async () => {
    const catTempId = -1752300000021
    const assetTempId = -1752300000022
    const expTempId = -1752300000023

    engine().enqueue('categories', catTempId, 'create', {
      name: '离线分类Multi',
      type: 'expense',
      currency: 'CNY',
    })
    engine().enqueue('assets', assetTempId, 'create', {
      name: '离线钱包Multi',
      category_id: catTempId,
      currency: 'CNY',
    })
    engine().enqueue('daily_expenses', expTempId, 'create', {
      ...COMPLETE_EXPENSE,
      category_id: catTempId,
      asset_id: assetTempId,
    })

    ;(categoriesApi.create as any).mockResolvedValueOnce({ id: 701 })
    ;(assetsApi.create as any).mockResolvedValueOnce({ id: 802 })
    ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 903 })

    await engine().pushLocal()

    expect(engine().getState().queue.length).toBe(0)
    expect(assetsApi.create).toHaveBeenCalledWith(
      expect.objectContaining({ category_id: 701 }),
      expect.any(Object),
    )
    expect(dailyExpensesApi.create).toHaveBeenCalledWith(
      expect.objectContaining({ category_id: 701, asset_id: 802 }),
      expect.any(Object),
    )
    expect(
      rowsFrom(query('SELECT id, category_id, asset_id FROM daily_expenses WHERE id = 903')),
    ).toEqual([{ id: 903, category_id: 701, asset_id: 802 }])
  })

  it('skips only the failing record and its dependents on HTTP 500 while pushing unrelated items', async () => {
    const parentTempId = -1752300000031
    const childTempId = -1752300000032
    const unrelatedTempId = -1752300000033

    engine().enqueue('assets', parentTempId, 'create', {
      name: 'Failing Parent',
      category_id: 1,
      currency: 'CNY',
    })
    engine().enqueue('daily_expenses', childTempId, 'create', {
      ...COMPLETE_EXPENSE,
      asset_id: parentTempId,
    })
    engine().enqueue('daily_expenses', unrelatedTempId, 'create', {
      ...COMPLETE_EXPENSE,
      asset_id: 1,
    })

    ;(assetsApi.create as any).mockRejectedValueOnce({
      response: { status: 500, data: { message: 'boom' } },
    })
    ;(dailyExpensesApi.create as any).mockResolvedValueOnce({ id: 995 })

    await engine().pushLocal()

    expect(assetsApi.create).toHaveBeenCalledTimes(1)
    expect(dailyExpensesApi.create).toHaveBeenCalledTimes(1)
    expect(dailyExpensesApi.create).toHaveBeenCalledWith(
      expect.objectContaining({ asset_id: 1 }),
      expect.any(Object),
    )
    const remainingIds = engine()
      .getState()
      .queue.map((q) => q.record_id)
    expect(remainingIds).toEqual([parentTempId, childTempId])
  })
})
