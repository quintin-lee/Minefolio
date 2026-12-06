/**
 * @file 离线同步远端全量分页拉取与本地差分协调逻辑
 */

import { persist, query, rowsFrom, run } from '@/db/local'
import { flattenCategoryTree, parseSyncTimestamp, upsertLocalRow } from './helpers'
import { AUTH_FAIL_CODE, LEDGER_SCOPED_TABLES, type SyncApi } from './types'

export interface PullRemoteContext {
  tables: string[]
  getApi(table: string): SyncApi | undefined
  isEpochCurrent(): boolean
  getActiveLedgerId(): number
  markPendingResync(): void
  markConflict(queueId: number, remotePayload?: Record<string, unknown>): void
  pushedInCycle?: Map<string, Set<number>>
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
    if (lid > 0 && !seenIds.has(lid) && !pendingIds.has(lid) && !pushedIds.has(lid)) {
      if (table === 'daily_expenses') {
        run('DELETE FROM expense_tags WHERE expense_id = ?', [lid])
      }
      run(`DELETE FROM ${table} WHERE id = ?`, [lid])
    }
  }
}

export async function pullRemoteTables(ctx: PullRemoteContext): Promise<boolean> {
  const pinnedLedgerId = ctx.getActiveLedgerId()
  const listConfig =
    pinnedLedgerId > 0 ? { headers: { 'X-Ledger-Id': String(pinnedLedgerId) } } : undefined
  let hadPullFailure = false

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
      let completedAllPages = false

      while (true) {
        const params: Record<string, any> = { page, page_size: pageSize }
        if (table === 'accounts') {
          params.include_archived = 1
        }
        const res: any = listConfig ? await api.list(params, listConfig) : await api.list(params)
        if (!ctx.isEpochCurrent()) return false
        if (ctx.getActiveLedgerId() !== pinnedLedgerId) {
          ctx.markPendingResync()
          return false
        }
        const rawRows = (res?.list ?? (Array.isArray(res) ? res : [])) as any[]
        const remoteRows = table === 'categories' ? flattenCategoryTree(rawRows) : rawRows

        for (const remote of remoteRows) {
          if (remote?.id !== undefined && remote?.id !== null) seenIds.add(Number(remote.id))
          if (remote?.ledger_id !== undefined && remote?.ledger_id !== null) {
            seenLedgerIds.add(Number(remote.ledger_id))
          }
          const localRow = rowsFrom(query(`SELECT * FROM ${table} WHERE id = ?`, [remote.id]))[0]
          const localUpdated = parseSyncTimestamp(localRow?.updated_at)
          const remoteUpdated = parseSyncTimestamp(remote.updated_at)
          const pendingItem = rowsFrom(
            query(
              'SELECT id FROM sync_queue WHERE table_name = ? AND record_id = ? AND synced = 0',
              [table, remote.id],
            ),
          )[0]
          if (pendingItem) {
            // 本地有未推送变更 → 冲突，保留本地行与 payload，填充远端版本
            ctx.markConflict(Number(pendingItem.id), remote as Record<string, unknown>)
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
          (res?.total !== undefined && page * pageSize >= res.total)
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
        reconcileDeletedLocalRows(
          table,
          isLedgerScoped,
          pinnedLedgerId,
          seenIds,
          seenLedgerIds,
          ctx.pushedInCycle?.get(table) ?? new Set<number>(),
        )
      }
    } catch (err: any) {
      if (!ctx.isEpochCurrent()) return false
      const code = Number(err?.response?.data?.code || 0)
      if (code === AUTH_FAIL_CODE) {
        throw err
      }
      hadPullFailure = true
      console.error(`[sync] Failed to pull remote data for table ${table}:`, err)
    }
  }

  if (!ctx.isEpochCurrent()) return false
  persist()
  return !hadPullFailure
}
