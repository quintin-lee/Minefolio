/**
 * @file IndexedDB 二进制快照持久化适配层
 * @description 替代 ~5MB 上限的 localStorage，直接存储加密后的 Uint8Array 二进制快照，消除 Base64 膨胀与配额瓶颈
 */

const DB_SNAPSHOT_NAME = 'minefolio_local_db_idb'
const DB_SNAPSHOT_STORE = 'snapshots'

export type SnapshotKey = 'primary' | 'locked_backup'

export function isIdbAvailable(): boolean {
  return typeof window !== 'undefined' && Boolean(window.indexedDB)
}

function openSnapshotDb(): Promise<IDBDatabase | null> {
  if (!isIdbAvailable()) {
    return Promise.resolve(null)
  }
  return new Promise((resolve) => {
    try {
      const req = window.indexedDB.open(DB_SNAPSHOT_NAME, 1)
      req.onupgradeneeded = () => {
        const database = req.result
        if (!database.objectStoreNames.contains(DB_SNAPSHOT_STORE)) {
          database.createObjectStore(DB_SNAPSHOT_STORE)
        }
      }
      req.onsuccess = () => resolve(req.result)
      req.onerror = () => resolve(null)
    } catch {
      resolve(null)
    }
  })
}

export async function idbGetSnapshot(key: SnapshotKey): Promise<unknown | null> {
  const database = await openSnapshotDb()
  if (!database) return null
  return new Promise((resolve) => {
    let settled = false
    let resultVal: unknown | null = null
    const finish = (val: unknown | null) => {
      if (settled) return
      settled = true
      try {
        database.close?.()
      } catch {
        // ignore close errors
      }
      resolve(val)
    }
    try {
      const tx = database.transaction(DB_SNAPSHOT_STORE, 'readonly')
      const store = tx.objectStore(DB_SNAPSHOT_STORE)
      const getReq = store.get(key)
      getReq.onsuccess = () => {
        resultVal = getReq.result ?? null
        finish(resultVal)
      }
      getReq.onerror = () => finish(null)
      tx.oncomplete = () => finish(resultVal)
      tx.onerror = () => finish(null)
      tx.onabort = () => finish(null)
    } catch {
      finish(null)
    }
  })
}

export async function idbPutSnapshot(key: SnapshotKey, value: unknown): Promise<void> {
  const database = await openSnapshotDb()
  if (!database) {
    throw new Error('IndexedDB unavailable for offline database snapshot')
  }
  return new Promise((resolve, reject) => {
    let settled = false
    const finish = (err?: unknown) => {
      if (settled) return
      settled = true
      try {
        database.close?.()
      } catch {
        // ignore close errors
      }
      if (err !== undefined) {
        reject(err)
      } else {
        resolve()
      }
    }
    try {
      const tx = database.transaction(DB_SNAPSHOT_STORE, 'readwrite')
      const store = tx.objectStore(DB_SNAPSHOT_STORE)
      const putReq = store.put(value, key)
      putReq.onerror = () => finish(putReq.error ?? new Error('IndexedDB put failed'))
      tx.oncomplete = () => finish()
      tx.onerror = () =>
        finish(tx.error ?? putReq.error ?? new Error('IndexedDB transaction failed'))
      tx.onabort = () =>
        finish(tx.error ?? putReq.error ?? new Error('IndexedDB transaction aborted'))
    } catch (err) {
      finish(err)
    }
  })
}

export async function idbDeleteSnapshot(key: SnapshotKey): Promise<void> {
  const database = await openSnapshotDb()
  if (!database) return
  return new Promise((resolve) => {
    let settled = false
    const finish = () => {
      if (settled) return
      settled = true
      try {
        database.close?.()
      } catch {
        // ignore close errors
      }
      resolve()
    }
    try {
      const tx = database.transaction(DB_SNAPSHOT_STORE, 'readwrite')
      const store = tx.objectStore(DB_SNAPSHOT_STORE)
      const delReq = store.delete(key)
      delReq.onerror = () => finish()
      tx.oncomplete = () => finish()
      tx.onerror = () => finish()
      tx.onabort = () => finish()
    } catch {
      finish()
    }
  })
}
