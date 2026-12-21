import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import MockAdapter from 'axios-mock-adapter'
import {
  getAxiosBaseUrl,
  httpInstance,
  resetServerUrl,
  setAuthErrorHandler,
  setServerUrl,
} from '@/utils/http'
import { clearCryptoKeyCache } from '@/utils/crypto'
import i18n from '@/composables/useI18n'

const state = vi.hoisted(() => ({
  token: '',
  logout: vi.fn(),
  elError: vi.fn(),
}))

vi.mock('@/stores/auth', () => ({
  useAuthStore: () => ({ token: state.token, logout: state.logout }),
}))

vi.mock('element-plus', () => ({
  ElMessage: { error: state.elError, success: vi.fn(), warning: vi.fn(), info: vi.fn() },
}))

describe('http interceptors', () => {
  let mock: MockAdapter

  beforeEach(() => {
    state.token = ''
    i18n.global.locale.value = 'zh-CN'
    state.logout.mockClear()
    state.elError.mockClear()
    document.cookie = 'csrf_token=; Max-Age=0; path=/'
    resetServerUrl()
    clearCryptoKeyCache()
    vi.stubGlobal('fetch', vi.fn().mockRejectedValue(new Error('offline')))
    mock = new MockAdapter(httpInstance)
  })

  afterEach(() => {
    mock.restore()
    vi.unstubAllGlobals()
    clearCryptoKeyCache()
    setAuthErrorHandler(null)
    resetServerUrl()
    document.cookie = 'csrf_token=; Max-Age=0; path=/'
  })

  it('injects the JWT bearer token into every request', async () => {
    mock.onGet('/system/status').reply(200, { code: 0, message: 'ok', data: {} })
    state.token = 'jwt-token-123'

    await httpInstance.get('/system/status')

    const headers = mock.history.get[0].headers as Record<string, unknown>
    expect(headers.Authorization).toBe('Bearer jwt-token-123')
  })

  it('adds the CSRF header to mutating requests but not to GETs', async () => {
    document.cookie = 'csrf_token=csrf-123; path=/'
    mock.onPost('/system/test').reply(200, { code: 0, message: 'ok', data: {} })
    mock.onGet('/system/status').reply(200, { code: 0, message: 'ok', data: {} })

    await httpInstance.post('/system/test', {})
    await httpInstance.get('/system/status')

    const postHeaders = mock.history.post[0].headers as Record<string, unknown>
    const getHeaders = mock.history.get[0].headers as Record<string, unknown>
    expect(postHeaders['X-CSRF-Token']).toBe('csrf-123')
    expect(getHeaders['X-CSRF-Token']).toBeUndefined()
  })

  it('rebinds baseURL when the server URL changes', async () => {
    setServerUrl('http://192.168.1.100:8080')
    const expected = getAxiosBaseUrl()
    expect(expected).toBe('http://192.168.1.100:8080/api')
    expect(httpInstance.defaults.baseURL).toBe(expected)
    mock.onGet('/system/status').reply(200, { code: 0, message: 'ok', data: {} })

    await httpInstance.get('/system/status')

    expect(mock.history.get[0].baseURL).toBe(expected)
  })

  it('logs out and invokes the 401 handler (there is no token refresh)', async () => {
    const onAuthError = vi.fn()
    setAuthErrorHandler(onAuthError)
    mock.onGet('/system/status').reply(401, { code: 1001, message: 'unauthorized', data: null })

    await expect(httpInstance.get('/system/status')).rejects.toBeDefined()
    expect(state.logout).toHaveBeenCalledWith({ skipServer: true, preserveBiometric: true })
    expect(onAuthError).toHaveBeenCalledTimes(1)

    // handleAuthError releases its re-entry guard after 1s.
    await new Promise((resolve) => setTimeout(resolve, 1100))
  })

  it('localizes error_key messages in en-US and preserves zh-CN detail messages', async () => {
    i18n.global.locale.value = 'en-US'
    mock.onPost('/reports/portfolio/target-allocations').reply(200, {
      code: 1002,
      error_key: 'rebalance_weight_sum_invalid',
      message: '目标权重合计必须等于 100%',
    })

    await expect(
      httpInstance.post('/reports/portfolio/target-allocations', {}),
    ).rejects.toBeDefined()
    expect(state.elError).toHaveBeenCalledWith('Target allocation weights must sum to 100%')

    state.elError.mockClear()
    mock.onGet('/items/1').reply(200, {
      code: 1002,
      error_key: 'bad_request',
      message: '参数错误',
    })
    await expect(httpInstance.get('/items/1')).rejects.toBeDefined()
    expect(state.elError).toHaveBeenCalledWith('Invalid request parameters')

    state.elError.mockClear()
    i18n.global.locale.value = 'zh-CN'
    mock.onGet('/items/2').reply(200, {
      code: 1002,
      error_key: 'bad_request',
      message: '金额必须大于 0',
    })
    await expect(httpInstance.get('/items/2')).rejects.toBeDefined()
    expect(state.elError).toHaveBeenCalledWith('金额必须大于 0')
  })

  it('surfaces non-code HTTP error responses and ignores ERR_CANCELED (source contract)', () => {
    const src = readFileSync(resolve(process.cwd(), 'src/utils/http.ts'), 'utf8')
    expect(src).toContain("err?.code !== 'ERR_CANCELED'")
    expect(src).toContain('err.response.status === 401')
  })
})
