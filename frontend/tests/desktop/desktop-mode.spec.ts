import { describe, it, expect, beforeEach, vi } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'

const localDbMocks = vi.hoisted(() => ({
  initLocalDb: vi.fn(async () => ({})),
  resetLocalDb: vi.fn(),
}))

const syncMocks = vi.hoisted(() => ({
  adoptOwner: vi.fn(),
}))

vi.mock('@/db/local', () => localDbMocks)
vi.mock('@/stores/sync', () => ({
  useSyncStore: () => syncMocks,
}))

vi.mock('@/api/auth', () => ({
  authApi: {
    login: vi.fn().mockResolvedValue({ token: 'desktop-jwt' }),
    logout: vi.fn().mockResolvedValue(undefined),
    me: vi.fn().mockResolvedValue({ id: 1, username: 'admin', created_at: '2026-01-01' }),
    verify2FaLogin: vi.fn(),
    changePassword: vi.fn(),
    register: vi.fn(),
  },
}))

vi.mock('@/api/system', () => ({
  systemApi: {
    status: vi.fn().mockResolvedValue({ initialized: true }),
    setup: vi.fn(),
  },
}))

import { useAuthStore } from '@/stores/auth'
import { clearCryptoKeyCache } from '@/utils/crypto'

describe('desktop build mode (__IS_MOBILE__ === false)', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    clearCryptoKeyCache()
    vi.clearAllMocks()

    global.fetch = vi.fn().mockResolvedValue({
      ok: true,
      json: async () => ({
        code: 0,
        data: { public_key: { kty: 'RSA', n: 'u1lq', e: 'AQAB' } },
      }),
    }) as any

    vi.spyOn(crypto.subtle, 'importKey').mockResolvedValue({} as CryptoKey)
    vi.spyOn(crypto.subtle, 'encrypt').mockResolvedValue(new Uint8Array([1, 2, 3]).buffer)
  })

  it('compiles with __IS_MOBILE__ set to false', () => {
    expect(__IS_MOBILE__).toBe(false)
  })

  it('skips offline local DB init and sync owner adoption during desktop login', async () => {
    const auth = useAuthStore()
    const res = await auth.login('admin', 'password123')

    expect(res.token).toBe('desktop-jwt')
    expect(auth.user?.username).toBe('admin')
    expect(localDbMocks.initLocalDb).not.toHaveBeenCalled()
    expect(syncMocks.adoptOwner).not.toHaveBeenCalled()
  })
})
