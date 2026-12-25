import { describe, it, expect, beforeEach, vi } from 'vitest'

const storeMap = vi.hoisted(() => new Map<string, string>())

const mockCapacitor = vi.hoisted(() => ({
  isNativePlatform: vi.fn(() => true),
  getPlatform: vi.fn(() => 'android'),
}))

const mockBiometricAuth = vi.hoisted(() => ({
  authenticate: vi.fn(async () => undefined),
  checkBiometry: vi.fn(async () => ({ isAvailable: true, biometryType: 3, reason: '' })),
}))

const mockSecureStorage = vi.hoisted(() => ({
  set: vi.fn(async (key: string, data: unknown) => {
    storeMap.set(key, JSON.stringify(data))
  }),
  get: vi.fn(async (key: string) => {
    const raw = storeMap.get(key)
    if (raw === undefined) return null
    try {
      return JSON.parse(raw)
    } catch {
      throw Object.assign(new Error('Invalid data'), { code: 'invalidData' })
    }
  }),
  getItem: vi.fn(async (key: string) => storeMap.get(key) ?? null),
  remove: vi.fn(async (key: string) => storeMap.delete(key)),
}))

vi.mock('@capacitor/core', () => ({
  Capacitor: mockCapacitor,
}))

vi.mock('@aparajita/capacitor-biometric-auth', () => ({
  BiometricAuth: mockBiometricAuth,
  BiometryType: { none: 0, touchId: 1, faceId: 2, fingerprintAuthentication: 3 },
}))

vi.mock('@aparajita/capacitor-secure-storage', () => ({
  SecureStorage: mockSecureStorage,
  KeychainAccess: {
    whenUnlocked: 0,
    whenUnlockedThisDeviceOnly: 1,
    afterFirstUnlock: 2,
    afterFirstUnlockThisDeviceOnly: 3,
    whenPasscodeSetThisDeviceOnly: 4,
  },
  StorageErrorType: {
    missingKey: 'missingKey',
    invalidData: 'invalidData',
    osError: 'osError',
    unknownError: 'unknownError',
  },
}))

import {
  authenticateAndGetRefreshToken,
  clearBiometricCredential,
  isBiometricLoginEnabled,
  saveBiometricCredential,
  updateStoredRefreshToken,
} from '@/utils/biometric-auth'

describe('biometric-auth SecureStorage pairing', () => {
  beforeEach(() => {
    storeMap.clear()
    localStorage.clear()
    vi.clearAllMocks()
    mockCapacitor.isNativePlatform.mockReturnValue(true)
    mockCapacitor.getPlatform.mockReturnValue('android')
  })

  it('round-trips JSON-serialized token via set/get without wrapping quotes', async () => {
    const token = 'a'.repeat(64)
    await saveBiometricCredential(token, 'alice')

    expect(storeMap.get('mf_mobile_refresh_token')).toBe(JSON.stringify(token))
    expect(isBiometricLoginEnabled()).toBe(true)

    const retrieved = await authenticateAndGetRefreshToken('Verify', 'Cancel')
    expect(retrieved).toBe(token)
    expect(mockBiometricAuth.authenticate).toHaveBeenCalledWith({
      reason: 'Verify',
      cancelTitle: 'Cancel',
      allowDeviceCredential: false,
    })
    expect(mockSecureStorage.get).toHaveBeenCalledWith('mf_mobile_refresh_token', false, false)
    expect(mockSecureStorage.getItem).not.toHaveBeenCalled()
  })

  it('returns exact rotated token after updateStoredRefreshToken', async () => {
    const rotated = 'b'.repeat(64)
    await saveBiometricCredential('a'.repeat(64), 'alice')
    await updateStoredRefreshToken(rotated)

    const retrieved = await authenticateAndGetRefreshToken('Verify')
    expect(retrieved).toBe(rotated)
  })

  it('falls back to getItem when underlying storage contains a raw non-JSON string', async () => {
    const rawToken = 'c'.repeat(64)
    storeMap.set('mf_mobile_refresh_token', rawToken)

    const retrieved = await authenticateAndGetRefreshToken('Verify')
    expect(retrieved).toBe(rawToken)
    expect(mockSecureStorage.get).toHaveBeenCalledWith('mf_mobile_refresh_token', false, false)
    expect(mockSecureStorage.getItem).toHaveBeenCalledWith('mf_mobile_refresh_token')
  })

  it('throws BIOMETRIC_CREDENTIAL_MISSING when stored credential is absent', async () => {
    await expect(authenticateAndGetRefreshToken('Verify')).rejects.toThrow(
      'BIOMETRIC_CREDENTIAL_MISSING',
    )
  })

  it('clears localStorage flags and removes secure storage entry on clearBiometricCredential', async () => {
    await saveBiometricCredential('d'.repeat(64), 'alice')
    expect(localStorage.getItem('minefolio_biometric_enabled')).toBe('1')
    expect(localStorage.getItem('minefolio_biometric_user')).toBe('alice')
    expect(storeMap.has('mf_mobile_refresh_token')).toBe(true)

    await clearBiometricCredential()

    expect(localStorage.getItem('minefolio_biometric_enabled')).toBeNull()
    expect(localStorage.getItem('minefolio_biometric_user')).toBeNull()
    expect(mockSecureStorage.remove).toHaveBeenCalledWith('mf_mobile_refresh_token', false)
    expect(storeMap.has('mf_mobile_refresh_token')).toBe(false)
  })
})
