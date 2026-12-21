/**
 * @file 离线同步元数据持久化、HTTP 错误提取与冲突丢弃分级恢复逻辑
 */

import { persist, query, rowsFrom, run } from '@/db/local'
import { deleteLocalRowWithJoins, upsertLocalRow } from './helpers'
import {
  AUTH_FAIL_CODE,
  SYNC_META_LAST_SYNC_AT,
  SYNC_META_LAST_SYNC_LEDGER_ID,
  SYNC_META_PENDING_DISCARD_REPAIRS,
  SYNC_META_TABLE_CURSORS,
  type PendingDiscardRepair,
  type SyncTableDef,
  type TableCursor,
} from './types'

export interface SyncMetaState {
  lastSyncAt: string | null
  lastSyncLedgerId: number | null
  tableCursors: Record<string, TableCursor>
  pendingDiscardRepairs: PendingDiscardRepair[]
}

export interface DiscardRepairContext {
  getTableDef(table: string): SyncTableDef | undefined
  isEpochCurrent(): boolean
  getActiveLedgerId(): number
  hasEffectiveCursorForTable(table: string, activeLedgerId: number): boolean
  pullTable(table: string, forceFull: boolean): Promise<boolean>
  removeRepair(repair: PendingDiscardRepair): void
  emitStateChanged(): void
}

export function extractSyncHttpError(err: unknown): {
  code: number
  status: number
  message: string
  remotePayload?: Record<string, unknown>
} {
  const errObj = err && typeof err === 'object' ? (err as Record<string, unknown>) : null
  const resp =
    errObj?.response && typeof errObj.response === 'object'
      ? (errObj.response as Record<string, unknown>)
      : null
  const data =
    resp?.data && typeof resp.data === 'object' ? (resp.data as Record<string, unknown>) : null
  const nestedData =
    data?.data && typeof data.data === 'object' ? (data.data as Record<string, unknown>) : null
  const remoteRaw = nestedData?.remote_payload ?? data?.remote_payload
  return {
    code: Number(data?.code || 0),
    status: Number(resp?.status || 0),
    message: String(data?.message || errObj?.message || '离线数据同步失败'),
    remotePayload:
      remoteRaw && typeof remoteRaw === 'object'
        ? (remoteRaw as Record<string, unknown>)
        : undefined,
  }
}

function readMetaJson<T>(key: string, fallback: T): T {
  const raw = rowsFrom(query('SELECT value FROM sync_meta WHERE key = ?', [key]))[0]?.value
  if (typeof raw !== 'string' || !raw.trim()) return fallback
  try {
    return JSON.parse(raw) as T
  } catch {
    return fallback
  }
}

function writeMetaValue(key: string, value: string): void {
  run('INSERT OR REPLACE INTO sync_meta (key, value) VALUES (?, ?)', [key, value])
}

export function loadSyncMetaState(): SyncMetaState {
  let lastSyncAt: string | null = null
  let lastSyncLedgerId: number | null = null
  const tableCursors: Record<string, TableCursor> = {}
  let pendingDiscardRepairs: PendingDiscardRepair[] = []

  const value = rowsFrom(
    query('SELECT value FROM sync_meta WHERE key = ?', [SYNC_META_LAST_SYNC_AT]),
  )[0]?.value
  if (typeof value === 'string') lastSyncAt = value

  const ledgerRaw = rowsFrom(
    query('SELECT value FROM sync_meta WHERE key = ?', [SYNC_META_LAST_SYNC_LEDGER_ID]),
  )[0]?.value
  if (ledgerRaw !== undefined && ledgerRaw !== null && ledgerRaw !== '') {
    const parsedLedger = Number(ledgerRaw)
    if (!Number.isNaN(parsedLedger)) lastSyncLedgerId = parsedLedger
  }

  const storedCursors = readMetaJson<unknown>(SYNC_META_TABLE_CURSORS, {})
  if (storedCursors && typeof storedCursors === 'object' && !Array.isArray(storedCursors)) {
    for (const [table, entry] of Object.entries(storedCursors as Record<string, unknown>)) {
      if (!entry || typeof entry !== 'object') continue
      const rec = entry as { serverTime?: unknown; ledgerId?: unknown }
      if (typeof rec.serverTime === 'string' && rec.serverTime.trim().length > 0) {
        tableCursors[table] = {
          serverTime: rec.serverTime.trim(),
          ledgerId: Number(rec.ledgerId || 0),
        }
      }
    }
  }

  const storedRepairs = readMetaJson<unknown>(SYNC_META_PENDING_DISCARD_REPAIRS, [])
  if (Array.isArray(storedRepairs)) {
    pendingDiscardRepairs = storedRepairs
      .filter((item): item is PendingDiscardRepair => {
        if (!item || typeof item !== 'object') return false
        const r = item as Record<string, unknown>
        return typeof r.table === 'string' && Number.isFinite(Number(r.recordId))
      })
      .map((r) => ({
        table: r.table,
        recordId: Number(r.recordId),
        ledgerId: Number(r.ledgerId || 0),
      }))
  }

  return { lastSyncAt, lastSyncLedgerId, tableCursors, pendingDiscardRepairs }
}

export function saveTableCursorsMeta(tableCursors: Record<string, TableCursor>): void {
  writeMetaValue(SYNC_META_TABLE_CURSORS, JSON.stringify(tableCursors))
}

export function savePendingDiscardRepairsMeta(repairs: PendingDiscardRepair[]): void {
  writeMetaValue(SYNC_META_PENDING_DISCARD_REPAIRS, JSON.stringify(repairs))
}

export function saveLastSyncMeta(
  at: string,
  ledgerId: number | undefined,
  tableCursors: Record<string, TableCursor>,
): void {
  writeMetaValue(SYNC_META_LAST_SYNC_AT, at)
  if (ledgerId !== undefined) {
    writeMetaValue(SYNC_META_LAST_SYNC_LEDGER_ID, String(ledgerId))
    saveTableCursorsMeta(tableCursors)
  }
}

export function isDiscardedRowRepaired(table: string, recordId: number): boolean {
  const row = rowsFrom(
    query(`SELECT updated_at, __deleted FROM ${table} WHERE id = ?`, [recordId]),
  )[0]
  if (!row) return true
  if (Number(row.__deleted) === 1) return true
  return typeof row.updated_at === 'string' && row.updated_at.trim().length > 0
}

/**
 * 丢弃无远端快照的 update 冲突后，按 3 级策略恢复本地行：
 * 1) 有单条查询接口的表执行 O(1) GET（404/1003 删除本地行）
 * 2) 单表增量拉取并提交该表游标
 * 3) 仅当远端记录早于游标时，对该单表执行全量拉取（不牵连其余表）
 */
export async function repairDiscardedRecord(
  ctx: DiscardRepairContext,
  repair: PendingDiscardRepair,
  options?: { skipIncrementalPull?: boolean },
): Promise<boolean> {
  if (!ctx.isEpochCurrent()) return false
  const def = ctx.getTableDef(repair.table)
  if (!def || isDiscardedRowRepaired(repair.table, repair.recordId)) {
    ctx.removeRepair(repair)
    persist()
    return true
  }

  const activeLedgerId = ctx.getActiveLedgerId()
  const effectiveLedgerId = repair.ledgerId > 0 ? repair.ledgerId : activeLedgerId
  const headers =
    effectiveLedgerId > 0 ? { headers: { 'X-Ledger-Id': String(effectiveLedgerId) } } : undefined

  if (def.api.get) {
    try {
      const res = headers
        ? await def.api.get(repair.recordId, headers)
        : await def.api.get(repair.recordId)
      if (!ctx.isEpochCurrent()) return false
      if (res && typeof res === 'object' && !Array.isArray(res)) {
        const rec = res as Record<string, unknown>
        const rowToSave =
          def.ledgerScoped &&
          effectiveLedgerId > 0 &&
          (rec.ledger_id === undefined || rec.ledger_id === null || Number(rec.ledger_id) === 0)
            ? { ...rec, ledger_id: effectiveLedgerId }
            : rec
        upsertLocalRow(repair.table, { ...rowToSave, id: rowToSave.id ?? repair.recordId }, def)
        ctx.removeRepair(repair)
        persist()
        ctx.emitStateChanged()
        return true
      }
      // 未配置单条 mock 返回 undefined/null 时回退到单表拉取
    } catch (err: unknown) {
      if (!ctx.isEpochCurrent()) return false
      const { code, status } = extractSyncHttpError(err)
      if (code === AUTH_FAIL_CODE) throw err
      if (status === 404 || code === 1003) {
        deleteLocalRowWithJoins(repair.table, repair.recordId, def)
        ctx.removeRepair(repair)
        persist()
        ctx.emitStateChanged()
        return true
      }
      // 非 404/1003 瞬时错误：保留持久化待恢复记录，交由下次 syncNow() 自动重试
      return false
    }
  }

  // 账本已切换时不跨账本拉取单表，保留待恢复记录
  if (repair.ledgerId > 0 && activeLedgerId > 0 && repair.ledgerId !== activeLedgerId) {
    return false
  }

  if (
    !options?.skipIncrementalPull &&
    ctx.hasEffectiveCursorForTable(repair.table, activeLedgerId)
  ) {
    const ok = await ctx.pullTable(repair.table, false)
    if (!ok || !ctx.isEpochCurrent()) return false
    if (isDiscardedRowRepaired(repair.table, repair.recordId)) {
      ctx.removeRepair(repair)
      persist()
      ctx.emitStateChanged()
      return true
    }
  }

  const fullOk = await ctx.pullTable(repair.table, true)
  if (!fullOk || !ctx.isEpochCurrent()) return false
  ctx.removeRepair(repair)
  persist()
  ctx.emitStateChanged()
  return true
}

export async function drainPendingDiscardRepairs(
  ctx: DiscardRepairContext,
  repairs: readonly PendingDiscardRepair[],
): Promise<void> {
  if (repairs.length === 0) return
  const activeLedgerId = ctx.getActiveLedgerId()
  const snapshot = [...repairs]
  for (const repair of snapshot) {
    if (!ctx.isEpochCurrent()) return
    if (isDiscardedRowRepaired(repair.table, repair.recordId)) {
      ctx.removeRepair(repair)
      persist()
      continue
    }
    if (repair.ledgerId > 0 && activeLedgerId > 0 && repair.ledgerId !== activeLedgerId) {
      continue
    }
    await repairDiscardedRecord(ctx, repair, { skipIncrementalPull: true })
  }
}
