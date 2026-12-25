/**
 * @file 移动端离线同步引擎（单例）
 * @description 唯一执行者：队列持久化在本地 SQLite sync_queue，内存状态为其镜像；
 *              统一处理入队、幂等推送、分表增量拉取、冲突确认与分级恢复、表驱动 ID 重映射与状态派发。
 */

import { flushPersist, persist, query, resetLocalDb, rowsFrom, run } from '@/db/local'
import { getServerUrl, isCustomServerUrl } from '@/utils/server-url'
import { syncApi } from '@/api/sync'
import type { SyncQueueItem } from '@/types/mobile'
import {
  deleteLocalRowWithJoins,
  isTempId,
  parsePayload,
  parseRemotePayload,
  parseSyncTimestamp,
  restoreLocalRowWithJoins,
  upsertLocalRow,
  writeLocalRow,
} from './helpers'
import { ensureQueueIdempotencyKey, generateSyncIdempotencyKey } from './idempotency'
import { pullRemoteTables } from './pull'
import { createDefaultSyncTables } from './registry'
import {
  findDependentQueueIds,
  hasPendingParentTempDependency,
  migrateLegacyPositiveTempIds,
  remapEntityRefs,
} from './remap'
import {
  drainPendingDiscardRepairs,
  extractSyncHttpError,
  loadSyncMetaState,
  repairDiscardedRecord,
  saveLastSyncMeta,
  savePendingDiscardRepairsMeta,
  saveTableCursorsMeta,
  type DiscardRepairContext,
} from './recovery'
import {
  AUTH_FAIL_CODE,
  CONFLICT_CODE,
  SYNC_OWNER_KEY,
  SYNC_STATE_EVENT,
  VALIDATION_CODES,
  type PendingDiscardRepair,
  type PushError,
  type SyncApi,
  type SyncOperation,
  type SyncStateSnapshot,
  type SyncTableDef,
  type TableCursor,
} from './types'

export { isTempId, parseSyncTimestamp }
export type {
  PendingDiscardRepair,
  PushError,
  SyncApi,
  SyncOperation,
  SyncStateSnapshot,
  SyncTableDef,
  TableCursor,
}

export class SyncEngine {
  private static instance: SyncEngine | null = null

  private readonly registeredTables = new Map<string, SyncTableDef>()
  private authFailHandler: (() => void) | null = null
  private queue: SyncQueueItem[] = []
  private syncing = false
  private lastSyncAt: string | null = null
  private lastSyncLedgerId: number | null = null
  private tableCursors: Record<string, TableCursor> = {}
  private pendingDiscardRepairs: PendingDiscardRepair[] = []
  private lastPullCursor: { serverTime?: string; ledgerId: number } | null = null
  private pushErrors: PushError[] = []
  private syncEpoch = 0
  private pendingResync = false

  private getActiveLedgerId(): number {
    if (typeof localStorage === 'undefined') return 0
    return Number(localStorage.getItem('minefolio_active_ledger_id') || 0)
  }

  private constructor() {
    this.registerDefaultTables()
  }

  static getInstance(): SyncEngine {
    if (!SyncEngine.instance) SyncEngine.instance = new SyncEngine()
    return SyncEngine.instance
  }

  // ---- 注册与状态 ----------------------------------------------------------

  registerTable(def: SyncTableDef): void {
    this.registeredTables.set(def.table, def)
  }

  unregisterTable(table: string): void {
    this.registeredTables.delete(table)
  }

  /** bootstrap 阶段显式注册默认可写表（构造函数已默认注册，重复调用幂等） */
  registerDefaultTables(): void {
    for (const def of createDefaultSyncTables()) {
      this.registerTable(def)
    }
  }

  /** 由 sync.ts 的 setSyncOnAuthFail 转发注入，避免引擎反向依赖 store 模块 */
  setAuthFailHandler(fn: (() => void) | null): void {
    this.authFailHandler = fn
  }

  reset(): void {
    this.syncEpoch += 1
    this.pendingResync = false
    this.queue = []
    this.lastSyncAt = null
    this.lastSyncLedgerId = null
    this.tableCursors = {}
    this.pendingDiscardRepairs = []
    this.lastPullCursor = null
    this.syncing = false
    this.pushErrors = []
    resetLocalDb()
    this.emitStateChanged()
  }

  private buildOwnerScope(userId: number, serverUrl?: string): { server: string; key: string } {
    const raw = (serverUrl ?? getServerUrl() ?? '').trim()
    const server = raw || 'origin'
    return { server, key: `${server}::${userId}` }
  }

  /** 本地离线库归属用户与服务端作用域；切换账号或服务端时清空旧库，避免跨库/跨账号推送 */
  adoptOwner(userId: number, serverUrl?: string): void {
    if (!userId || typeof localStorage === 'undefined') return
    const prevRaw = (localStorage.getItem(SYNC_OWNER_KEY) || '').trim()
    const { server, key: nextKey } = this.buildOwnerScope(userId, serverUrl)
    const isSameLegacyOrigin =
      (server === 'origin' || !isCustomServerUrl()) && prevRaw === String(userId)
    if (prevRaw && prevRaw !== nextKey && !isSameLegacyOrigin) {
      this.reset()
    }
    localStorage.setItem(SYNC_OWNER_KEY, nextKey)
  }

  /** 立即中止在途同步周期并使过期异步结果失效 */
  abortInFlight(): void {
    this.syncEpoch += 1
    this.pendingResync = false
    this.syncing = false
    this.emitStateChanged()
  }

  /** 等待所有排队的本地 SQLite 加密持久化落盘完成 */
  async flushLocalPersistence(): Promise<void> {
    await flushPersist()
  }

  getState(): SyncStateSnapshot {
    return {
      queue: [...this.queue],
      syncing: this.syncing,
      lastSyncAt: this.lastSyncAt,
      pushErrors: [...this.pushErrors],
    }
  }

  getConflicts(): SyncQueueItem[] {
    return this.queue.filter((q) => q.synced === 0 && q.conflict === 1)
  }

  getPushErrors(): PushError[] {
    return [...this.pushErrors]
  }

  clearPushErrors(): void {
    this.pushErrors = []
    this.emitStateChanged()
  }

  /** 从 DB 装载队列与游标元数据；initLocalDb() 之后调用 */
  init(): void {
    // 清理历史遗留的已同步队列行，释放离线库空间
    run('DELETE FROM sync_queue WHERE synced = 1')
    migrateLegacyPositiveTempIds(this.registeredTables)

    const meta = loadSyncMetaState()
    this.lastSyncAt = meta.lastSyncAt
    this.lastSyncLedgerId = meta.lastSyncLedgerId
    this.lastPullCursor = null
    this.tableCursors = meta.tableCursors
    this.pendingDiscardRepairs = meta.pendingDiscardRepairs

    this.loadQueue()
    this.emitStateChanged()
  }

  // ---- 队列与游标内部操作 --------------------------------------------------

  private loadQueue(): void {
    const res = query(
      'SELECT id, table_name, record_id, operation, payload, local_version, synced, conflict, ledger_id, remote_payload, idempotency_key, base_version FROM sync_queue WHERE synced = 0 ORDER BY id ASC',
    )
    this.queue = rowsFrom(res).map((r) => ({
      id: Number(r.id),
      table_name: String(r.table_name),
      record_id: Number(r.record_id),
      operation: r.operation as SyncQueueItem['operation'],
      payload: String(r.payload),
      local_version: String(r.local_version),
      synced: Number(r.synced),
      conflict: Number(r.conflict),
      ledger_id: Number(r.ledger_id || 0),
      idempotency_key: r.idempotency_key ? String(r.idempotency_key) : null,
      base_version: r.base_version ? String(r.base_version) : null,
      remote_payload: parseRemotePayload(r.remote_payload),
    }))
    this.emitStateChanged()
  }

  private emitStateChanged(): void {
    if (typeof window === 'undefined') return
    window.dispatchEvent(new CustomEvent(SYNC_STATE_EVENT))
  }

  private markSynced(queueId: number): void {
    run('DELETE FROM sync_queue WHERE id = ?', [queueId])
    persist()
    this.loadQueue()
  }

  private markConflict(queueId: number, remotePayload?: Record<string, unknown>): void {
    const remote = remotePayload === undefined ? null : JSON.stringify(remotePayload)
    run('UPDATE sync_queue SET conflict = 1, remote_payload = ? WHERE id = ?', [remote, queueId])
    persist()
    this.loadQueue()
  }

  private enqueueDiscardRepair(repair: PendingDiscardRepair): void {
    const exists = this.pendingDiscardRepairs.some(
      (r) =>
        r.table === repair.table &&
        r.recordId === repair.recordId &&
        r.ledgerId === repair.ledgerId,
    )
    if (!exists) {
      this.pendingDiscardRepairs.push(repair)
      savePendingDiscardRepairsMeta(this.pendingDiscardRepairs)
    }
  }

  private removeDiscardRepair(repair: PendingDiscardRepair): void {
    this.pendingDiscardRepairs = this.pendingDiscardRepairs.filter(
      (r) =>
        !(
          r.table === repair.table &&
          r.recordId === repair.recordId &&
          r.ledgerId === repair.ledgerId
        ),
    )
    savePendingDiscardRepairsMeta(this.pendingDiscardRepairs)
  }

  private setLastSync(at: string, ledgerId?: number): void {
    this.lastSyncAt = at
    if (ledgerId !== undefined) {
      this.lastSyncLedgerId = ledgerId
      for (const table of this.registeredTables.keys()) {
        this.tableCursors[table] = { serverTime: at, ledgerId }
      }
    }
    saveLastSyncMeta(at, ledgerId, this.tableCursors)
    persist()
    this.emitStateChanged()
  }

  private hasEffectiveCursorForTable(table: string, activeLedgerId: number): boolean {
    const cursor = this.tableCursors[table]
    if (cursor && cursor.ledgerId === activeLedgerId && cursor.serverTime.trim().length > 0) {
      return true
    }
    return Boolean(
      this.lastSyncAt &&
      this.lastSyncAt.trim().length > 0 &&
      (this.lastSyncLedgerId === null || this.lastSyncLedgerId === activeLedgerId),
    )
  }

  private createRepairContext(epoch: number): DiscardRepairContext {
    return {
      getTableDef: (table) => this.registeredTables.get(table),
      isEpochCurrent: () => epoch === this.syncEpoch,
      getActiveLedgerId: () => this.getActiveLedgerId(),
      hasEffectiveCursorForTable: (table, activeLedgerId) =>
        this.hasEffectiveCursorForTable(table, activeLedgerId),
      pullTable: (table, forceFull) => this.pullRemote(undefined, { tables: [table], forceFull }),
      removeRepair: (repair) => this.removeDiscardRepair(repair),
      emitStateChanged: () => this.emitStateChanged(),
    }
  }

  // ---- 公开 API ------------------------------------------------------------

  enqueue(
    tableName: string,
    recordId: number,
    operation: SyncOperation,
    payload: Record<string, unknown>,
    ledgerId?: number,
    idempotencyKey?: string,
  ): void {
    const tableDef = this.registeredTables.get(tableName)
    if (!tableDef) {
      throw new Error(`[SyncEngine] 未注册的离线同步表: ${tableName}`)
    }
    const queuePayload: Record<string, unknown> = { ...payload }
    const activeLedger = Number(
      ledgerId ?? payload.ledger_id ?? localStorage.getItem('minefolio_active_ledger_id') ?? 0,
    )
    if (queuePayload.ledger_id === undefined && activeLedger > 0) {
      queuePayload.ledger_id = activeLedger
    }
    const resolvedKey =
      operation === 'create'
        ? idempotencyKey && idempotencyKey.trim().length > 0
          ? idempotencyKey.trim()
          : generateSyncIdempotencyKey(tableName)
        : null
    let baseVersion: string | null = null
    if ((operation === 'update' || operation === 'delete') && recordId > 0 && !isTempId(recordId)) {
      try {
        const existingRow = rowsFrom(
          query(`SELECT updated_at, created_at FROM ${tableName} WHERE id = ?`, [recordId]),
        )[0]
        const ver = existingRow?.updated_at ?? existingRow?.created_at
        if (typeof ver === 'string' && ver.trim().length > 0) {
          baseVersion = ver.trim()
        }
      } catch {
        // 查询失败时不阻断入队，降级为无 If-Match
      }
    }
    try {
      writeLocalRow(tableName, operation, recordId, queuePayload, tableDef)
    } catch (err) {
      // 本地镜像写入失败（如 payload 缺少必填列）不阻断入队：
      // 变更仍可推送到服务端，下次 pull 会补齐本地缓存。
      console.warn('[SyncEngine] 本地镜像写入失败，继续入队:', err)
    }

    run(
      'INSERT INTO sync_queue (table_name, record_id, operation, payload, local_version, ledger_id, remote_payload, idempotency_key, base_version) VALUES (?, ?, ?, ?, ?, ?, NULL, ?, ?)',
      [
        tableName,
        recordId,
        operation,
        JSON.stringify(queuePayload),
        new Date().toISOString(),
        activeLedger,
        resolvedKey,
        baseVersion,
      ],
    )
    persist()
    this.loadQueue()
  }

  private markDependentQueueConflicts(
    failedTable: string,
    failedTempId: number,
    afterQueueId: number,
  ): void {
    for (const candId of findDependentQueueIds(
      failedTable,
      failedTempId,
      afterQueueId,
      this.registeredTables.values(),
    )) {
      this.markConflict(candId)
    }
  }

  private applyCreatedIdRemap(
    tableName: string,
    queueId: number,
    oldId: number,
    newId: number,
  ): void {
    const existing = rowsFrom(query(`SELECT 1 FROM ${tableName} WHERE id = ? LIMIT 1`, [newId]))
    if (existing.length > 0) {
      // Idempotent retry returned an ID already materialized by pullRemote; drop temp row
      run(`DELETE FROM ${tableName} WHERE id = ?`, [oldId])
    } else {
      run(`UPDATE ${tableName} SET id = ? WHERE id = ?`, [newId, oldId])
    }
    run(
      'UPDATE sync_queue SET record_id = ?, base_version = NULL WHERE table_name = ? AND record_id = ? AND id > ?',
      [newId, tableName, oldId, queueId],
    )
    remapEntityRefs(this.registeredTables.get(tableName), oldId, newId, queueId)
  }

  async pushLocal(): Promise<Map<string, Set<number>>> {
    const epoch = this.syncEpoch
    const pushedInCycle = new Map<string, Set<number>>()
    const blockedRecords = new Set<string>()
    const tableDefs = Array.from(this.registeredTables.values())
    this.loadQueue()
    for (const item of this.queue) {
      if (epoch !== this.syncEpoch) return pushedInCycle
      if (item.conflict === 1) continue
      const def = this.registeredTables.get(item.table_name)
      if (!def) continue
      // 逐条重读 DB：record_id / payload 可能被本轮更早的 create remap 改写
      const fresh = rowsFrom(
        query(
          'SELECT record_id, operation, payload, ledger_id, conflict, idempotency_key, base_version FROM sync_queue WHERE id = ?',
          [item.id],
        ),
      )[0]
      if (!fresh || Number(fresh.conflict) === 1) continue
      const recordId = Number(fresh.record_id)
      const operation = fresh.operation as SyncOperation
      if (blockedRecords.has(`${item.table_name}:${recordId}`)) {
        continue
      }
      const itemLedgerId = Number(fresh.ledger_id || item.ledger_id || 0)
      const payload = parsePayload(fresh.payload)
      if (hasPendingParentTempDependency(item.id, item.table_name, recordId, payload, tableDefs)) {
        // 父实体仍在等待获配真实服务端 ID（如 500 重试窗口期）-> 暂缓推送子项，保持 queued 状态
        continue
      }
      // 账本为入队时快照，不读取当前活跃账本
      const headers: Record<string, string> = {}
      if (itemLedgerId > 0) headers['X-Ledger-Id'] = String(itemLedgerId)
      if (operation === 'create') {
        headers['Idempotency-Key'] = ensureQueueIdempotencyKey(
          item.id,
          item.table_name,
          fresh.idempotency_key,
        )
      } else if (
        (operation === 'update' || operation === 'delete') &&
        typeof fresh.base_version === 'string' &&
        fresh.base_version.trim().length > 0
      ) {
        headers['If-Match'] = fresh.base_version.trim()
      }
      const config = Object.keys(headers).length > 0 ? { headers } : undefined
      try {
        let effectiveId = recordId
        if (operation === 'create') {
          const res: unknown = config
            ? await def.api.create(payload, config)
            : await def.api.create(payload)
          if (epoch !== this.syncEpoch) return pushedInCycle
          const rawId =
            typeof res === 'number'
              ? res
              : res && typeof res === 'object' && 'id' in res
                ? (res as { id?: unknown }).id
                : null
          const newId =
            typeof rawId === 'number' || typeof rawId === 'string' ? Number(rawId) : null
          if (newId) effectiveId = newId
          if (newId && newId !== recordId) {
            this.applyCreatedIdRemap(item.table_name, item.id, recordId, newId)
          }
        } else if (operation === 'update') {
          const res: unknown = config
            ? await def.api.update(recordId, payload, config)
            : await def.api.update(recordId, payload)
          if (epoch !== this.syncEpoch) return pushedInCycle
          const nextVer =
            res &&
            typeof res === 'object' &&
            'updated_at' in res &&
            typeof (res as { updated_at?: unknown }).updated_at === 'string' &&
            (res as { updated_at: string }).updated_at.trim().length > 0
              ? (res as { updated_at: string }).updated_at.trim()
              : null
          run(
            'UPDATE sync_queue SET base_version = ? WHERE table_name = ? AND record_id = ? AND id > ? AND synced = 0',
            [nextVer, item.table_name, recordId, item.id],
          )
        } else if (operation === 'delete') {
          if (config) await def.api.delete(recordId, config)
          else await def.api.delete(recordId)
          if (epoch !== this.syncEpoch) return pushedInCycle
        }
        this.markSynced(item.id)
        if (operation !== 'delete' && effectiveId > 0) {
          let set = pushedInCycle.get(item.table_name)
          if (!set) {
            set = new Set<number>()
            pushedInCycle.set(item.table_name, set)
          }
          set.add(effectiveId)
        }
      } catch (e: unknown) {
        if (epoch !== this.syncEpoch) return pushedInCycle
        const { code, status, message, remotePayload } = extractSyncHttpError(e)
        if (code === AUTH_FAIL_CODE) {
          throw e
        }
        if (
          code === CONFLICT_CODE ||
          (status >= 400 &&
            status < 500 &&
            status !== 401 &&
            status !== 408 &&
            status !== 400 &&
            status !== 422 &&
            status !== 429)
        ) {
          this.markConflict(item.id, remotePayload)
          if (operation === 'create') {
            this.markDependentQueueConflicts(item.table_name, recordId, item.id)
          }
        } else if (VALIDATION_CODES.has(code) || status === 400 || status === 422) {
          // 仍依赖未完成父实体的子项不得被误删（保留于冲突队列待用户/重映射恢复）
          if (
            hasPendingParentTempDependency(item.id, item.table_name, recordId, payload, tableDefs)
          ) {
            this.markConflict(item.id, remotePayload)
            continue
          }
          // 校验/权限类永久失败：放弃队列项，记录错误供设置页提示；create 失败一并清理本地占位行，并将依赖该临时 ID 的后续项标为冲突以防级联丢失
          if (operation === 'create') {
            this.markDependentQueueConflicts(item.table_name, recordId, item.id)
            deleteLocalRowWithJoins(item.table_name, recordId, def)
          }
          run('DELETE FROM sync_queue WHERE id = ?', [item.id])
          this.pushErrors.push({ queueId: item.id, table: item.table_name, message })
          persist()
          this.loadQueue()
        } else if (status >= 500) {
          // 服务端 5xx 可能是单条记录异常：仅阻塞同记录与依赖其临时 ID 的子项，避免队头阻塞无关记录
          blockedRecords.add(`${item.table_name}:${recordId}`)
          continue
        } else {
          // 429 限流 / 超时 / 网络瞬时错误：立即中断本轮推送，避免在断网或限流下风暴重试
          break
        }
      }
    }
    return pushedInCycle
  }

  async pullRemote(
    pushedInCycle?: Map<string, Set<number>>,
    options?: { forceFull?: boolean; tables?: string[] },
  ): Promise<boolean> {
    const epoch = this.syncEpoch
    const cursorBox: { value: { serverTime?: string; ledgerId: number } | null } = { value: null }
    this.lastPullCursor = null
    const allTables = Array.from(this.registeredTables.keys())
    const targetTables = options?.tables ?? allTables
    const isSubsetPull = options?.tables !== undefined
    const syncedTablesInPull = new Map<string, { serverTime?: string; ledgerId: number }>()

    const ok = await pullRemoteTables({
      tables: targetTables,
      getApi: (table) => this.registeredTables.get(table)?.api,
      getTableDef: (table) => this.registeredTables.get(table),
      isEpochCurrent: () => epoch === this.syncEpoch,
      getActiveLedgerId: () => this.getActiveLedgerId(),
      markPendingResync: () => {
        this.pendingResync = true
      },
      markConflict: (queueId, remotePayload) => this.markConflict(queueId, remotePayload),
      pushedInCycle,
      lastSyncAt: this.lastSyncAt,
      lastSyncLedgerId: this.lastSyncLedgerId,
      tableCursors: this.tableCursors,
      forceFull: options?.forceFull,
      listTombstones: (params, config) => syncApi.listTombstones(params, config),
      onTableSynced: (table, serverTime, ledgerId) => {
        syncedTablesInPull.set(table, { serverTime, ledgerId })
      },
      onCursorCandidate: (serverTime, ledgerId) => {
        cursorBox.value = { serverTime, ledgerId }
        this.lastPullCursor = cursorBox.value
      },
    })

    if (epoch !== this.syncEpoch) return false

    if ((!ok || isSubsetPull) && syncedTablesInPull.size > 0) {
      const fallbackAt = cursorBox.value?.serverTime || new Date().toISOString()
      for (const [table, info] of syncedTablesInPull) {
        this.tableCursors[table] = {
          serverTime: info.serverTime || fallbackAt,
          ledgerId: info.ledgerId,
        }
      }
      saveTableCursorsMeta(this.tableCursors)
      persist()
    }

    this.emitStateChanged()
    return ok
  }

  async syncNow(): Promise<void> {
    if (this.syncing) return
    const epoch = this.syncEpoch
    this.syncing = true
    this.emitStateChanged()
    try {
      let resyncRounds = 0
      while (true) {
        this.pendingResync = false
        const pushedInCycle = await this.pushLocal()
        if (epoch !== this.syncEpoch) return
        const pullSucceeded = await this.pullRemote(pushedInCycle)
        if (epoch !== this.syncEpoch) return
        if (this.pendingResync && resyncRounds < 2) {
          resyncRounds += 1
          continue
        }
        if (pullSucceeded && !this.pendingResync) {
          const cursorAt = this.lastPullCursor?.serverTime || new Date().toISOString()
          const cursorLedger = this.lastPullCursor?.ledgerId ?? this.getActiveLedgerId()
          this.setLastSync(cursorAt, cursorLedger)
          await drainPendingDiscardRepairs(
            this.createRepairContext(epoch),
            this.pendingDiscardRepairs,
          )
        }
        break
      }
    } catch (e: unknown) {
      if (epoch !== this.syncEpoch) return
      // 网络/超时静默；鉴权失效统一由 syncNow 触发 handler（pushLocal / pullRemote 遇 1001 均直接抛出）
      const { code } = extractSyncHttpError(e)
      if (code === AUTH_FAIL_CODE) this.authFailHandler?.()
    } finally {
      if (epoch === this.syncEpoch) {
        this.syncing = false
        this.emitStateChanged()
      }
    }
  }

  async resolveConflict(queueId: number, action: 'retry' | 'discard'): Promise<void> {
    if (action === 'retry') {
      run(
        'UPDATE sync_queue SET conflict = 0, remote_payload = NULL, base_version = NULL WHERE id = ?',
        [queueId],
      )
      persist()
      this.loadQueue()
      await this.syncNow()
    } else {
      let pendingRepair: PendingDiscardRepair | null = null
      const row = rowsFrom(
        query(
          'SELECT table_name, record_id, operation, ledger_id, remote_payload FROM sync_queue WHERE id = ?',
          [queueId],
        ),
      )[0]
      if (row) {
        const tableName = String(row.table_name)
        const recordId = Number(row.record_id)
        const operation = String(row.operation) as SyncOperation
        const rowLedgerId = Number(row.ledger_id || 0)
        const remotePayload = parseRemotePayload(row.remote_payload)
        const tableDef = this.registeredTables.get(tableName)
        if (tableDef) {
          if (operation === 'create') {
            deleteLocalRowWithJoins(tableName, recordId, tableDef)
          } else if (remotePayload) {
            upsertLocalRow(
              tableName,
              { ...remotePayload, id: remotePayload.id ?? recordId },
              tableDef,
            )
          } else if (operation === 'delete') {
            restoreLocalRowWithJoins(tableName, recordId, tableDef)
          } else if (operation === 'update') {
            // 1004 更新冲突且缺少远端快照：清空本地 updated_at 并持久化待恢复记录，后续按分级策略精准恢复
            run(`UPDATE ${tableName} SET updated_at = NULL WHERE id = ?`, [recordId])
            pendingRepair = {
              table: tableName,
              recordId,
              ledgerId: rowLedgerId > 0 ? rowLedgerId : this.getActiveLedgerId(),
            }
            this.enqueueDiscardRepair(pendingRepair)
          }
        }
      }
      run('DELETE FROM sync_queue WHERE id = ?', [queueId])
      persist()
      this.loadQueue()
      if (pendingRepair) {
        const epoch = this.syncEpoch
        try {
          await repairDiscardedRecord(this.createRepairContext(epoch), pendingRepair)
        } catch (err: unknown) {
          if (epoch !== this.syncEpoch) return
          const { code } = extractSyncHttpError(err)
          if (code === AUTH_FAIL_CODE) {
            this.authFailHandler?.()
          }
          // 离线/瞬时失败保留 pending_discard_repairs，下次 syncNow() 自动补齐
        }
      }
    }
  }
}
