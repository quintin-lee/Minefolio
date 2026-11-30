<template>
  <div class="code-block-wrapper">
    <div class="code-block-header">
      <div class="header-left">
        <span class="lang-badge">{{ displayLang }}</span>
      </div>
      <button
        class="copy-btn"
        :class="{ 'is-copied': copied }"
        :title="copied ? '已复制' : '复制代码'"
        @click="copyCode"
      >
        <Icon :icon="copied ? 'ph:check' : 'ph:copy'" class="copy-icon" />
        <span class="copy-text">{{ copied ? '已复制' : '复制' }}</span>
      </button>
    </div>
    <div class="code-block-body">
      <!-- eslint-disable-next-line vue/no-v-html -- output from highlight.js or HTML-escaped fallback -->
      <pre class="code-pre"><code class="hljs" v-html="highlightedHtml"></code></pre>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, onUnmounted } from 'vue'
import { Icon } from '@iconify/vue'
import { copyTextToClipboard } from '@/utils/clipboard'
import { codeHighlightCache, CODE_HIGHLIGHT_CACHE_LIMIT } from '@/utils/chat-md-cache'
import hljs from 'highlight.js/lib/core'
import 'highlight.js/styles/atom-one-dark.css'
import javascript from 'highlight.js/lib/languages/javascript'
import typescript from 'highlight.js/lib/languages/typescript'
import python from 'highlight.js/lib/languages/python'
import bash from 'highlight.js/lib/languages/bash'
import yaml from 'highlight.js/lib/languages/yaml'
import json from 'highlight.js/lib/languages/json'
import markdown from 'highlight.js/lib/languages/markdown'
import sql from 'highlight.js/lib/languages/sql'
import c from 'highlight.js/lib/languages/c'
import cpp from 'highlight.js/lib/languages/cpp'
import css from 'highlight.js/lib/languages/css'
import xml from 'highlight.js/lib/languages/xml'

hljs.registerLanguage('javascript', javascript)
hljs.registerLanguage('js', javascript)
hljs.registerLanguage('typescript', typescript)
hljs.registerLanguage('ts', typescript)
hljs.registerLanguage('python', python)
hljs.registerLanguage('py', python)
hljs.registerLanguage('bash', bash)
hljs.registerLanguage('sh', bash)
hljs.registerLanguage('yaml', yaml)
hljs.registerLanguage('yml', yaml)
hljs.registerLanguage('json', json)
hljs.registerLanguage('markdown', markdown)
hljs.registerLanguage('md', markdown)
hljs.registerLanguage('sql', sql)
hljs.registerLanguage('c', c)
hljs.registerLanguage('cpp', cpp)
hljs.registerLanguage('css', css)
hljs.registerLanguage('xml', xml)
hljs.registerLanguage('html', xml)

const props = defineProps<{
  code: string
  lang?: string
}>()

const copied = ref(false)
let copyTimer: ReturnType<typeof setTimeout> | null = null

function cacheKey(code: string, lang: string): string {
  return `${lang}::${code}`
}

const displayLang = computed(() => {
  const l = (props.lang || '').trim().toLowerCase()
  if (!l) return 'CODE'
  const map: Record<string, string> = {
    js: 'JAVASCRIPT',
    ts: 'TYPESCRIPT',
    py: 'PYTHON',
    sh: 'BASH',
    bash: 'BASH',
    yml: 'YAML',
    md: 'MARKDOWN',
  }
  return map[l] || l.toUpperCase()
})

const highlightedHtml = computed(() => {
  const rawCode = props.code || ''
  const l = (props.lang || '').trim().toLowerCase()
  const key = cacheKey(rawCode, l)
  const cached = codeHighlightCache.get(key)
  if (cached !== undefined) return cached
  let html: string
  if (l && hljs.getLanguage(l)) {
    try {
      html = hljs.highlight(rawCode, { language: l }).value
    } catch {
      html = ''
    }
    if (!html) {
      try {
        html = hljs.highlightAuto(rawCode).value
      } catch {
        html = rawCode.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
      }
    }
  } else {
    try {
      html = hljs.highlightAuto(rawCode).value
    } catch {
      html = rawCode.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
    }
  }
  if (codeHighlightCache.size >= CODE_HIGHLIGHT_CACHE_LIMIT) {
    const firstKey = codeHighlightCache.keys().next().value as string
    codeHighlightCache.delete(firstKey)
  }
  codeHighlightCache.set(key, html)
  return html
})

async function copyCode() {
  const ok = await copyTextToClipboard(props.code)
  if (ok) {
    copied.value = true
    if (copyTimer) clearTimeout(copyTimer)
    copyTimer = setTimeout(() => {
      copied.value = false
    }, 2000)
  }
}

onUnmounted(() => {
  if (copyTimer) clearTimeout(copyTimer)
})
</script>

<style scoped>
.code-block-wrapper {
  margin: 10px 0;
  border-radius: var(--mf-radius-md, 8px);
  background: #0f172a;
  border: 1px solid rgba(255, 255, 255, 0.1);
  box-shadow: var(--mf-shadow-sm);
  overflow: hidden;
}

.code-block-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 6px 12px;
  background: #1e293b;
  border-bottom: 1px solid rgba(255, 255, 255, 0.08);
}

.lang-badge {
  font-family: var(--mf-font-mono, monospace);
  font-size: 11px;
  font-weight: 600;
  letter-spacing: 0.5px;
  color: #38bdf8;
  background: rgba(56, 189, 248, 0.12);
  padding: 2px 8px;
  border-radius: 4px;
  border: 1px solid rgba(56, 189, 248, 0.25);
}

.copy-btn {
  display: flex;
  align-items: center;
  gap: 5px;
  background: transparent;
  border: 1px solid transparent;
  color: #94a3b8;
  font-size: 12px;
  padding: 3px 8px;
  border-radius: 4px;
  cursor: pointer;
  transition: all 0.2s ease;
}

.copy-btn:hover {
  color: #f8fafc;
  background: rgba(255, 255, 255, 0.08);
  border-color: rgba(255, 255, 255, 0.12);
}

.copy-btn.is-copied {
  color: var(--mf-success);
  background: var(--mf-success-light);
  border-color: var(--mf-success-border);
}

.copy-icon {
  font-size: 14px;
}

.code-block-body {
  position: relative;
}

.code-pre {
  margin: 0;
  padding: 12px 16px;
  background: #0f172a;
  overflow-x: auto;
  font-family: var(--mf-font-mono, monospace);
  font-size: 12.5px;
  line-height: 1.6;
}

.code-pre :deep(.hljs) {
  background: transparent;
  padding: 0;
  font-family: inherit;
  color: #f8fafc;
}

/* Light Theme Adaptations */
[data-theme='light'] .code-block-wrapper,
html.light .code-block-wrapper {
  background: #f8fafc;
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
}

[data-theme='light'] .code-block-header,
html.light .code-block-header {
  background: #f1f5f9;
  border-bottom: 1px solid var(--mf-border);
}

[data-theme='light'] .lang-badge,
html.light .lang-badge {
  color: var(--mf-primary);
  background: var(--mf-primary-light);
  border-color: var(--mf-primary-border);
}

[data-theme='light'] .copy-btn,
html.light .copy-btn {
  color: var(--mf-text-muted);
}

[data-theme='light'] .copy-btn:hover,
html.light .copy-btn:hover {
  color: var(--mf-text-main);
  background: rgba(0, 0, 0, 0.05);
  border-color: rgba(0, 0, 0, 0.1);
}

[data-theme='light'] .code-pre,
html.light .code-pre {
  background: #f8fafc;
}

[data-theme='light'] .code-pre :deep(.hljs),
html.light .code-pre :deep(.hljs) {
  color: #0f172a;
}

[data-theme='light'] .code-pre :deep(.hljs-keyword),
[data-theme='light'] .code-pre :deep(.hljs-selector-tag),
html.light .code-pre :deep(.hljs-keyword),
html.light .code-pre :deep(.hljs-selector-tag) {
  color: #7c3aed;
  font-weight: 600;
}

[data-theme='light'] .code-pre :deep(.hljs-string),
[data-theme='light'] .code-pre :deep(.hljs-attribute),
html.light .code-pre :deep(.hljs-string),
html.light .code-pre :deep(.hljs-attribute) {
  color: #059669;
}

[data-theme='light'] .code-pre :deep(.hljs-title),
[data-theme='light'] .code-pre :deep(.hljs-section),
html.light .code-pre :deep(.hljs-title),
html.light .code-pre :deep(.hljs-section) {
  color: #2563eb;
  font-weight: 600;
}

[data-theme='light'] .code-pre :deep(.hljs-number),
[data-theme='light'] .code-pre :deep(.hljs-literal),
html.light .code-pre :deep(.hljs-number),
html.light .code-pre :deep(.hljs-literal) {
  color: #d97706;
}

[data-theme='light'] .code-pre :deep(.hljs-comment),
html.light .code-pre :deep(.hljs-comment) {
  color: #94a3b8;
  font-style: italic;
}

[data-theme='light'] .code-pre :deep(.hljs-variable),
[data-theme='light'] .code-pre :deep(.hljs-template-variable),
html.light .code-pre :deep(.hljs-variable),
html.light .code-pre :deep(.hljs-template-variable) {
  color: #e11d48;
}
</style>
