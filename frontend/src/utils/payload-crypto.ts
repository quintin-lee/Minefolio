/**
 * @file Axios 与 Fetch 全接口混合加密信封编解码器
 * @description 与后端 payload_crypto_middleware.c 严格对齐：
 *   - Header 密钥信封：X-Enc-Version / X-Enc-Kid / X-Enc-Key / X-Enc-Ts / X-Enc-Nonce
 *   - 敏感 Query 加密：X-Enc-Query (AAD: v1|qry|<METHOD>|<PATH>|<ts>|<nonce>|<kid>)
 *   - JSON 请求/响应：application/vnd.minefolio.enc+json ({ iv, ct })
 *   - 二进制上传/下载：application/vnd.minefolio.enc-bin (MFEC\x01 || iv[12] || ct || tag[16])
 */

import type { AxiosRequestConfig, AxiosResponse, InternalAxiosRequestConfig } from 'axios'
import {
  aesGcmDecrypt,
  aesGcmEncrypt,
  base64urlToBytes,
  bytesToBase64url,
  clearCryptoKeyCache,
  getServerCryptoMeta,
  randomBytes,
  wrapDekWithPublicKey,
} from '@/utils/crypto'

export const ENC_VERSION = '1'
export const ENC_JSON_MIME = 'application/vnd.minefolio.enc+json'
export const ENC_BIN_MIME = 'application/vnd.minefolio.enc-bin'
const MFEC_MAGIC = [0x4d, 0x46, 0x45, 0x43] as const

export interface RequestEncryptionState {
  dek: Uint8Array
  method: string
  path: string
  tsStr: string
  nonce: string
  kid: string
  encMode?: string
  origUrl?: string
  origParams?: unknown
  origData?: unknown
  origContentType?: string
}

export interface EncryptedAxiosConfig extends InternalAxiosRequestConfig {
  __mfEnc?: RequestEncryptionState
  __mfEncRetried?: boolean
}

const textEncoder = new TextEncoder()
const textDecoder = new TextDecoder()

export function getHeaderValue(headers: unknown, name: string): string | undefined {
  if (!headers || typeof headers !== 'object') return undefined
  const h = headers as Record<string, unknown> & { get?: (k: string) => unknown }
  if (typeof h.get === 'function') {
    const v = h.get(name)
    if (v !== undefined && v !== null) return String(v)
  }
  const target = name.toLowerCase()
  for (const [k, v] of Object.entries(h)) {
    if (k.toLowerCase() === target && v !== undefined && v !== null) {
      return String(v)
    }
  }
  return undefined
}

export function setHeaderValue(headers: unknown, name: string, value: string): void {
  if (!headers || typeof headers !== 'object') return
  const h = headers as Record<string, unknown> & { set?: (k: string, v: string) => void }
  if (typeof h.set === 'function') {
    h.set(name, value)
    return
  }
  const target = name.toLowerCase()
  for (const k of Object.keys(h)) {
    if (k.toLowerCase() === target && k !== name) {
      delete h[k]
    }
  }
  h[name] = value
}

export function deleteHeaderValue(headers: unknown, name: string): void {
  if (!headers || typeof headers !== 'object') return
  const h = headers as Record<string, unknown> & { delete?: (k: string) => void }
  if (typeof h.delete === 'function') {
    h.delete(name)
    return
  }
  const target = name.toLowerCase()
  for (const k of Object.keys(h)) {
    if (k.toLowerCase() === target) {
      delete h[k]
    }
  }
}

export function isExemptApiPath(path: string, method: string): boolean {
  if (method.toUpperCase() === 'OPTIONS') return true
  if (
    path === '/healthz' ||
    path === '/mcp' ||
    path === '/api/auth/public-key' ||
    path === '/auth/public-key'
  ) {
    return true
  }
  return path.startsWith('/api/auth/oauth/') || path.startsWith('/auth/oauth/')
}

function appendParamsToSearchParams(sp: URLSearchParams, params: unknown): void {
  if (!params) return
  if (params instanceof URLSearchParams) {
    params.forEach((v, k) => sp.append(k, v))
    return
  }
  if (typeof params === 'object') {
    for (const [k, raw] of Object.entries(params as Record<string, unknown>)) {
      if (raw === undefined || raw === null) continue
      if (Array.isArray(raw)) {
        for (const item of raw) {
          if (item !== undefined && item !== null) sp.append(k, String(item))
        }
      } else {
        sp.append(k, String(raw))
      }
    }
  }
}

export function resolveApiPathAndQuery(
  baseURL: string | undefined,
  url: string | undefined,
  params: unknown,
): { cleanUrl: string; aadPath: string; queryString: string } {
  const rawUrl = url || ''
  const qIdx = rawUrl.indexOf('?')
  const urlNoQuery = qIdx >= 0 ? rawUrl.slice(0, qIdx) : rawUrl
  const inlineQs = qIdx >= 0 ? rawUrl.slice(qIdx + 1) : ''

  const sp = new URLSearchParams(inlineQs)
  appendParamsToSearchParams(sp, params)

  let aadPath: string
  if (/^https?:\/\//i.test(urlNoQuery)) {
    aadPath = new URL(urlNoQuery).pathname
  } else {
    let basePath = baseURL || ''
    if (/^https?:\/\//i.test(basePath)) {
      basePath = new URL(basePath).pathname
    }
    const cleanBase = basePath.replace(/\/+$/, '')
    const cleanRel = urlNoQuery.startsWith('/') ? urlNoQuery : `/${urlNoQuery}`
    if (cleanBase && cleanRel !== cleanBase && !cleanRel.startsWith(`${cleanBase}/`)) {
      aadPath = `${cleanBase}${cleanRel}`
    } else {
      aadPath = cleanRel
    }
  }

  return {
    cleanUrl: urlNoQuery,
    aadPath,
    queryString: sp.toString(),
  }
}

function buildAad(parts: string[]): Uint8Array {
  return textEncoder.encode(parts.join('|'))
}

function buildMfecFrame(iv: Uint8Array, ctAndTag: Uint8Array): Uint8Array {
  const out = new Uint8Array(17 + ctAndTag.length)
  out[0] = MFEC_MAGIC[0]
  out[1] = MFEC_MAGIC[1]
  out[2] = MFEC_MAGIC[2]
  out[3] = MFEC_MAGIC[3]
  out[4] = 0x01
  out.set(iv, 5)
  out.set(ctAndTag, 17)
  return out
}

async function readBinaryData(data: unknown): Promise<Uint8Array> {
  if (data instanceof Uint8Array) return data
  if (data instanceof ArrayBuffer) return new Uint8Array(data)
  if (typeof Blob !== 'undefined' && data instanceof Blob) {
    if (typeof data.arrayBuffer === 'function') {
      return new Uint8Array(await data.arrayBuffer())
    }
    return new Promise<Uint8Array>((resolve, reject) => {
      const reader = new FileReader()
      reader.onload = () => resolve(new Uint8Array(reader.result as ArrayBuffer))
      reader.onerror = () => reject(reader.error ?? new Error('Failed to read blob'))
      reader.readAsArrayBuffer(data)
    })
  }
  if (typeof data === 'string') {
    return textEncoder.encode(data)
  }
  return textEncoder.encode(JSON.stringify(data))
}

async function serializeRequestBody(
  data: unknown,
  explicitContentType: string | undefined,
): Promise<{ bytes: Uint8Array; isBinary: boolean; origContentType: string }> {
  if (typeof FormData !== 'undefined' && data instanceof FormData) {
    const res = new Response(data)
    const ct = res.headers.get('content-type') || 'multipart/form-data'
    const buf = new Uint8Array(await res.arrayBuffer())
    return { bytes: buf, isBinary: true, origContentType: ct }
  }
  if (
    (typeof Blob !== 'undefined' && data instanceof Blob) ||
    data instanceof ArrayBuffer ||
    data instanceof Uint8Array
  ) {
    const bytes = await readBinaryData(data)
    return {
      bytes,
      isBinary: true,
      origContentType: explicitContentType || 'application/octet-stream',
    }
  }
  if (
    explicitContentType &&
    !explicitContentType.toLowerCase().includes('application/json') &&
    typeof data === 'string'
  ) {
    return {
      bytes: textEncoder.encode(data),
      isBinary: true,
      origContentType: explicitContentType,
    }
  }
  const jsonText = typeof data === 'string' ? data : JSON.stringify(data)
  return {
    bytes: textEncoder.encode(jsonText),
    isBinary: false,
    origContentType: explicitContentType || 'application/json',
  }
}

/**
 * 在 Axios 请求拦截器中按服务端协商模式自动加密 Query 与请求体
 */
export async function encryptAxiosRequest(
  config: InternalAxiosRequestConfig,
): Promise<InternalAxiosRequestConfig> {
  const encConfig = config as EncryptedAxiosConfig
  if (getHeaderValue(config.headers, 'X-Enc-Version')) {
    return config
  }

  const method = (config.method || 'GET').toUpperCase()
  const { cleanUrl, aadPath, queryString } = resolveApiPathAndQuery(
    config.baseURL,
    config.url,
    config.params,
  )
  if (isExemptApiPath(aadPath, method)) {
    return config
  }

  const meta = await getServerCryptoMeta()
  if (!meta || meta.encMode === 'off' || !meta.kid) {
    return config
  }

  const origContentType = getHeaderValue(config.headers, 'Content-Type')
  const state: RequestEncryptionState = {
    dek: randomBytes(32),
    method,
    path: aadPath,
    tsStr: String(Math.floor(Date.now() / 1000) + meta.clockOffsetSec),
    nonce: bytesToBase64url(randomBytes(16)),
    kid: meta.kid,
    encMode: meta.encMode,
    origUrl: config.url,
    origParams: config.params,
    origData: config.data,
    origContentType,
  }

  const ek = await wrapDekWithPublicKey(state.dek, meta)
  setHeaderValue(config.headers, 'X-Enc-Version', ENC_VERSION)
  setHeaderValue(config.headers, 'X-Enc-Kid', state.kid)
  setHeaderValue(config.headers, 'X-Enc-Key', ek)
  setHeaderValue(config.headers, 'X-Enc-Ts', state.tsStr)
  setHeaderValue(config.headers, 'X-Enc-Nonce', state.nonce)

  if (queryString) {
    const qIv = randomBytes(12)
    const qAad = buildAad(['v1', 'qry', method, aadPath, state.tsStr, state.nonce, state.kid])
    const qCt = await aesGcmEncrypt(state.dek, qIv, textEncoder.encode(queryString), qAad)
    const combined = new Uint8Array(qIv.length + qCt.length)
    combined.set(qIv, 0)
    combined.set(qCt, qIv.length)
    setHeaderValue(config.headers, 'X-Enc-Query', bytesToBase64url(combined))
    config.url = cleanUrl
    config.params = undefined
  }

  const hasBody = config.data !== undefined && config.data !== null
  if (hasBody) {
    const {
      bytes,
      isBinary,
      origContentType: origCt,
    } = await serializeRequestBody(config.data, origContentType)
    const bIv = randomBytes(12)
    const bAad = buildAad(['v1', 'req', method, aadPath, state.tsStr, state.nonce, state.kid])
    const ctAndTag = await aesGcmEncrypt(state.dek, bIv, bytes, bAad)

    if (isBinary) {
      config.data = buildMfecFrame(bIv, ctAndTag)
      setHeaderValue(config.headers, 'Content-Type', ENC_BIN_MIME)
      setHeaderValue(config.headers, 'X-Enc-Orig-Type', origCt)
    } else {
      config.data = JSON.stringify({
        iv: bytesToBase64url(bIv),
        ct: bytesToBase64url(ctAndTag),
      })
      setHeaderValue(config.headers, 'Content-Type', ENC_JSON_MIME)
    }
  }

  if (!queryString && !hasBody) {
    const hIv = randomBytes(12)
    const hAad = buildAad(['v1', 'hdr', method, aadPath, state.tsStr, state.nonce, state.kid])
    const hTag = await aesGcmEncrypt(state.dek, hIv, new Uint8Array(0), hAad)
    const combined = new Uint8Array(hIv.length + hTag.length)
    combined.set(hIv, 0)
    combined.set(hTag, hIv.length)
    setHeaderValue(config.headers, 'X-Enc-Auth', bytesToBase64url(combined))
  }

  encConfig.__mfEnc = state
  return config
}

async function readJsonEnvelope(data: unknown): Promise<{ iv: string; ct: string } | null> {
  let obj: unknown = data
  if (typeof Blob !== 'undefined' && data instanceof Blob) {
    const text =
      typeof data.text === 'function'
        ? await data.text()
        : textDecoder.decode(await readBinaryData(data))
    obj = JSON.parse(text)
  } else if (typeof data === 'string') {
    obj = JSON.parse(data)
  }
  if (!obj || typeof obj !== 'object') return null
  const rec = obj as Record<string, unknown>
  if (typeof rec.iv !== 'string' || typeof rec.ct !== 'string') return null
  return { iv: rec.iv, ct: rec.ct }
}

const CRYPTO_HANDSHAKE_CODES = new Set([1010, 1011, 1012, 1013, 429])

/**
 * 解密服务端返回的 AES-256-GCM JSON 或 MFEC 二进制响应载荷
 */
export async function decryptAxiosResponse(res: AxiosResponse): Promise<AxiosResponse> {
  const encConfig = res.config as EncryptedAxiosConfig | undefined
  const enc = encConfig?.__mfEnc
  const encVer = getHeaderValue(res.headers, 'X-Enc-Version')
  if (!enc || encVer !== ENC_VERSION) {
    if (enc && enc.encMode === 'required' && res.status >= 200 && res.status < 300) {
      const code =
        res.data && typeof res.data === 'object' && 'code' in (res.data as Record<string, unknown>)
          ? Number((res.data as Record<string, unknown>).code)
          : NaN
      if (!CRYPTO_HANDSHAKE_CODES.has(code)) {
        throw new Error('Unexpected unencrypted response in required encryption mode')
      }
    }
    return res
  }

  const resAad = buildAad(['v1', 'res', enc.method, enc.path, enc.tsStr, enc.nonce])
  const respCt = (getHeaderValue(res.headers, 'Content-Type') || '').toLowerCase()

  if (respCt.includes(ENC_BIN_MIME)) {
    const raw = await readBinaryData(res.data)
    if (
      raw.length < 33 ||
      raw[0] !== MFEC_MAGIC[0] ||
      raw[1] !== MFEC_MAGIC[1] ||
      raw[2] !== MFEC_MAGIC[2] ||
      raw[3] !== MFEC_MAGIC[3] ||
      raw[4] !== 0x01
    ) {
      throw new Error('Invalid MFEC binary response frame')
    }
    const iv = raw.subarray(5, 17)
    const ctAndTag = raw.subarray(17)
    const plain = await aesGcmDecrypt(enc.dek, iv, ctAndTag, resAad)
    const origType = getHeaderValue(res.headers, 'X-Enc-Orig-Type') || 'application/octet-stream'

    if (encConfig?.responseType === 'blob') {
      const copy = new Uint8Array(plain.byteLength)
      copy.set(plain)
      res.data = new Blob([copy], { type: origType })
    } else if (encConfig?.responseType === 'arraybuffer') {
      res.data = plain.buffer.slice(plain.byteOffset, plain.byteOffset + plain.byteLength)
    } else {
      res.data = textDecoder.decode(plain)
    }
    return res
  }

  const env = await readJsonEnvelope(res.data)
  if (!env) {
    throw new Error('Malformed encrypted JSON response envelope')
  }
  const iv = base64urlToBytes(env.iv)
  const ctAndTag = base64urlToBytes(env.ct)
  const plain = await aesGcmDecrypt(enc.dek, iv, ctAndTag, resAad)
  const plainText = textDecoder.decode(plain)
  res.data = JSON.parse(plainText)
  return res
}

/**
 * 1010 / 1011 / 1012 异常重试前恢复原始请求配置并清除旧加密头
 */
export function restoreConfigForRetry(config: EncryptedAxiosConfig): AxiosRequestConfig {
  const enc = config.__mfEnc
  if (enc) {
    config.url = enc.origUrl
    config.params = enc.origParams
    config.data = enc.origData
    if (enc.origContentType) {
      setHeaderValue(config.headers, 'Content-Type', enc.origContentType)
    } else {
      deleteHeaderValue(config.headers, 'Content-Type')
    }
  }
  deleteHeaderValue(config.headers, 'X-Enc-Version')
  deleteHeaderValue(config.headers, 'X-Enc-Kid')
  deleteHeaderValue(config.headers, 'X-Enc-Key')
  deleteHeaderValue(config.headers, 'X-Enc-Ts')
  deleteHeaderValue(config.headers, 'X-Enc-Nonce')
  deleteHeaderValue(config.headers, 'X-Enc-Query')
  deleteHeaderValue(config.headers, 'X-Enc-Auth')
  deleteHeaderValue(config.headers, 'X-Enc-Orig-Type')
  config.__mfEnc = undefined
  config.__mfEncRetried = true
  return config
}

/**
 * 为原生 fetch 请求（如 AI SSE 流）构造加密请求头与密文请求体
 */
export async function prepareEncryptedFetch(
  method: string,
  aadPath: string,
  payload: unknown,
  baseHeaders: Record<string, string>,
): Promise<{
  headers: Record<string, string>
  body: string
  enc: RequestEncryptionState | null
}> {
  const meta = await getServerCryptoMeta()
  const jsonPlain = typeof payload === 'string' ? payload : JSON.stringify(payload)
  if (!meta || meta.encMode === 'off' || !meta.kid) {
    return { headers: { ...baseHeaders }, body: jsonPlain, enc: null }
  }

  const upperMethod = method.toUpperCase()
  const state: RequestEncryptionState = {
    dek: randomBytes(32),
    method: upperMethod,
    path: aadPath,
    tsStr: String(Math.floor(Date.now() / 1000) + meta.clockOffsetSec),
    nonce: bytesToBase64url(randomBytes(16)),
    kid: meta.kid,
    encMode: meta.encMode,
  }
  const ek = await wrapDekWithPublicKey(state.dek, meta)
  const bIv = randomBytes(12)
  const bAad = buildAad(['v1', 'req', upperMethod, aadPath, state.tsStr, state.nonce, state.kid])
  const ctAndTag = await aesGcmEncrypt(state.dek, bIv, textEncoder.encode(jsonPlain), bAad)

  return {
    headers: {
      ...baseHeaders,
      'Content-Type': ENC_JSON_MIME,
      'X-Enc-Version': ENC_VERSION,
      'X-Enc-Kid': state.kid,
      'X-Enc-Key': ek,
      'X-Enc-Ts': state.tsStr,
      'X-Enc-Nonce': state.nonce,
    },
    body: JSON.stringify({
      iv: bytesToBase64url(bIv),
      ct: bytesToBase64url(ctAndTag),
    }),
    enc: state,
  }
}

/**
 * 解密单帧加密 SSE 事件载荷并校验单调递增序号 seq
 */
export async function decryptSseFrame(
  enc: RequestEncryptionState,
  frameData: Record<string, unknown>,
  expectedSeq: number,
): Promise<{ event: string; data: Record<string, unknown> }> {
  if (
    frameData.seq !== expectedSeq ||
    typeof frameData.iv !== 'string' ||
    typeof frameData.ct !== 'string'
  ) {
    throw new Error('SSE 密文帧序号或格式异常，已中止流')
  }
  const aad = buildAad([
    'v1',
    'sse',
    enc.method,
    enc.path,
    enc.tsStr,
    enc.nonce,
    String(expectedSeq),
  ])
  const plain = await aesGcmDecrypt(
    enc.dek,
    base64urlToBytes(frameData.iv),
    base64urlToBytes(frameData.ct),
    aad,
  )
  const inner = JSON.parse(textDecoder.decode(plain)) as Record<string, unknown>
  const ev = typeof inner.event === 'string' && inner.event ? inner.event : 'delta'
  const data =
    inner.data && typeof inner.data === 'object' ? (inner.data as Record<string, unknown>) : {}
  return { event: ev, data }
}

/**
 * 解析并按需解密 fetch JSON 响应体（支持明文 JSON 与 application/vnd.minefolio.enc+json）
 */
export async function decryptFetchJsonBody(
  resp: Response,
  enc: RequestEncryptionState | null,
): Promise<Record<string, unknown> | null> {
  try {
    const raw =
      typeof resp.json === 'function'
        ? ((await resp.json()) as Record<string, unknown> | null)
        : (JSON.parse(await resp.text()) as Record<string, unknown> | null)
    if (!raw || typeof raw !== 'object') return null

    const ct = (resp.headers?.get('content-type') || '').toLowerCase()
    const encVer = resp.headers?.get('x-enc-version')
    if (enc && encVer === ENC_VERSION && ct.includes(ENC_JSON_MIME)) {
      if (typeof raw.iv !== 'string' || typeof raw.ct !== 'string') return null
      const aad = buildAad(['v1', 'res', enc.method, enc.path, enc.tsStr, enc.nonce])
      const plain = await aesGcmDecrypt(
        enc.dek,
        base64urlToBytes(raw.iv),
        base64urlToBytes(raw.ct),
        aad,
      )
      return JSON.parse(textDecoder.decode(plain)) as Record<string, unknown>
    }
    return raw
  } catch {
    return null
  }
}

/**
 * 发起支持加密与 1010/1011/1012 自动重试的流式 fetch 请求
 */
export async function fetchEncryptedStreamResponse(
  url: string,
  payload: unknown,
  getHeaders: () => Record<string, string>,
  signal?: AbortSignal,
): Promise<{
  resp: Response
  enc: RequestEncryptionState | null
  preParsedJson?: Record<string, unknown> | null
}> {
  const aadPath = /^https?:\/\//i.test(url) ? new URL(url).pathname : url.split('?')[0] || url

  for (let attempt = 0; attempt < 2; attempt++) {
    const { headers, body, enc } = await prepareEncryptedFetch(
      'POST',
      aadPath,
      payload,
      getHeaders(),
    )
    const resp = await fetch(url, {
      method: 'POST',
      headers,
      credentials: 'same-origin',
      body,
      signal,
    })

    const contentType = (resp.headers?.get('content-type') || '').toLowerCase()
    const isJsonResp =
      contentType.includes('application/json') ||
      contentType.includes(ENC_JSON_MIME) ||
      (!resp.ok && typeof resp.json === 'function')

    if (!isJsonResp) {
      return { resp, enc }
    }

    const preParsedJson = await decryptFetchJsonBody(resp, enc)
    const code = preParsedJson?.code
    if (attempt === 0 && (code === 1010 || code === 1011 || code === 1012)) {
      clearCryptoKeyCache()
      await getServerCryptoMeta({ forceRefresh: true })
      continue
    }
    return { resp, enc, preParsedJson }
  }

  throw new Error('Encrypted stream retry exhausted')
}
