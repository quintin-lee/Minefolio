import { Marked, type Tokens } from 'marked'
import DOMPurify from 'dompurify'
import { resolveInternalLink } from '@/utils/copilot-links'

function escapeAttr(val: string): string {
  return val
    .replace(/&/g, '&amp;')
    .replace(/"/g, '&quot;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
}

function safeLinkHook(node: Element): void {
  if (node.tagName === 'A') {
    const href = node.getAttribute('href') || ''
    const trimmed = href.trim()
    if (/^(javascript|vbscript|data):/i.test(trimmed)) {
      node.removeAttribute('href')
    } else if (trimmed) {
      node.setAttribute('target', '_blank')
      node.setAttribute('rel', 'noopener noreferrer')
    }
  }
}

const copilotMarked = new Marked({
  async: false,
  breaks: true,
  renderer: {
    link({ href, tokens }: Tokens.Link) {
      const trimmed = typeof href === 'string' ? href.trim() : ''
      if (trimmed.startsWith('minefolio://')) {
        const labelHtml = this.parser.parseInline(tokens)
        if (resolveInternalLink(trimmed)) {
          return `<span class="mf-copilot-link" role="link" tabindex="0" data-copilot-href="${escapeAttr(trimmed)}">${labelHtml}</span>`
        }
        return `<span class="mf-copilot-link-invalid">${labelHtml}</span>`
      }
      return false
    },
  },
})

/**
 * Render Markdown text into sanitized HTML with safe external link attributes
 * and allowlisted minefolio:// internal navigation chips.
 */
export function renderSafeMarkdown(text?: string): string {
  if (!text) return ''
  DOMPurify.addHook('afterSanitizeAttributes', safeLinkHook)
  try {
    const rawHtml = copilotMarked.parse(text) as string
    return DOMPurify.sanitize(rawHtml, {
      ADD_ATTR: ['data-copilot-href', 'role', 'tabindex'],
    })
  } catch {
    const escaped = text
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;')
    return DOMPurify.sanitize(`<pre>${escaped}</pre>`)
  } finally {
    DOMPurify.removeHook('afterSanitizeAttributes', safeLinkHook)
  }
}
