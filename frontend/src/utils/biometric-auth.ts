import { Capacitor } from '@capacitor/core'
import { BiometricAuth, BiometryType } from '@aparajita/capacitor-biometric-auth'
import {
  KeychainAccess,
  SecureStorage,
  StorageErrorType,
} from '@aparajita/capacitor-secure-storage'
import { getServerUrl } from './server-url'

const BIOMETRIC_ENABLED_KEY = 'minefolio_biometric_enabled'
const BIOMETRIC_USER_KEY = 'minefolio_biometric_user'
const BIOMETRIC_SERVER_KEY = 'minefolio_biometric_server'
const DEVICE_ID_KEY = 'minefolio_device_id'
const SECURE_REFRESH_TOKEN_KEY = 'mf_mobile_refresh_token'

function getCurrentServerScope(): string {
  return (getServerUrl() || '').trim() || 'origin'
}

export interface BiometricSupportInfo {
  isAvailable: boolean
  biometryType: BiometryType
  reason: string
}

export function isNativeMobile(): boolean {
  return typeof __IS_MOBILE__ !== 'undefined' && __IS_MOBILE__ && Capacitor.isNativePlatform()
}

export function getOrCreateDeviceId(): string {
  const existing = localStorage.getItem(DEVICE_ID_KEY)
  if (existing && existing.length > 0) {
    return existing
  }
  const generated =
    typeof crypto !== 'undefined' && typeof crypto.randomUUID === 'function'
      ? crypto.randomUUID()
      : `mf-${Date.now()}-${Math.random().toString(36).slice(2, 10)}`
  localStorage.setItem(DEVICE_ID_KEY, generated)
  return generated
}

export function getMobileDeviceName(): string {
  const platform = Capacitor.getPlatform()
  if (platform === 'ios') return 'iOS Device'
  if (platform === 'android') return 'Android Device'
  return 'Mobile Device'
}

export function isBiometricLoginEnabled(): boolean {
  if (!isNativeMobile() || localStorage.getItem(BIOMETRIC_ENABLED_KEY) !== '1') {
    return false
  }
  const boundServer = (localStorage.getItem(BIOMETRIC_SERVER_KEY) || '').trim()
  if (boundServer && boundServer !== getCurrentServerScope()) {
    return false
  }
  return true
}

export function getBiometricUsername(): string {
  return localStorage.getItem(BIOMETRIC_USER_KEY) || ''
}

export async function checkBiometricSupport(): Promise<BiometricSupportInfo> {
  if (!isNativeMobile()) {
    return { isAvailable: false, biometryType: BiometryType.none, reason: 'Not native mobile' }
  }
  try {
    const info = await BiometricAuth.checkBiometry()
    return {
      isAvailable: info.isAvailable,
      biometryType: info.biometryType,
      reason: info.reason || '',
    }
  } catch (e: unknown) {
    return {
      isAvailable: false,
      biometryType: BiometryType.none,
      reason: e instanceof Error ? e.message : 'Biometry unavailable',
    }
  }
}

export async function verifyBiometricPrompt(reason: string, cancelTitle?: string): Promise<void> {
  await BiometricAuth.authenticate({
    reason,
    cancelTitle,
    allowDeviceCredential: false,
  })
}

export async function saveBiometricCredential(
  refreshToken: string,
  username: string,
): Promise<void> {
  await SecureStorage.set(
    SECURE_REFRESH_TOKEN_KEY,
    refreshToken,
    false,
    false,
    KeychainAccess.whenUnlockedThisDeviceOnly,
  )
  localStorage.setItem(BIOMETRIC_ENABLED_KEY, '1')
  localStorage.setItem(BIOMETRIC_SERVER_KEY, getCurrentServerScope())
  if (username) {
    localStorage.setItem(BIOMETRIC_USER_KEY, username)
  }
}

export async function authenticateAndGetRefreshToken(
  reason: string,
  cancelTitle?: string,
): Promise<string> {
  await verifyBiometricPrompt(reason, cancelTitle)
  let stored: unknown
  try {
    stored = await SecureStorage.get(SECURE_REFRESH_TOKEN_KEY, false, false)
  } catch (err: unknown) {
    if ((err as { code?: string })?.code === StorageErrorType.invalidData) {
      stored = await SecureStorage.getItem(SECURE_REFRESH_TOKEN_KEY)
    } else {
      throw err
    }
  }
  if (typeof stored !== 'string' || stored.length === 0) {
    throw new Error('BIOMETRIC_CREDENTIAL_MISSING')
  }
  return stored
}

export async function updateStoredRefreshToken(refreshToken: string): Promise<void> {
  await SecureStorage.set(
    SECURE_REFRESH_TOKEN_KEY,
    refreshToken,
    false,
    false,
    KeychainAccess.whenUnlockedThisDeviceOnly,
  )
}

export async function clearBiometricCredential(): Promise<void> {
  localStorage.removeItem(BIOMETRIC_ENABLED_KEY)
  localStorage.removeItem(BIOMETRIC_USER_KEY)
  localStorage.removeItem(BIOMETRIC_SERVER_KEY)
  if (!isNativeMobile()) {
    return
  }
  try {
    await SecureStorage.remove(SECURE_REFRESH_TOKEN_KEY, false)
  } catch {
    // 忽略安全存储中键不存在时的异常
  }
}
