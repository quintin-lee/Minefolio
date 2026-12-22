/**
 * @file 移动端离线同步表的单一声明式注册表
 * @description 集中维护每张可同步表的 REST 路径、API 适配、账本作用域、外键引用、关联表与远端归一化钩子。
 *              新增可同步表时只需在此处追加一条声明，无需分别修改 remap/pull/offline-http。
 */

import { accountsApi } from '@/api/accounts'
import { assetsApi } from '@/api/assets'
import { categoriesApi } from '@/api/categories'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { tagsApi } from '@/api/tags'
import { transactionsApi } from '@/api/transactions'
import { transfersApi, type CreateTransferRequest } from '@/api/transfers'
import { flattenCategoryTree, syncLocalExpenseTags } from './helpers'
import type { SyncApi, SyncRequestConfig, SyncTableDef } from './types'

/** 默认可同步表的 REST 路径片段 -> SQLite 表名映射（供 offline-http 复用） */
export const DEFAULT_SYNC_TABLE_PATHS: Readonly<Record<string, string>> = {
  accounts: 'accounts',
  categories: 'categories',
  tags: 'tags',
  assets: 'assets',
  transactions: 'transactions',
  transfers: 'transfers',
  'daily-expenses': 'daily_expenses',
}

type SyncGetMethod = 'get' | 'detail'
type SyncGetFn = (id: number, config?: SyncRequestConfig) => Promise<unknown>

interface SyncableCrudApi<TCreate, TUpdate, TListParams> {
  create(data: TCreate, config?: SyncRequestConfig): Promise<unknown>
  update(id: number, data: TUpdate, config?: SyncRequestConfig): Promise<unknown>
  delete(id: number, config?: SyncRequestConfig): Promise<unknown>
  list(params?: TListParams, config?: SyncRequestConfig): Promise<unknown>
}

/**
 * 将各域 API 对象适配为 SyncApi 契约，并保持调用参数个数不变
 * （避免为省略的 config 传入多余的 undefined，兼容严格参数断言）。
 */
function adaptSyncApi<TCreate, TUpdate, TListParams, K extends SyncGetMethod>(
  api: SyncableCrudApi<TCreate, TUpdate, TListParams> & Record<K, SyncGetFn>,
  getMethod: K,
): SyncApi
function adaptSyncApi<TCreate, TUpdate, TListParams>(
  api: SyncableCrudApi<TCreate, TUpdate, TListParams>,
): SyncApi
function adaptSyncApi<TCreate, TUpdate, TListParams, K extends SyncGetMethod>(
  api: SyncableCrudApi<TCreate, TUpdate, TListParams> & Partial<Record<SyncGetMethod, SyncGetFn>>,
  getMethod?: K,
): SyncApi {
  const adapted: SyncApi = {
    create: (payload, config) =>
      config
        ? api.create(payload as unknown as TCreate, config)
        : api.create(payload as unknown as TCreate),
    update: (id, payload, config) =>
      config
        ? api.update(id, payload as unknown as TUpdate, config)
        : api.update(id, payload as unknown as TUpdate),
    delete: (id, config) => (config ? api.delete(id, config) : api.delete(id)),
    list: (params, config) =>
      config
        ? api.list(params as unknown as TListParams | undefined, config)
        : api.list(params as unknown as TListParams | undefined),
  }
  if (getMethod) {
    adapted.get = (id, config) => {
      const fn = api[getMethod]
      if (typeof fn !== 'function') return Promise.resolve(undefined)
      return config ? fn.call(api, id, config) : fn.call(api, id)
    }
  }
  return adapted
}

/**
 * transfers 服务端仅提供创建端点 (POST /api/transfers)：离线同步只推送 create，
 * 未提供 list 时 pull 自动跳过该表；update/delete 不可用，触发时拒推并保留队列项。
 */
function transfersSyncApi(): SyncApi {
  const notSupported = (): Promise<unknown> =>
    Promise.reject(new Error('transfers 离线同步仅支持 create 操作'))
  return {
    create: (payload, config) =>
      config
        ? transfersApi.create(payload as unknown as CreateTransferRequest, config)
        : transfersApi.create(payload as unknown as CreateTransferRequest),
    update: notSupported,
    delete: notSupported,
  }
}

/** 创建默认可同步表的声明（按父 -> 子拓扑顺序排列） */
export function createDefaultSyncTables(): SyncTableDef[] {
  return [
    {
      table: 'accounts',
      api: adaptSyncApi(accountsApi, 'get'),
      apiPath: 'accounts',
      ledgerScoped: true,
      listParams: { include_archived: 1 },
      references: [{ kind: 'scalar', table: 'assets', column: 'account_id' }],
    },
    {
      table: 'categories',
      api: adaptSyncApi(categoriesApi),
      apiPath: 'categories',
      ledgerScoped: true,
      normalizeRemoteRows: flattenCategoryTree,
      references: [
        { kind: 'scalar', table: 'categories', column: 'parent_id' },
        { kind: 'scalar', table: 'assets', column: 'category_id' },
        { kind: 'scalar', table: 'transactions', column: 'category_id' },
        { kind: 'scalar', table: 'daily_expenses', column: 'category_id' },
      ],
    },
    {
      table: 'tags',
      api: adaptSyncApi(tagsApi),
      apiPath: 'tags',
      ledgerScoped: false,
      references: [
        {
          kind: 'join',
          joinTable: 'expense_tags',
          column: 'tag_id',
          queueTable: 'daily_expenses',
          queueArrayKey: 'tags',
        },
      ],
    },
    {
      table: 'assets',
      api: adaptSyncApi(assetsApi, 'detail'),
      apiPath: 'assets',
      ledgerScoped: true,
      references: [
        { kind: 'scalar', table: 'daily_expenses', column: 'asset_id' },
        { kind: 'scalar', table: 'transactions', column: 'asset_id' },
        { kind: 'scalar', table: 'transactions', column: 'linked_asset_id' },
        { kind: 'scalar', table: 'transfers', column: 'from_asset_id' },
        { kind: 'scalar', table: 'transfers', column: 'to_asset_id' },
      ],
    },
    {
      table: 'transactions',
      api: adaptSyncApi(transactionsApi),
      apiPath: 'transactions',
      ledgerScoped: true,
      references: [{ kind: 'scalar', table: 'transactions', column: 'parent_tx_id' }],
    },
    {
      table: 'transfers',
      api: transfersSyncApi(),
      apiPath: 'transfers',
      ledgerScoped: true,
    },
    {
      table: 'daily_expenses',
      api: adaptSyncApi(dailyExpensesApi),
      apiPath: 'daily-expenses',
      ledgerScoped: true,
      references: [{ kind: 'join', joinTable: 'expense_tags', column: 'expense_id' }],
      childJoins: [{ joinTable: 'expense_tags', ownerColumn: 'expense_id' }],
      afterLocalWrite: (recordId, record) => {
        if (record.tags !== undefined) {
          syncLocalExpenseTags(recordId, record.tags)
        }
      },
    },
  ]
}
