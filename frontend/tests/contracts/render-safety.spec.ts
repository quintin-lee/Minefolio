import { describe, expect, it } from 'vitest'
import DOMPurify from 'dompurify'
import { renderSafeMarkdown } from '@/utils/markdown'

describe('rendered content cannot execute markup', () => {
  it('external links get safe attributes without mutating DOMPurify globally', () => {
    const html = renderSafeMarkdown('[example](https://example.com)')
    expect(html).toContain('target="_blank"')
    expect(html).toContain('rel="noopener noreferrer"')

    const plain = DOMPurify.sanitize('<a href="https://example.com">x</a>')
    expect(plain).not.toContain('noopener')
    expect(plain).not.toContain('target="_blank"')
  })

  it('strips scripts and event-handler attributes from markdown', () => {
    const html = renderSafeMarkdown('<img src=x onerror="alert(1)">\n\n<script>alert(2)</script>')
    expect(html).not.toContain('onerror')
    expect(html).not.toContain('<script')
  })
})
