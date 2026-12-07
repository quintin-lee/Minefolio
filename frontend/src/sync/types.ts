/**
 * @file 移动端离线同步引擎类型与常量定义
 */

export type SyncOperation = 'create' | 'update' | 'delete'

export interface SyncRequestConfig {
  headers?: Record<string, string>
}

export interface SyncApi {
  create(payload: Record<string, unknown>, config?: SyncRequestConfig): Promise<unknown>
  update(id: number, payload: Record<string, unknown>, config?: SyncRequestConfig): Promise<unknown>
  delete(id: number, config?: SyncRequestConfig): Promise<unknown>
  list(params?: Record<string, unknown>, config?: SyncRequestConfig): Promise<unknown>
}

export interface SyncTableDef {
  table: string
  api: SyncApi
}

export interface RemapHandlers {
  onAssetRemap(oldId: number, newId: number, afterQueueId: number): void
  onAccountRemap(oldId: number, newId: number, afterQueueId: number): void
  onCategoryRemap?(oldId: number, newId: number, afterQueueId: number): void
  onTagRemap?(oldId: number, newId: number, afterQueueId: number): void
  onTransactionRemap?(oldId: number, newId: number, afterQueueId: number): void
}

export interface PushError {
  queueId: number
  table: string
  message: string
}

export interface SyncStateSnapshot {
  queue: import('@/types/mobile').SyncQueueItem[]
  syncing: boolean
  lastSyncAt: string | null
  pushErrors: PushError[]
}

/** 后端业务错误码：1001 鉴权失效、1004 资源/操作冲突 */
export const AUTH_FAIL_CODE = 1001
export const CONFLICT_CODE = 1004

/** 不标冲突、直接放弃队列项并提示用户的校验/权限类业务码 */
export const VALIDATION_CODES = new Set([1002, 1003, 2001])

export const SYNC_STATE_EVENT = 'minefolio:sync-state-changed'
export const SYNC_OWNER_KEY = 'minefolio_sync_owner_id'

export const LEDGER_SCOPED_TABLES = new Set([
  'categories',
  'assets',
  'accounts',
  'account_permissions',
  'transactions',
  'daily_expenses',
])
