import { describe, it, expect } from 'vitest'
import { readGlobalCss, readChatCss } from './support/styles'

describe('global stylesheet contracts', () => {
  it('keeps :focus-visible outline-only, narrows mermaid error selectors, and uses safe-area toast inset in index.css', () => {
    const css = readGlobalCss()
    expect(css).not.toMatch(/:focus-visible\s*\{[^}]*background\s*:/s)
    expect(css).toContain('env(safe-area-inset-bottom)')
    expect(css).not.toContain('body > div[id^="d-"]')
  })

  it('removes hardcoded legacy #00d4ff cyan colors in chat-page.css', () => {
    const css = readChatCss()
    expect(css).not.toContain('#00d4ff')
    expect(css).not.toMatch(/0,\s*212,\s*255/)
    expect(css).toContain('rgba(0, 0, 0, 0.45)')
  })
})
