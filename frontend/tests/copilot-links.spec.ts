import { afterEach, describe, it, expect, vi } from 'vitest'

const linkMocks = vi.hoisted(() => ({ isMobile: false }))

vi.mock('@/utils/http', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/utils/http')>()
  return {
    ...actual,
    isMobileMode: () => linkMocks.isMobile,
  }
})

import { resolveInternalLink } from '@/utils/copilot-links'
import { renderSafeMarkdown } from '@/utils/markdown'

describe('copilot-links allowlist & markdown rendering', () => {
  afterEach(() => {
    linkMocks.isMobile = false
  })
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
    expect(resolveInternalLink('minefolio://im-pending')).toEqual({
      path: '/settings',
      query: { tab: 'im' },
    })
    expect(resolveInternalLink('minefolio://im-pending?code=K9M4P2TX')).toEqual({
      path: '/settings',
      query: { tab: 'im', confirm: 'K9M4P2TX' },
    })
  })

  it('rejects malformed params, traversal, unknown routes, and XSS schemes', () => {
    expect(resolveInternalLink('minefolio://asset/0')).toBeNull()
    expect(resolveInternalLink('minefolio://asset/-1')).toBeNull()
    expect(resolveInternalLink('minefolio://asset/42/../settings')).toBeNull()
    expect(resolveInternalLink('minefolio://daily-expenses?month=2026-13')).toBeNull()
    expect(resolveInternalLink('minefolio://reports?month=bad')).toBeNull()
    expect(resolveInternalLink('minefolio://transactions?asset_id=abc')).toBeNull()
    expect(resolveInternalLink('minefolio://im-pending?code=lowercase')).toBeNull()
    expect(resolveInternalLink('minefolio://im-pending?code=SHORT')).toBeNull()
    expect(resolveInternalLink('minefolio://im-pending?code=K9M4P2TX&extra=1')).toBeNull()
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

  it('maps minefolio://daily-expenses to /m/expenses in mobile mode', () => {
    linkMocks.isMobile = true
    expect(resolveInternalLink('minefolio://daily-expenses')).toEqual({ path: '/m/expenses' })
    expect(resolveInternalLink('minefolio://daily-expenses?month=2026-04')).toEqual({
      path: '/m/expenses',
      query: { month: '2026-04' },
    })
    expect(resolveInternalLink('minefolio://reports?month=2026-04')).toEqual({
      path: '/m/reports',
      query: { month: '2026-04' },
    })
    expect(resolveInternalLink('minefolio://im-pending?code=K9M4P2TX')).toEqual({
      path: '/m/settings',
      query: { tab: 'im', confirm: 'K9M4P2TX' },
    })
  })

  it('renderSafeMarkdown adds target="_blank" rel="noopener noreferrer" and strips javascript: hrefs', () => {
    const safeHtml = renderSafeMarkdown('[OpenAI](https://openai.com)')
    expect(safeHtml).toContain('target="_blank"')
    expect(safeHtml).toContain('rel="noopener noreferrer"')

    const xssHtml = renderSafeMarkdown('[Click](javascript:alert(1))')
    expect(xssHtml.toLowerCase()).not.toContain('javascript:')
  })
})
