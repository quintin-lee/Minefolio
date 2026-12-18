/**
 * @file 离线同步远端全量分页拉取与本地差分协调逻辑
 */

import { persist, query, rowsFrom, run } from '@/db/local'
import { flattenCategoryTree, isTempId, parseSyncTimestamp, upsertLocalRow } from './helpers'
import { AUTH_FAIL_CODE, LEDGER_SCOPED_TABLES, type SyncApi } from './types'

export interface SyncTombstoneEntry {
  table_name: string
  record_id: number
  deleted_at?: string
}

export interface PullRemoteContext {
  tables: string[]
  getApi(table: string): SyncApi | undefined
  isEpochCurrent(): boolean
  getActiveLedgerId(): number
  markPendingResync(): void
  markConflict(queueId: number, remotePayload?: Record<string, unknown>): void
  pushedInCycle?: Map<string, Set<number>>
  lastSyncAt?: string | null
  lastSyncLedgerId?: number | null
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
  onCursorCandidate?: (serverTime: string | undefined, ledgerId: number) => void
}

function reconcileDeletedLocalRows(
  table: string,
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
      if (table === 'daily_expenses') {
        run('DELETE FROM expense_tags WHERE expense_id = ?', [lid])
      }
      run(`DELETE FROM ${table} WHERE id = ?`, [lid])
    }
  }
}

function applyTombstonesForTable(
  table: string,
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
    if (table === 'daily_expenses') {
      run('DELETE FROM expense_tags WHERE expense_id = ?', [tid])
    }
    run(`DELETE FROM ${table} WHERE id = ?`, [tid])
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

export async function pullRemoteTables(ctx: PullRemoteContext): Promise<boolean> {
  const pinnedLedgerId = ctx.getActiveLedgerId()
  const listConfig =
    pinnedLedgerId > 0 ? { headers: { 'X-Ledger-Id': String(pinnedLedgerId) } } : undefined
  let hadPullFailure = false

  const since =
    !ctx.forceFull && typeof ctx.lastSyncAt === 'string' && ctx.lastSyncAt.trim().length > 0
      ? ctx.lastSyncAt.trim()
      : null
  const sameLedger =
    ctx.lastSyncLedgerId === undefined ||
    ctx.lastSyncLedgerId === null ||
    ctx.lastSyncLedgerId === pinnedLedgerId

  let incremental = false
  let serverTime: string | undefined
  const tombstonesByTable = new Map<string, SyncTombstoneEntry[]>()

  if (since && sameLedger && ctx.listTombstones) {
    try {
      const tombRes = await ctx.listTombstones({ since }, listConfig)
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
        incremental = false
        tombstonesByTable.clear()
      } else {
        incremental = true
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
      incremental = false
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
    const api = ctx.getApi(table)
    if (!api?.list) continue
    const isLedgerScoped = LEDGER_SCOPED_TABLES.has(table)

    try {
      let page = 1
      const pageSize = 500
      const seenIds = new Set<number>()
      const seenLedgerIds = new Set<number>([0])
      const seenUpdatedAt = new Map<number, number>()
      let completedAllPages = false

      while (true) {
        const params: Record<string, unknown> = { page, page_size: pageSize }
        if (table === 'accounts') {
          params.include_archived = 1
        }
        if (incremental && since) {
          params.updated_since = since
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
        if (
          !serverTime &&
          typeof resObj?.server_time === 'string' &&
          resObj.server_time.trim().length > 0
        ) {
          serverTime = resObj.server_time.trim()
        }
        const rawRows: Record<string, unknown>[] = Array.isArray(resObj?.list)
          ? (resObj.list as Record<string, unknown>[])
          : Array.isArray(res)
            ? (res as Record<string, unknown>[])
            : []
        const resTotal = typeof resObj?.total === 'number' ? resObj.total : undefined
        const remoteRows = table === 'categories' ? flattenCategoryTree(rawRows) : rawRows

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
          const pendingItem = rowsFrom(
            query(
              'SELECT id FROM sync_queue WHERE table_name = ? AND record_id = ? AND synced = 0',
              [table, Number(remote.id)],
            ),
          )[0]
          if (pendingItem) {
            // 本地有未推送变更 → 冲突，保留本地行与 payload，填充远端版本
            ctx.markConflict(Number(pendingItem.id), remote)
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
            upsertLocalRow(table, rowToSave)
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
        if (incremental) {
          applyTombstonesForTable(
            table,
            tombstonesByTable.get(table) ?? [],
            pushedIds,
            seenUpdatedAt,
          )
        } else {
          reconcileDeletedLocalRows(
            table,
            isLedgerScoped,
            pinnedLedgerId,
            seenIds,
            seenLedgerIds,
            pushedIds,
          )
        }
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
