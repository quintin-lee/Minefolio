import i18n from '@/composables/useI18n'

export interface ErrorEnvelopeLike {
  code?: unknown
  error_key?: unknown
  message?: unknown
}

const CJK_RE = /[\u4e00-\u9fff]/

const GENERIC_ERROR_KEYS = new Set([
  'bad_request',
  'not_found',
  'conflict',
  'forbidden',
  'internal_error',
])

export function defaultErrorKeyForCode(code: unknown): string {
  if (typeof code !== 'number') return ''
  switch (code) {
    case 1001:
    case 401:
      return 'unauthorized'
    case 1002:
    case 400:
      return 'bad_request'
    case 1003:
    case 404:
      return 'not_found'
    case 1004:
    case 409:
      return 'conflict'
    case 1010:
      return 'crypto_key_expired'
    case 1011:
      return 'crypto_replay_detected'
    case 1012:
      return 'crypto_encryption_required'
    case 1013:
      return 'crypto_decrypt_failed'
    case 2001:
    case 403:
      return 'forbidden'
    case 429:
      return 'rate_limited'
    default:
      return code !== 0 ? 'internal_error' : ''
  }
}

export function resolveApiErrorMessage(body?: ErrorEnvelopeLike | null, status?: number): string {
  const { t, te, locale } = i18n.global
  const rawKey = typeof body?.error_key === 'string' ? body.error_key.trim() : ''
  const key = rawKey || defaultErrorKeyForCode(body?.code)
  const rawMsg = typeof body?.message === 'string' ? body.message.trim() : ''
  const fullKey = key ? `errors.${key}` : ''
  const hasTranslation = Boolean(fullKey && te(fullKey))

  if (locale.value !== 'zh-CN') {
    if (hasTranslation) {
      return t(fullKey)
    }
    if (rawMsg && rawMsg !== 'error' && !CJK_RE.test(rawMsg)) {
      return rawMsg
    }
    return status ? t('errors.requestFailedStatus', { status }) : t('errors.requestFailed')
  }

  // zh-CN: specific semantic keys use localized template; generic codes preserve backend detail when provided.
  if (hasTranslation && key && !GENERIC_ERROR_KEYS.has(key)) {
    return t(fullKey)
  }
  if (rawMsg && rawMsg !== 'error') {
    return rawMsg
  }
  if (hasTranslation) {
    return t(fullKey)
  }
  return status ? t('errors.requestFailedStatus', { status }) : t('errors.requestFailed')
}

export function extractErrorMessage(err: unknown, fallback = ''): string {
  if (typeof err === 'string') return err || fallback
  if (err && typeof err === 'object') {
    const obj = err as { response?: { data?: { message?: unknown } }; message?: unknown }
    const respMsg = obj.response?.data?.message
    if (typeof respMsg === 'string' && respMsg.trim()) return respMsg
    if (typeof obj.message === 'string' && obj.message.trim()) return obj.message
  }
  return fallback
}

export function extractErrorStatus(err: unknown): { status?: number; code?: number } {
  if (!err || typeof err !== 'object') return {}
  const obj = err as { response?: { status?: unknown; data?: { code?: unknown } } }
  const status = typeof obj.response?.status === 'number' ? obj.response.status : undefined
  const code = typeof obj.response?.data?.code === 'number' ? obj.response.data.code : undefined
  return { status, code }
}
