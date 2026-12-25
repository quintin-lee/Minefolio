import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import MockAdapter from 'axios-mock-adapter'
import nodeCrypto from 'node:crypto'
import http, { httpInstance, resetServerUrl } from '@/utils/http'
import { clearCryptoKeyCache } from '@/utils/crypto'
import { aesGcmDecryptPure, aesGcmEncryptPure } from '@/utils/aes-gcm'
import { ENC_BIN_MIME, ENC_JSON_MIME } from '@/utils/payload-crypto'

const state = vi.hoisted(() => ({
  token: 'test-jwt',
  logout: vi.fn(),
  elError: vi.fn(),
}))

vi.mock('@/stores/auth', () => ({
  useAuthStore: () => ({ token: state.token, logout: state.logout }),
}))

vi.mock('element-plus', () => ({
  ElMessage: { error: state.elError, success: vi.fn(), warning: vi.fn(), info: vi.fn() },
}))

function toB64Url(buf: Buffer | Uint8Array): string {
  return Buffer.from(buf)
    .toString('base64')
    .replace(/\+/g, '-')
    .replace(/\//g, '_')
    .replace(/=+$/, '')
}

function fromB64Url(s: string): Buffer {
  const b64 = s.replace(/-/g, '+').replace(/_/g, '/')
  return Buffer.from(b64 + '='.repeat((4 - (b64.length % 4)) % 4), 'base64')
}

function createServerKeySlot(encMode: 'off' | 'optional' | 'required' = 'optional') {
  const { publicKey, privateKey } = nodeCrypto.generateKeyPairSync('rsa', { modulusLength: 2048 })
  const jwk = publicKey.export({ format: 'jwk' }) as { kty: string; n: string; e: string }
  const spki = publicKey.export({ format: 'der', type: 'spki' })
  const kid = nodeCrypto.createHash('sha256').update(spki).digest('hex').slice(0, 16)
  return { jwk, privateKey, kid, encMode }
}

function unwrapRequestDek(
  privateKey: nodeCrypto.KeyObject,
  headers: Record<string, unknown>,
): Buffer {
  const ek = String(headers['X-Enc-Key'] || headers['x-enc-key'] || '')
  return nodeCrypto.privateDecrypt(
    {
      key: privateKey,
      padding: nodeCrypto.constants.RSA_PKCS1_OAEP_PADDING,
      oaepHash: 'sha256',
    },
    fromB64Url(ek),
  )
}

function nodeDecryptGcm(dek: Buffer, iv: Buffer, ctAndTag: Buffer, aad: string): Buffer {
  const ct = ctAndTag.subarray(0, ctAndTag.length - 16)
  const tag = ctAndTag.subarray(ctAndTag.length - 16)
  const decipher = nodeCrypto.createDecipheriv('aes-256-gcm', dek, iv)
  decipher.setAAD(Buffer.from(aad, 'utf8'))
  decipher.setAuthTag(tag)
  return Buffer.concat([decipher.update(ct), decipher.final()])
}

function nodeEncryptGcm(dek: Buffer, pt: Buffer, aad: string): { iv: Buffer; ctAndTag: Buffer } {
  const iv = nodeCrypto.randomBytes(12)
  const cipher = nodeCrypto.createCipheriv('aes-256-gcm', dek, iv)
  cipher.setAAD(Buffer.from(aad, 'utf8'))
  const ct = Buffer.concat([cipher.update(pt), cipher.final()])
  const tag = cipher.getAuthTag()
  return { iv, ctAndTag: Buffer.concat([ct, tag]) }
}

describe('pure-TS AES-256-GCM fallback cross-compatibility with OpenSSL', () => {
  it('matches Node OpenSSL AES-256-GCM across 0B, unaligned, multi-block, and UTF-8 payloads', () => {
    const key = nodeCrypto.randomBytes(32)
    const aad = Buffer.from('v1|req|POST|/api/transactions|1733368800|nonce1|kid1', 'utf8')

    for (const pt of [
      Buffer.alloc(0),
      Buffer.from('hello'),
      Buffer.from('0123456789abcdef'),
      Buffer.from('黄金定投 & 收益 1234.5678', 'utf8'),
      nodeCrypto.randomBytes(4099),
    ]) {
      const iv = nodeCrypto.randomBytes(12)
      const ctAndTag = aesGcmEncryptPure(key, iv, pt, aad)
      const nodePlain = nodeDecryptGcm(key, iv, Buffer.from(ctAndTag), aad.toString('utf8'))
      expect(nodePlain.equals(pt)).toBe(true)

      const { iv: iv2, ctAndTag: nodeCt } = nodeEncryptGcm(key, pt, aad.toString('utf8'))
      const purePlain = aesGcmDecryptPure(key, iv2, nodeCt, aad)
      expect(Buffer.from(purePlain).equals(pt)).toBe(true)
    }
  })

  it('rejects tampered ciphertext tag and mismatched AAD', () => {
    const key = nodeCrypto.randomBytes(32)
    const iv = nodeCrypto.randomBytes(12)
    const aad = Buffer.from('v1|req|POST|/api/a|1|n|k', 'utf8')
    const ctAndTag = aesGcmEncryptPure(key, iv, Buffer.from('secret'), aad)

    const tampered = new Uint8Array(ctAndTag)
    tampered[tampered.length - 1] = tampered[tampered.length - 1]! ^ 0xff
    expect(() => aesGcmDecryptPure(key, iv, tampered, aad)).toThrow(/authentication failed/)

    const wrongAad = Buffer.from('v1|req|POST|/api/b|1|n|k', 'utf8')
    expect(() => aesGcmDecryptPure(key, iv, ctAndTag, wrongAad)).toThrow(/authentication failed/)
  })
})

describe('full-API Axios payload encryption', () => {
  let mock: MockAdapter
  let slot: ReturnType<typeof createServerKeySlot>

  beforeEach(() => {
    clearCryptoKeyCache()
    resetServerUrl()
    state.elError.mockClear()
    slot = createServerKeySlot('optional')
    mock = new MockAdapter(httpInstance)

    global.fetch = vi.fn().mockImplementation(async () => ({
      ok: true,
      json: async () => ({
        code: 0,
        message: 'ok',
        data: {
          public_key: slot.jwk,
          kid: slot.kid,
          enc_version: 1,
          enc_mode: slot.encMode,
          alg: 'RSA-OAEP-256+A256GCM',
          server_time: Math.floor(Date.now() / 1000),
        },
      }),
    })) as unknown as typeof fetch
  })

  afterEach(() => {
    mock.restore()
    clearCryptoKeyCache()
    vi.unstubAllGlobals()
  })

  it('encrypts POST JSON body and decrypts encrypted JSON response', async () => {
    mock.onPost('/transactions').reply((cfg) => {
      const h = (cfg.headers ?? {}) as Record<string, unknown>
      expect(h['X-Enc-Version']).toBe('1')
      expect(h['X-Enc-Kid']).toBe(slot.kid)
      expect(h['Content-Type']).toBe(ENC_JSON_MIME)

      const dek = unwrapRequestDek(slot.privateKey, h)
      const ts = String(h['X-Enc-Ts'])
      const nonce = String(h['X-Enc-Nonce'])
      const env = JSON.parse(String(cfg.data)) as { iv: string; ct: string }
      const reqPlain = nodeDecryptGcm(
        dek,
        fromB64Url(env.iv),
        fromB64Url(env.ct),
        `v1|req|POST|/api/transactions|${ts}|${nonce}|${slot.kid}`,
      )
      expect(JSON.parse(reqPlain.toString('utf8'))).toEqual({ note: '黄金定投', amount: '100.50' })

      const respPlain = Buffer.from(JSON.stringify({ code: 0, message: 'ok', data: { id: 99 } }))
      const { iv, ctAndTag } = nodeEncryptGcm(
        dek,
        respPlain,
        `v1|res|POST|/api/transactions|${ts}|${nonce}`,
      )
      return [
        200,
        { iv: toB64Url(iv), ct: toB64Url(ctAndTag) },
        { 'x-enc-version': '1', 'content-type': ENC_JSON_MIME },
      ]
    })

    const res = await http.post<{ id: number }>('/transactions', {
      note: '黄金定投',
      amount: '100.50',
    })
    expect(res).toEqual({ id: 99 })
  })

  it('encrypts GET query parameters into X-Enc-Query and strips plaintext URL query', async () => {
    mock.onGet('/transactions').reply((cfg) => {
      expect(cfg.url).toBe('/transactions')
      expect(cfg.params).toBeUndefined()
      const h = (cfg.headers ?? {}) as Record<string, unknown>
      const dek = unwrapRequestDek(slot.privateKey, h)
      const ts = String(h['X-Enc-Ts'])
      const nonce = String(h['X-Enc-Nonce'])
      const qBytes = fromB64Url(String(h['X-Enc-Query']))
      const qs = nodeDecryptGcm(
        dek,
        qBytes.subarray(0, 12),
        qBytes.subarray(12),
        `v1|qry|GET|/api/transactions|${ts}|${nonce}|${slot.kid}`,
      ).toString('utf8')
      const sp = new URLSearchParams(qs)
      expect(sp.get('asset_id')).toBe('42')
      expect(sp.get('page')).toBe('2')

      const respPlain = Buffer.from(JSON.stringify({ code: 0, message: 'ok', data: { total: 1 } }))
      const { iv, ctAndTag } = nodeEncryptGcm(
        dek,
        respPlain,
        `v1|res|GET|/api/transactions|${ts}|${nonce}`,
      )
      return [
        200,
        { iv: toB64Url(iv), ct: toB64Url(ctAndTag) },
        { 'x-enc-version': '1', 'content-type': ENC_JSON_MIME },
      ]
    })

    const res = await http.get<{ total: number }>('/transactions?asset_id=42', {
      params: { page: 2 },
    })
    expect(res).toEqual({ total: 1 })
  })

  it('attaches X-Enc-Auth header authentication tag on bodyless requests without query', async () => {
    mock.onDelete('/assets/42').reply((cfg) => {
      const h = (cfg.headers ?? {}) as Record<string, unknown>
      expect(h['X-Enc-Query']).toBeUndefined()
      const dek = unwrapRequestDek(slot.privateKey, h)
      const ts = String(h['X-Enc-Ts'])
      const nonce = String(h['X-Enc-Nonce'])
      const authBytes = fromB64Url(String(h['X-Enc-Auth']))
      expect(authBytes.length).toBe(28)
      const plain = nodeDecryptGcm(
        dek,
        authBytes.subarray(0, 12),
        authBytes.subarray(12),
        `v1|hdr|DELETE|/api/assets/42|${ts}|${nonce}|${slot.kid}`,
      )
      expect(plain.length).toBe(0)

      const respPlain = Buffer.from(JSON.stringify({ code: 0, message: 'ok', data: { ok: true } }))
      const { iv, ctAndTag } = nodeEncryptGcm(
        dek,
        respPlain,
        `v1|res|DELETE|/api/assets/42|${ts}|${nonce}`,
      )
      return [
        200,
        { iv: toB64Url(iv), ct: toB64Url(ctAndTag) },
        { 'x-enc-version': '1', 'content-type': ENC_JSON_MIME },
      ]
    })

    const res = await http.delete<{ ok: boolean }>('/assets/42')
    expect(res).toEqual({ ok: true })
  })

  it('decrypts MFEC binary blob download and preserves original Content-Type', async () => {
    mock.onGet('/export/transactions').reply((cfg) => {
      const h = (cfg.headers ?? {}) as Record<string, unknown>
      const dek = unwrapRequestDek(slot.privateKey, h)
      const ts = String(h['X-Enc-Ts'])
      const nonce = String(h['X-Enc-Nonce'])
      const csv = Buffer.from('date,amount\n2026-12-05,100.00\n', 'utf8')
      const { iv, ctAndTag } = nodeEncryptGcm(
        dek,
        csv,
        `v1|res|GET|/api/export/transactions|${ts}|${nonce}`,
      )
      const mfec = Buffer.concat([Buffer.from('MFEC\x01', 'latin1'), iv, ctAndTag])
      return [
        200,
        new Blob([mfec], { type: ENC_BIN_MIME }),
        {
          'x-enc-version': '1',
          'content-type': ENC_BIN_MIME,
          'x-enc-orig-type': 'text/csv; charset=utf-8',
        },
      ]
    })

    const blob = await http.get<Blob>('/export/transactions', { responseType: 'blob' })
    expect(blob).toBeInstanceOf(Blob)
    expect(blob.type).toContain('text/csv')
    const text =
      typeof blob.text === 'function'
        ? await blob.text()
        : await new Promise<string>((resolve, reject) => {
            const reader = new FileReader()
            reader.onload = () => resolve(String(reader.result ?? ''))
            reader.onerror = () => reject(reader.error ?? new Error('Failed to read blob'))
            reader.readAsText(blob)
          })
    expect(text).toBe('date,amount\n2026-12-05,100.00\n')
  })

  it('works seamlessly when crypto.subtle is unavailable (HTTP LAN fallback)', async () => {
    const origCrypto = globalThis.crypto
    vi.stubGlobal('crypto', {
      getRandomValues: origCrypto.getRandomValues.bind(origCrypto),
      subtle: undefined,
    })

    mock.onPost('/assets').reply((cfg) => {
      const h = (cfg.headers ?? {}) as Record<string, unknown>
      const dek = unwrapRequestDek(slot.privateKey, h)
      const ts = String(h['X-Enc-Ts'])
      const nonce = String(h['X-Enc-Nonce'])
      const env = JSON.parse(String(cfg.data)) as { iv: string; ct: string }
      const reqPlain = nodeDecryptGcm(
        dek,
        fromB64Url(env.iv),
        fromB64Url(env.ct),
        `v1|req|POST|/api/assets|${ts}|${nonce}|${slot.kid}`,
      )
      expect(JSON.parse(reqPlain.toString('utf8'))).toEqual({ name: 'LAN Gold' })

      const { iv, ctAndTag } = nodeEncryptGcm(
        dek,
        Buffer.from(JSON.stringify({ code: 0, message: 'ok', data: { ok: true } })),
        `v1|res|POST|/api/assets|${ts}|${nonce}`,
      )
      return [
        200,
        { iv: toB64Url(iv), ct: toB64Url(ctAndTag) },
        { 'x-enc-version': '1', 'content-type': ENC_JSON_MIME },
      ]
    })

    const res = await http.post<{ ok: boolean }>('/assets', { name: 'LAN Gold' })
    expect(res).toEqual({ ok: true })
  })

  it('auto-refreshes key and retries once on 1010/1011/1012, never retries 1013, and skips when off', async () => {
    const rotatedSlot = createServerKeySlot('required')
    let calls = 0
    mock.onPost('/assets').reply((cfg) => {
      calls++
      const h = (cfg.headers ?? {}) as Record<string, unknown>
      if (calls === 1) {
        expect(h['X-Enc-Kid']).toBe(slot.kid)
        slot = rotatedSlot
        return [200, { code: 1010, message: 'KEY_EXPIRED' }]
      }
      expect(h['X-Enc-Kid']).toBe(rotatedSlot.kid)
      const dek = unwrapRequestDek(rotatedSlot.privateKey, h)
      const ts = String(h['X-Enc-Ts'])
      const nonce = String(h['X-Enc-Nonce'])
      const { iv, ctAndTag } = nodeEncryptGcm(
        dek,
        Buffer.from(JSON.stringify({ code: 0, message: 'ok', data: { retried: true } })),
        `v1|res|POST|/api/assets|${ts}|${nonce}`,
      )
      return [
        200,
        { iv: toB64Url(iv), ct: toB64Url(ctAndTag) },
        { 'x-enc-version': '1', 'content-type': ENC_JSON_MIME },
      ]
    })

    const retried = await http.post<{ retried: boolean }>('/assets', { name: 'Test' })
    expect(retried).toEqual({ retried: true })
    expect(calls).toBe(2)

    // 1013 must NOT retry
    let failCalls = 0
    mock.onPost('/fail').reply(() => {
      failCalls++
      return [200, { code: 1013, message: 'DECRYPT_FAILED' }]
    })
    await expect(http.post('/fail', { x: 1 })).rejects.toBeDefined()
    expect(failCalls).toBe(1)

    // enc_mode === 'off' sends plaintext
    clearCryptoKeyCache()
    slot = createServerKeySlot('off')
    mock.onPost('/plain').reply((cfg) => {
      const h = (cfg.headers ?? {}) as Record<string, unknown>
      expect(h['X-Enc-Version']).toBeUndefined()
      expect(cfg.data).toBe(JSON.stringify({ plain: true }))
      return [200, { code: 0, message: 'ok', data: { plain: true } }]
    })
    const plainRes = await http.post<{ plain: boolean }>('/plain', { plain: true })
    expect(plainRes).toEqual({ plain: true })
  })
})
