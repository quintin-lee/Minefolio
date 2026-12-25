/**
 * @file 移动端离线 HTTP 代理客户端与本地存储降级处理
 * @description 拦截日常收支、交易流水、资产等核心业务的增删改请求，网络不可用时自动降级写入本地 SQLite 并入队待同步队列
 */

// frontend/src/utils/offline-http.ts
import type { AxiosRequestConfig } from 'axios'
import http, { isNetworkError } from './http'
export { isNetworkError }
import { query, rowsFrom } from '@/db/local'
import { useAuthStore } from '@/stores/auth'
import { SyncEngine } from '@/sync/SyncEngine'
import { isTempId } from '@/sync/helpers'
import { generateSyncIdempotencyKey } from '@/sync/idempotency'
import { DEFAULT_SYNC_TABLE_PATHS } from '@/sync/registry'
import { t } from '@/utils/locale'
import { ElMessage } from 'element-plus'

export { isTempId }

/** URL 路径片段到本地 SQLite 数据库表名的映射（复用同步注册表单一来源） */
const TABLE_BY_PATH: Readonly<Record<string, string>> = DEFAULT_SYNC_TABLE_PATHS
const TABLE_PATH_PATTERN = Object.keys(DEFAULT_SYNC_TABLE_PATHS)
  .map((p) => p.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'))
  .join('|')
const TABLE_URL_REGEX = new RegExp(`^(?:\\/api)?\\/(${TABLE_PATH_PATTERN})(?:\\/-?\\d+)?(?:\\?|$)`)

/**
 * 根据请求 URL 解析其对应的本地数据表名
 * 仅匹配集合路径或其数字 ID 子资源（如 `/daily-expenses`、`/daily-expenses/12`），
 * 排除 `/daily-expenses/import`、`/transactions/monthly` 等子动作接口。
 * @param url 请求路径
 * @returns 数据库表名，若不匹配返回 null
 */
function tableNameFromUrl(url: string): string | null {
  const m = url.match(TABLE_URL_REGEX)
  if (!m || !m[1]) return null
  return TABLE_BY_PATH[m[1]] ?? null
}

/**
 * 从 RESTful URL 路径中提取末尾资源数字 ID（支持负临时 ID）
 * @param url 请求路径 (如 "/assets/123" 或 "/assets/-1752120000000")
 * @returns 资源 ID 数字，若无返回 null
 */
function extractId(url: string): number | null {
  const m = url.match(/\/(-?\d+)(?:\?|$)/)
  return m ? Number(m[1]) : null
}

/**
 * 生成一个不与本地现有行和待同步队列冲突的负临时 ID (基于负时间戳，遇冲突递减)。
 * 离线创建的本地行、同步队列 record_id、外键引用必须使用同一 ID，
 * 否则同步完成后的 ID 重映射会失配并产生重复记录。
 * @param table 目标表名
 * @returns 可用的负临时记录 ID
 */
export function nextLocalId(table: string): number {
  let candidate = -Math.max(1, Date.now())
  while (
    rowsFrom(query(`SELECT id FROM ${table} WHERE id = ? LIMIT 1`, [candidate])).length > 0 ||
    rowsFrom(query('SELECT id FROM sync_queue WHERE record_id = ? LIMIT 1', [candidate])).length > 0
  ) {
    candidate -= 1
  }
  return candidate
}

/**
 * 判断错误是否属于 1001 鉴权未授权
 * @param err 捕获的异常对象
 * @returns 是否为鉴权异常
 */
function isAuthError(err: unknown): boolean {
  return (err as { response?: { data?: { code?: unknown } } } | null)?.response?.data?.code === 1001
}

export type OfflineRequestResult<T = Record<string, unknown>> = T & {
  offline?: boolean
  id?: number
}

/**
 * 执行支持离线降级的 HTTP 网络请求
 * @description
 * 1. 优先尝试向服务端发送在线请求
 * 2. 若发生 1001 鉴权错误则立即注销并抛出
 * 3. 若发生网络/超时故障且为写操作 (POST/PUT/DELETE) 并且匹配业务表，则降级写入本地 SQLite 并提示用户离线保存
 * 4. 读操作 (GET) 及 HTTP 4xx/5xx / 业务错误直接透传抛出
 *
 * @param method HTTP 方法 ('get' | 'post' | 'put' | 'delete')
 * @param url 接口路径
 * @param data 请求体参数 (可选)
 * @returns 请求响应数据或离线写入占位结果
 */
function enqueueOfflineWrite(
  table: string,
  id: number | null,
  operation: 'create' | 'update' | 'delete',
  data: Record<string, unknown> | undefined,
  idempotencyKey: string | undefined,
): { offline: true; id: number } {
  const rawPayloadId =
    typeof data?.id === 'number' && Number.isSafeInteger(data.id) ? data.id : null
  const recordId = id ?? rawPayloadId ?? nextLocalId(table)
  SyncEngine.getInstance().enqueue(
    table,
    recordId,
    operation,
    data ?? {},
    undefined,
    idempotencyKey,
  )
  ElMessage.success(t('viewsMobileCore.mobileComponents.runtime.offlineSaved'))
  return { offline: true, id: recordId }
}

export async function offlineRequest<T = Record<string, unknown>>(
  method: 'get' | 'post' | 'put' | 'delete',
  url: string,
  data?: Record<string, unknown>,
  config?: AxiosRequestConfig,
): Promise<OfflineRequestResult<T>> {
  const table = tableNameFromUrl(url)
  if (table) {
    const id = extractId(url)
    const operation: 'create' | 'update' | 'delete' =
      method === 'post' ? 'create' : method === 'put' ? 'update' : 'delete'
    const idempotencyKey = operation === 'create' ? generateSyncIdempotencyKey(table) : undefined
    const isAborted = Boolean(config?.signal?.aborted)
    if (
      method !== 'get' &&
      !isAborted &&
      typeof navigator !== 'undefined' &&
      navigator.onLine === false
    ) {
      return enqueueOfflineWrite(
        table,
        id,
        operation,
        data,
        idempotencyKey,
      ) as OfflineRequestResult<T>
    }
    try {
      const mergedHeaders = idempotencyKey
        ? {
            ...((config?.headers as Record<string, string> | undefined) ?? {}),
            'Idempotency-Key': idempotencyKey,
          }
        : config?.headers
      const reqConfig: AxiosRequestConfig = {
        ...config,
        method,
        url,
        data,
        ...(mergedHeaders ? { headers: mergedHeaders } : {}),
      }
      const res = await http.request<T>(reqConfig)
      return res as OfflineRequestResult<T>
    } catch (err: unknown) {
      if (isAuthError(err)) {
        await useAuthStore().logout?.({ skipServer: true, preserveBiometric: true })
        throw err
      }
      // 仅对明确传输层网络故障或当前明确离线状态下的写操作做离线落库；取消请求、JSON/加密/代码异常与服务端 4xx/5xx 直接抛出
      const isExplicitOffline = typeof navigator !== 'undefined' && navigator.onLine === false
      if (method === 'get' || (!isNetworkError(err) && !isExplicitOffline)) throw err
      return enqueueOfflineWrite(
        table,
        id,
        operation,
        data,
        idempotencyKey,
      ) as OfflineRequestResult<T>
    }
  }
  // 非业务表请求（如 summary、reports）→ 直接透传
  return (await http.request<T>({ ...config, method, url, data })) as OfflineRequestResult<T>
}

/**
 * 离线支持版 HTTP API 请求对象
 */
export const offlineApi = {
  /** 发送 GET 请求 */
  get: <T = Record<string, unknown>>(url: string, config?: AxiosRequestConfig) =>
    offlineRequest<T>('get', url, undefined, config),
  /** 发送 POST 请求 (离线自动落库) */
  post: <T = Record<string, unknown>>(
    url: string,
    data?: Record<string, unknown>,
    config?: AxiosRequestConfig,
  ) => offlineRequest<T>('post', url, data, config),
  /** 发送 PUT 请求 (离线自动落库) */
  put: <T = Record<string, unknown>>(
    url: string,
    data?: Record<string, unknown>,
    config?: AxiosRequestConfig,
  ) => offlineRequest<T>('put', url, data, config),
  /** 发送 DELETE 请求 (离线自动落库) */
  delete: <T = Record<string, unknown>>(url: string, config?: AxiosRequestConfig) =>
    offlineRequest<T>('delete', url, undefined, config),
}
