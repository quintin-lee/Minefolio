/**
 * @file 离线创建获得服务端真实 ID 后的表驱动外键与队列依赖重映射引擎
 */

import { persist, query, rowsFrom, run } from '@/db/local'
import { isTempId, LEGACY_POSITIVE_TEMP_ID_MIN, parsePayload } from './helpers'
import type { SyncTableDef } from './types'

const STATIC_SCALAR_FK_KEYS = ['ledger_id', 'from_asset_id', 'to_asset_id'] as const
const DEFAULT_SCALAR_FK_KEYS = [
  'account_id',
  'asset_id',
  'category_id',
  'parent_id',
  'linked_asset_id',
  'parent_tx_id',
] as const
const DEFAULT_ARRAY_FK_KEYS = ['tags'] as const

type QueueRewriteRule = { kind: 'scalar'; key: string } | { kind: 'array'; key: string }

function toNumericId(value: unknown): number {
  if (value === null || value === undefined || value === '' || typeof value === 'boolean') {
    return NaN
  }
  const num = Number(value)
  return Number.isFinite(num) ? num : NaN
}

function matchesId(value: unknown, targetId: number): boolean {
  return toNumericId(value) === targetId
}

/** 从已注册表声明中汇总所有标量外键字段与数组外键字段 */
export function collectDependencyKeys(tables?: Iterable<SyncTableDef>): {
  scalarKeys: Set<string>
  arrayKeys: Set<string>
} {
  const scalarKeys = new Set<string>(STATIC_SCALAR_FK_KEYS)
  const arrayKeys = new Set<string>()

  if (tables) {
    for (const def of tables) {
      for (const ref of def.references ?? []) {
        if (ref.kind === 'scalar') {
          scalarKeys.add(ref.payloadKey ?? ref.column)
        } else if (ref.queueArrayKey) {
          arrayKeys.add(ref.queueArrayKey)
        }
      }
    }
  } else {
    for (const key of DEFAULT_SCALAR_FK_KEYS) scalarKeys.add(key)
    for (const key of DEFAULT_ARRAY_FK_KEYS) arrayKeys.add(key)
  }

  return { scalarKeys, arrayKeys }
}

function remapArrayItems(
  items: unknown[],
  oldId: number,
  newId: number,
): { remapped: unknown[]; changed: boolean } {
  let changed = false
  const remapped = items.map((entry) => {
    if (matchesId(entry, oldId)) {
      changed = true
      return newId
    }
    if (
      entry &&
      typeof entry === 'object' &&
      matchesId((entry as Record<string, unknown>).id, oldId)
    ) {
      changed = true
      return { ...(entry as Record<string, unknown>), id: newId }
    }
    return entry
  })
  return { remapped, changed }
}

/**
 * 依据表的声明式 references，通用地将旧临时 ID 重映射到真实服务端 ID
 * （同时更新本地 SQL 依赖行、多对多关联表及后续未同步队列项的 payload）。
 */
export function remapEntityRefs(
  def: SyncTableDef | undefined,
  oldId: number,
  newId: number,
  afterQueueId: number,
): void {
  if (def?.onRemap) {
    def.onRemap(oldId, newId, afterQueueId)
    return
  }

  const rulesByQueueTable = new Map<string, QueueRewriteRule[]>()
  const addRule = (tableName: string, rule: QueueRewriteRule) => {
    const list = rulesByQueueTable.get(tableName) ?? []
    list.push(rule)
    rulesByQueueTable.set(tableName, list)
  }

  for (const ref of def?.references ?? []) {
    if (ref.kind === 'scalar') {
      run(`UPDATE ${ref.table} SET ${ref.column} = ? WHERE ${ref.column} = ?`, [newId, oldId])
      addRule(ref.table, { kind: 'scalar', key: ref.payloadKey ?? ref.column })
    } else {
      // 复合主键冲突时忽略（同一主实体已用真实 ID 关联）
      run(`UPDATE OR IGNORE ${ref.joinTable} SET ${ref.column} = ? WHERE ${ref.column} = ?`, [
        newId,
        oldId,
      ])
      run(`DELETE FROM ${ref.joinTable} WHERE ${ref.column} = ?`, [oldId])
      if (ref.queueTable && ref.queueArrayKey) {
        addRule(ref.queueTable, { kind: 'array', key: ref.queueArrayKey })
      }
    }
  }

  if (rulesByQueueTable.size > 0) {
    const queueTables = Array.from(rulesByQueueTable.keys())
    const placeholders = queueTables.map(() => '?').join(', ')
    const queued = rowsFrom(
      query(
        `SELECT id, table_name, payload FROM sync_queue WHERE synced = 0 AND id > ? AND table_name IN (${placeholders})`,
        [afterQueueId, ...queueTables],
      ),
    )
    for (const q of queued) {
      const rules = rulesByQueueTable.get(String(q.table_name))
      if (!rules) continue
      const payload = parsePayload(q.payload)
      let changed = false
      for (const rule of rules) {
        if (rule.kind === 'scalar') {
          if (matchesId(payload[rule.key], oldId)) {
            payload[rule.key] = newId
            changed = true
          }
        } else {
          const arr = payload[rule.key]
          if (Array.isArray(arr)) {
            const result = remapArrayItems(arr, oldId, newId)
            if (result.changed) {
              payload[rule.key] = result.remapped
              changed = true
            }
          }
        }
      }
      if (changed) {
        run('UPDATE sync_queue SET payload = ? WHERE id = ?', [
          JSON.stringify(payload),
          Number(q.id),
        ])
      }
    }
  }

  persist()
}

/** 查找依赖失败临时 ID 的后续未冲突队列项 ID，供冲突标记使用 */
export function findDependentQueueIds(
  failedTable: string,
  failedTempId: number,
  afterQueueId: number,
  tables?: Iterable<SyncTableDef>,
): number[] {
  const { scalarKeys, arrayKeys } = collectDependencyKeys(tables)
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
      String(cand.table_name) === failedTable && matchesId(cand.record_id, failedTempId)
    let fkMatch = false
    if (!sameRecord) {
      const p = parsePayload(String(cand.payload || '{}'))
      for (const key of scalarKeys) {
        if (matchesId(p[key], failedTempId)) {
          fkMatch = true
          break
        }
      }
      if (!fkMatch) {
        for (const key of arrayKeys) {
          const arr = p[key]
          if (!Array.isArray(arr)) continue
          fkMatch = arr.some(
            (t: unknown) =>
              matchesId(t, failedTempId) ||
              (Boolean(t && typeof t === 'object') &&
                matchesId((t as Record<string, unknown>).id, failedTempId)),
          )
          if (fkMatch) break
        }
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
  tables?: Iterable<SyncTableDef>,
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
    const rid = toNumericId(row.record_id)
    if (!isTempId(rid)) continue
    if (String(row.table_name) === tableName && rid === recordId) {
      return true
    }
    pendingIds.add(rid)
  }
  if (pendingIds.size === 0) return false

  const { scalarKeys, arrayKeys } = collectDependencyKeys(tables)
  for (const key of scalarKeys) {
    const fkVal = toNumericId(payload[key])
    if (isTempId(fkVal) && pendingIds.has(fkVal)) {
      return true
    }
  }

  for (const key of arrayKeys) {
    const arr = payload[key]
    if (!Array.isArray(arr)) continue
    for (const item of arr) {
      const id =
        typeof item === 'number' || typeof item === 'string'
          ? toNumericId(item)
          : item && typeof item === 'object'
            ? toNumericId((item as Record<string, unknown>).id)
            : NaN
      if (isTempId(id) && pendingIds.has(id)) {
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
export function migrateLegacyPositiveTempIds(registeredTables: Map<string, SyncTableDef>): number {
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
    const def = registeredTables.get(tableName)
    if (!def || !(oldId >= LEGACY_POSITIVE_TEMP_ID_MIN)) continue

    const newId = allocateMigratedNegativeId(tableName, oldId)
    run(`UPDATE ${tableName} SET id = ? WHERE id = ?`, [newId, oldId])
    run('UPDATE sync_queue SET record_id = ? WHERE table_name = ? AND record_id = ? AND id >= ?', [
      newId,
      tableName,
      oldId,
      queueId,
    ])
    remapEntityRefs(def, oldId, newId, queueId)
    migrated += 1
  }
  if (migrated > 0) {
    persist()
  }
  return migrated
}
