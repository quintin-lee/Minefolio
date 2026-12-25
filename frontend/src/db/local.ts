// sql.js (WASM SQLite) wrapper, persisted to IndexedDB (binary AES-256-GCM) with legacy localStorage migration.
import initSqlJs, { type Database, type SqlJsStatic } from 'sql.js'
import { LOCAL_SCHEMA } from './schema'
import type { DbResult, SqlValue } from '@/types/mobile'
import { SQL_WASM_BASE64 } from './generated/sql-wasm-base64'
import {
  encryptPayload,
  decryptPayload,
  encryptBinaryPayload,
  decryptBinaryPayload,
  isEncryptedBinarySnapshot,
} from '@/utils/crypto-storage'
import { isIdbAvailable, idbGetSnapshot, idbPutSnapshot, idbDeleteSnapshot } from './idb-store'

const STORAGE_KEY = 'minefolio_local_db'
const LOCKED_BACKUP_KEY = 'minefolio_local_db_locked_backup'
let db: Database | null = null
let sqlJs: SqlJsStatic | null = null
let sqlJsPromise: Promise<SqlJsStatic> | null = null
let initPromise: Promise<Database> | null = null
let initEpoch = 0
let persistCoalesceSeq = 0
let pendingCoalescePromise: Promise<void> | null = null

export interface LocalDbStatus {
  decryptFailed: boolean
  quotaExceeded: boolean
  lastError: string | null
  hasLockedBackup: boolean
}

const localDbStatus: LocalDbStatus = {
  decryptFailed: false,
  quotaExceeded: false,
  lastError: null,
  hasLockedBackup: false,
}

declare global {
  var __minefolio_persist_queue__: Promise<void> | undefined

  var __minefolio_persist_epoch__: number | undefined
}

function getPersistEpoch(): number {
  if (globalThis.__minefolio_persist_epoch__ === undefined) {
    globalThis.__minefolio_persist_epoch__ = 0
  }
  return globalThis.__minefolio_persist_epoch__
}

export function getLocalDbStatus(): LocalDbStatus {
  const hasBackup =
    localDbStatus.hasLockedBackup ||
    (typeof localStorage !== 'undefined' && Boolean(localStorage.getItem(LOCKED_BACKUP_KEY)))
  return { ...localDbStatus, hasLockedBackup: hasBackup }
}

export async function flushPersist(): Promise<void> {
  if (globalThis.__minefolio_persist_queue__) {
    await globalThis.__minefolio_persist_queue__
  }
}

// base64 -> Uint8Array，把 wasm 内嵌进构建产物，运行时无任何网络请求
function base64ToBytes(b64: string): Uint8Array {
  const bin = atob(b64)
  const bytes = new Uint8Array(bin.length)
  for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i)
  return bytes
}

async function ensureSqlJs(): Promise<SqlJsStatic> {
  if (sqlJs) return sqlJs
  if (!sqlJsPromise) {
    // 直接用内嵌的 wasm 二进制（经 manualChunks 拆入 vendor-sql），浏览器/Capacitor/测试均无网络请求
    sqlJsPromise = initSqlJs({ wasmBinary: base64ToBytes(SQL_WASM_BASE64) })
      .then((instance) => {
        sqlJs = instance
        return instance
      })
      .finally(() => {
        sqlJsPromise = null
      })
  }
  return sqlJsPromise
}

export function nowIso(): string {
  return new Date().toISOString()
}

export async function initLocalDb(): Promise<Database> {
  if (db) return db
  if (initPromise) return initPromise

  const myEpoch = initEpoch
  const task = (async (): Promise<Database> => {
    await flushPersist()
    if (db && myEpoch === initEpoch) return db
    const SQL = await ensureSqlJs()
    let migratedFromLegacy = false
    let nextDb: Database | null = null

    if (isIdbAvailable()) {
      const idbSnap = await idbGetSnapshot('primary')
      if (isEncryptedBinarySnapshot(idbSnap)) {
        try {
          const bytes = await decryptBinaryPayload(idbSnap)
          nextDb = new SQL.Database(bytes)
          localDbStatus.decryptFailed = false
          localDbStatus.lastError = null
        } catch (err) {
          const msg = err instanceof Error ? err.message : String(err)
          console.error(
            '[localDb] Failed to restore database from IndexedDB, backing up locked snapshot before initializing fresh:',
            err,
          )
          localDbStatus.decryptFailed = true
          localDbStatus.lastError = msg
          try {
            const existingBackup = await idbGetSnapshot('locked_backup')
            if (!existingBackup) {
              await idbPutSnapshot('locked_backup', idbSnap)
            }
            localDbStatus.hasLockedBackup = true
          } catch {
            // ignore backup write errors
          }
          nextDb = new SQL.Database()
        }
      }
    }

    if (!nextDb) {
      const saved = typeof localStorage !== 'undefined' ? localStorage.getItem(STORAGE_KEY) : null
      if (saved) {
        try {
          const bytes = await decryptPayload(saved)
          nextDb = new SQL.Database(bytes)
          localDbStatus.decryptFailed = false
          localDbStatus.lastError = null
          migratedFromLegacy = isIdbAvailable()
        } catch (err) {
          const msg = err instanceof Error ? err.message : String(err)
          console.error(
            '[localDb] Failed to restore database from localStorage, backing up locked payload before initializing fresh:',
            err,
          )
          localDbStatus.decryptFailed = true
          localDbStatus.lastError = msg
          if (typeof localStorage !== 'undefined') {
            try {
              if (!localStorage.getItem(LOCKED_BACKUP_KEY)) {
                localStorage.setItem(LOCKED_BACKUP_KEY, saved)
              }
              localDbStatus.hasLockedBackup = true
            } catch {
              // 忽略备份写入配额不足
            }
          }
          nextDb = new SQL.Database()
        }
      } else {
        nextDb = new SQL.Database()
      }
    }

    if (myEpoch !== initEpoch) {
      nextDb.close()
      return initLocalDb()
    }

    // 幂等迁移：新建表 + 旧库补列（CREATE/ALTER 均带 IF NOT EXISTS 语义）
    nextDb.run(LOCAL_SCHEMA)
    migrateColumns(nextDb)
    db = nextDb
    if (migratedFromLegacy) {
      persist()
    }
    return db
  })()

  initPromise = task.finally(() => {
    if (initPromise === task) {
      initPromise = null
    }
  })
  return initPromise
}

/**
 * 旧本地库补列迁移（列已存在时 ALTER 会抛错，捕获后忽略）
 */
export function migrateColumns(database: Database): void {
  const stmts = [
    'ALTER TABLE categories ADD COLUMN ledger_id INTEGER DEFAULT 0',
    'ALTER TABLE assets ADD COLUMN account_id INTEGER',
    'ALTER TABLE assets ADD COLUMN ledger_id INTEGER DEFAULT 0',
    'ALTER TABLE transactions ADD COLUMN ledger_id INTEGER DEFAULT 0',
    'ALTER TABLE transactions ADD COLUMN is_opening INTEGER DEFAULT 0',
    'ALTER TABLE daily_expenses ADD COLUMN ledger_id INTEGER DEFAULT 0',
    'ALTER TABLE sync_queue ADD COLUMN ledger_id INTEGER DEFAULT 0',
    'ALTER TABLE sync_queue ADD COLUMN remote_payload TEXT',
    'ALTER TABLE sync_queue ADD COLUMN idempotency_key TEXT',
    'ALTER TABLE sync_queue ADD COLUMN base_version TEXT',
    "ALTER TABLE assets ADD COLUMN symbol TEXT DEFAULT ''",
    "ALTER TABLE assets ADD COLUMN quote_source TEXT DEFAULT ''",
    'ALTER TABLE assets ADD COLUMN last_sync_at TEXT',
    "ALTER TABLE assets ADD COLUMN cost_method TEXT DEFAULT 'weighted_average'",
    'ALTER TABLE transactions ADD COLUMN parent_tx_id INTEGER',
    'ALTER TABLE transactions ADD COLUMN fx_rate_to_cny REAL DEFAULT 1.0',
    'ALTER TABLE accounts ADD COLUMN updated_at TEXT',
    'ALTER TABLE assets ADD COLUMN updated_at TEXT',
    'ALTER TABLE transactions ADD COLUMN updated_at TEXT',
    'ALTER TABLE daily_expenses ADD COLUMN updated_at TEXT',
    'ALTER TABLE categories ADD COLUMN updated_at TEXT',
    'ALTER TABLE tags ADD COLUMN updated_at TEXT',
  ]
  for (const sql of stmts) {
    try {
      database.run(sql)
    } catch {
      // 列已存在 → 忽略
    }
  }
}

export function getDb(): Database {
  if (!db) throw new Error('localDb not initialized; call initLocalDb() first')
  return db
}

export function query(sql: string, params: SqlValue[] = []): DbResult[] {
  return getDb().exec(sql, params) as DbResult[]
}

export function run(sql: string, params: SqlValue[] = []): void {
  getDb().run(sql, params)
}

function isQuotaExceededError(err: unknown): boolean {
  if (!err || typeof err !== 'object') return false
  const e = err as { name?: string; code?: number }
  return e.name === 'QuotaExceededError' || e.code === 22
}

function hasPersistenceBackend(): boolean {
  return isIdbAvailable() || typeof localStorage !== 'undefined'
}

async function writeEncryptedSnapshot(data: Uint8Array, epoch: number): Promise<void> {
  if (!hasPersistenceBackend()) return
  if (epoch !== getPersistEpoch()) return
  try {
    if (isIdbAvailable()) {
      const snapshot = await encryptBinaryPayload(data)
      if (epoch !== getPersistEpoch()) return
      await idbPutSnapshot('primary', snapshot)
      if (typeof localStorage !== 'undefined') {
        localStorage.removeItem(STORAGE_KEY)
      }
      localDbStatus.quotaExceeded = false
      return
    }
    const encoded = await encryptPayload(data)
    if (epoch !== getPersistEpoch()) return
    localStorage.setItem(STORAGE_KEY, encoded)
    localDbStatus.quotaExceeded = false
  } catch (err) {
    if (epoch !== getPersistEpoch()) return
    const msg = err instanceof Error ? err.message : String(err)
    localDbStatus.lastError = msg
    if (isQuotaExceededError(err)) {
      localDbStatus.quotaExceeded = true
      console.error('[localDb] storage quota exceeded while persisting offline database:', err)
      if (typeof window !== 'undefined') {
        window.dispatchEvent(
          new CustomEvent('minefolio:localdb-quota-exceeded', { detail: { message: msg } }),
        )
      }
    } else {
      console.error('[localDb] Failed to persist SQLite state:', err)
    }
  }
}

function enqueuePersist(data: Uint8Array): Promise<void> {
  const epoch = getPersistEpoch()
  const prev = globalThis.__minefolio_persist_queue__ ?? Promise.resolve()
  const next = prev.catch(() => undefined).then(() => writeEncryptedSnapshot(data, epoch))
  globalThis.__minefolio_persist_queue__ = next
  return next
}

export function persist(): void {
  if (!db || !hasPersistenceBackend()) return
  if (pendingCoalescePromise) return
  const epoch = getPersistEpoch()
  const seq = ++persistCoalesceSeq
  const prev = globalThis.__minefolio_persist_queue__ ?? Promise.resolve()
  // 合并同轮同步连续写入（如 writeLocalRow + SyncEngine.enqueue）为单次导出+加密落盘
  const next = prev
    .catch(() => undefined)
    .then(async () => {
      if (pendingCoalescePromise === next) {
        pendingCoalescePromise = null
      }
      if (!db || epoch !== getPersistEpoch() || seq !== persistCoalesceSeq) return
      try {
        const data = db.export()
        await writeEncryptedSnapshot(data, epoch)
      } catch (err) {
        console.error('[localDb] Failed to export SQLite state:', err)
      }
    })
  pendingCoalescePromise = next
  globalThis.__minefolio_persist_queue__ = next
}

export async function persistAsync(): Promise<void> {
  if (!db || !hasPersistenceBackend()) return
  pendingCoalescePromise = null
  persistCoalesceSeq += 1
  try {
    const data = db.export()
    await enqueuePersist(data)
  } catch (err) {
    console.error('[localDb] Failed to export SQLite state:', err)
  }
}

export function resetLocalDb(): void {
  initEpoch += 1
  initPromise = null
  globalThis.__minefolio_persist_epoch__ = getPersistEpoch() + 1
  pendingCoalescePromise = null
  persistCoalesceSeq += 1
  if (db) {
    db.close()
    db = null
  }
  localDbStatus.decryptFailed = false
  localDbStatus.quotaExceeded = false
  localDbStatus.lastError = null
  localDbStatus.hasLockedBackup = false
  if (typeof localStorage !== 'undefined') {
    localStorage.removeItem(STORAGE_KEY)
    localStorage.removeItem(LOCKED_BACKUP_KEY)
  }
  if (isIdbAvailable()) {
    const prev = globalThis.__minefolio_persist_queue__ ?? Promise.resolve()
    globalThis.__minefolio_persist_queue__ = prev
      .catch(() => undefined)
      .then(() =>
        Promise.all([idbDeleteSnapshot('primary'), idbDeleteSnapshot('locked_backup')]).then(
          () => undefined,
        ),
      )
  }
}

// 将 exec 结果转为对象数组（过滤软删记录由调用方决定）
export function rowsFrom(result: DbResult[]): Record<string, unknown>[] {
  const first = result[0]
  if (!first) return []
  const { columns, values } = first
  return values.map((row) => {
    const obj: Record<string, unknown> = {}
    columns.forEach((c, i) => {
      obj[c] = row[i]
    })
    return obj
  })
}
