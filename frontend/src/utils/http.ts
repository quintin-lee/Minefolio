/**
 * @file Axios HTTP 统一网络客户端
 * @description 封装 Axios 实例，自动解包响应数据外壳 ({ code, message, data } -> data)，自动注入 JWT Bearer Token、X-Ledger-Id 与 X-CSRF-Token，
 * 统一处理 1001 鉴权失效重定向与错误防抖 Toast 提示，并支持桌面端与移动端多平台适配。
 */

import axios from 'axios'
import type { AxiosInstance, AxiosResponse, AxiosRequestConfig } from 'axios'

/** 后端统一响应信封 */
export interface ApiEnvelope<T = unknown> {
  code: number
  error_key?: string
  message: string
  data: T
}

/**
 * 解包后端响应信封 ({ code, message, data } -> data)。
 * 全站唯一的网络边界类型断点：调用方以 http.get<T>/post<T>/put<T>/delete<T> 声明解包后载荷类型，
 * 此处 unknown -> T 断言承载该约定。仅当 body 形状匹配 {code:number, message:string, data?}（非数组）
 * 且 data 不为 undefined（包括 null、0、false、""）时解包；domain payload 恰含 data 字段时原样返回。
 */
export function unwrapEnvelope<T>(body: unknown): T {
  if (
    body &&
    typeof body === 'object' &&
    !Array.isArray(body) &&
    typeof (body as Record<string, unknown>).code === 'number' &&
    typeof (body as Record<string, unknown>).message === 'string' &&
    'data' in body
  ) {
    const data = (body as { data?: unknown }).data
    if (data !== undefined) {
      return data as T
    }
  }
  return body as T
}
import { useAuthStore } from '@/stores/auth'
import { ElMessage } from 'element-plus'
import i18n from '@/composables/useI18n'
import { resolveApiErrorMessage } from '@/utils/error-i18n'

/** 移动端运行模式标识 */
let mobileMode = false

/**
 * 设置移动端模式开关 (关闭桌面式全局 401 路由强行跳转与网络错误 Toast，交由离线同步机制处理)
 * @param on 是否启用移动端模式
 */
export function setMobileMode(on: boolean): void {
  mobileMode = on
}

/**
 * 获取当前是否处于移动端运行模式
 */
export function isMobileMode(): boolean {
  return mobileMode
}

const NETWORK_ERROR_CODES = new Set([
  'ERR_NETWORK',
  'ECONNABORTED',
  'ETIMEDOUT',
  'ECONNREFUSED',
  'ECONNRESET',
  'ENOTFOUND',
  'EAI_AGAIN',
  'ENETUNREACH',
  'EHOSTUNREACH',
  'ERR_INTERNET_DISCONNECTED',
  'ERR_NAME_NOT_RESOLVED',
  'ERR_CONNECTION_REFUSED',
  'ERR_CONNECTION_RESET',
  'ERR_CONNECTION_TIMED_OUT',
  'ERR_TIMED_OUT',
])

const NON_NETWORK_ERROR_NAMES = new Set([
  'AbortError',
  'CanceledError',
  'SyntaxError',
  'ReferenceError',
  'RangeError',
  'URIError',
  'EvalError',
  'OperationError',
  'InvalidAccessError',
  'DataError',
  'NotSupportedError',
  'QuotaExceededError',
])

const NETWORK_MESSAGE_RE =
  /^(?:network error|failed to fetch|load failed|fetch failed|network request failed)$/i
const NETWORK_DETAIL_RE =
  /^networkerror\b|^timeout of \d+ms exceeded|network unreachable|connection refused|connection reset|socket hang up|internet connection appears to be offline/i

/**
 * 严格判定错误是否为无服务端响应的传输层网络/超时故障：
 * 排除取消请求 (AbortError / CanceledError / ERR_CANCELED)、HTTP 响应错误、加密/JSON/本地代码逻辑错误。
 */
export function isNetworkError(err: unknown): boolean {
  if (!err || typeof err !== 'object') return false
  if (axios.isCancel(err)) return false

  const e = err as {
    response?: unknown
    request?: unknown
    isAxiosError?: unknown
    code?: unknown
    name?: unknown
    message?: unknown
    crypto_failed?: unknown
  }
  if (e.response !== undefined && e.response !== null) return false
  if (e.crypto_failed === true) return false

  const code = typeof e.code === 'string' ? e.code : ''
  const name = typeof e.name === 'string' ? e.name : ''
  if (code === 'ERR_CANCELED' || code === 'ABORT_ERR') return false
  if (NON_NETWORK_ERROR_NAMES.has(name)) return false
  if (
    err instanceof SyntaxError ||
    err instanceof ReferenceError ||
    err instanceof RangeError ||
    err instanceof URIError ||
    err instanceof EvalError ||
    err instanceof TypeError
  ) {
    // Safari / Firefox / Chrome 在 fetch 断网时常抛出无 response 的 TypeError("Failed to fetch" / "Load failed")
    const typeMsg = typeof e.message === 'string' ? e.message.trim() : ''
    if (
      err instanceof TypeError &&
      (NETWORK_MESSAGE_RE.test(typeMsg) || NETWORK_DETAIL_RE.test(typeMsg))
    ) {
      return true
    }
    return false
  }

  if (code && NETWORK_ERROR_CODES.has(code)) {
    return true
  }
  const msg = typeof e.message === 'string' ? e.message.trim() : ''
  if (NETWORK_MESSAGE_RE.test(msg) || NETWORK_DETAIL_RE.test(msg)) {
    return true
  }
  if (e.isAxiosError === true && Boolean(e.request) && !code) {
    return true
  }
  return false
}

/**
 * 移动端未接入离线本地库的只读视图在请求失败时调用：抑制重复弹窗并在断网时给出明确离线提示
 */
export function notifyMobileReadError(err: unknown, moduleLabel: string): void {
  if (!isNetworkError(err)) {
    return
  }
  showDebouncedError(i18n.global.t('errors.mobileOfflineRead', { module: moduleLabel }))
}

/** 上次错误提示内容 */
let lastErrorMsg = ''
/** 上次错误提示时间戳 */
let lastErrorTime = 0

/**
 * 带有防抖功能的错误消息弹出提示 (1.5秒内相同错误信息不重复弹窗)
 * @param msg 错误文本
 */
function showDebouncedError(msg: string) {
  const now = Date.now()
  if (msg === lastErrorMsg && now - lastErrorTime < 1500) {
    return
  }
  lastErrorMsg = msg
  lastErrorTime = now
  ElMessage.error(msg)
}

/** 是否正在处理 401 鉴权未授权跳转 */
let isHandlingAuthError = false

/** 自定义 401 鉴权失效处理钩子 (由 main 或 main-mobile 注入特定平台的 router 导航) */
type AuthErrorHandler = () => void
let customAuthErrorHandler: AuthErrorHandler | null = null

/**
 * 注入自定义 401 鉴权失效处理钩子
 * @param handler 回调函数
 */
export function setAuthErrorHandler(handler: AuthErrorHandler | null): void {
  customAuthErrorHandler = handler
}

/**
 * 处理 1001 登录鉴权失效：注销状态并安全导航回登录页
 */
export function handleAuthError() {
  if (isHandlingAuthError) return
  isHandlingAuthError = true
  useAuthStore().logout({ skipServer: true, preserveBiometric: true })

  if (customAuthErrorHandler) {
    try {
      customAuthErrorHandler()
    } finally {
      setTimeout(() => {
        isHandlingAuthError = false
      }, 1000)
    }
    return
  }

  if (!mobileMode) {
    if (typeof window !== 'undefined' && window.location.pathname !== '/login') {
      window.location.href = '/login'
    }
  }
  setTimeout(() => {
    isHandlingAuthError = false
  }, 1000)
}

export {
  STORAGE_KEY_SERVER_URL,
  onServerUrlChange,
  normalizeServerUrl,
  isValidServerUrl,
  getServerUrl,
  isCustomServerUrl,
  setServerUrl,
  resetServerUrl,
  buildApiUrl,
  getAxiosBaseUrl,
  testServerConnection,
  type ServerConnectionTestResult,
  type ServerUrlChangeHook,
} from './server-url'
import { getAxiosBaseUrl, onServerUrlChange } from './server-url'
import { clearCryptoKeyCache, getServerCryptoMeta } from './crypto'
import {
  decryptAxiosResponse,
  encryptAxiosRequest,
  restoreConfigForRetry,
  type EncryptedAxiosConfig,
} from './payload-crypto'

/**
 * 从 document.cookie 中安全提取指定 Cookie 值
 * @description 使用正则匹配完整 Cookie 名称与值，避免因 HttpOnly / SameSite 等顺序变化导致的分隔符解析失败
 * @param name Cookie 键名 (如 'csrf_token')
 * @returns 解码后的 Cookie 字符串值，若不存在返回 null
 */
export function getCookie(name: string): string | null {
  const cookie = document.cookie || ''
  const re = new RegExp('(?:^|;\\s*)' + name.replace(/[.*+?^${}()|[\\]\\.]/g, '\\$&') + '=([^;]*)')
  const match = cookie.match(re)
  return match && match[1] ? decodeURIComponent(match[1]) : null
}

function isBlobLike(data: unknown): data is Blob {
  return (
    (typeof Blob !== 'undefined' && data instanceof Blob) ||
    Object.prototype.toString.call(data) === '[object Blob]'
  )
}

async function readBlobText(blob: Blob): Promise<string> {
  if (typeof blob.text === 'function') {
    return blob.text()
  }
  return new Promise<string>((resolve, reject) => {
    const reader = new FileReader()
    reader.onload = () => resolve(String(reader.result ?? ''))
    reader.onerror = () => reject(reader.error ?? new Error('Failed to read blob'))
    reader.readAsText(blob)
  })
}

async function parseBlobErrorBody(data: unknown): Promise<ApiEnvelope | undefined> {
  if (isBlobLike(data) && typeof data.type === 'string' && data.type.includes('application/json')) {
    try {
      const text = await readBlobText(data)
      return JSON.parse(text) as ApiEnvelope
    } catch {
      return undefined
    }
  }
  return undefined
}

/**
 * 创建并配置预置拦截器的 Axios 实例
 * @returns AxiosInstance
 */
function createHttp(): AxiosInstance {
  const instance = axios.create({
    baseURL: getAxiosBaseUrl(),
    timeout: 10000,
    // 鉴权走 JWT Bearer (Authorization 头)，CSRF 走自定义 X-CSRF-Token 头 (拦截器手动注入)，
    // 均不依赖 cookie。withCredentials=true 会强制 CORS 响应必须带
    // Access-Control-Allow-Credentials + 精确 origin，在 Capacitor WebView 下反向代理
    // 未配置该响应头时请求被 CORS 拦截 (抛无 response 的 TypeError)，表现为
    // "测试连接成功 (fetch 不受 withCredentials 约束) 但登录失败 (axios 被拦)"。
    // 桌面浏览器与移动端统一关闭，彻底消除该差异。
    withCredentials: false,
  })

  // 请求拦截器：自动注入最新 baseURL、JWT Bearer Token、X-Ledger-Id、CSRF Token 及全接口加密信封
  instance.interceptors.request.use(async (config) => {
    config.baseURL = getAxiosBaseUrl()
    const auth = useAuthStore()
    if (auth.token) {
      config.headers.Authorization = `Bearer ${auth.token}`
    }
    const activeLedgerId = localStorage.getItem('minefolio_active_ledger_id')
    const headers = config.headers as Record<string, unknown> | undefined
    const hasLedgerHeader = Boolean(headers?.['X-Ledger-Id'] || headers?.['x-ledger-id'])
    if (activeLedgerId && !hasLedgerHeader) {
      config.headers['X-Ledger-Id'] = activeLedgerId
    }
    const method = (config.method || 'get').toUpperCase()
    if (method !== 'GET' && method !== 'HEAD' && method !== 'OPTIONS') {
      const csrf = getCookie('csrf_token')
      if (csrf) {
        config.headers['X-CSRF-Token'] = csrf
      }
    }
    return encryptAxiosRequest(config)
  })

  const shouldRetryCryptoError = (code: unknown, config?: AxiosRequestConfig): boolean => {
    const encCfg = config as EncryptedAxiosConfig | undefined
    return !encCfg?.__mfEncRetried && (code === 1010 || code === 1011 || code === 1012)
  }

  // 响应拦截器：自动解密加密信封并统一处理业务异常与鉴权失败；信封解包由 http.get/post/put/delete 包装函数完成
  instance.interceptors.response.use(
    async (res: AxiosResponse) => {
      await decryptAxiosResponse(res)
      const parsedBlob = await parseBlobErrorBody(res.data)
      const body = (parsedBlob ?? res.data) as ApiEnvelope | undefined
      if (body && typeof body === 'object' && typeof body.code === 'number' && body.code !== 0) {
        if (shouldRetryCryptoError(body.code, res.config)) {
          clearCryptoKeyCache()
          await getServerCryptoMeta({ forceRefresh: true })
          const retryCfg = restoreConfigForRetry(res.config as EncryptedAxiosConfig)
          return instance.request(retryCfg)
        }
        if (body.code === 1001) {
          handleAuthError()
        } else {
          showDebouncedError(resolveApiErrorMessage(body, res.status))
        }
        return Promise.reject({
          response: {
            status: body.code === 1003 ? 404 : res.status,
            data: body,
          },
        })
      }
      return res
    },
    async (err) => {
      if (err.response) {
        await decryptAxiosResponse(err.response)
        const parsedBlob = await parseBlobErrorBody(err.response.data)
        if (parsedBlob) {
          err.response.data = parsedBlob
        }
        const code = err.response.data?.code
        if (shouldRetryCryptoError(code, err.config)) {
          clearCryptoKeyCache()
          await getServerCryptoMeta({ forceRefresh: true })
          const retryCfg = restoreConfigForRetry(err.config as EncryptedAxiosConfig)
          return instance.request(retryCfg)
        }
        if (code === 1001 || err.response.status === 401) {
          handleAuthError()
        } else if (code) {
          showDebouncedError(resolveApiErrorMessage(err.response.data, err.response.status))
        } else if (err?.code !== 'ERR_CANCELED') {
          showDebouncedError(resolveApiErrorMessage(err.response.data, err.response.status))
        }
      } else if (
        !mobileMode &&
        err?.code !== 'ERR_CANCELED' &&
        err?.name !== 'AbortError' &&
        err?.name !== 'CanceledError'
      ) {
        showDebouncedError(i18n.global.t('errors.networkError'))
      }
      return Promise.reject(err)
    },
  )

  return instance
}

const httpInstance: AxiosInstance = createHttp()

// Exposed so interceptor tests can attach axios-mock-adapter to this exact instance.
export { httpInstance }

// 当服务端地址发生变更时自动更新 Axios 实例的默认 baseURL
onServerUrlChange(() => {
  httpInstance.defaults.baseURL = getAxiosBaseUrl()
})

/**
 * 类型化请求包装：返回解包后的 data（Promise<T>），调用方以单一泛型声明载荷类型。
 * 解包约定见 unwrapEnvelope；拦截器仅负责错误映射，不再改写响应体。
 */
const http = {
  get: <T>(url: string, config?: AxiosRequestConfig) =>
    httpInstance.get<T>(url, config).then((res) => unwrapEnvelope<T>(res.data)),
  post: <T>(url: string, data?: unknown, config?: AxiosRequestConfig) =>
    httpInstance.post<T>(url, data, config).then((res) => unwrapEnvelope<T>(res.data)),
  put: <T>(url: string, data?: unknown, config?: AxiosRequestConfig) =>
    httpInstance.put<T>(url, data, config).then((res) => unwrapEnvelope<T>(res.data)),
  delete: <T>(url: string, config?: AxiosRequestConfig) =>
    httpInstance.delete<T>(url, config).then((res) => unwrapEnvelope<T>(res.data)),
  request: <T>(config: AxiosRequestConfig) =>
    httpInstance.request<T>(config).then((res) => unwrapEnvelope<T>(res.data)),
}

export default http
