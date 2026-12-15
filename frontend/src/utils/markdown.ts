import { marked } from 'marked'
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

function transformCopilotLinks(rawHtml: string): string {
  return rawHtml.replace(
    /<a\b[^>]*\bhref=(?:"(minefolio:\/\/[^"]*)"|'(minefolio:\/\/[^']*)')[^>]*>([\s\S]*?)<\/a>/gi,
    (_full, dqHref: string | undefined, sqHref: string | undefined, innerHtml: string) => {
      const decodedHref = (dqHref ?? sqHref ?? '').replace(/&amp;/g, '&').trim()
      if (resolveInternalLink(decodedHref)) {
        return `<span class="mf-copilot-link" role="link" tabindex="0" data-copilot-href="${escapeAttr(decodedHref)}">${innerHtml}</span>`
      }
      return `<span class="mf-copilot-link-invalid">${innerHtml}</span>`
    },
  )
}

/**
 * Render Markdown text into sanitized HTML with safe external link attributes
 * and allowlisted minefolio:// internal navigation chips.
 */
export function renderSafeMarkdown(text?: string): string {
  if (!text) return ''
  DOMPurify.addHook('afterSanitizeAttributes', safeLinkHook)
  try {
    const rawHtml = marked.parse(text, { async: false, breaks: true }) as string
    const transformed = transformCopilotLinks(rawHtml)
    // FORBID_TAGS 防御纵深：DOMPurify 默认允许 img，Prompt Injection 外链图片
    // 会绕过 safeLinkHook（仅校验 <a href>）向外部端点发起 GET 请求外泄数据；
    // 与 backend loop_safety.c ai_strip_markdown_images 配合，模型侧已剥离
    // Markdown 图片语法，前端渲染层再禁用 img/picture/source/iframe/object/embed
    // 彻底封堵 <untrusted_tool_result> 标签逃逸注入的 HTML 媒体标签。
    return DOMPurify.sanitize(transformed, {
      ADD_ATTR: ['data-copilot-href', 'role', 'tabindex'],
      FORBID_TAGS: ['img', 'picture', 'source', 'iframe', 'object', 'embed'],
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
