import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import MockAdapter from 'axios-mock-adapter'
import {
  getAxiosBaseUrl,
  httpInstance,
  resetServerUrl,
  setAuthErrorHandler,
  setServerUrl,
} from '@/utils/http'
import { clearCryptoKeyCache } from '@/utils/crypto'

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
    expect(state.logout).toHaveBeenCalledWith({ skipServer: true })
    expect(onAuthError).toHaveBeenCalledTimes(1)

    // handleAuthError releases its re-entry guard after 1s.
    await new Promise((resolve) => setTimeout(resolve, 1100))
  })
})
