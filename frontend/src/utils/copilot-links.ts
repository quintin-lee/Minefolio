import type { RouteLocationRaw } from 'vue-router'

const POSITIVE_INT_RE = /^[1-9]\d{0,15}$/
const MONTH_RE = /^(19|20)\d{2}-(0[1-9]|1[0-2])$/

/**
 * Resolve an allowlisted minefolio:// internal link to a Vue Router target.
 * Returns null for any unsupported route, invalid param, or non-internal URI.
 */
export function resolveInternalLink(href: string): RouteLocationRaw | null {
  if (!href || typeof href !== 'string') return null
  const trimmed = href.trim()
  if (!trimmed.startsWith('minefolio://')) return null

  const rest = trimmed.slice('minefolio://'.length)
  if (!rest || rest.includes('..') || /[\s\\<>]/.test(rest)) return null

  const qIdx = rest.indexOf('?')
  const pathPart = qIdx >= 0 ? rest.slice(0, qIdx) : rest
  const queryPart = qIdx >= 0 ? rest.slice(qIdx + 1) : ''

  if (pathPart.startsWith('asset/')) {
    if (queryPart) return null
    const id = pathPart.slice('asset/'.length)
    if (!POSITIVE_INT_RE.test(id)) return null
    return { path: `/assets/${id}` }
  }

  if (pathPart === 'holdings' && !queryPart) {
    return { path: '/holdings' }
  }

  if (pathPart === 'plans' && !queryPart) {
    return { path: '/plans' }
  }

  if (pathPart === 'daily-expenses' || pathPart === 'reports') {
    const params = new URLSearchParams(queryPart)
    const keys = Array.from(params.keys())
    if (keys.length === 0) return { path: `/${pathPart}` }
    if (keys.length !== 1 || keys[0] !== 'month') return null
    const month = params.get('month') || ''
    if (!MONTH_RE.test(month)) return null
    return { path: `/${pathPart}`, query: { month } }
  }

  if (pathPart === 'transactions') {
    const params = new URLSearchParams(queryPart)
    const keys = Array.from(params.keys())
    if (keys.length !== 1 || keys[0] !== 'asset_id') return null
    const assetId = params.get('asset_id') || ''
    if (!POSITIVE_INT_RE.test(assetId)) return null
    return { path: '/transactions', query: { asset_id: assetId } }
  }

  return null
}
