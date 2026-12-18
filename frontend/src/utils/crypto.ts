/**
 * @file 全接口混合加密与 RSA-OAEP / AES-256-GCM 加密工具模块
 * @description 优先使用 Web Cryptography API (crypto.subtle) 执行 RSA-OAEP-256 与 AES-256-GCM；
 *              在非安全上下文（如 http:// 域名、内网 IP）浏览器禁用 crypto.subtle 时，
 *              自动降级到纯 TypeScript RFC 8017 RSA-OAEP 与按需懒加载的 NIST SP 800-38D AES-GCM 实现。
 */

import { buildApiUrl, onServerUrlChange } from '@/utils/server-url'
import {
  base64urlToBytes,
  bytesToBase64url,
  encryptRsaOaepSha256,
  parseRsaJwk,
  type RsaPublicParams,
} from '@/utils/rsa-oaep'

export { base64urlToBytes, bytesToBase64url }

const PUBLIC_KEY_FETCH_TIMEOUT_MS = 5000

export type ApiEncMode = 'off' | 'optional' | 'required'

export interface RsaJwk {
  kty: 'RSA'
  n: string
  e: string
}

export interface ServerCryptoMeta {
  jwk: RsaJwk
  kid: string
  encVersion: number
  encMode: ApiEncMode
  alg: string
  clockOffsetSec: number
}

// 当服务端地址发生变更时自动重置公钥与加密协商缓存
onServerUrlChange(() => {
  clearCryptoKeyCache()
})

let cacheGeneration = 0
let cachedMeta: ServerCryptoMeta | null = null
let metaPromise: Promise<ServerCryptoMeta> | null = null
let cachedCryptoKey: CryptoKey | null = null
let keyPromise: Promise<CryptoKey> | null = null
let cachedFallbackKey: RsaPublicParams | null = null
let fallbackKeyPromise: Promise<RsaPublicParams> | null = null

/**
 * 清除 RSA 公钥及加密协商缓存（在密钥轮换、401/1010/1011 重试或重新初始化时调用）
 */
export function clearCryptoKeyCache(): void {
  cacheGeneration += 1
  cachedMeta = null
  metaPromise = null
  cachedCryptoKey = null
  keyPromise = null
  cachedFallbackKey = null
  fallbackKeyPromise = null
}

function getWebCrypto(): Crypto {
  if (typeof globalThis.crypto === 'undefined') {
    throw new Error(
      '当前浏览环境不支持 WebCrypto（缺少加密 API，请切换 HTTPS 或使用现代浏览器访问）',
    )
  }
  return globalThis.crypto
}

function normalizeBase64Url(value: string): string {
  return value.trim().replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '')
}

function normalizeEncMode(raw: unknown, hasKid: boolean): ApiEncMode {
  if (raw === 'off' || raw === 'optional' || raw === 'required') {
    return raw
  }
  return hasKid ? 'optional' : 'off'
}

async function fetchServerCryptoMeta(): Promise<ServerCryptoMeta> {
  if (cachedMeta) {
    return cachedMeta
  }
  if (metaPromise) {
    return metaPromise
  }

  const gen = cacheGeneration
  let settled = false
  let pending: Promise<ServerCryptoMeta> | null = null

  pending = (async () => {
    const controller = new AbortController()
    const timer = setTimeout(() => controller.abort(), PUBLIC_KEY_FETCH_TIMEOUT_MS)
    try {
      const res = await fetch(buildApiUrl('/auth/public-key'), { signal: controller.signal })
      if (!res.ok) throw new Error('Failed to fetch public key')
      const body = await res.json()
      const data = body?.data ?? {}
      const rawPk = data.public_key
      const jwk = (typeof rawPk === 'string' ? JSON.parse(rawPk) : rawPk) as RsaJwk
      const kid = typeof data.kid === 'string' ? data.kid : ''
      const encVersion = typeof data.enc_version === 'number' ? data.enc_version : 1
      const encMode = normalizeEncMode(data.enc_mode, kid.length > 0)
      const alg = typeof data.alg === 'string' ? data.alg : 'RSA-OAEP-256+A256GCM'
      const clockOffsetSec =
        typeof data.server_time === 'number' ? Math.round(data.server_time - Date.now() / 1000) : 0

      const meta: ServerCryptoMeta = {
        jwk,
        kid,
        encVersion,
        encMode,
        alg,
        clockOffsetSec,
      }
      if (gen === cacheGeneration && (metaPromise === null || metaPromise === pending)) {
        cachedMeta = meta
      }
      return meta
    } finally {
      settled = true
      clearTimeout(timer)
      if (metaPromise === pending) {
        metaPromise = null
      }
    }
  })()

  if (!settled && gen === cacheGeneration) {
    metaPromise = pending
  }
  return pending
}

/**
 * 获取服务端加密协商元信息；非强制刷新下请求异常或离线时返回 null（不阻塞离线降级或无后端单测）
 */
export async function getServerCryptoMeta(opts?: {
  forceRefresh?: boolean
}): Promise<ServerCryptoMeta | null> {
  if (opts?.forceRefresh) {
    clearCryptoKeyCache()
  }
  try {
    return await fetchServerCryptoMeta()
  } catch {
    return null
  }
}

async function getCryptoKey(subtle: SubtleCrypto, providedJwk?: RsaJwk): Promise<CryptoKey> {
  if (cachedCryptoKey) {
    return cachedCryptoKey
  }
  if (keyPromise) {
    return keyPromise
  }

  const gen = cacheGeneration
  let settled = false
  let pending: Promise<CryptoKey> | null = null

  pending = (async () => {
    try {
      const jwk = providedJwk ?? (await fetchServerCryptoMeta()).jwk
      const key = await subtle.importKey(
        'jwk',
        {
          kty: jwk.kty,
          n: normalizeBase64Url(jwk.n),
          e: normalizeBase64Url(jwk.e),
        },
        { name: 'RSA-OAEP', hash: 'SHA-256' },
        false,
        ['encrypt'],
      )
      if (gen === cacheGeneration && (keyPromise === null || keyPromise === pending)) {
        cachedCryptoKey = key
      }
      return key
    } finally {
      settled = true
      if (keyPromise === pending) {
        keyPromise = null
      }
    }
  })()

  if (!settled && gen === cacheGeneration) {
    keyPromise = pending
  }
  return pending
}

async function getFallbackKey(providedJwk?: RsaJwk): Promise<RsaPublicParams> {
  if (cachedFallbackKey) {
    return cachedFallbackKey
  }
  if (fallbackKeyPromise) {
    return fallbackKeyPromise
  }

  const gen = cacheGeneration
  let settled = false
  let pending: Promise<RsaPublicParams> | null = null

  pending = (async () => {
    try {
      const jwk = providedJwk ?? (await fetchServerCryptoMeta()).jwk
      const params = parseRsaJwk(jwk)
      if (
        gen === cacheGeneration &&
        (fallbackKeyPromise === null || fallbackKeyPromise === pending)
      ) {
        cachedFallbackKey = params
      }
      return params
    } finally {
      settled = true
      if (fallbackKeyPromise === pending) {
        fallbackKeyPromise = null
      }
    }
  })()

  if (!settled && gen === cacheGeneration) {
    fallbackKeyPromise = pending
  }
  return pending
}

async function encryptRsaBytes(bytes: Uint8Array, providedJwk?: RsaJwk): Promise<string> {
  const cryptoObj = getWebCrypto()

  if (cryptoObj.subtle) {
    const cryptoKey = await getCryptoKey(cryptoObj.subtle, providedJwk)
    const encrypted = await cryptoObj.subtle.encrypt({ name: 'RSA-OAEP' }, cryptoKey, bytes)
    return bytesToBase64url(new Uint8Array(encrypted))
  }

  if (typeof cryptoObj.getRandomValues !== 'function') {
    throw new Error(
      '当前浏览环境不支持 WebCrypto（RSA 加密仅在 HTTPS、localhost 或支持安全随机数的环境下可用）',
    )
  }

  const params = await getFallbackKey(providedJwk)
  const encryptedBytes = encryptRsaOaepSha256(
    params,
    bytes,
    cryptoObj.getRandomValues.bind(cryptoObj),
  )
  return bytesToBase64url(encryptedBytes)
}

/**
 * 生成指定字节数的密码学安全随机数
 */
export function randomBytes(len: number): Uint8Array {
  const cryptoObj = getWebCrypto()
  if (typeof cryptoObj.getRandomValues !== 'function') {
    throw new Error('当前浏览环境缺少 crypto.getRandomValues 安全随机数支持')
  }
  const buf = new Uint8Array(len)
  cryptoObj.getRandomValues(buf)
  return buf
}

/**
 * 使用服务端 RSA-OAEP-256 公钥包裹随机 32 字节 AES-256 DEK
 */
export async function wrapDekWithPublicKey(
  dek: Uint8Array,
  meta: ServerCryptoMeta,
): Promise<string> {
  return encryptRsaBytes(dek, meta.jwk)
}

function toArrayBuffer(view: Uint8Array): ArrayBuffer {
  const copy = new Uint8Array(view.byteLength)
  copy.set(view)
  return copy.buffer
}

/**
 * AES-256-GCM 认证加密（输出 ciphertext || 16B tag）；无 crypto.subtle 时自动懒加载纯 TS 实现
 */
export async function aesGcmEncrypt(
  key: Uint8Array,
  iv: Uint8Array,
  plaintext: Uint8Array,
  aad: Uint8Array = new Uint8Array(0),
): Promise<Uint8Array> {
  const cryptoObj = getWebCrypto()
  if (cryptoObj.subtle) {
    const aesKey = await cryptoObj.subtle.importKey(
      'raw',
      toArrayBuffer(key),
      { name: 'AES-GCM' },
      false,
      ['encrypt'],
    )
    const encrypted = await cryptoObj.subtle.encrypt(
      {
        name: 'AES-GCM',
        iv: toArrayBuffer(iv),
        additionalData: toArrayBuffer(aad),
        tagLength: 128,
      },
      aesKey,
      toArrayBuffer(plaintext),
    )
    return new Uint8Array(encrypted)
  }

  const { aesGcmEncryptPure } = await import('./aes-gcm')
  return aesGcmEncryptPure(key, iv, plaintext, aad)
}

/**
 * AES-256-GCM 认证解密（输入 ciphertext || 16B tag）；无 crypto.subtle 时自动懒加载纯 TS 实现
 */
export async function aesGcmDecrypt(
  key: Uint8Array,
  iv: Uint8Array,
  ctAndTag: Uint8Array,
  aad: Uint8Array = new Uint8Array(0),
): Promise<Uint8Array> {
  const cryptoObj = getWebCrypto()
  if (cryptoObj.subtle) {
    const aesKey = await cryptoObj.subtle.importKey(
      'raw',
      toArrayBuffer(key),
      { name: 'AES-GCM' },
      false,
      ['decrypt'],
    )
    const decrypted = await cryptoObj.subtle.decrypt(
      {
        name: 'AES-GCM',
        iv: toArrayBuffer(iv),
        additionalData: toArrayBuffer(aad),
        tagLength: 128,
      },
      aesKey,
      toArrayBuffer(ctAndTag),
    )
    return new Uint8Array(decrypted)
  }

  const { aesGcmDecryptPure } = await import('./aes-gcm')
  return aesGcmDecryptPure(key, iv, ctAndTag, aad)
}

/**
 * 使用服务端 RSA-OAEP-256 公钥加密用户密码或敏感文本
 * @param password 明文字符串 (如登录/注册密码)
 * @returns 加密后的 Base64url 密文字符串 (作为 password_enc 字段提交给服务端)
 */
export async function encryptPassword(password: string): Promise<string> {
  const encoded = new TextEncoder().encode(password)
  return encryptRsaBytes(encoded)
}

/** 别名导出：加密普通敏感文本 */
export const encryptText = encryptPassword
