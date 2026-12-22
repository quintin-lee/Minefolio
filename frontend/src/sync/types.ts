/**
 * @file 移动端离线同步引擎类型与常量定义
 */

export type SyncOperation = 'create' | 'update' | 'delete'

export interface SyncRequestConfig {
  headers?: Record<string, string>
}

export interface SyncApi {
  get?(id: number, config?: SyncRequestConfig): Promise<unknown>
  create(payload: Record<string, unknown>, config?: SyncRequestConfig): Promise<unknown>
  update(id: number, payload: Record<string, unknown>, config?: SyncRequestConfig): Promise<unknown>
  delete(id: number, config?: SyncRequestConfig): Promise<unknown>
  /** 仅创建端点（如 transfers）不提供 list 时 pull 自动跳过该表 */
  list?(params?: Record<string, unknown>, config?: SyncRequestConfig): Promise<unknown>
}

/** 标量外键引用：子表 column（及后续队列 payloadKey）指向当前表的 ID */
export interface ScalarFkRef {
  kind: 'scalar'
  table: string
  column: string
  payloadKey?: string
}

/** 多对多/子关联表引用：joinTable.column 指向当前表 ID；可选重写队列中的数组字段 */
export interface JoinTableRef {
  kind: 'join'
  joinTable: string
  column: string
  queueTable?: string
  queueArrayKey?: string
}

export type TableRefSpec = ScalarFkRef | JoinTableRef

/** 从属关联表声明：主行软删/恢复/硬删时联动处理的子关联表 */
export interface ChildJoinSpec {
  joinTable: string
  ownerColumn: string
}

/** 单表增量拉取游标 */
export interface TableCursor {
  serverTime: string
  ledgerId: number
}

/** 丢弃无远端快照的 update 冲突后，待恢复的持久化记录 */
export interface PendingDiscardRepair {
  table: string
  recordId: number
  ledgerId: number
}

export interface SyncTableDef {
  table: string
  api: SyncApi
  apiPath?: string
  ledgerScoped?: boolean
  listParams?: Record<string, unknown>
  normalizeRemoteRows?: (rows: Record<string, unknown>[]) => Record<string, unknown>[]
  references?: readonly TableRefSpec[]
  childJoins?: readonly ChildJoinSpec[]
  afterLocalWrite?: (recordId: number, record: Record<string, unknown>) => void
  onRemap?: (oldId: number, newId: number, afterQueueId: number) => void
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

export const SYNC_META_LAST_SYNC_AT = 'last_sync_at'
export const SYNC_META_LAST_SYNC_LEDGER_ID = 'last_sync_ledger_id'
export const SYNC_META_TABLE_CURSORS = 'table_cursors'
export const SYNC_META_PENDING_DISCARD_REPAIRS = 'pending_discard_repairs'

export const LEDGER_SCOPED_TABLES = new Set([
  'categories',
  'assets',
  'accounts',
  'account_permissions',
  'transactions',
  'transfers',
  'daily_expenses',
])
