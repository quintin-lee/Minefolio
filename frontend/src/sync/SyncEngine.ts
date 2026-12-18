/**
 * @file 移动端离线同步引擎（单例）
 * @description 唯一执行者：队列持久化在本地 SQLite sync_queue，内存状态为其镜像；
 *              统一处理入队、幂等推送、远端拉取、冲突手动确认、ID 重映射与状态事件派发。
 */

import { flushPersist, persist, query, resetLocalDb, rowsFrom, run } from '@/db/local'
import { getServerUrl, isCustomServerUrl } from '@/utils/server-url'
import { accountsApi } from '@/api/accounts'
import { assetsApi } from '@/api/assets'
import { categoriesApi } from '@/api/categories'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { syncApi } from '@/api/sync'
import { tagsApi } from '@/api/tags'
import { transactionsApi } from '@/api/transactions'
import type { SyncQueueItem } from '@/types/mobile'
import {
  isTempId,
  parsePayload,
  parseRemotePayload,
  parseSyncTimestamp,
  upsertLocalRow,
  writeLocalRow,
} from './helpers'
import { ensureQueueIdempotencyKey, generateSyncIdempotencyKey } from './idempotency'
import { pullRemoteTables } from './pull'
import {
  createDefaultRemapHandlers,
  findDependentQueueIds,
  hasPendingParentTempDependency,
  migrateLegacyPositiveTempIds,
} from './remap'
import {
  AUTH_FAIL_CODE,
  CONFLICT_CODE,
  SYNC_OWNER_KEY,
  SYNC_STATE_EVENT,
  VALIDATION_CODES,
  type PushError,
  type RemapHandlers,
  type SyncApi,
  type SyncOperation,
  type SyncStateSnapshot,
  type SyncTableDef,
} from './types'

export { isTempId, parseSyncTimestamp }
export type { PushError, RemapHandlers, SyncApi, SyncOperation, SyncStateSnapshot, SyncTableDef }

function extractSyncHttpError(err: unknown): {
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

// 各 API 模块的 create/update 入参是具体 Input 类型，运行时接收宽松 Record 载荷，
// 在引擎边界统一适配为 SyncApi 契约。
const API_BY_TABLE: Record<string, SyncApi> = {
  accounts: accountsApi as unknown as SyncApi,
  categories: categoriesApi as unknown as SyncApi,
  tags: tagsApi as unknown as SyncApi,
  assets: assetsApi as unknown as SyncApi,
  transactions: transactionsApi as unknown as SyncApi,
  daily_expenses: dailyExpensesApi as unknown as SyncApi,
}

export class SyncEngine {
  private static instance: SyncEngine | null = null

  private readonly registeredTables = new Map<string, SyncTableDef>()
  private remapHandlers: RemapHandlers | null = null
  private authFailHandler: (() => void) | null = null
  private queue: SyncQueueItem[] = []
  private syncing = false
  private lastSyncAt: string | null = null
  private lastSyncLedgerId: number | null = null
  private lastPullCursor: { serverTime?: string; ledgerId: number } | null = null
  private pushErrors: PushError[] = []
  private syncEpoch = 0
  private pendingResync = false

  private getActiveLedgerId(): number {
    if (typeof localStorage === 'undefined') return 0
    return Number(localStorage.getItem('minefolio_active_ledger_id') || 0)
  }

  private constructor() {
    for (const [table, api] of Object.entries(API_BY_TABLE)) {
      this.registeredTables.set(table, { table, api })
    }
    this.remapHandlers = createDefaultRemapHandlers()
  }

  static getInstance(): SyncEngine {
    if (!SyncEngine.instance) SyncEngine.instance = new SyncEngine()
    return SyncEngine.instance
  }

  // ---- 注册与状态 ----------------------------------------------------------

  registerTable(def: SyncTableDef): void {
    this.registeredTables.set(def.table, def)
  }

  /** bootstrap 阶段显式注册 6 张可写表（构造函数已默认注册，重复调用幂等） */
  registerDefaultTables(): void {
    for (const [table, api] of Object.entries(API_BY_TABLE)) {
      this.registerTable({ table, api })
    }
  }

  registerRemapHandlers(handlers: RemapHandlers): void {
    this.remapHandlers = handlers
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

  /** 从 DB 装载队列与 last_sync_at；initLocalDb() 之后调用 */
  init(): void {
    // 清理历史遗留的已同步队列行，释放离线库空间
    run('DELETE FROM sync_queue WHERE synced = 1')
    migrateLegacyPositiveTempIds(new Set(this.registeredTables.keys()), this.remapHandlers)
    const res = query("SELECT value FROM sync_meta WHERE key = 'last_sync_at'")
    const value = rowsFrom(res)[0]?.value
    if (typeof value === 'string') this.lastSyncAt = value
    const ledgerRes = query("SELECT value FROM sync_meta WHERE key = 'last_sync_ledger_id'")
    const ledgerRaw = rowsFrom(ledgerRes)[0]?.value
    if (ledgerRaw !== undefined && ledgerRaw !== null && ledgerRaw !== '') {
      const parsedLedger = Number(ledgerRaw)
      if (!Number.isNaN(parsedLedger)) this.lastSyncLedgerId = parsedLedger
    }
    this.loadQueue()
    this.emitStateChanged()
  }

  // ---- 队列内部操作 --------------------------------------------------------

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

  private setLastSync(at: string, ledgerId?: number): void {
    this.lastSyncAt = at
    run("INSERT OR REPLACE INTO sync_meta (key, value) VALUES ('last_sync_at', ?)", [at])
    if (ledgerId !== undefined) {
      this.lastSyncLedgerId = ledgerId
      run("INSERT OR REPLACE INTO sync_meta (key, value) VALUES ('last_sync_ledger_id', ?)", [
        String(ledgerId),
      ])
    }
    persist()
    this.emitStateChanged()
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
    if (!this.registeredTables.has(tableName)) {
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
      writeLocalRow(tableName, operation, recordId, queuePayload)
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
    for (const candId of findDependentQueueIds(failedTable, failedTempId, afterQueueId)) {
      this.markConflict(candId)
    }
  }

  private applyCreatedIdRemap(
    tableName: string,
    queueId: number,
    oldId: number,
    newId: number,
  ): void {
    run(`UPDATE ${tableName} SET id = ? WHERE id = ?`, [newId, oldId])
    run(
      'UPDATE sync_queue SET record_id = ?, base_version = NULL WHERE table_name = ? AND record_id = ? AND id > ?',
      [newId, tableName, oldId, queueId],
    )
    if (tableName === 'assets') {
      this.remapHandlers?.onAssetRemap(oldId, newId, queueId)
    } else if (tableName === 'accounts') {
      this.remapHandlers?.onAccountRemap(oldId, newId, queueId)
    } else if (tableName === 'categories') {
      this.remapHandlers?.onCategoryRemap?.(oldId, newId, queueId)
    } else if (tableName === 'tags') {
      this.remapHandlers?.onTagRemap?.(oldId, newId, queueId)
    } else if (tableName === 'daily_expenses') {
      run('UPDATE OR IGNORE expense_tags SET expense_id = ? WHERE expense_id = ?', [newId, oldId])
      run('DELETE FROM expense_tags WHERE expense_id = ?', [oldId])
      persist()
    } else if (tableName === 'transactions') {
      this.remapHandlers?.onTransactionRemap?.(oldId, newId, queueId)
    } else {
      persist()
    }
  }

  async pushLocal(): Promise<Map<string, Set<number>>> {
    const epoch = this.syncEpoch
    const pushedInCycle = new Map<string, Set<number>>()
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
      const itemLedgerId = Number(fresh.ledger_id || item.ledger_id || 0)
      const payload = parsePayload(fresh.payload)
      if (hasPendingParentTempDependency(item.id, item.table_name, recordId, payload)) {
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
          if (config) await def.api.update(recordId, payload, config)
          else await def.api.update(recordId, payload)
          if (epoch !== this.syncEpoch) return pushedInCycle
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
          if (hasPendingParentTempDependency(item.id, item.table_name, recordId, payload)) {
            this.markConflict(item.id, remotePayload)
            continue
          }
          // 校验/权限类永久失败：放弃队列项，记录错误供设置页提示；create 失败一并清理本地占位行，并将依赖该临时 ID 的后续项标为冲突以防级联丢失
          if (operation === 'create') {
            this.markDependentQueueConflicts(item.table_name, recordId, item.id)
            if (item.table_name === 'daily_expenses') {
              run('DELETE FROM expense_tags WHERE expense_id = ?', [recordId])
            }
            run(`DELETE FROM ${item.table_name} WHERE id = ?`, [recordId])
          }
          run('DELETE FROM sync_queue WHERE id = ?', [item.id])
          this.pushErrors.push({ queueId: item.id, table: item.table_name, message })
          persist()
          this.loadQueue()
        } else {
          // 429 / 5xx / 超时 / 网络瞬时错误：保留当前队列项并中断本轮推送，确保父实体未就绪时不继续推送后续依赖项
          break
        }
      }
    }
    return pushedInCycle
  }

  async pullRemote(
    pushedInCycle?: Map<string, Set<number>>,
    options?: { forceFull?: boolean },
  ): Promise<boolean> {
    const epoch = this.syncEpoch
    this.lastPullCursor = null
    const ok = await pullRemoteTables({
      tables: Object.keys(API_BY_TABLE),
      getApi: (table) => this.registeredTables.get(table)?.api ?? API_BY_TABLE[table],
      isEpochCurrent: () => epoch === this.syncEpoch,
      getActiveLedgerId: () => this.getActiveLedgerId(),
      markPendingResync: () => {
        this.pendingResync = true
      },
      markConflict: (queueId, remotePayload) => this.markConflict(queueId, remotePayload),
      pushedInCycle,
      lastSyncAt: this.lastSyncAt,
      lastSyncLedgerId: this.lastSyncLedgerId,
      forceFull: options?.forceFull,
      listTombstones: (params, config) => syncApi.listTombstones(params, config),
      onCursorCandidate: (serverTime, ledgerId) => {
        this.lastPullCursor = { serverTime, ledgerId }
      },
    })
    if (epoch === this.syncEpoch) {
      this.emitStateChanged()
    }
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
      let needsPullAfterDiscard = false
      const row = rowsFrom(
        query(
          'SELECT table_name, record_id, operation, remote_payload FROM sync_queue WHERE id = ?',
          [queueId],
        ),
      )[0]
      if (row) {
        const tableName = String(row.table_name)
        const recordId = Number(row.record_id)
        const operation = String(row.operation) as SyncOperation
        const remotePayload = parseRemotePayload(row.remote_payload)
        if (this.registeredTables.has(tableName)) {
          if (operation === 'create') {
            if (tableName === 'daily_expenses') {
              run('DELETE FROM expense_tags WHERE expense_id = ?', [recordId])
            }
            run(`DELETE FROM ${tableName} WHERE id = ?`, [recordId])
          } else if (remotePayload) {
            upsertLocalRow(tableName, { ...remotePayload, id: remotePayload.id ?? recordId })
          } else if (operation === 'delete') {
            run(`UPDATE ${tableName} SET __deleted = 0 WHERE id = ?`, [recordId])
            if (tableName === 'daily_expenses') {
              run('UPDATE expense_tags SET __deleted = 0 WHERE expense_id = ?', [recordId])
            }
          } else if (operation === 'update') {
            // 1004 更新冲突且缺少远端快照时，清空本地 updated_at 并触发一次拉取恢复远端状态
            run(`UPDATE ${tableName} SET updated_at = NULL WHERE id = ?`, [recordId])
            needsPullAfterDiscard = true
          }
        }
      }
      run('DELETE FROM sync_queue WHERE id = ?', [queueId])
      persist()
      this.loadQueue()
      if (needsPullAfterDiscard) {
        try {
          await this.pullRemote(undefined, { forceFull: true })
        } catch {
          // 离线降级：updated_at=NULL 已保证下次 pull 时由远端完整覆盖
        }
      }
    }
  }
}
