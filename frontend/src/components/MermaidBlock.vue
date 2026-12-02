<template>
  <div class="mermaid-block-wrapper" :class="{ 'has-error': !!renderError, 'is-loading': loading }">
    <!-- Header Toolbar -->
    <div class="mermaid-header">
      <div class="header-left">
        <div class="type-badge">
          <Icon :icon="diagramInfo.icon" class="type-icon" />
          <span>{{ diagramInfo.label }}</span>
        </div>
        <span v-if="isStreaming" class="streaming-pill">
          <span class="streaming-dot"></span>
          生成中
        </span>
      </div>

      <div class="header-actions">
        <!-- Switch View (Chart <-> Code) -->
        <button
          class="tool-btn"
          :class="{ active: viewMode === 'code' }"
          :title="viewMode === 'code' ? '切换为图表视图' : '查看 Mermaid 源码'"
          @click="toggleViewMode"
        >
          <Icon :icon="viewMode === 'code' ? 'ph:chart-pie-slice' : 'ph:code'" />
          <span class="btn-text">{{ viewMode === 'code' ? '图表' : '源码' }}</span>
        </button>

        <!-- Line Style Toggle for Flowcharts (直角圆角 vs 平滑曲线) -->
        <button
          v-if="diagramInfo.type === 'flowchart' && viewMode === 'chart'"
          class="tool-btn"
          :title="
            curveMode === 'linear'
              ? '当前：折线圆角 (点击切换为平滑曲线)'
              : '当前：平滑曲线 (点击切换为折线圆角)'
          "
          @click="toggleCurveMode"
        >
          <Icon :icon="curveMode === 'linear' ? 'ph:arrows-split' : 'ph:bezier-curve'" />
          <span class="btn-text">{{ curveMode === 'linear' ? '折线' : '曲线' }}</span>
        </button>

        <!-- Copy Code -->
        <button class="tool-btn" title="复制 Mermaid 源码" @click="handleCopyCode">
          <Icon
            :icon="copiedCode ? 'ph:check-bold' : 'ph:copy'"
            :class="{ 'text-success': copiedCode }"
          />
          <span class="btn-text">{{ copiedCode ? '已复制' : '复制' }}</span>
        </button>

        <!-- Export Dropdown -->
        <el-dropdown trigger="click" @command="handleExport">
          <button class="tool-btn" title="导出图片">
            <Icon icon="ph:download-simple" />
            <span class="btn-text">导出</span>
          </button>
          <template #dropdown>
            <el-dropdown-menu class="mermaid-export-menu">
              <el-dropdown-item command="png">
                <Icon icon="ph:image" class="menu-icon" />
                <span>导出 PNG (高清)</span>
              </el-dropdown-item>
              <el-dropdown-item command="svg">
                <Icon icon="ph:file-svg" class="menu-icon" />
                <span>导出 SVG 矢量图</span>
              </el-dropdown-item>
              <el-dropdown-item command="copy-svg" divided>
                <Icon icon="ph:copy" class="menu-icon" />
                <span>复制 SVG 代码</span>
              </el-dropdown-item>
            </el-dropdown-menu>
          </template>
        </el-dropdown>

        <!-- Fullscreen Preview -->
        <button class="tool-btn expand-btn" title="全屏放大与交互查看" @click="openModal">
          <Icon icon="ph:arrows-out-simple" />
        </button>
      </div>
    </div>

    <!-- Body Area -->
    <div class="mermaid-body">
      <!-- Loading State -->
      <div v-if="loading && !svgContent" class="mermaid-loading">
        <div class="loading-spinner"></div>
        <span>正在渲染图表...</span>
      </div>

      <!-- Error State -->
      <div v-else-if="renderError && viewMode === 'chart'" class="mermaid-error">
        <div class="error-header">
          <Icon icon="ph:warning-circle-fill" class="error-icon" />
          <div class="error-info">
            <div class="error-title">图表语法解析异常</div>
            <div class="error-msg">{{ renderError }}</div>
          </div>
          <el-button size="small" plain type="primary" @click="handleRetry">
            <Icon icon="ph:arrows-clockwise" class="btn-icon" />
            <span>重试</span>
          </el-button>
        </div>
        <!-- Raw code fallback in error -->
        <div class="error-code-preview">
          <div class="code-preview-bar">
            <span>Mermaid 源码：</span>
            <button class="mini-copy-btn" @click="handleCopyCode">复制源码</button>
          </div>
          <pre><code>{{ code }}</code></pre>
        </div>
      </div>

      <!-- Code View Mode -->
      <div v-else-if="viewMode === 'code'" class="mermaid-code-view">
        <pre><code class="language-mermaid">{{ code }}</code></pre>
      </div>

      <!-- Rendered Chart View Mode -->
      <div v-else class="mermaid-chart-view" title="双击全屏放大查看" @dblclick="openModal">
        <!-- eslint-disable-next-line vue/no-v-html -- sanitized via sanitizeMermaidSvg + securityLevel strict -->
        <div class="svg-container" v-html="svgContent"></div>
        <div class="chart-hover-hint">
          <Icon icon="ph:magnifying-glass-plus" />
          <span>点击或双击全屏交互预览</span>
        </div>
      </div>
    </div>

    <!-- Interactive Fullscreen Zoom & Pan Modal -->
    <MermaidZoomModal
      :open="isModalOpen"
      :svg-content="svgContent"
      :diagram-icon="diagramInfo.icon"
      :diagram-label="diagramInfo.label"
      @close="closeModal"
      @export="handleExport"
    />
  </div>
</template>

<script setup lang="ts">
import { ref, computed, watch, onUnmounted } from 'vue'
import { Icon } from '@iconify/vue'
import { ElMessage } from 'element-plus'
import { useThemeStore } from '@/stores/theme'
import { copyTextToClipboard } from '@/utils/clipboard'
import { mermaidSvgCache, MERMAID_SVG_CACHE_LIMIT } from '@/utils/chat-md-cache'
import { detectDiagramType, renderMermaidSvg, downloadSvg, downloadPng } from '@/utils/mermaid'
import MermaidZoomModal from '@/components/mermaid/MermaidZoomModal.vue'

const props = defineProps<{
  code: string
  isStreaming?: boolean
}>()

const themeStore = useThemeStore()

const loading = ref(true)
const svgContent = ref('')
const renderError = ref('')
const viewMode = ref<'chart' | 'code'>('chart')
const copiedCode = ref(false)
const curveMode = ref<'linear' | 'basis'>('linear')
let copyTimer: number | null = null

// Diagram type information
const diagramInfo = computed(() => detectDiagramType(props.code))

let isUnmounted = false

// Unique container ID for Mermaid render
let seq = 0
function generateId() {
  return `mermaid-${Date.now()}-${Math.random().toString(36).slice(2, 7)}-${seq++}`
}

async function renderDiagram(isSilent = false) {
  if (isUnmounted) return
  if (!props.code || !props.code.trim()) {
    loading.value = false
    svgContent.value = ''
    renderError.value = ''
    return
  }

  const currentTheme = themeStore.resolvedTheme
  const key = cacheKeyForRender(props.code, curveMode.value, currentTheme)
  const cached = mermaidSvgCache.get(key)
  if (cached) {
    svgContent.value = cached
    renderError.value = ''
    loading.value = false
    return
  }

  const seq = ++renderSeq
  loading.value = true
  if (!isSilent) {
    renderError.value = ''
  }

  try {
    const id = generateId()
    const result = await renderMermaidSvg(id, props.code, {
      curve: curveMode.value,
      theme: currentTheme,
    })
    if (isUnmounted || seq !== renderSeq) return
    svgContent.value = result.svg
    renderError.value = ''
    if (mermaidSvgCache.size >= MERMAID_SVG_CACHE_LIMIT) {
      const firstKey = mermaidSvgCache.keys().next().value as string
      mermaidSvgCache.delete(firstKey)
    }
    mermaidSvgCache.set(key, result.svg)
  } catch (err: unknown) {
    if (isUnmounted || seq !== renderSeq) return
    if (!isSilent && !props.isStreaming) {
      const errorMsg = err instanceof Error ? err.message : String(err)
      renderError.value = errorMsg
    }
  } finally {
    if (!isUnmounted && seq === renderSeq) loading.value = false
  }
}

function toggleCurveMode() {
  curveMode.value = curveMode.value === 'linear' ? 'basis' : 'linear'
  renderDiagram(false)
}

function handleRetry() {
  renderDiagram()
}

function toggleViewMode() {
  viewMode.value = viewMode.value === 'chart' ? 'code' : 'chart'
}

async function handleCopyCode() {
  const ok = await copyTextToClipboard(props.code)
  if (ok) {
    copiedCode.value = true
    ElMessage.success('Mermaid 源码已复制')
    if (copyTimer) clearTimeout(copyTimer)
    copyTimer = window.setTimeout(() => {
      copiedCode.value = false
    }, 2000)
  } else {
    ElMessage.error('复制失败，请手动复制')
  }
}

async function handleExport(type: string) {
  if (!svgContent.value) {
    ElMessage.warning('暂无可导出的图表内容')
    return
  }

  const baseName = `minefolio-${diagramInfo.value.type}-${Date.now()}`

  if (type === 'svg') {
    downloadSvg(svgContent.value, `${baseName}.svg`)
    ElMessage.success('已导出 SVG 矢量图')
  } else if (type === 'png') {
    try {
      ElMessage.info('正在生成高清 PNG...')
      await downloadPng(svgContent.value, `${baseName}.png`, 2, themeStore.resolvedTheme)
      ElMessage.success('已导出 PNG 图片')
    } catch {
      ElMessage.error('导出 PNG 失败')
    }
  } else if (type === 'copy-svg') {
    try {
      await navigator.clipboard.writeText(svgContent.value)
      ElMessage.success('SVG 代码已复制到剪贴板')
    } catch {
      ElMessage.error('复制失败')
    }
  }
}

const isModalOpen = ref(false)

function openModal() {
  if (!svgContent.value) return
  isModalOpen.value = true
}

function closeModal() {
  isModalOpen.value = false
}

let streamDebounceTimer: number | null = null
let renderSeq = 0

function cacheKeyForRender(code: string, curve: string, theme: string): string {
  return `${theme}::${curve}::${code}`
}

watch(
  () => [props.code, props.isStreaming, themeStore.resolvedTheme] as const,
  ([, isStreaming, currentTheme]) => {
    if (isStreaming) {
      if (streamDebounceTimer) clearTimeout(streamDebounceTimer)
      streamDebounceTimer = window.setTimeout(() => {
        renderDiagram(true)
      }, 500)
    } else {
      if (streamDebounceTimer) clearTimeout(streamDebounceTimer)
      const key = cacheKeyForRender(props.code, curveMode.value, currentTheme)
      if (mermaidSvgCache.has(key)) {
        svgContent.value = mermaidSvgCache.get(key)!
        renderError.value = ''
        return
      }
      renderDiagram(false)
    }
  },
  { immediate: true },
)

onUnmounted(() => {
  isUnmounted = true
  renderSeq++
  if (copyTimer) {
    clearTimeout(copyTimer)
    copyTimer = null
  }
  if (streamDebounceTimer) {
    clearTimeout(streamDebounceTimer)
    streamDebounceTimer = null
  }
})
</script>

<style scoped>
.mermaid-block-wrapper {
  margin: 14px 0;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-lg, 12px);
  overflow: hidden;
  box-shadow: var(--mf-shadow-md);
  backdrop-filter: blur(12px);
  transition:
    border-color 0.2s,
    box-shadow 0.2s;
}

.mermaid-block-wrapper:hover {
  border-color: var(--mf-border-hover);
  box-shadow: var(--mf-shadow-glow);
}

.mermaid-block-wrapper.has-error {
  border-color: rgba(239, 68, 68, 0.4);
}

/* Header */
.mermaid-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 14px;
  background: var(--mf-surface-card);
  border-bottom: 1px solid var(--mf-border);
}

.header-left {
  display: flex;
  align-items: center;
  gap: 8px;
}

.type-badge {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  padding: 2px 8px;
  border-radius: 6px;
  background: var(--mf-primary-light);
  border: 1px solid var(--mf-primary-border);
  color: var(--mf-primary);
  font-size: 11px;
  font-weight: 600;
  letter-spacing: 0.2px;
}

.type-icon {
  font-size: 13px;
}

.streaming-pill {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  font-size: 11px;
  color: var(--mf-text-muted);
}

.streaming-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background: var(--mf-primary);
  animation: mf-pulse 1.2s infinite;
}

@keyframes mf-pulse {
  0%,
  100% {
    opacity: 1;
    transform: scale(1);
  }
  50% {
    opacity: 0.3;
    transform: scale(0.8);
  }
}

.header-actions {
  display: flex;
  align-items: center;
  gap: 6px;
}

.tool-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: 6px;
  padding: 3px 8px;
  color: var(--mf-text-muted);
  font-size: 11px;
  cursor: pointer;
  transition: all 0.15s;
}

.tool-btn:hover {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary-border);
  color: var(--mf-primary);
}

.tool-btn.active {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}

.expand-btn {
  padding: 3px 6px;
}

.text-success {
  color: var(--mf-success, #10b981) !important;
}

/* Body */
.mermaid-body {
  position: relative;
  min-height: 80px;
}

.mermaid-loading {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  padding: 36px 16px;
  color: var(--mf-text-muted);
  gap: 10px;
  font-size: 12px;
}

.loading-spinner {
  width: 24px;
  height: 24px;
  border: 2px solid var(--mf-primary-border);
  border-top-color: var(--mf-primary);
  border-radius: 50%;
  animation: mf-spin 0.8s linear infinite;
}

@keyframes mf-spin {
  to {
    transform: rotate(360deg);
  }
}

/* Chart View */
.mermaid-chart-view {
  position: relative;
  display: flex;
  justify-content: center;
  align-items: center;
  padding: 28px 24px;
  overflow-x: auto;
  cursor: zoom-in;
  background-color: var(--mf-surface);
  background-image: radial-gradient(circle at 1px 1px, var(--mf-border) 1.2px, transparent 0);
  background-size: 18px 18px;
  border-radius: calc(var(--mf-radius-lg, 12px) - 2px);
}

.svg-container :deep(svg) {
  max-width: 100%;
  height: auto;
  display: block;
  margin: 0 auto;
}

.svg-container :deep(foreignObject) {
  overflow: visible;
}

.svg-container :deep(foreignObject div),
.svg-container :deep(foreignObject span),
.svg-container :deep(.nodeLabel),
.svg-container :deep(.label) {
  font-family:
    'Inter',
    -apple-system,
    BlinkMacSystemFont,
    'Segoe UI',
    Roboto,
    'PingFang SC',
    'Hiragino Sans GB',
    'Microsoft YaHei',
    sans-serif;
}

[data-theme='light'] .mermaid-chart-view,
html.light .mermaid-chart-view {
  position: relative;
  display: flex;
  justify-content: center;
  align-items: center;
  padding: 28px 24px;
  overflow-x: auto;
  cursor: zoom-in;
  background-color: var(--mf-surface);
  background-image: radial-gradient(circle at 1px 1px, var(--mf-border) 1.2px, transparent 0);
  background-size: 18px 18px;
  border-radius: calc(var(--mf-radius-lg, 12px) - 2px);
}

.chart-hover-hint {
  position: absolute;
  bottom: 8px;
  right: 10px;
  display: inline-flex;
  align-items: center;
  gap: 4px;
  font-size: 10px;
  color: var(--mf-text-muted);
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border-subtle);
  padding: 2px 6px;
  border-radius: 4px;
  opacity: 0;
  pointer-events: none;
  transition: opacity 0.2s;
}

.mermaid-chart-view:hover .chart-hover-hint {
  opacity: 0.9;
}

/* Code View */
.mermaid-code-view {
  padding: 12px 16px;
  background: var(--mf-surface-card);
  overflow-x: auto;
}

.mermaid-code-view pre {
  margin: 0;
  padding: 0;
  background: transparent;
  border: none;
}

.mermaid-code-view code {
  font-family: var(--mf-font-mono, monospace);
  font-size: 12px;
  color: var(--mf-text-main);
  line-height: 1.6;
}

/* Error View */
.mermaid-error {
  padding: 14px 16px;
  background: rgba(239, 68, 68, 0.06);
}

.error-header {
  display: flex;
  align-items: flex-start;
  gap: 10px;
}

.error-icon {
  font-size: 18px;
  color: var(--mf-danger, #ef4444);
  flex-shrink: 0;
  margin-top: 2px;
}

.error-info {
  flex: 1;
  min-width: 0;
}

.error-title {
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-danger);
  margin-bottom: 2px;
}

.error-msg {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-family: var(--mf-font-mono, monospace);
  word-break: break-all;
}

.error-code-preview {
  margin-top: 10px;
  border-top: 1px dashed rgba(239, 68, 68, 0.2);
  padding-top: 8px;
}

.code-preview-bar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  font-size: 11px;
  color: var(--mf-text-muted);
  margin-bottom: 4px;
}

.mini-copy-btn {
  background: transparent;
  border: none;
  color: var(--mf-primary);
  font-size: 11px;
  cursor: pointer;
  text-decoration: underline;
}

.error-code-preview pre {
  margin: 0;
  padding: 8px 10px;
  background: var(--mf-surface-muted);
  border-radius: 6px;
  font-size: 11px;
  color: var(--mf-text-muted);
  max-height: 140px;
  overflow-y: auto;
}
</style>
