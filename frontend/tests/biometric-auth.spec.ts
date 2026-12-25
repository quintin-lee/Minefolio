import { describe, it, expect, beforeEach, vi } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'

const biometricMocks = vi.hoisted(() => ({
  verifyBiometricPrompt: vi.fn(),
  getOrCreateDeviceId: vi.fn(() => 'dev-uuid-123'),
  getMobileDeviceName: vi.fn(() => 'Android Device'),
  saveBiometricCredential: vi.fn(),
  authenticateAndGetRefreshToken: vi.fn(),
  updateStoredRefreshToken: vi.fn(),
  clearBiometricCredential: vi.fn(),
  isBiometricLoginEnabled: vi.fn(() => false),
  checkBiometricSupport: vi.fn(async () => ({ isAvailable: true, biometryType: 3, reason: '' })),
  isNativeMobile: vi.fn(() => true),
  getBiometricUsername: vi.fn(() => 'alice'),
}))

const authApiMocks = vi.hoisted(() => ({
  me: vi.fn(async () => ({
    id: 1,
    username: 'alice',
    role: 'user',
    created_at: '2026-01-01T00:00:00Z',
  })),
  logout: vi.fn(async () => undefined),
  mobileBiometricRegister: vi.fn(async () => ({
    refresh_token: 'rt-initial-001',
    refresh_expires_in: 2592000,
  })),
  mobileRefresh: vi.fn(async () => ({
    token: 'jwt-new-24h',
    expires_in: 86400,
    refresh_token: 'rt-rotated-002',
    refresh_expires_in: 2592000,
  })),
  mobileBiometricRevoke: vi.fn(async () => undefined),
}))

vi.mock('@/utils/biometric-auth', () => biometricMocks)
vi.mock('@/api/auth', () => ({ authApi: authApiMocks }))
vi.mock('@/db/local', () => ({ initLocalDb: vi.fn(async () => undefined) }))
vi.mock('@/stores/sync', () => ({ useSyncStore: () => ({ adoptOwner: vi.fn() }) }))

import { useAuthStore } from '@/stores/auth'

describe('authStore mobile biometric flow', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('enables biometric login and saves 30-day refresh token', async () => {
    const auth = useAuthStore()
    auth.setToken('jwt-initial')
    auth.setUser({ id: 1, username: 'alice', created_at: '2026-01-01T00:00:00Z' })

    await auth.enableBiometricLogin('Verify to enable')

    expect(biometricMocks.verifyBiometricPrompt).toHaveBeenCalledWith('Verify to enable', undefined)
    expect(authApiMocks.mobileBiometricRegister).toHaveBeenCalledWith(
      'dev-uuid-123',
      'Android Device',
    )
    expect(biometricMocks.saveBiometricCredential).toHaveBeenCalledWith('rt-initial-001', 'alice')
    expect(auth.biometricEnabled).toBe(true)
  })

  it('logs in with biometric prompt, rotates refresh token, and stores 24h JWT', async () => {
    biometricMocks.authenticateAndGetRefreshToken.mockResolvedValueOnce('rt-initial-001')
    const auth = useAuthStore()

    const res = await auth.loginWithBiometric('Verify to sign in', 'Cancel')

    expect(biometricMocks.authenticateAndGetRefreshToken).toHaveBeenCalledWith(
      'Verify to sign in',
      'Cancel',
    )
    expect(authApiMocks.mobileRefresh).toHaveBeenCalledWith('dev-uuid-123', 'rt-initial-001')
    expect(res.token).toBe('jwt-new-24h')
    expect(auth.token).toBe('jwt-new-24h')
    expect(localStorage.getItem('token')).toBe('jwt-new-24h')
    expect(biometricMocks.updateStoredRefreshToken).toHaveBeenCalledWith('rt-rotated-002')
  })

  it('clears local biometric credential when server rejects with 401/1001', async () => {
    biometricMocks.authenticateAndGetRefreshToken.mockResolvedValueOnce('rt-expired')
    authApiMocks.mobileRefresh.mockRejectedValueOnce({
      response: { status: 401, data: { code: 1001 } },
    })
    const auth = useAuthStore()
    auth.biometricEnabled = true

    await expect(auth.loginWithBiometric('Verify')).rejects.toBeTruthy()
    expect(biometricMocks.clearBiometricCredential).toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(false)
  })

  it('clears stale biometric credential when stored credential is missing', async () => {
    biometricMocks.authenticateAndGetRefreshToken.mockRejectedValueOnce(
      new Error('BIOMETRIC_CREDENTIAL_MISSING'),
    )
    const auth = useAuthStore()
    auth.biometricEnabled = true

    await expect(auth.loginWithBiometric('Verify')).rejects.toThrow('BIOMETRIC_CREDENTIAL_MISSING')
    expect(biometricMocks.clearBiometricCredential).toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(false)
    expect(authApiMocks.mobileRefresh).not.toHaveBeenCalled()
  })

  it('preserves biometric credential when prompt is cancelled by user', async () => {
    biometricMocks.authenticateAndGetRefreshToken.mockRejectedValueOnce({ code: 'userCancel' })
    const auth = useAuthStore()
    auth.biometricEnabled = true

    await expect(auth.loginWithBiometric('Verify')).rejects.toEqual({ code: 'userCancel' })
    expect(biometricMocks.clearBiometricCredential).not.toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(true)
  })

  it('clears stale biometric credential on account switch during fetchUser', async () => {
    const auth = useAuthStore()
    auth.biometricEnabled = true
    biometricMocks.getBiometricUsername.mockReturnValue('alice')
    authApiMocks.me.mockResolvedValueOnce({
      id: 2,
      username: 'bob',
      role: 'user',
      created_at: '2026-01-01T00:00:00Z',
    })

    await auth.fetchUser()

    expect(biometricMocks.clearBiometricCredential).toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(false)
  })

  it('preserves biometric credential when same user fetches profile', async () => {
    const auth = useAuthStore()
    auth.biometricEnabled = true
    biometricMocks.getBiometricUsername.mockReturnValue('alice')
    authApiMocks.me.mockResolvedValueOnce({
      id: 1,
      username: 'alice',
      role: 'user',
      created_at: '2026-01-01T00:00:00Z',
    })

    await auth.fetchUser()

    expect(biometricMocks.clearBiometricCredential).not.toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(true)
  })

  it('revokes device credential when disabling biometric login', async () => {
    const auth = useAuthStore()
    auth.setToken('jwt-active')
    auth.biometricEnabled = true

    await auth.disableBiometricLogin()

    expect(authApiMocks.mobileBiometricRevoke).toHaveBeenCalledWith('dev-uuid-123')
    expect(biometricMocks.clearBiometricCredential).toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(false)
  })

  it('preserves biometric credential on 401 session expiry logout', async () => {
    const auth = useAuthStore()
    auth.setToken('jwt-expired')
    auth.biometricEnabled = true
    biometricMocks.isBiometricLoginEnabled.mockReturnValue(true)

    await auth.logout({ skipServer: true, preserveBiometric: true })

    expect(auth.token).toBe('')
    expect(authApiMocks.mobileBiometricRevoke).not.toHaveBeenCalled()
    expect(biometricMocks.clearBiometricCredential).not.toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(true)
  })

  it('revokes device credential and clears local storage on explicit logout', async () => {
    const auth = useAuthStore()
    auth.setToken('jwt-active')
    auth.biometricEnabled = true
    biometricMocks.isBiometricLoginEnabled.mockReturnValue(true)

    await auth.logout()

    expect(authApiMocks.mobileBiometricRevoke).toHaveBeenCalledWith('dev-uuid-123', 'jwt-active')
    expect(authApiMocks.logout).toHaveBeenCalledWith('jwt-active')
    expect(biometricMocks.clearBiometricCredential).toHaveBeenCalled()
    expect(auth.biometricEnabled).toBe(false)
  })
})
