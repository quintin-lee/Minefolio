import type { RouteLocationRaw } from 'vue-router'
import { isMobileMode } from '@/utils/http'

const POSITIVE_INT_RE = /^[1-9]\d{0,15}$/
const MONTH_RE = /^(19|20)\d{2}-(0[1-9]|1[0-2])$/
const IM_CONFIRM_CODE_RE = /^[A-Z0-9]{8}$/

/**
 * 路由前缀: 移动端 (/m/*) 与桌面端 (/) 使用两套独立路由,
 * minefolio:// 内部链接必须解析到当前激活的路由体系, 否则移动端跳 404
 */
function basePath(p: string): string {
  return isMobileMode() ? `/m/${p}` : `/${p}`
}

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
    return { path: basePath('assets') + `/${id}` }
  }

  if (pathPart === 'holdings' && !queryPart) {
    return { path: basePath('holdings') }
  }

  if (pathPart === 'plans' && !queryPart) {
    return { path: basePath('plans') }
  }

  if (pathPart === 'daily-expenses' || pathPart === 'reports') {
    const resolvedPath =
      pathPart === 'daily-expenses'
        ? isMobileMode()
          ? '/m/expenses'
          : '/daily-expenses'
        : basePath('reports')
    const params = new URLSearchParams(queryPart)
    const keys = Array.from(params.keys())
    if (keys.length === 0) return { path: resolvedPath }
    if (keys.length !== 1 || keys[0] !== 'month') return null
    const month = params.get('month') || ''
    if (!MONTH_RE.test(month)) return null
    return { path: resolvedPath, query: { month } }
  }

  if (pathPart === 'transactions') {
    const params = new URLSearchParams(queryPart)
    const keys = Array.from(params.keys())
    if (keys.length !== 1 || keys[0] !== 'asset_id') return null
    const assetId = params.get('asset_id') || ''
    if (!POSITIVE_INT_RE.test(assetId)) return null
    return { path: basePath('transactions'), query: { asset_id: assetId } }
  }

  if (pathPart === 'im-pending') {
    const params = new URLSearchParams(queryPart)
    const keys = Array.from(params.keys())
    if (keys.length === 0) {
      return { path: basePath('settings'), query: { tab: 'im' } }
    }
    if (keys.length !== 1 || keys[0] !== 'code') return null
    const code = params.get('code') || ''
    if (!IM_CONFIRM_CODE_RE.test(code)) return null
    return { path: basePath('settings'), query: { tab: 'im', confirm: code } }
  }

  return null
}
