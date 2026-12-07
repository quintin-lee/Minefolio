import { describe, it, expect, beforeEach, vi } from 'vitest'
import {
  initLocalDb,
  getDb,
  run,
  query,
  rowsFrom,
  resetLocalDb,
  persist,
  persistAsync,
  flushPersist,
  getLocalDbStatus,
} from '@/db/local'
import { idbGetSnapshot } from '@/db/idb-store'
import { encryptPayload, isEncryptedBinarySnapshot } from '@/utils/crypto-storage'

beforeEach(() => {
  resetLocalDb()
})

// 真实 App 重启语义：重置模块状态（db 置空）但保留 polyfill 的 localStorage，
// 从而验证 persist() → 重新 initLocalDb() 能从 localStorage 恢复数据。
async function reloadDb() {
  vi.resetModules()
  return await import('@/db/local')
}

describe('local db', () => {
  it('creates tables and inserts a daily_expense', async () => {
    await initLocalDb()
    run(
      'INSERT INTO daily_expenses (id, user_id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?,?)',
      [1, 1, 10, 20, 'expense', 12.5, 'CNY', '2026-08-13'],
    )
    const res = query('SELECT * FROM daily_expenses WHERE id = 1')
    const rows = rowsFrom(res)
    expect(rows.length).toBe(1)
    expect(rows[0].amount).toBe(12.5)
    expect(rows[0].__deleted).toBe(0)
  })

  it('soft-deletes without physical removal', async () => {
    await initLocalDb()
    run(
      'INSERT INTO daily_expenses (id, user_id, category_id, asset_id, expense_type, amount, currency, expense_date) VALUES (?,?,?,?,?,?,?,?)',
      [2, 1, 10, 20, 'expense', 5, 'CNY', '2026-08-13'],
    )
    run('UPDATE daily_expenses SET __deleted = 1, updated_at = NULL WHERE id = 2')
    const res = query('SELECT * FROM daily_expenses WHERE id = 2')
    expect(rowsFrom(res)[0].__deleted).toBe(1)
  })

  it('persists and reloads from localStorage', async () => {
    await initLocalDb()
    run('INSERT INTO sync_meta (key, value) VALUES (?,?)', ['last_sync_at', '2026-08-13T00:00:00Z'])
    persist()

    const fresh = await reloadDb()
    await fresh.initLocalDb()
    const res = fresh.query("SELECT value FROM sync_meta WHERE key = 'last_sync_at'")
    expect(fresh.rowsFrom(res)[0].value).toBe('2026-08-13T00:00:00Z')
  })

  it('migrates legacy db to add ledger_id columns to all sync tables', async () => {
    await initLocalDb()
    run('INSERT INTO assets (id, category_id, name, ledger_id) VALUES (?,?,?,?)', [
      101,
      1,
      '测试资产',
      2,
    ])
    run(
      'INSERT INTO transactions (id, asset_id, transaction_type, amount, transaction_date, ledger_id) VALUES (?,?,?,?,?,?)',
      [201, 101, 'income', 50, '2026-11-19', 2],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?)',
      [301, 1, 101, 'expense', 15, '2026-11-19', 2],
    )
    run(
      'INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, ledger_id) VALUES (?,?,?,?,?,?)',
      ['assets', 101, 'create', '{}', '2026-11-19T00:00:00Z', 2],
    )

    const assetRow = rowsFrom(query('SELECT ledger_id FROM assets WHERE id = 101'))[0]
    expect(assetRow.ledger_id).toBe(2)

    const txRow = rowsFrom(query('SELECT ledger_id FROM transactions WHERE id = 201'))[0]
    expect(txRow.ledger_id).toBe(2)

    const expRow = rowsFrom(query('SELECT ledger_id FROM daily_expenses WHERE id = 301'))[0]
    expect(expRow.ledger_id).toBe(2)

    const qRow = rowsFrom(query('SELECT ledger_id FROM sync_queue WHERE record_id = 101'))[0]
    expect(qRow.ledger_id).toBe(2)
  })

  it('migrates legacy sync_queue to add remote_payload without data loss', async () => {
    await initLocalDb()
    // 模拟老库：重建不含 remote_payload 列的 sync_queue 并写入一条待推送项
    getDb().run('DROP TABLE sync_queue')
    getDb().run(`CREATE TABLE sync_queue (
      id            INTEGER PRIMARY KEY AUTOINCREMENT,
      table_name    TEXT NOT NULL,
      record_id     INTEGER NOT NULL,
      ledger_id     INTEGER DEFAULT 0,
      operation     TEXT NOT NULL CHECK(operation IN ('create','update','delete')),
      payload       TEXT NOT NULL,
      local_version TEXT NOT NULL,
      synced        INTEGER DEFAULT 0,
      conflict      INTEGER DEFAULT 0
    )`)
    run(
      'INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version) VALUES (?,?,?,?,?)',
      ['assets', 101, 'create', '{}', '2026-11-19T00:00:00Z'],
    )
    persist()
    await flushPersist()

    const fresh = await reloadDb()
    await fresh.initLocalDb()
    const rows = fresh.rowsFrom(fresh.query('SELECT * FROM sync_queue WHERE record_id = 101'))
    expect(rows.length).toBe(1)
    expect(rows[0].table_name).toBe('assets')
    expect(rows[0].remote_payload).toBeNull()
    // 重复初始化幂等，不重复加列
    await fresh.initLocalDb()
    expect(
      fresh.rowsFrom(fresh.query('SELECT * FROM sync_queue WHERE record_id = 101')).length,
    ).toBe(1)
  })

  it('persists encrypted binary v2 snapshot to IndexedDB without writing plaintext or localStorage blob', async () => {
    await initLocalDb()
    run('INSERT INTO sync_meta (key, value) VALUES (?,?)', ['sec_test', 'v1'])
    persist()
    const immediate = localStorage.getItem('minefolio_local_db')
    expect(immediate?.startsWith('b64:')).not.toBe(true)

    await flushPersist()
    expect(localStorage.getItem('minefolio_local_db')).toBeNull()
    const snap = await idbGetSnapshot('primary')
    expect(isEncryptedBinarySnapshot(snap)).toBe(true)
  })

  it('migrates legacy localStorage enc:v1 snapshot into IndexedDB and removes legacy key', async () => {
    await initLocalDb()
    run('INSERT INTO sync_meta (key, value) VALUES (?,?)', ['migrated_key', 'ok'])
    const legacyEnc = await encryptPayload(getDb().export())
    resetLocalDb()
    await flushPersist()
    localStorage.setItem('minefolio_local_db', legacyEnc)

    const fresh = await reloadDb()
    await fresh.initLocalDb()
    await fresh.flushPersist()

    expect(
      fresh.rowsFrom(fresh.query("SELECT value FROM sync_meta WHERE key = 'migrated_key'"))[0]
        ?.value,
    ).toBe('ok')
    expect(localStorage.getItem('minefolio_local_db')).toBeNull()
    expect(isEncryptedBinarySnapshot(await idbGetSnapshot('primary'))).toBe(true)
  })

  it('coalesces multiple synchronous persist() calls into a single db.export()', async () => {
    await initLocalDb()
    const exportSpy = vi.spyOn(getDb(), 'export')
    persist()
    persist()
    persist()
    await flushPersist()
    expect(exportSpy).toHaveBeenCalledTimes(1)
  })

  it('preserves locked backup and sets decryptFailed when enc:v1 restore fails', async () => {
    const lockedPayload = 'enc:v1:badiv:badcipher'
    localStorage.setItem('minefolio_local_db', lockedPayload)
    await initLocalDb()

    expect(localStorage.getItem('minefolio_local_db_locked_backup')).toBe(lockedPayload)
    expect(getLocalDbStatus().decryptFailed).toBe(true)
    expect(getLocalDbStatus().hasLockedBackup).toBe(true)
  })

  it('adds a missing account_id column to a legacy assets table without losing rows', async () => {
    await initLocalDb()
    getDb().run('DROP TABLE assets')
    getDb().run(`CREATE TABLE assets (
      id INTEGER PRIMARY KEY,
      category_id INTEGER NOT NULL,
      name TEXT NOT NULL,
      currency TEXT DEFAULT 'CNY',
      __deleted INTEGER DEFAULT 0
    )`)
    run('INSERT INTO assets (id, category_id, name) VALUES (?,?,?)', [101, 1, 'legacy asset'])
    persist()
    await flushPersist()

    const fresh = await reloadDb()
    await fresh.initLocalDb()
    const row = fresh.rowsFrom(
      fresh.query('SELECT id, name, account_id FROM assets WHERE id = 101'),
    )[0]
    expect(row.name).toBe('legacy asset')
    expect(row.account_id).toBeNull()
  })

  it('flags quota exhaustion and emits an event when the snapshot cannot be persisted', async () => {
    await initLocalDb()
    run('INSERT INTO sync_meta (key, value) VALUES (?,?)', ['quota', '1'])
    const onQuota = vi.fn()
    window.addEventListener('minefolio:localdb-quota-exceeded', onQuota)
    const originalOpen = window.indexedDB.open.bind(window.indexedDB)
    vi.spyOn(window.indexedDB, 'open').mockImplementation((name: string, version?: number) => {
      const req = originalOpen(name, version)
      if (name !== 'minefolio_local_db_idb') return req
      let userSuccess: ((ev: Event) => void) | null = null
      Object.defineProperty(req, 'onsuccess', {
        configurable: true,
        get: () => userSuccess,
        set: (fn) => {
          userSuccess = (ev: Event) => {
            const fakeDb = req.result as unknown as { transaction: (...a: any[]) => any }
            const origTx = fakeDb.transaction.bind(fakeDb)
            fakeDb.transaction = (storeName: string, mode?: IDBTransactionMode) => {
              const tx = origTx(storeName, mode)
              if (mode === 'readwrite') {
                const origStore = tx.objectStore.bind(tx)
                tx.objectStore = (s: string) => {
                  const store = origStore(s)
                  return {
                    ...store,
                    put() {
                      const putReq: any = {
                        error: new DOMException('quota full', 'QuotaExceededError'),
                        onerror: null,
                        onsuccess: null,
                      }
                      queueMicrotask(() => {
                        putReq.onerror?.()
                        tx.onerror?.()
                      })
                      return putReq
                    },
                  }
                }
              }
              return tx
            }
            fn(ev)
          }
        },
      })
      return req
    })

    try {
      await persistAsync()
      expect(getLocalDbStatus().quotaExceeded).toBe(true)
      expect(onQuota).toHaveBeenCalledTimes(1)
    } finally {
      vi.restoreAllMocks()
      window.removeEventListener('minefolio:localdb-quota-exceeded', onQuota)
    }
  })
})
