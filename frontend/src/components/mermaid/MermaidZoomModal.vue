<template>
  <teleport to="body">
    <transition name="mf-modal-fade">
      <div
        v-if="open"
        ref="modalOverlayRef"
        class="mermaid-modal-overlay"
        tabindex="-1"
        @click.self="emit('close')"
        @keydown.esc="emit('close')"
      >
        <div class="mermaid-modal-content">
          <div class="modal-header">
            <div class="modal-title">
              <Icon :icon="diagramIcon" class="modal-type-icon" />
              <span>{{ diagramLabel }} - 全屏预览</span>
            </div>
            <div class="modal-header-actions">
              <button class="modal-tool-btn" title="导出 PNG" @click="emit('export', 'png')">
                <Icon icon="ph:image" />
                <span>导出 PNG</span>
              </button>
              <button class="modal-tool-btn" title="导出 SVG" @click="emit('export', 'svg')">
                <Icon icon="ph:file-svg" />
                <span>导出 SVG</span>
              </button>
              <button class="modal-close-btn" title="关闭 (ESC)" @click="emit('close')">
                <Icon icon="ph:x-bold" />
              </button>
            </div>
          </div>

          <div
            ref="canvasRef"
            class="modal-canvas"
            :class="{ 'is-dragging': isDragging }"
            @wheel.prevent="handleWheel"
            @mousedown="startPan"
            @mousemove="onPan"
            @mouseup="endPan"
            @mouseleave="endPan"
          >
            <!-- eslint-disable vue/no-v-html -- sanitized via sanitizeMermaidSvg + securityLevel strict -->
            <div
              class="modal-svg-wrapper"
              :style="{
                transform: `translate(${panX}px, ${panY}px) scale(${zoomScale})`,
                transformOrigin: 'center center',
              }"
              v-html="svgContent"
            ></div>
            <!-- eslint-enable vue/no-v-html -->
          </div>

          <div class="modal-controls-pill">
            <button class="pill-btn" title="缩小 (滚轮向下)" @click="zoomOut">
              <Icon icon="ph:minus-bold" />
            </button>
            <span class="pill-zoom-text">{{ Math.round(zoomScale * 100) }}%</span>
            <button class="pill-btn" title="放大 (滚轮向上)" @click="zoomIn">
              <Icon icon="ph:plus-bold" />
            </button>
            <div class="pill-divider"></div>
            <button class="pill-btn text-btn" title="自适应窗口" @click="fitView">
              <Icon icon="ph:frame-corners" />
              <span>自适应</span>
            </button>
            <button class="pill-btn text-btn" title="重置比例 (1:1)" @click="resetTransform">
              <Icon icon="ph:arrow-counter-clockwise" />
              <span>重置</span>
            </button>
            <div class="pill-divider"></div>
            <div class="pill-hint">
              <Icon icon="ph:hand-grabbing" />
              <span>按住拖拽 · 滚轮缩放</span>
            </div>
          </div>
        </div>
      </div>
    </transition>
  </teleport>
</template>

<script setup lang="ts">
import { nextTick, ref, watch } from 'vue'
import { Icon } from '@iconify/vue'

const props = defineProps<{
  open: boolean
  svgContent: string
  diagramIcon: string
  diagramLabel: string
}>()

const emit = defineEmits<{
  close: []
  export: [type: string]
}>()

const modalOverlayRef = ref<HTMLElement | null>(null)
const canvasRef = ref<HTMLElement | null>(null)
const zoomScale = ref(1)
const panX = ref(0)
const panY = ref(0)
const isDragging = ref(false)
let startX = 0
let startY = 0

function resetTransform() {
  zoomScale.value = 1
  panX.value = 0
  panY.value = 0
}

function fitView() {
  zoomScale.value = 1.15
  panX.value = 0
  panY.value = 0
}

function zoomIn() {
  zoomScale.value = Math.min(5, Number((zoomScale.value * 1.25).toFixed(2)))
}

function zoomOut() {
  zoomScale.value = Math.max(0.2, Number((zoomScale.value / 1.25).toFixed(2)))
}

function handleWheel(e: WheelEvent) {
  const delta = e.deltaY < 0 ? 1.15 : 0.85
  const newScale = Math.min(5, Math.max(0.2, zoomScale.value * delta))
  zoomScale.value = Number(newScale.toFixed(2))
}

function startPan(e: MouseEvent) {
  if (e.button !== 0) return
  isDragging.value = true
  startX = e.clientX - panX.value
  startY = e.clientY - panY.value
}

function onPan(e: MouseEvent) {
  if (!isDragging.value) return
  panX.value = e.clientX - startX
  panY.value = e.clientY - startY
}

function endPan() {
  isDragging.value = false
}

watch(
  () => props.open,
  (opened) => {
    if (!opened) return
    resetTransform()
    nextTick(() => {
      modalOverlayRef.value?.focus()
    })
  },
)
</script>

<style scoped>
.mermaid-modal-overlay {
  position: fixed;
  top: 0;
  left: 0;
  right: 0;
  bottom: 0;
  z-index: var(--mf-z-fullscreen, 3500);
  background: rgba(4, 8, 18, 0.85);
  backdrop-filter: blur(16px);
  display: flex;
  flex-direction: column;
  outline: none;
}

.mermaid-modal-content {
  display: flex;
  flex-direction: column;
  width: 100%;
  height: 100%;
  position: relative;
  overflow: hidden;
}

.modal-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 14px 24px;
  background: var(--mf-surface-muted);
  border-bottom: 1px solid var(--mf-border);
  z-index: 10;
}

.modal-title {
  display: flex;
  align-items: center;
  gap: 10px;
  font-size: 15px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.modal-type-icon {
  font-size: 18px;
  color: var(--mf-primary);
}

.modal-header-actions {
  display: flex;
  align-items: center;
  gap: 10px;
}

.modal-tool-btn {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  padding: 6px 12px;
  color: var(--mf-text-main);
  font-size: 12px;
  cursor: pointer;
  transition: all 0.15s;
}

.modal-tool-btn:hover {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}

.modal-close-btn {
  background: transparent;
  border: 1px solid transparent;
  border-radius: 8px;
  padding: 6px;
  color: var(--mf-text-muted);
  font-size: 18px;
  display: flex;
  align-items: center;
  justify-content: center;
  cursor: pointer;
  transition: all 0.15s;
}

.modal-close-btn:hover {
  background: rgba(239, 68, 68, 0.15);
  border-color: var(--mf-danger);
  color: var(--mf-danger);
}

.modal-canvas {
  flex: 1;
  width: 100%;
  height: 100%;
  display: flex;
  align-items: center;
  justify-content: center;
  position: relative;
  overflow: hidden;
  cursor: grab;
  user-select: none;
  background-color: var(--mf-background);
  background-image: radial-gradient(var(--mf-primary-light) 1.2px, transparent 1.2px);
  background-size: 20px 20px;
}

.modal-canvas.is-dragging {
  cursor: grabbing;
}

.modal-svg-wrapper {
  display: flex;
  align-items: center;
  justify-content: center;
  transition: transform 0.05s linear;
  max-width: 90%;
  max-height: 90%;
}

.modal-svg-wrapper :deep(svg) {
  max-width: 100%;
  max-height: 100%;
  display: block;
}

.modal-svg-wrapper :deep(foreignObject) {
  overflow: visible;
}

.modal-svg-wrapper :deep(foreignObject div),
.modal-svg-wrapper :deep(foreignObject span),
.modal-svg-wrapper :deep(.nodeLabel),
.modal-svg-wrapper :deep(.label) {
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
  color: var(--mf-text-main);
}

.modal-controls-pill {
  position: absolute;
  bottom: 28px;
  left: 50%;
  transform: translateX(-50%);
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 16px;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border-hover);
  border-radius: 30px;
  box-shadow: var(--mf-shadow-lg), var(--mf-shadow-glow);
  backdrop-filter: blur(20px);
  z-index: 10;
}

.pill-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  background: var(--mf-surface-hover);
  border: 1px solid var(--mf-border);
  border-radius: 16px;
  padding: 5px 10px;
  color: var(--mf-text-main);
  font-size: 13px;
  cursor: pointer;
  transition: all 0.15s;
}

.pill-btn:hover {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}

.pill-btn.text-btn {
  font-size: 11px;
  padding: 5px 12px;
}

.pill-zoom-text {
  font-size: 12px;
  font-weight: 600;
  color: var(--mf-primary);
  min-width: 44px;
  text-align: center;
  font-family: var(--mf-font-mono, monospace);
}

.pill-divider {
  width: 1px;
  height: 16px;
  background: var(--mf-border);
  margin: 0 4px;
}

.pill-hint {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  font-size: 11px;
  color: var(--mf-text-muted);
  padding: 0 4px;
}

.mf-modal-fade-enter-active,
.mf-modal-fade-leave-active {
  transition: opacity 0.25s ease;
}

.mf-modal-fade-enter-from,
.mf-modal-fade-leave-to {
  opacity: 0;
}
</style>
