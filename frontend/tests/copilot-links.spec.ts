import { describe, it, expect } from 'vitest'
import { resolveInternalLink } from '@/utils/copilot-links'
import { renderSafeMarkdown } from '@/utils/markdown'

describe('copilot-links allowlist & markdown rendering', () => {
  it('resolves all 6 allowlisted minefolio:// routes with valid parameters', () => {
    expect(resolveInternalLink('minefolio://asset/42')).toEqual({ path: '/assets/42' })
    expect(resolveInternalLink('minefolio://daily-expenses?month=2026-11')).toEqual({
      path: '/daily-expenses',
      query: { month: '2026-11' },
    })
    expect(resolveInternalLink('minefolio://transactions?asset_id=7')).toEqual({
      path: '/transactions',
      query: { asset_id: '7' },
    })
    expect(resolveInternalLink('minefolio://reports?month=2026-02')).toEqual({
      path: '/reports',
      query: { month: '2026-02' },
    })
    expect(resolveInternalLink('minefolio://holdings')).toEqual({ path: '/holdings' })
    expect(resolveInternalLink('minefolio://plans')).toEqual({ path: '/plans' })
  })

  it('rejects malformed params, traversal, unknown routes, and XSS schemes', () => {
    expect(resolveInternalLink('minefolio://asset/0')).toBeNull()
    expect(resolveInternalLink('minefolio://asset/-1')).toBeNull()
    expect(resolveInternalLink('minefolio://asset/42/../settings')).toBeNull()
    expect(resolveInternalLink('minefolio://daily-expenses?month=2026-13')).toBeNull()
    expect(resolveInternalLink('minefolio://reports?month=bad')).toBeNull()
    expect(resolveInternalLink('minefolio://transactions?asset_id=abc')).toBeNull()
    expect(resolveInternalLink('minefolio://settings')).toBeNull()
    expect(resolveInternalLink('javascript:alert(1)')).toBeNull()
    expect(resolveInternalLink('https://example.com')).toBeNull()
  })

  it('renders allowlisted minefolio:// links as safe copilot chips and strips unsafe ones', () => {
    const html = renderSafeMarkdown(
      '查看 [腾讯控股](minefolio://asset/42) 与 [非法](minefolio://settings) 以及 [XSS](javascript:alert(1))',
    )
    expect(html).toContain('class="mf-copilot-link"')
    expect(html).toContain('data-copilot-href="minefolio://asset/42"')
    expect(html).toContain('腾讯控股')
    expect(html).not.toContain('data-copilot-href="minefolio://settings"')
    expect(html).not.toContain('javascript:')
  })
})
