/**
 * @file 离线同步本地 SQLite 读写与时间解析辅助函数
 */

import { persist, query, rowsFrom, run } from '@/db/local'
import { TABLE_COLUMNS } from '@/db/schema'
import type { SqlValue } from '@/types/mobile'
import type { ChildJoinSpec, SyncOperation, SyncTableDef } from './types'

/** 统一解析后端无时区后缀的 UTC 时间字符串 */
export const LEGACY_POSITIVE_TEMP_ID_MIN = 1_000_000_000_000

/** 判断 ID 是否为历史正时间戳临时 ID */
export function isLegacyPositiveTempId(id: unknown): boolean {
  return typeof id === 'number' && Number.isSafeInteger(id) && id >= LEGACY_POSITIVE_TEMP_ID_MIN
}

/** 统一临时 ID 判定：负临时 ID 或历史正时间戳临时 ID */
export function isTempId(id: unknown): boolean {
  return (
    typeof id === 'number' &&
    Number.isSafeInteger(id) &&
    (id < 0 || id >= LEGACY_POSITIVE_TEMP_ID_MIN)
  )
}

export function parseSyncTimestamp(ts: unknown): number {
  if (!ts || typeof ts !== 'string') return 0
  const trimmed = ts.trim()
  if (!trimmed) return 0
  let normalized = trimmed
  if (/^\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}:\d{2}(\.\d+)?$/.test(trimmed)) {
    normalized = trimmed.replace(' ', 'T') + 'Z'
  }
  const ms = Date.parse(normalized)
  return Number.isNaN(ms) ? 0 : ms
}

export function parsePayload(raw: unknown): Record<string, unknown> {
  try {
    return JSON.parse(String(raw)) as Record<string, unknown>
  } catch {
    return {}
  }
}

export function parseRemotePayload(raw: unknown): Record<string, unknown> | undefined {
  if (raw === null || raw === undefined || raw === '') return undefined
  try {
    return JSON.parse(String(raw)) as Record<string, unknown>
  } catch {
    return undefined
  }
}

/** 递归展平分类树，确保各级子分类进入本地 SQLite 且不被差异清理误删 */
export function flattenCategoryTree(nodes: Record<string, unknown>[]): Record<string, unknown>[] {
  const flat: Record<string, unknown>[] = []
  const visited = new Set<number>()
  const visit = (items: unknown[]) => {
    for (const item of items) {
      if (!item || typeof item !== 'object') continue
      const row = item as Record<string, unknown>
      if (row.id !== undefined && row.id !== null) {
        const id = Number(row.id)
        if (visited.has(id)) continue
        visited.add(id)
      }
      const { children, ...rest } = row
      flat.push(rest)
      if (Array.isArray(children) && children.length > 0) {
        visit(children)
      }
    }
  }
  visit(nodes)
  return flat
}

/** 同步日常收支的本地 expense_tags 关联表 */
export function syncLocalExpenseTags(expenseId: number, rawTags: unknown): void {
  let tagList: unknown = rawTags
  if (typeof tagList === 'string') {
    try {
      tagList = JSON.parse(tagList)
    } catch {
      return
    }
  }
  if (!Array.isArray(tagList)) return
  run('DELETE FROM expense_tags WHERE expense_id = ?', [expenseId])
  for (const item of tagList) {
    const itemObj = item && typeof item === 'object' ? (item as Record<string, unknown>) : null
    let tagId = typeof item === 'number' ? item : Number(itemObj?.id || 0)
    if (tagId === 0 && itemObj && typeof itemObj.name === 'string') {
      const match = rowsFrom(
        query('SELECT id FROM tags WHERE name = ? AND __deleted = 0 LIMIT 1', [
          String(itemObj.name),
        ]),
      )[0]
      if (match?.id) tagId = Number(match.id)
    }
    if (Number.isSafeInteger(tagId) && tagId !== 0) {
      run('INSERT OR REPLACE INTO expense_tags (expense_id, tag_id, __deleted) VALUES (?, ?, 0)', [
        expenseId,
        tagId,
      ])
    }
  }
}

function resolveChildJoins(table: string, tableDef?: SyncTableDef): readonly ChildJoinSpec[] {
  if (tableDef?.childJoins) return tableDef.childJoins
  if (!tableDef && table === 'daily_expenses') {
    return [{ joinTable: 'expense_tags', ownerColumn: 'expense_id' }]
  }
  return []
}

/** 物理删除本地行及其声明的从属关联表记录 */
export function deleteLocalRowWithJoins(
  table: string,
  recordId: number,
  tableDef?: SyncTableDef,
): void {
  for (const join of resolveChildJoins(table, tableDef)) {
    run(`DELETE FROM ${join.joinTable} WHERE ${join.ownerColumn} = ?`, [recordId])
  }
  run(`DELETE FROM ${table} WHERE id = ?`, [recordId])
}

/** 取消本地行及其声明的从属关联表记录的软删标记 */
export function restoreLocalRowWithJoins(
  table: string,
  recordId: number,
  tableDef?: SyncTableDef,
): void {
  run(`UPDATE ${table} SET __deleted = 0 WHERE id = ?`, [recordId])
  for (const join of resolveChildJoins(table, tableDef)) {
    run(`UPDATE ${join.joinTable} SET __deleted = 0 WHERE ${join.ownerColumn} = ?`, [recordId])
  }
}

function runAfterLocalWrite(
  table: string,
  recordId: number,
  record: Record<string, unknown>,
  tableDef?: SyncTableDef,
): void {
  if (tableDef?.afterLocalWrite) {
    tableDef.afterLocalWrite(recordId, record)
  } else if (!tableDef && table === 'daily_expenses' && record.tags !== undefined) {
    syncLocalExpenseTags(recordId, record.tags)
  }
}

/** 本地 sqlite upsert（用于入队时写入本地镜像） */
export function writeLocalRow(
  table: string,
  operation: SyncOperation,
  recordId: number,
  payload: Record<string, unknown>,
  tableDef?: SyncTableDef,
): void {
  if (operation === 'delete') {
    run(`UPDATE ${table} SET __deleted = 1 WHERE id = ?`, [recordId])
    for (const join of resolveChildJoins(table, tableDef)) {
      run(`UPDATE ${join.joinTable} SET __deleted = 1 WHERE ${join.ownerColumn} = ?`, [recordId])
    }
    persist()
    return
  }
  const allowed = TABLE_COLUMNS[table]
  const cols = Object.keys(payload).filter(
    (k) =>
      k !== '__deleted' &&
      k !== 'id' &&
      (!allowed || allowed.includes(k)) &&
      payload[k] !== undefined,
  )
  if (cols.length > 0) {
    const toSqlVal = (v: unknown): SqlValue =>
      typeof v === 'boolean' ? (v ? 1 : 0) : (v as SqlValue)
    const placeholders = cols.map(() => '?').join(', ')
    const updates = cols.map((c) => `${c} = ?`).join(', ')
    run(
      `INSERT INTO ${table} (${cols.join(', ')}, id, __deleted) VALUES (${placeholders}, ?, 0)
       ON CONFLICT(id) DO UPDATE SET ${updates}, __deleted = 0`,
      [
        ...cols.map((c) => toSqlVal(payload[c])),
        recordId,
        ...cols.map((c) => toSqlVal(payload[c])),
      ],
    )
  }
  runAfterLocalWrite(table, recordId, payload, tableDef)
  persist()
}

/** 从远端拉取的完整记录写入本地 sqlite */
export function upsertLocalRow(
  table: string,
  record: Record<string, unknown>,
  tableDef?: SyncTableDef,
): void {
  const allowed = TABLE_COLUMNS[table]
  const cols = Object.keys(record).filter(
    (k) => k !== '__deleted' && (!allowed || allowed.includes(k)) && record[k] !== undefined,
  )
  if (cols.length > 0) {
    const toSqlVal = (v: unknown): SqlValue =>
      typeof v === 'boolean' ? (v ? 1 : 0) : (v as SqlValue)
    const placeholders = cols.map(() => '?').join(', ')
    const updates = cols.map((c) => `${c} = ?`).join(', ')
    run(
      `INSERT INTO ${table} (${cols.join(', ')}, __deleted) VALUES (${placeholders}, 0)
       ON CONFLICT(id) DO UPDATE SET ${updates}, __deleted = 0`,
      [...cols.map((c) => toSqlVal(record[c])), ...cols.map((c) => toSqlVal(record[c]))],
    )
  }
  if (record.id !== undefined && record.id !== null) {
    runAfterLocalWrite(table, Number(record.id), record, tableDef)
  }
}
