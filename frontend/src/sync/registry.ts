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
import { flattenCategoryTree, syncLocalExpenseTags } from './helpers'
import type { SyncApi, SyncRequestConfig, SyncTableDef } from './types'

/** 默认可同步表的 REST 路径片段 -> SQLite 表名映射（供 offline-http 复用） */
export const DEFAULT_SYNC_TABLE_PATHS: Readonly<Record<string, string>> = {
  accounts: 'accounts',
  categories: 'categories',
  tags: 'tags',
  assets: 'assets',
  transactions: 'transactions',
  'daily-expenses': 'daily_expenses',
}

type DynamicApi = Record<string, ((...args: unknown[]) => Promise<unknown>) | undefined>

/**
 * 将各域 API 对象动态适配为 SyncApi 契约，并保持调用参数个数不变
 * （避免为省略的 config 传入多余的 undefined，兼容严格参数断言）。
 */
function adaptSyncApi(api: object, getMethod?: 'get' | 'detail'): SyncApi {
  const target = api as DynamicApi
  const adapted: SyncApi = {
    create: (payload: Record<string, unknown>, config?: SyncRequestConfig) =>
      config ? target.create!(payload, config) : target.create!(payload),
    update: (id: number, payload: Record<string, unknown>, config?: SyncRequestConfig) =>
      config ? target.update!(id, payload, config) : target.update!(id, payload),
    delete: (id: number, config?: SyncRequestConfig) =>
      config ? target.delete!(id, config) : target.delete!(id),
    list: (params?: Record<string, unknown>, config?: SyncRequestConfig) =>
      config ? target.list!(params, config) : target.list!(params),
  }
  if (getMethod) {
    adapted.get = (id: number, config?: SyncRequestConfig) => {
      const fn = target[getMethod]
      if (typeof fn !== 'function') return Promise.resolve(undefined)
      return config ? fn(id, config) : fn(id)
    }
  }
  return adapted
}

/** 创建默认 6 张可同步表的声明（按父 -> 子拓扑顺序排列） */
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
