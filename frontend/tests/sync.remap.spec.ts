import { describe, it, expect, beforeEach, vi } from 'vitest'
import { initLocalDb, query, run, rowsFrom, resetLocalDb } from '@/db/local'
import {
  remapEntityRefs,
  hasPendingParentTempDependency,
  findDependentQueueIds,
  collectDependencyKeys,
  migrateLegacyPositiveTempIds,
} from '@/sync/remap'
import { LEGACY_POSITIVE_TEMP_ID_MIN } from '@/sync/helpers'
import type { SyncTableDef, SyncOperation } from '@/sync/types'

function enqueue(
  id: number,
  tableName: string,
  recordId: number,
  payload: Record<string, unknown>,
  opts: { operation?: SyncOperation; synced?: number; conflict?: number } = {},
): void {
  const { operation = 'update', synced = 0, conflict = 0 } = opts
  run(
    `INSERT INTO sync_queue (id, table_name, record_id, operation, payload, local_version, synced, conflict)
     VALUES (?, ?, ?, ?, ?, '2026-01-01T00:00:00.000Z', ?, ?)`,
    [id, tableName, recordId, operation, JSON.stringify(payload), synced, conflict],
  )
}

function queuePayload(id: number): Record<string, unknown> {
  const rows = rowsFrom(query('SELECT payload FROM sync_queue WHERE id = ?', [id]))
  return JSON.parse(String(rows[0]?.payload ?? '{}'))
}

beforeEach(async () => {
  vi.clearAllMocks()
  localStorage.clear()
  resetLocalDb()
  await initLocalDb()
})

describe('remapEntityRefs', () => {
  const assetsDef: SyncTableDef = {
    table: 'assets',
    api: {},
    references: [
      { kind: 'scalar', table: 'daily_expenses', column: 'asset_id', payloadKey: 'asset_id' },
    ],
  }

  it('rewrites local scalar FK rows and later queue payloads only (scalar segment)', () => {
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, amount, expense_date) VALUES (?, ?, ?, ?, ?)',
      [10, 5, -1, 12, '2026-01-02'],
    )
    enqueue(1, 'daily_expenses', -1, { asset_id: -1, category_id: 5 }, { operation: 'create' })
    enqueue(2, 'daily_expenses', 10, { asset_id: -1 })
    enqueue(3, 'transactions', 20, { asset_id: -1 })

    remapEntityRefs(assetsDef, -1, 88, 1)

    // local table FK updated
    expect(rowsFrom(query('SELECT asset_id FROM daily_expenses WHERE id = 10'))[0]?.asset_id).toBe(
      88,
    )
    // strictly id > afterQueueId is rewritten
    expect(queuePayload(2).asset_id).toBe(88)
    // boundary: id === afterQueueId untouched
    expect(queuePayload(1).asset_id).toBe(-1)
    // tables not in the reference rules untouched
    expect(queuePayload(3).asset_id).toBe(-1)
  })

  it('rewrites local transfers rows and later transfers payloads when assets gain real ids', () => {
    const def: SyncTableDef = {
      table: 'assets',
      api: {},
      references: [
        { kind: 'scalar', table: 'transfers', column: 'from_asset_id' },
        { kind: 'scalar', table: 'transfers', column: 'to_asset_id' },
      ],
    }
    run(
      'INSERT INTO transfers (id, from_asset_id, to_asset_id, amount, transfer_date) VALUES (?, ?, ?, ?, ?)',
      [10, -1, 20, 100, '2026-01-02'],
    )
    enqueue(1, 'transfers', -10, { from_asset_id: -1, to_asset_id: 20 }, { operation: 'create' })
    enqueue(2, 'transfers', 10, { from_asset_id: -1, to_asset_id: 20 }, { operation: 'create' })

    remapEntityRefs(def, -1, 88, 1)

    const row = rowsFrom(query('SELECT from_asset_id, to_asset_id FROM transfers WHERE id = 10'))[0]
    expect(row).toEqual({ from_asset_id: 88, to_asset_id: 20 })
    expect(queuePayload(2).from_asset_id).toBe(88)
    // boundary: id === afterQueueId untouched
    expect(queuePayload(1).from_asset_id).toBe(-1)
  })

  it('ignores composite-PK conflicts in UPDATE OR IGNORE and purges stale join rows (join segment)', () => {
    const tagsDef: SyncTableDef = {
      table: 'tags',
      api: {},
      references: [
        {
          kind: 'join',
          joinTable: 'expense_tags',
          column: 'tag_id',
          queueTable: 'daily_expenses',
          queueArrayKey: 'tags',
        },
      ],
    }
    run('INSERT INTO expense_tags (expense_id, tag_id) VALUES (?, ?)', [1, -1])
    run('INSERT INTO expense_tags (expense_id, tag_id) VALUES (?, ?)', [1, 99])
    run('INSERT INTO expense_tags (expense_id, tag_id) VALUES (?, ?)', [2, -1])
    run('INSERT INTO expense_tags (expense_id, tag_id) VALUES (?, ?)', [3, -1])

    remapEntityRefs(tagsDef, -1, 99, 0)

    const ids = rowsFrom(query('SELECT tag_id FROM expense_tags ORDER BY tag_id, expense_id')).map(
      (r) => r.tag_id,
    )
    // no stale -1 rows; (1,99) was IGNOREd by the composite PK then the stale (1,-1) deleted
    expect(ids).toEqual([99, 99, 99])
    const single = rowsFrom(query('SELECT COUNT(*) AS c FROM expense_tags WHERE expense_id = 1'))
    expect(single[0]?.c).toBe(1)
  })

  it('rewrites queue payload arrays (numbers and {id} objects) for join rules', () => {
    const tagsDef: SyncTableDef = {
      table: 'tags',
      api: {},
      references: [
        {
          kind: 'join',
          joinTable: 'expense_tags',
          column: 'tag_id',
          queueTable: 'daily_expenses',
          queueArrayKey: 'tags',
        },
      ],
    }
    run('INSERT INTO expense_tags (expense_id, tag_id) VALUES (?, ?)', [1, -1])
    enqueue(1, 'daily_expenses', 1, { tags: [-1, { id: -1 }, 7] }, { operation: 'create' })
    enqueue(2, 'daily_expenses', 2, { tags: [5] })
    enqueue(3, 'daily_expenses', 3, { note: 'no tags key' })

    remapEntityRefs(tagsDef, -1, 99, 0)

    expect(queuePayload(1).tags).toEqual([99, { id: 99 }, 7])
    expect(queuePayload(2).tags).toEqual([5])
    expect(queuePayload(3)).toEqual({ note: 'no tags key' })
  })

  it('delegates to onRemap hooks and skips built-in SQL rewrites', () => {
    const onRemap = vi.fn()
    const def: SyncTableDef = { table: 'categories', api: {}, onRemap }
    enqueue(1, 'daily_expenses', 1, { category_id: -5 })

    remapEntityRefs(def, -5, 60, 1)

    expect(onRemap).toHaveBeenCalledWith(-5, 60, 1)
    expect(queuePayload(1).category_id).toBe(-5)
  })

  it('is a no-op (except persist) when the table has no definition', () => {
    enqueue(1, 'daily_expenses', 1, { asset_id: -1 })
    expect(() => remapEntityRefs(undefined, -1, 88, 0)).not.toThrow()
    expect(queuePayload(1).asset_id).toBe(-1)
  })
})

describe('hasPendingParentTempDependency', () => {
  it('returns true when an earlier pending create on the same table+temp record exists', () => {
    enqueue(3, 'daily_expenses', -100, {}, { operation: 'create' })
    expect(hasPendingParentTempDependency(5, 'daily_expenses', -100, {})).toBe(true)
    // same table but a real (non-temp) record id is not tracked as a pending parent
    enqueue(4, 'daily_expenses', 200, {}, { operation: 'create' })
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 200, {})).toBe(false)
  })

  it('returns true when a scalar FK points at an earlier pending temp create', () => {
    enqueue(1, 'categories', -1, {}, { operation: 'create' })
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 100, { category_id: -1 })).toBe(true)
  })

  it('returns true when a tags array holds an earlier pending temp create ({id} or scalar)', () => {
    enqueue(1, 'tags', -2, {}, { operation: 'create' })
    expect(
      hasPendingParentTempDependency(5, 'daily_expenses', 100, { tags: [{ id: -2 }, 7] }),
    ).toBe(true)
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 100, { tags: [-2] })).toBe(true)
  })

  it('returns false for real (non-temp) FK values and for temp ids with no pending create', () => {
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 100, { category_id: 1 })).toBe(false)
    enqueue(1, 'categories', -9, {}, { operation: 'create' })
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 100, { category_id: -1 })).toBe(
      false,
    )
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 100, { category_id: 1 })).toBe(false)
  })

  it('ignores pending creates that are synced already or queued after the child', () => {
    enqueue(1, 'categories', -8, {}, { operation: 'create', synced: 1 })
    enqueue(10, 'categories', -7, {}, { operation: 'create' })
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 1, { category_id: -8 })).toBe(false)
    expect(hasPendingParentTempDependency(5, 'daily_expenses', 1, { category_id: -7 })).toBe(false)
  })

  it('treats legacy positive temp ids (>= 1e12) as pending parents', () => {
    enqueue(1, 'assets', LEGACY_POSITIVE_TEMP_ID_MIN, {}, { operation: 'create' })
    expect(
      hasPendingParentTempDependency(5, 'daily_expenses', 100, {
        asset_id: LEGACY_POSITIVE_TEMP_ID_MIN,
      }),
    ).toBe(true)
  })

  it('respects the declared reference keys when explicit tables are supplied', () => {
    const def: SyncTableDef = {
      table: 'categories',
      api: {},
      references: [
        {
          kind: 'scalar',
          table: 'daily_expenses',
          column: 'expense_category_id',
          payloadKey: 'expense_category_id',
        },
        {
          kind: 'join',
          joinTable: 'expense_chips',
          column: 'chip_id',
          queueTable: 'daily_expenses',
          queueArrayKey: 'chips',
        },
      ],
    }
    enqueue(1, 'categories', -1, {}, { operation: 'create' })
    enqueue(2, 'tags', -2, {}, { operation: 'create' })
    // declared key matches a pending parent
    expect(
      hasPendingParentTempDependency(5, 'daily_expenses', 100, { expense_category_id: -1 }, [def]),
    ).toBe(true)
    expect(
      hasPendingParentTempDependency(5, 'daily_expenses', 100, { chips: [{ id: -2 }] }, [def]),
    ).toBe(true)
    // default keys (category_id / tags) are NOT in the declared set
    expect(
      hasPendingParentTempDependency(5, 'daily_expenses', 100, { category_id: -1, tags: [-2] }, [
        def,
      ]),
    ).toBe(false)
  })
})

describe('collectDependencyKeys', () => {
  it('falls back to default scalar/array key sets when no tables are given', () => {
    const { scalarKeys, arrayKeys } = collectDependencyKeys()
    expect([...scalarKeys].sort()).toEqual(
      [
        'account_id',
        'asset_id',
        'category_id',
        'from_asset_id',
        'ledger_id',
        'linked_asset_id',
        'parent_id',
        'parent_tx_id',
        'to_asset_id',
      ].sort(),
    )
    expect([...arrayKeys]).toEqual(['tags'])
  })

  it('adds declared payload keys and queueArrayKey on top of the static FK set', () => {
    const def: SyncTableDef = {
      table: 'categories',
      api: {},
      references: [
        {
          kind: 'scalar',
          table: 'daily_expenses',
          column: 'expense_category_id',
          payloadKey: 'expense_category_id',
        },
        {
          kind: 'join',
          joinTable: 'expense_tags',
          column: 'tag_id',
          queueTable: 'daily_expenses',
          queueArrayKey: 'tags',
        },
      ],
    }
    const { scalarKeys, arrayKeys } = collectDependencyKeys([def])
    expect(scalarKeys.has('expense_category_id')).toBe(true)
    expect(scalarKeys.has('ledger_id')).toBe(true)
    // join refs without payloadKey do not add scalar keys
    expect(scalarKeys.has('tag_id')).toBe(false)
    expect([...arrayKeys]).toEqual(['tags'])
  })
})

describe('findDependentQueueIds', () => {
  it('collects later conflict-free queue items matching the record, scalar FKs, or array FKs', () => {
    enqueue(2, 'categories', -1, {})
    enqueue(3, 'daily_expenses', 11, { category_id: -1 })
    enqueue(4, 'daily_expenses', 12, { tags: [{ id: -1 }] })
    enqueue(5, 'daily_expenses', 13, { asset_id: 2 })
    enqueue(1, 'daily_expenses', 14, { category_id: -1 }) // not id > afterQueueId
    enqueue(6, 'daily_expenses', 15, { category_id: -1 }, { conflict: 1 })

    expect(findDependentQueueIds('categories', -1, 1)).toEqual([2, 3, 4])
  })

  it('returns empty when nothing depends on the failed temp id', () => {
    enqueue(2, 'daily_expenses', 11, { asset_id: 3 })
    expect(findDependentQueueIds('categories', -1, 1)).toEqual([])
  })
})

describe('migrateLegacyPositiveTempIds', () => {
  const MIN = LEGACY_POSITIVE_TEMP_ID_MIN
  const assetsDef: SyncTableDef = {
    table: 'assets',
    api: {},
    references: [
      { kind: 'scalar', table: 'daily_expenses', column: 'asset_id', payloadKey: 'asset_id' },
    ],
  }
  const registry = new Map<string, SyncTableDef>([['assets', assetsDef]])

  function insertAsset(id: number, name: string): void {
    run('INSERT INTO assets (id, category_id, name, currency) VALUES (?, ?, ?, ?)', [
      id,
      5,
      name,
      'CNY',
    ])
  }

  it('renames the local row, rewrites the queue record_id, local FKs, and later payloads', () => {
    insertAsset(MIN, 'A')
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, amount, expense_date) VALUES (?, ?, ?, ?, ?)',
      [10, 5, MIN, 12, '2026-01-02'],
    )
    enqueue(1, 'assets', MIN, { name: 'A' }, { operation: 'create' })
    enqueue(2, 'daily_expenses', 10, { asset_id: MIN })

    expect(migrateLegacyPositiveTempIds(registry)).toBe(1)

    // local row renamed to the deterministic negative id
    expect(rowsFrom(query('SELECT name FROM assets WHERE id = ?', [-MIN]))[0]?.name).toBe('A')
    expect(rowsFrom(query('SELECT id FROM assets WHERE id = ?', [MIN]))).toHaveLength(0)
    // queue create now points at the migrated entity
    expect(rowsFrom(query('SELECT record_id FROM sync_queue WHERE id = 1'))[0]?.record_id).toBe(
      -MIN,
    )
    // local FK row rewritten
    expect(rowsFrom(query('SELECT asset_id FROM daily_expenses WHERE id = 10'))[0]?.asset_id).toBe(
      -MIN,
    )
    // later queue payloads rewritten
    expect(queuePayload(2).asset_id).toBe(-MIN)
  })

  it('steps down one per collision when the target negative id already exists locally', () => {
    insertAsset(-MIN, 'B')
    insertAsset(MIN, 'A')
    enqueue(1, 'assets', MIN, {}, { operation: 'create' })

    expect(migrateLegacyPositiveTempIds(registry)).toBe(1)

    expect(rowsFrom(query('SELECT name FROM assets WHERE id = ?', [-MIN - 1]))[0]?.name).toBe('A')
    expect(rowsFrom(query('SELECT name FROM assets WHERE id = ?', [-MIN]))[0]?.name).toBe('B')
    expect(rowsFrom(query('SELECT record_id FROM sync_queue WHERE id = 1'))[0]?.record_id).toBe(
      -MIN - 1,
    )
  })

  it('steps down when the target negative id is already claimed by a sync_queue record', () => {
    insertAsset(MIN, 'A')
    enqueue(1, 'assets', MIN, {}, { operation: 'create' })
    enqueue(2, 'daily_expenses', -MIN, {}, { operation: 'delete' })

    expect(migrateLegacyPositiveTempIds(registry)).toBe(1)

    expect(rowsFrom(query('SELECT record_id FROM sync_queue WHERE id = 1'))[0]?.record_id).toBe(
      -MIN - 1,
    )
    // the pre-existing claim on -MIN is untouched
    expect(rowsFrom(query('SELECT record_id FROM sync_queue WHERE id = 2'))[0]?.record_id).toBe(
      -MIN,
    )
  })

  it('migrates several pending creates in ascending queue order to distinct negative ids', () => {
    insertAsset(MIN, 'A')
    insertAsset(MIN + 1, 'B')
    enqueue(1, 'assets', MIN, {}, { operation: 'create' })
    enqueue(2, 'assets', MIN + 1, {}, { operation: 'create' })

    expect(migrateLegacyPositiveTempIds(registry)).toBe(2)

    expect(rowsFrom(query('SELECT name FROM assets WHERE id = ?', [-MIN]))[0]?.name).toBe('A')
    expect(rowsFrom(query('SELECT name FROM assets WHERE id = ?', [-MIN - 1]))[0]?.name).toBe('B')
    const recs = rowsFrom(
      query('SELECT record_id FROM sync_queue WHERE table_name = ? ORDER BY id', ['assets']),
    ).map((r) => r.record_id)
    expect(recs).toEqual([-MIN, -(MIN + 1)])
  })

  it('skips unregistered tables, below-threshold ids, synced rows, and non-create operations', () => {
    insertAsset(MIN, 'A')
    enqueue(1, 'categories', MIN, {}, { operation: 'create' }) // table has no registered def
    enqueue(2, 'assets', MIN - 1, {}, { operation: 'create' }) // below the legacy threshold
    enqueue(3, 'assets', MIN, {}, { operation: 'create', synced: 1 }) // already synced
    enqueue(4, 'assets', MIN, {}, { operation: 'update' }) // not a create

    expect(migrateLegacyPositiveTempIds(registry)).toBe(0)

    // nothing renamed or rewritten
    expect(rowsFrom(query('SELECT id FROM assets WHERE id = ?', [MIN]))).toHaveLength(1)
    expect(rowsFrom(query('SELECT record_id FROM sync_queue WHERE id = 3'))[0]?.record_id).toBe(MIN)
  })

  it('returns 0 when there are no legacy pending creates', () => {
    enqueue(1, 'assets', MIN, {}, { operation: 'create', synced: 1 })
    expect(migrateLegacyPositiveTempIds(registry)).toBe(0)
  })
})
