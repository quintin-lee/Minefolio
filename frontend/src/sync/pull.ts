/**
 * @file 离线同步远端分页拉取与本地差分协调逻辑（支持分表增量游标）
 */

import { persist, query, rowsFrom } from '@/db/local'
import {
  deleteLocalRowWithJoins,
  flattenCategoryTree,
  isTempId,
  parseSyncTimestamp,
  upsertLocalRow,
} from './helpers'
import {
  AUTH_FAIL_CODE,
  LEDGER_SCOPED_TABLES,
  type SyncApi,
  type SyncTableDef,
  type TableCursor,
} from './types'

export interface SyncTombstoneEntry {
  table_name: string
  record_id: number
  deleted_at?: string
}

export interface PullRemoteContext {
  tables: string[]
  getApi(table: string): SyncApi | undefined
  getTableDef?(table: string): SyncTableDef | undefined
  isEpochCurrent(): boolean
  getActiveLedgerId(): number
  markPendingResync(): void
  markConflict(queueId: number, remotePayload?: Record<string, unknown>): void
  pushedInCycle?: Map<string, Set<number>>
  lastSyncAt?: string | null
  lastSyncLedgerId?: number | null
  tableCursors?: Record<string, TableCursor>
  forceFull?: boolean
  listTombstones?: (
    params?: { since?: string },
    config?: { headers?: Record<string, string> },
  ) => Promise<{
    server_time?: string
    tombstones?: SyncTombstoneEntry[]
    truncated?: boolean
    retention_cutoff?: string
  }>
  onTableSynced?: (table: string, serverTime: string | undefined, ledgerId: number) => void
  onCursorCandidate?: (serverTime: string | undefined, ledgerId: number) => void
}

function reconcileDeletedLocalRows(
  table: string,
  tableDef: SyncTableDef | undefined,
  isLedgerScoped: boolean,
  pinnedLedgerId: number,
  seenIds: Set<number>,
  seenLedgerIds: Set<number>,
  pushedIds: Set<number>,
): void {
  const pendingIds = new Set(
    rowsFrom(
      query('SELECT DISTINCT record_id FROM sync_queue WHERE table_name = ? AND synced = 0', [
        table,
      ]),
    ).map((r) => Number(r.record_id)),
  )
  let localRows: Record<string, unknown>[]
  if (isLedgerScoped) {
    if (pinnedLedgerId > 0) {
      localRows = rowsFrom(
        query(
          `SELECT id FROM ${table} WHERE __deleted = 0 AND (ledger_id = ? OR ledger_id = 0 OR ledger_id IS NULL)`,
          [pinnedLedgerId],
        ),
      )
    } else {
      const lids = Array.from(seenLedgerIds)
      const placeholders = lids.map(() => '?').join(', ')
      localRows = rowsFrom(
        query(
          `SELECT id FROM ${table} WHERE __deleted = 0 AND (ledger_id IN (${placeholders}) OR ledger_id IS NULL)`,
          lids,
        ),
      )
    }
  } else {
    localRows = rowsFrom(query(`SELECT id FROM ${table} WHERE __deleted = 0`))
  }
  for (const lr of localRows) {
    const lid = Number(lr.id)
    if (
      lid > 0 &&
      !isTempId(lid) &&
      !seenIds.has(lid) &&
      !pendingIds.has(lid) &&
      !pushedIds.has(lid)
    ) {
      deleteLocalRowWithJoins(table, lid, tableDef)
    }
  }
}

function applyTombstonesForTable(
  table: string,
  tableDef: SyncTableDef | undefined,
  tombstones: SyncTombstoneEntry[],
  pushedIds: Set<number>,
  seenUpdatedAt: Map<number, number>,
): void {
  if (tombstones.length === 0) return
  const pendingIds = new Set(
    rowsFrom(
      query('SELECT DISTINCT record_id FROM sync_queue WHERE table_name = ? AND synced = 0', [
        table,
      ]),
    ).map((r) => Number(r.record_id)),
  )
  for (const tomb of tombstones) {
    const tid = Number(tomb.record_id)
    if (!(tid > 0) || pendingIds.has(tid) || pushedIds.has(tid)) continue
    const pulledAt = seenUpdatedAt.get(tid)
    const deletedAt = parseSyncTimestamp(tomb.deleted_at)
    if (pulledAt !== undefined && pulledAt > deletedAt) continue
    deleteLocalRowWithJoins(table, tid, tableDef)
  }
}

function extractErrorCode(err: unknown): number {
  if (!err || typeof err !== 'object') return 0
  const resp = (err as { response?: unknown }).response
  if (!resp || typeof resp !== 'object') return 0
  const data = (resp as { data?: unknown }).data
  if (!data || typeof data !== 'object') return 0
  return Number((data as { code?: unknown }).code || 0)
}

function resolveTableSince(
  table: string,
  ctx: PullRemoteContext,
  pinnedLedgerId: number,
  globalSince: string | null,
  sameLedger: boolean,
): string | null {
  if (ctx.forceFull) return null
  const tableCursor = ctx.tableCursors?.[table]
  if (
    tableCursor &&
    tableCursor.ledgerId === pinnedLedgerId &&
    typeof tableCursor.serverTime === 'string' &&
    tableCursor.serverTime.trim().length > 0
  ) {
    return tableCursor.serverTime.trim()
  }
  if (sameLedger && globalSince) {
    return globalSince
  }
  return null
}

function pickEarliestSince(values: Iterable<string | null>): string | null {
  let earliest: string | null = null
  let earliestMs = Infinity
  for (const val of values) {
    if (!val) continue
    const ms = parseSyncTimestamp(val)
    if (earliest === null || ms < earliestMs) {
      earliest = val
      earliestMs = ms
    }
  }
  return earliest
}

export async function pullRemoteTables(ctx: PullRemoteContext): Promise<boolean> {
  const pinnedLedgerId = ctx.getActiveLedgerId()
  const listConfig =
    pinnedLedgerId > 0 ? { headers: { 'X-Ledger-Id': String(pinnedLedgerId) } } : undefined
  let hadPullFailure = false

  const globalSince =
    !ctx.forceFull && typeof ctx.lastSyncAt === 'string' && ctx.lastSyncAt.trim().length > 0
      ? ctx.lastSyncAt.trim()
      : null
  const sameLedger =
    ctx.lastSyncLedgerId === undefined ||
    ctx.lastSyncLedgerId === null ||
    ctx.lastSyncLedgerId === pinnedLedgerId

  const tableSinceMap = new Map<string, string | null>()
  for (const table of ctx.tables) {
    tableSinceMap.set(table, resolveTableSince(table, ctx, pinnedLedgerId, globalSince, sameLedger))
  }

  const earliestSince = pickEarliestSince(tableSinceMap.values())
  let tombstonesAvailable = false
  let serverTime: string | undefined
  const tombstonesByTable = new Map<string, SyncTombstoneEntry[]>()

  if (earliestSince && ctx.listTombstones) {
    try {
      const tombRes = await ctx.listTombstones({ since: earliestSince }, listConfig)
      if (!ctx.isEpochCurrent()) return false
      if (ctx.getActiveLedgerId() !== pinnedLedgerId) {
        ctx.markPendingResync()
        return false
      }
      if (typeof tombRes?.server_time === 'string' && tombRes.server_time.trim().length > 0) {
        serverTime = tombRes.server_time.trim()
      }
      if (tombRes?.truncated === true) {
        // 离线游标早于保留期或墓碑被分页截断 → 主动降级全量拉取与完整差集清理
        tombstonesAvailable = false
        tombstonesByTable.clear()
      } else {
        tombstonesAvailable = true
        for (const item of tombRes?.tombstones ?? []) {
          if (!item || typeof item.table_name !== 'string') continue
          const list = tombstonesByTable.get(item.table_name) ?? []
          list.push(item)
          tombstonesByTable.set(item.table_name, list)
        }
      }
    } catch (err: unknown) {
      if (!ctx.isEpochCurrent()) return false
      const code = extractErrorCode(err)
      if (code === AUTH_FAIL_CODE) {
        throw err
      }
      // 非鉴权失败时降级为全量拉取，确保不会遗漏删除一致性
      tombstonesAvailable = false
      tombstonesByTable.clear()
      console.warn('[sync] 增量墓碑查询失败，降级为全量拉取:', err)
    }
  }

  for (const table of ctx.tables) {
    if (!ctx.isEpochCurrent()) return false
    if (ctx.getActiveLedgerId() !== pinnedLedgerId) {
      ctx.markPendingResync()
      return false
    }
    const tableDef = ctx.getTableDef?.(table)
    const api = ctx.getApi(table)
    if (!api?.list) continue
    const isLedgerScoped = tableDef?.ledgerScoped ?? LEDGER_SCOPED_TABLES.has(table)
    const tableSince = tombstonesAvailable ? (tableSinceMap.get(table) ?? null) : null
    const isTableIncremental = Boolean(tableSince)
    const extraListParams =
      tableDef?.listParams ?? (table === 'accounts' ? { include_archived: 1 } : undefined)

    try {
      let page = 1
      const pageSize = 500
      const seenIds = new Set<number>()
      const seenLedgerIds = new Set<number>([0])
      const seenUpdatedAt = new Map<number, number>()
      let tableServerTime: string | undefined
      let completedAllPages = false

      while (true) {
        const params: Record<string, unknown> = {
          page,
          page_size: pageSize,
          ...(extraListParams ?? {}),
        }
        if (isTableIncremental && tableSince) {
          params.updated_since = tableSince
        }
        const res: unknown = listConfig
          ? await api.list(params, listConfig)
          : await api.list(params)
        if (!ctx.isEpochCurrent()) return false
        if (ctx.getActiveLedgerId() !== pinnedLedgerId) {
          ctx.markPendingResync()
          return false
        }
        const resObj =
          res && typeof res === 'object' && !Array.isArray(res)
            ? (res as Record<string, unknown>)
            : null
        if (typeof resObj?.server_time === 'string' && resObj.server_time.trim().length > 0) {
          const ts = resObj.server_time.trim()
          if (!tableServerTime) tableServerTime = ts
          if (!serverTime) serverTime = ts
        }
        const rawRows: Record<string, unknown>[] = Array.isArray(resObj?.list)
          ? (resObj.list as Record<string, unknown>[])
          : Array.isArray(res)
            ? (res as Record<string, unknown>[])
            : []
        const resTotal = typeof resObj?.total === 'number' ? resObj.total : undefined
        const remoteRows = tableDef?.normalizeRemoteRows
          ? tableDef.normalizeRemoteRows(rawRows)
          : table === 'categories'
            ? flattenCategoryTree(rawRows)
            : rawRows

        for (const remote of remoteRows) {
          if (remote?.id !== undefined && remote?.id !== null) seenIds.add(Number(remote.id))
          if (remote?.ledger_id !== undefined && remote?.ledger_id !== null) {
            seenLedgerIds.add(Number(remote.ledger_id))
          }
          const localRow = rowsFrom(
            query(`SELECT * FROM ${table} WHERE id = ?`, [Number(remote.id)]),
          )[0]
          const localUpdated = parseSyncTimestamp(localRow?.updated_at)
          const remoteUpdated = parseSyncTimestamp(remote.updated_at)
          if (remote?.id !== undefined && remote?.id !== null) {
            seenUpdatedAt.set(Number(remote.id), remoteUpdated)
          }
          const pendingItems = rowsFrom(
            query(
              'SELECT id, conflict, base_version FROM sync_queue WHERE table_name = ? AND record_id = ? AND synced = 0 ORDER BY id ASC',
              [table, Number(remote.id)],
            ),
          )
          if (pendingItems.length > 0) {
            const first = pendingItems[0]!
            const baseTs = parseSyncTimestamp(first.base_version ?? localRow?.updated_at)
            if (
              Number(first.conflict) === 1 ||
              (remoteUpdated > 0 && baseTs > 0 && remoteUpdated > baseTs)
            ) {
              // 远端确实前进或已处于冲突态 → 保留本地行与 payload，填充远端版本
              ctx.markConflict(Number(first.id), remote)
            }
            continue
          }
          if (!localRow || remoteUpdated >= localUpdated) {
            const rowToSave =
              isLedgerScoped &&
              pinnedLedgerId > 0 &&
              (remote.ledger_id === undefined ||
                remote.ledger_id === null ||
                Number(remote.ledger_id) === 0)
                ? { ...remote, ledger_id: pinnedLedgerId }
                : remote
            upsertLocalRow(table, rowToSave, tableDef)
          }
        }

        if (
          rawRows.length === 0 ||
          Array.isArray(res) ||
          rawRows.length < pageSize ||
          (resTotal !== undefined && page * pageSize >= resTotal)
        ) {
          completedAllPages = true
          break
        }
        page++
      }

      if (completedAllPages) {
        if (ctx.getActiveLedgerId() !== pinnedLedgerId) {
          ctx.markPendingResync()
          return false
        }
        const pushedIds = ctx.pushedInCycle?.get(table) ?? new Set<number>()
        if (isTableIncremental) {
          applyTombstonesForTable(
            table,
            tableDef,
            tombstonesByTable.get(table) ?? [],
            pushedIds,
            seenUpdatedAt,
          )
        } else {
          reconcileDeletedLocalRows(
            table,
            tableDef,
            isLedgerScoped,
            pinnedLedgerId,
            seenIds,
            seenLedgerIds,
            pushedIds,
          )
        }
        ctx.onTableSynced?.(table, tableServerTime ?? serverTime, pinnedLedgerId)
      }
    } catch (err: unknown) {
      if (!ctx.isEpochCurrent()) return false
      const code = extractErrorCode(err)
      if (code === AUTH_FAIL_CODE) {
        throw err
      }
      hadPullFailure = true
      console.error(`[sync] Failed to pull remote data for table ${table}:`, err)
    }
  }

  if (!ctx.isEpochCurrent()) return false
  if (!hadPullFailure) {
    ctx.onCursorCandidate?.(serverTime, pinnedLedgerId)
  }
  persist()
  return !hadPullFailure
}
