/**
 * @file 离线创建获得服务端真实 ID 后的外键与队列依赖重映射工具
 */

import { persist, query, rowsFrom, run } from '@/db/local'
import { isTempId, LEGACY_POSITIVE_TEMP_ID_MIN, parsePayload } from './helpers'
import type { RemapHandlers } from './types'

const DEPENDENT_FK_COLS = [
  'account_id',
  'asset_id',
  'category_id',
  'parent_id',
  'ledger_id',
  'from_asset_id',
  'to_asset_id',
  'linked_asset_id',
  'parent_tx_id',
] as const

/** 资产离线创建获得服务端 ID 后，重映射本地依赖行与后续队列 payload */
export function remapAssetRefs(oldId: number, newId: number, afterQueueId: number): void {
  run('UPDATE daily_expenses SET asset_id = ? WHERE asset_id = ?', [newId, oldId])
  run('UPDATE transactions SET asset_id = ? WHERE asset_id = ?', [newId, oldId])
  run('UPDATE transactions SET linked_asset_id = ? WHERE linked_asset_id = ?', [newId, oldId])
  const queued = rowsFrom(
    query(
      "SELECT id, table_name, payload FROM sync_queue WHERE synced = 0 AND id > ? AND table_name IN ('daily_expenses', 'transactions')",
      [afterQueueId],
    ),
  )
  for (const q of queued) {
    const payload = parsePayload(q.payload)
    const isTx = q.table_name === 'transactions'
    let changed = false
    if (payload.asset_id === oldId) {
      payload.asset_id = newId
      changed = true
    }
    if (isTx && payload.linked_asset_id === oldId) {
      payload.linked_asset_id = newId
      changed = true
    }
    if (changed) {
      run('UPDATE sync_queue SET payload = ? WHERE id = ?', [JSON.stringify(payload), Number(q.id)])
    }
  }
  persist()
}

/** 账户离线创建获得服务端 ID 后，重映射本地 assets.account_id 与后续队列 payload */
export function remapAccountRefs(oldId: number, newId: number, afterQueueId: number): void {
  run('UPDATE assets SET account_id = ? WHERE account_id = ?', [newId, oldId])
  const queued = rowsFrom(
    query(
      "SELECT id, payload FROM sync_queue WHERE synced = 0 AND id > ? AND table_name = 'assets'",
      [afterQueueId],
    ),
  )
  for (const q of queued) {
    const payload = parsePayload(q.payload)
    if (payload.account_id === oldId) {
      payload.account_id = newId
      run('UPDATE sync_queue SET payload = ? WHERE id = ?', [JSON.stringify(payload), Number(q.id)])
    }
  }
  persist()
}

/** 分类离线创建获得服务端 ID 后，重映射父分类引用与依赖行的 category_id */
export function remapCategoryRefs(oldId: number, newId: number, afterQueueId: number): void {
  run('UPDATE categories SET parent_id = ? WHERE parent_id = ?', [newId, oldId])
  run('UPDATE assets SET category_id = ? WHERE category_id = ?', [newId, oldId])
  run('UPDATE transactions SET category_id = ? WHERE category_id = ?', [newId, oldId])
  run('UPDATE daily_expenses SET category_id = ? WHERE category_id = ?', [newId, oldId])
  const queued = rowsFrom(
    query(
      "SELECT id, table_name, payload FROM sync_queue WHERE synced = 0 AND id > ? AND table_name IN ('categories', 'assets', 'transactions', 'daily_expenses')",
      [afterQueueId],
    ),
  )
  for (const q of queued) {
    const payload = parsePayload(q.payload)
    const key = q.table_name === 'categories' ? 'parent_id' : 'category_id'
    if (payload[key] === oldId) {
      payload[key] = newId
      run('UPDATE sync_queue SET payload = ? WHERE id = ?', [JSON.stringify(payload), Number(q.id)])
    }
  }
  persist()
}

/** 标签离线创建获得服务端 ID 后，重映射本地关联表与后续队列 payload.tags */
export function remapTagRefs(oldId: number, newId: number, afterQueueId: number): void {
  // 复合主键冲突时忽略（同一支出已用真实 ID 关联该标签）
  run('UPDATE OR IGNORE expense_tags SET tag_id = ? WHERE tag_id = ?', [newId, oldId])
  run('DELETE FROM expense_tags WHERE tag_id = ?', [oldId])
  const queued = rowsFrom(
    query(
      "SELECT id, payload FROM sync_queue WHERE synced = 0 AND id > ? AND table_name = 'daily_expenses'",
      [afterQueueId],
    ),
  )
  for (const q of queued) {
    const payload = parsePayload(q.payload)
    const tags = payload.tags
    if (Array.isArray(tags)) {
      let changed = false
      const remapped = tags.map((t) => {
        if (t === oldId) {
          changed = true
          return newId
        }
        if (t && typeof t === 'object' && Number((t as Record<string, unknown>).id) === oldId) {
          changed = true
          return { ...(t as Record<string, unknown>), id: newId }
        }
        return t
      })
      if (changed) {
        payload.tags = remapped
        run('UPDATE sync_queue SET payload = ? WHERE id = ?', [
          JSON.stringify(payload),
          Number(q.id),
        ])
      }
    }
  }
  persist()
}

/** 交易离线创建获得服务端 ID 后，重映射子交易（如费用/关联单）的 parent_tx_id */
export function remapTransactionRefs(oldId: number, newId: number, afterQueueId: number): void {
  run('UPDATE transactions SET parent_tx_id = ? WHERE parent_tx_id = ?', [newId, oldId])
  const queued = rowsFrom(
    query(
      "SELECT id, payload FROM sync_queue WHERE synced = 0 AND id > ? AND table_name = 'transactions'",
      [afterQueueId],
    ),
  )
  for (const q of queued) {
    const payload = parsePayload(q.payload)
    if (Number(payload.parent_tx_id) === oldId) {
      payload.parent_tx_id = newId
      run('UPDATE sync_queue SET payload = ? WHERE id = ?', [JSON.stringify(payload), Number(q.id)])
    }
  }
  persist()
}

export function createDefaultRemapHandlers(): RemapHandlers {
  return {
    onAssetRemap: remapAssetRefs,
    onAccountRemap: remapAccountRefs,
    onCategoryRemap: remapCategoryRefs,
    onTagRemap: remapTagRefs,
    onTransactionRemap: remapTransactionRefs,
  }
}

/** 查找依赖失败临时 ID 的后续未冲突队列项 ID，供冲突标记使用 */
export function findDependentQueueIds(
  failedTable: string,
  failedTempId: number,
  afterQueueId: number,
): number[] {
  const candidates = rowsFrom(
    query(
      'SELECT id, table_name, record_id, payload, conflict FROM sync_queue WHERE id > ? AND conflict = 0',
      [afterQueueId],
    ),
  )
  const matchedIds: number[] = []
  for (const cand of candidates) {
    const candId = Number(cand.id)
    const sameRecord =
      String(cand.table_name) === failedTable && Number(cand.record_id) === failedTempId
    let fkMatch = false
    if (!sameRecord) {
      const p = parsePayload(String(cand.payload || '{}'))
      for (const col of DEPENDENT_FK_COLS) {
        if (Number(p[col]) === failedTempId) {
          fkMatch = true
          break
        }
      }
      if (!fkMatch && Array.isArray(p.tags)) {
        fkMatch = p.tags.some(
          (t: unknown) =>
            Number(t) === failedTempId ||
            (Boolean(t && typeof t === 'object') &&
              Number((t as Record<string, unknown>).id) === failedTempId),
        )
      }
    }
    if (sameRecord || fkMatch) {
      matchedIds.push(candId)
    }
  }
  return matchedIds
}

/** 若存在更早创建且尚未获配真实服务端 ID 的父实体（负临时 ID 或历史正临时 ID），则暂缓推送子项以免被误删 */
export function hasPendingParentTempDependency(
  queueId: number,
  tableName: string,
  recordId: number,
  payload: Record<string, unknown>,
): boolean {
  const pendingCreates = rowsFrom(
    query(
      "SELECT table_name, record_id FROM sync_queue WHERE synced = 0 AND operation = 'create' AND id < ?",
      [queueId],
    ),
  )
  if (pendingCreates.length === 0) return false

  const pendingIds = new Set<number>()
  for (const row of pendingCreates) {
    const rid = Number(row.record_id)
    if (!isTempId(rid)) continue
    if (String(row.table_name) === tableName && rid === recordId) {
      return true
    }
    pendingIds.add(rid)
  }
  if (pendingIds.size === 0) return false

  for (const col of DEPENDENT_FK_COLS) {
    const fkVal = Number(payload[col])
    if (isTempId(fkVal) && pendingIds.has(fkVal)) {
      return true
    }
  }

  if (Array.isArray(payload.tags)) {
    for (const tag of payload.tags) {
      const tid =
        typeof tag === 'number' || typeof tag === 'string'
          ? Number(tag)
          : tag && typeof tag === 'object'
            ? Number((tag as Record<string, unknown>).id)
            : NaN
      if (isTempId(tid) && pendingIds.has(tid)) {
        return true
      }
    }
  }

  return false
}

function allocateMigratedNegativeId(tableName: string, oldId: number): number {
  let candidate = -Math.max(1, Math.abs(oldId))
  while (
    rowsFrom(query(`SELECT id FROM ${tableName} WHERE id = ? LIMIT 1`, [candidate])).length > 0 ||
    rowsFrom(query('SELECT id FROM sync_queue WHERE record_id = ? LIMIT 1', [candidate])).length > 0
  ) {
    candidate -= 1
  }
  return candidate
}

/** 将历史遗留的正时间戳临时 ID（>= 1e12）统一迁移为负临时 ID，并同步更新本地表外键与后续队列 */
export function migrateLegacyPositiveTempIds(
  registeredTables: Set<string>,
  remapHandlers: RemapHandlers | null,
): number {
  const legacyCreates = rowsFrom(
    query(
      "SELECT id, table_name, record_id FROM sync_queue WHERE synced = 0 AND operation = 'create' AND record_id >= ? ORDER BY id ASC",
      [LEGACY_POSITIVE_TEMP_ID_MIN],
    ),
  )
  let migrated = 0
  for (const row of legacyCreates) {
    const queueId = Number(row.id)
    const tableName = String(row.table_name)
    const oldId = Number(row.record_id)
    if (!registeredTables.has(tableName) || !(oldId >= LEGACY_POSITIVE_TEMP_ID_MIN)) continue

    const newId = allocateMigratedNegativeId(tableName, oldId)
    run(`UPDATE ${tableName} SET id = ? WHERE id = ?`, [newId, oldId])
    run('UPDATE sync_queue SET record_id = ? WHERE table_name = ? AND record_id = ? AND id >= ?', [
      newId,
      tableName,
      oldId,
      queueId,
    ])
    if (tableName === 'assets') {
      remapHandlers?.onAssetRemap(oldId, newId, queueId)
    } else if (tableName === 'accounts') {
      remapHandlers?.onAccountRemap(oldId, newId, queueId)
    } else if (tableName === 'categories') {
      remapHandlers?.onCategoryRemap?.(oldId, newId, queueId)
    } else if (tableName === 'tags') {
      remapHandlers?.onTagRemap?.(oldId, newId, queueId)
    } else if (tableName === 'daily_expenses') {
      run('UPDATE OR IGNORE expense_tags SET expense_id = ? WHERE expense_id = ?', [newId, oldId])
      run('DELETE FROM expense_tags WHERE expense_id = ?', [oldId])
    } else if (tableName === 'transactions') {
      remapHandlers?.onTransactionRemap?.(oldId, newId, queueId)
    }
    migrated += 1
  }
  if (migrated > 0) {
    persist()
  }
  return migrated
}
