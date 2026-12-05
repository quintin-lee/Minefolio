import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import nodeCrypto from 'node:crypto'

const state = vi.hoisted(() => ({
  handleAuthError: vi.fn(),
}))

vi.mock('@/utils/http', () => ({
  default: {
    get: vi.fn(),
    post: vi.fn(),
    put: vi.fn(),
    delete: vi.fn(),
  },
  getCookie: vi.fn(() => ''),
  buildApiUrl: vi.fn((p: string) => `/api${p}`),
  handleAuthError: state.handleAuthError,
}))

import { chatStream, runWorkflowStream } from '@/api/ai'
import { clearCryptoKeyCache } from '@/utils/crypto'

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

function createServerKeySlot(encMode: 'optional' | 'required' = 'optional') {
  const { publicKey, privateKey } = nodeCrypto.generateKeyPairSync('rsa', { modulusLength: 2048 })
  const jwk = publicKey.export({ format: 'jwk' }) as { kty: string; n: string; e: string }
  const spki = publicKey.export({ format: 'der', type: 'spki' })
  const kid = nodeCrypto.createHash('sha256').update(spki).digest('hex').slice(0, 16)
  return { jwk, privateKey, kid, encMode }
}

function unwrapFetchRequest(
  privateKey: nodeCrypto.KeyObject,
  init: RequestInit | undefined,
  path: string,
  kid: string,
) {
  const headers = (init?.headers ?? {}) as Record<string, string>
  const ek = headers['X-Enc-Key'] || ''
  const dek = nodeCrypto.privateDecrypt(
    {
      key: privateKey,
      padding: nodeCrypto.constants.RSA_PKCS1_OAEP_PADDING,
      oaepHash: 'sha256',
    },
    fromB64Url(ek),
  )
  const ts = headers['X-Enc-Ts'] || ''
  const nonce = headers['X-Enc-Nonce'] || ''
  const env = JSON.parse(String(init?.body || '{}')) as { iv: string; ct: string }
  const ctBuf = fromB64Url(env.ct)
  const decipher = nodeCrypto.createDecipheriv('aes-256-gcm', dek, fromB64Url(env.iv))
  decipher.setAAD(Buffer.from(`v1|req|POST|${path}|${ts}|${nonce}|${kid}`, 'utf8'))
  decipher.setAuthTag(ctBuf.subarray(ctBuf.length - 16))
  const plain = Buffer.concat([
    decipher.update(ctBuf.subarray(0, ctBuf.length - 16)),
    decipher.final(),
  ])
  return { dek, ts, nonce, body: JSON.parse(plain.toString('utf8')) as Record<string, unknown> }
}

function encryptGcmFrame(dek: Buffer, aad: string, plainObj: Record<string, unknown>) {
  const iv = nodeCrypto.randomBytes(12)
  const cipher = nodeCrypto.createCipheriv('aes-256-gcm', dek, iv)
  cipher.setAAD(Buffer.from(aad, 'utf8'))
  const pt = Buffer.from(JSON.stringify(plainObj), 'utf8')
  const ct = Buffer.concat([cipher.update(pt), cipher.final()])
  const tag = cipher.getAuthTag()
  return { iv: toB64Url(iv), ct: toB64Url(Buffer.concat([ct, tag])) }
}

describe('AI SSE frame-by-frame encryption', () => {
  let slot: ReturnType<typeof createServerKeySlot>

  beforeEach(() => {
    clearCryptoKeyCache()
    state.handleAuthError.mockClear()
    slot = createServerKeySlot('optional')
  })

  afterEach(() => {
    clearCryptoKeyCache()
  })

  it('encrypts chatStream and runWorkflowStream payloads and decrypts event: enc frames with keepalive', async () => {
    const encoder = new TextEncoder()
    global.fetch = vi.fn().mockImplementation(async (url: string, init?: RequestInit) => {
      if (url.includes('/auth/public-key')) {
        return {
          ok: true,
          status: 200,
          json: async () => ({
            code: 0,
            data: {
              public_key: slot.jwk,
              kid: slot.kid,
              enc_version: 1,
              enc_mode: slot.encMode,
              server_time: Math.floor(Date.now() / 1000),
            },
          }),
        }
      }
      const path = url.includes('/ai/workflows/run') ? '/api/ai/workflows/run' : '/api/ai/chat'
      const { dek, ts, nonce, body } = unwrapFetchRequest(slot.privateKey, init, path, slot.kid)
      const f1 = encryptGcmFrame(dek, `v1|sse|POST|${path}|${ts}|${nonce}|1`, {
        event: 'delta',
        data: {
          content: path.includes('workflows') ? '工作流正文' : `回答:${String(body.content)}`,
        },
      })
      const f2 = encryptGcmFrame(dek, `v1|sse|POST|${path}|${ts}|${nonce}|2`, {
        event: path.includes('workflows') ? 'workflow_complete' : 'done',
        data: { finish_reason: 'stop' },
      })
      const sseBytes = encoder.encode(
        [
          `event: enc\ndata: ${JSON.stringify({ seq: 1, ...f1 })}\n\n`,
          ': keepalive\n\n',
          `event: enc\ndata: ${JSON.stringify({ seq: 2, ...f2 })}\n\n`,
        ].join(''),
      )
      return {
        ok: true,
        status: 200,
        headers: new Headers({ 'content-type': 'text/event-stream', 'x-enc-version': '1' }),
        body: new ReadableStream<Uint8Array>({
          start(c) {
            c.enqueue(sseBytes)
            c.close()
          },
        }),
      }
    }) as unknown as typeof fetch

    const chatChunks = []
    for await (const c of chatStream({ content: '你好' })) chatChunks.push(c)
    expect(chatChunks).toEqual([
      { type: 'delta', content: '回答:你好' },
      { type: 'done', finish_reason: 'stop' },
    ])

    const wfChunks = []
    for await (const c of runWorkflowStream({ workflow_id: 'wf_test' })) wfChunks.push(c)
    expect(wfChunks[0]).toMatchObject({ type: 'delta', content: '工作流正文' })
    expect(wfChunks[1]).toMatchObject({ type: 'workflow_complete' })
  })

  it('aborts stream on out-of-order seq or tampered GCM tag', async () => {
    const encoder = new TextEncoder()
    let mode: 'bad-seq' | 'bad-tag' = 'bad-seq'

    global.fetch = vi.fn().mockImplementation(async (url: string, init?: RequestInit) => {
      if (url.includes('/auth/public-key')) {
        return {
          ok: true,
          status: 200,
          json: async () => ({
            code: 0,
            data: { public_key: slot.jwk, kid: slot.kid, enc_version: 1, enc_mode: 'required' },
          }),
        }
      }
      const { dek, ts, nonce } = unwrapFetchRequest(slot.privateKey, init, '/api/ai/chat', slot.kid)
      const f = encryptGcmFrame(dek, `v1|sse|POST|/api/ai/chat|${ts}|${nonce}|1`, {
        event: 'delta',
        data: { content: 'ok' },
      })
      const payload =
        mode === 'bad-seq'
          ? { seq: 2, ...f }
          : { seq: 1, iv: f.iv, ct: f.ct.slice(0, -2) + (f.ct.endsWith('AA') ? 'BB' : 'AA') }
      return {
        ok: true,
        status: 200,
        headers: new Headers({ 'content-type': 'text/event-stream', 'x-enc-version': '1' }),
        body: new ReadableStream<Uint8Array>({
          start(c) {
            c.enqueue(encoder.encode(`event: enc\ndata: ${JSON.stringify(payload)}\n\n`))
            c.close()
          },
        }),
      }
    }) as unknown as typeof fetch

    const iter1 = chatStream({ content: 'x' })[Symbol.asyncIterator]()
    await expect(iter1.next()).rejects.toThrow(/序号/)

    mode = 'bad-tag'
    const iter2 = chatStream({ content: 'x' })[Symbol.asyncIterator]()
    await expect(iter2.next()).rejects.toThrow()
  })

  it('retries once on 1010 KEY_EXPIRED and handles encrypted 1001 auth failure', async () => {
    const encoder = new TextEncoder()
    const newSlot = createServerKeySlot('required')
    let chatAttempts = 0
    let sendAuthErr = false

    global.fetch = vi.fn().mockImplementation(async (url: string, init?: RequestInit) => {
      if (url.includes('/auth/public-key')) {
        return {
          ok: true,
          status: 200,
          json: async () => ({
            code: 0,
            data: { public_key: slot.jwk, kid: slot.kid, enc_version: 1, enc_mode: 'required' },
          }),
        }
      }
      chatAttempts++
      const headers = (init?.headers ?? {}) as Record<string, string>
      if (chatAttempts === 1 && !sendAuthErr) {
        expect(headers['X-Enc-Kid']).toBe(slot.kid)
        slot = newSlot
        return {
          ok: true,
          status: 200,
          headers: new Headers({ 'content-type': 'application/json' }),
          json: async () => ({ code: 1010, message: 'KEY_EXPIRED' }),
        }
      }
      const { dek, ts, nonce } = unwrapFetchRequest(slot.privateKey, init, '/api/ai/chat', slot.kid)
      if (sendAuthErr) {
        const errEnv = encryptGcmFrame(dek, `v1|res|POST|/api/ai/chat|${ts}|${nonce}`, {
          code: 1001,
          message: 'unauthorized encrypted',
        })
        return {
          ok: true,
          status: 200,
          headers: new Headers({
            'content-type': 'application/vnd.minefolio.enc+json',
            'x-enc-version': '1',
          }),
          json: async () => errEnv,
        }
      }
      const f1 = encryptGcmFrame(dek, `v1|sse|POST|/api/ai/chat|${ts}|${nonce}|1`, {
        event: 'done',
        data: { finish_reason: 'stop' },
      })
      return {
        ok: true,
        status: 200,
        headers: new Headers({ 'content-type': 'text/event-stream', 'x-enc-version': '1' }),
        body: new ReadableStream<Uint8Array>({
          start(c) {
            c.enqueue(encoder.encode(`event: enc\ndata: ${JSON.stringify({ seq: 1, ...f1 })}\n\n`))
            c.close()
          },
        }),
      }
    }) as unknown as typeof fetch

    const chunks = []
    for await (const c of chatStream({ content: 'retry' })) chunks.push(c)
    expect(chatAttempts).toBe(2)
    expect(chunks).toEqual([{ type: 'done', finish_reason: 'stop' }])

    sendAuthErr = true
    const iter = chatStream({ content: 'authfail' })[Symbol.asyncIterator]()
    await expect(iter.next()).rejects.toThrow(/unauthorized encrypted/)
    expect(state.handleAuthError).toHaveBeenCalledTimes(1)
  })
})
