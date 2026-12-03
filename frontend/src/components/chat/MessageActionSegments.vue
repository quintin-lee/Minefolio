<template>
  <!-- 本轮参考的长期财务记忆溯源胶囊 -->
  <div v-if="memoryRefs && memoryRefs.length > 0" class="memory-refs-wrap">
    <button type="button" class="memory-refs-trigger" @click="refsExpanded = !refsExpanded">
      <Icon icon="ph:brain" class="memory-pill-icon" />
      <span>本轮参考了 {{ memoryRefs.length }} 条长期记忆</span>
      <Icon :icon="refsExpanded ? 'ph:caret-up-bold' : 'ph:caret-down-bold'" class="toggle-caret" />
    </button>
    <div v-if="refsExpanded" class="memory-refs-list">
      <div v-for="refItem in memoryRefs" :key="refItem.id" class="memory-ref-row">
        <span class="ref-kind-tag">{{ memoryKindLabel(refItem.kind) }}</span>
        <span class="ref-title">{{ refItem.title || refItem.memory_key }}</span>
        <span class="ref-mode-tag">{{ matchModeLabel(refItem.match_mode, refItem.pinned) }}</span>
      </div>
    </div>
  </div>

  <!-- Tool Calls Collapsible Card -->
  <div v-if="toolCalls && toolCalls.length" class="tool-card">
    <div class="tool-card-header" @click="toggleTools">
      <div class="tool-card-left">
        <Icon
          :icon="isToolsStreaming ? 'ph:spinner-gap' : 'ph:wrench-bold'"
          class="tool-card-icon"
          :class="{ 'spinning-sparkle': isToolsStreaming }"
        />
        <span class="tool-card-status">
          {{ isToolsStreaming ? '正在调用工具...' : `已调用 ${toolCalls.length} 个工具` }}
        </span>
        <div class="tool-steps-preview">
          <span
            v-for="(tc, i) in toolCalls"
            :key="i"
            class="tool-step-pill"
            :class="{
              'pill-pending': tc.args && !tc.result,
              'pill-done': !!tc.result,
            }"
          >
            <Icon :icon="getToolIcon(tc.name)" class="pill-icon" />
            <span class="pill-text">{{ getToolLabel(tc.name) }}</span>
          </span>
        </div>
      </div>
      <Icon
        :icon="isToolsExpanded ? 'ph:caret-down-bold' : 'ph:caret-right-bold'"
        class="tool-card-caret"
      />
    </div>
    <div v-if="isToolsExpanded" class="tool-card-body">
      <div
        v-for="(tc, i) in toolCalls"
        :key="i"
        class="tool-timeline-step tool-call-item"
        :class="{ 'step-expanded': isStepExpanded(i) }"
      >
        <div class="tool-step-header tool-call-item-header" @click="toggleStep(i)">
          <div class="step-badge">
            <span class="step-num">{{ i + 1 }}</span>
            <Icon :icon="getToolIcon(tc.name)" class="tool-item-icon" />
          </div>
          <div class="step-title-area">
            <span class="tool-step-label">{{ getToolSemanticSummary(tc.name, tc.args) }}</span>
            <span class="tool-call-name">{{ tc.name }}</span>
          </div>
          <div class="step-status-area">
            <span v-if="tc.args && !tc.result" class="tool-item-pending">
              <Icon icon="ph:spinner-gap" class="spinning-sparkle" />
              执行中...
            </span>
            <span v-else-if="tc.result" class="tool-item-done" :title="getResultSummary(tc.result)">
              <Icon icon="ph:check-circle-bold" />
              <span>{{ getResultSummary(tc.result) }}</span>
            </span>
            <button
              type="button"
              class="tool-step-toggle"
              :title="isStepExpanded(i) ? '收起详情' : '展开参数与结果 (极客模式)'"
              :aria-expanded="isStepExpanded(i)"
              @click.stop="toggleStep(i)"
            >
              <span class="toggle-text">{{ isStepExpanded(i) ? '收起' : '详情' }}</span>
              <Icon
                :icon="isStepExpanded(i) ? 'ph:caret-up-bold' : 'ph:caret-down-bold'"
                class="toggle-caret"
              />
            </button>
          </div>
        </div>
        <div v-if="isStepExpanded(i)" class="tool-step-details">
          <div v-if="tc.args" class="tool-detail-section">
            <div class="tool-detail-label">
              <span>调用参数 (Arguments)</span>
            </div>
            <pre class="tool-call-args">{{ tc.args }}</pre>
          </div>
          <div v-if="tc.result" class="tool-detail-section">
            <div class="tool-detail-label">
              <span>执行结果 (Result)</span>
            </div>
            <pre class="tool-call-result">{{ tc.result }}</pre>
          </div>
        </div>
      </div>
    </div>
  </div>

  <!-- 长期财务记忆保存反馈胶囊 -->
  <div v-if="savedMemoryItems.length > 0" class="memory-saved-list">
    <div
      v-for="mem in savedMemoryItems"
      :key="mem.id"
      class="memory-saved-pill"
      :class="{ 'is-undone': undoneMemoryIds.has(mem.id) }"
    >
      <Icon icon="ph:brain-bold" class="memory-pill-icon" />
      <span class="memory-pill-text">
        {{
          undoneMemoryIds.has(mem.id)
            ? `已撤销记忆：${mem.summary}`
            : mem.action === 'updated'
              ? `已更新记忆：${mem.summary}`
              : `已记住：${mem.summary}`
        }}
      </span>
      <el-button
        v-if="!undoneMemoryIds.has(mem.id)"
        link
        type="primary"
        size="small"
        :loading="undoingMemoryId === mem.id"
        @click="handleUndoMemory(mem)"
      >
        撤销
      </el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue'
import { Icon } from '@iconify/vue'
import { ElMessage } from 'element-plus'
import { aiMemoryApi, type AiMemoryKind } from '@/api/ai-memory'
import type { AiMemoryRefItem } from '@/api/ai'
import { emitDataUpdated } from '@/utils/data-events'
import {
  getToolLabel,
  getToolIcon,
  getToolSemanticSummary,
  getResultSummary,
} from '@/utils/chat-tool-meta'

const props = defineProps<{
  messageId?: number
  isStreaming?: boolean
  toolCalls?: { id: string; name: string; args?: string; result?: string }[]
  memoryRefs?: AiMemoryRefItem[]
}>()

interface SavedMemoryPrevious {
  kind: AiMemoryKind
  title: string
  content: string
  pinned: boolean
  enabled: boolean
  expires_at?: string
}

interface SavedMemoryFeedback {
  id: number
  summary: string
  action: 'created' | 'updated'
  previous?: SavedMemoryPrevious
}

const refsExpanded = ref(false)
const undoneMemoryIds = ref<Set<number>>(new Set())
const undoingMemoryId = ref<number | null>(null)

function memoryKindLabel(kind: string): string {
  switch (kind) {
    case 'profile':
      return '画像'
    case 'preference':
      return '偏好'
    case 'rule':
      return '规则'
    default:
      return '事实'
  }
}

function matchModeLabel(mode: string, pinned: boolean): string {
  if (pinned || mode === 'pinned') return '置顶'
  if (mode === 'hybrid') return '语义混合'
  if (mode === 'vector') return '语义'
  if (mode === 'lexical') return '关键词'
  return '默认'
}

const savedMemoryItems = computed<SavedMemoryFeedback[]>(() => {
  if (!props.toolCalls || props.toolCalls.length === 0) return []
  const items: SavedMemoryFeedback[] = []
  const seenIds = new Set<number>()
  for (const tc of props.toolCalls) {
    if (tc.name !== 'save_user_memory' || !tc.result) continue
    try {
      const parsed = typeof tc.result === 'string' ? JSON.parse(tc.result) : tc.result
      if (parsed && parsed.memory_saved === true && Number(parsed.id) > 0) {
        const id = Number(parsed.id)
        if (seenIds.has(id)) continue
        seenIds.add(id)
        const rawSummary = String(
          parsed.title || parsed.content || parsed.memory_key || `记忆 #${id}`,
        ).trim()
        const summary = rawSummary.length > 48 ? `${rawSummary.slice(0, 48)}…` : rawSummary
        const action = parsed.action === 'updated' ? 'updated' : 'created'
        const previous =
          action === 'updated' && parsed.previous && typeof parsed.previous === 'object'
            ? (parsed.previous as SavedMemoryPrevious)
            : undefined
        items.push({ id, summary, action, previous })
      }
    } catch {
      // ignore non-JSON tool result
    }
  }
  return items
})

async function handleUndoMemory(mem: SavedMemoryFeedback) {
  const id = mem.id
  if (undoingMemoryId.value === id || undoneMemoryIds.value.has(id)) return
  undoingMemoryId.value = id
  try {
    if (mem.action === 'updated' && mem.previous) {
      await aiMemoryApi.updateMemory(id, {
        kind: mem.previous.kind,
        title: mem.previous.title ?? '',
        content: mem.previous.content,
        pinned: Boolean(mem.previous.pinned),
        enabled: mem.previous.enabled !== false,
        expires_at: mem.previous.expires_at ? mem.previous.expires_at : null,
      })
      ElMessage.success('已恢复原记忆')
    } else {
      await aiMemoryApi.deleteMemory(id)
      ElMessage.success('已撤销该条长期记忆')
    }
    const next = new Set(undoneMemoryIds.value)
    next.add(id)
    undoneMemoryIds.value = next
    emitDataUpdated(['ai_memory'], 'system')
  } catch (err: unknown) {
    const msg = err instanceof Error ? err.message : '撤销记忆失败'
    ElMessage.error(msg)
  } finally {
    undoingMemoryId.value = null
  }
}

const toolsManualExpanded = ref<boolean | null>(null)
const expandedStepIndices = ref(new Set<number>())

function isStepExpanded(idx: number): boolean {
  return expandedStepIndices.value.has(idx)
}

function toggleStep(idx: number) {
  const next = new Set(expandedStepIndices.value)
  if (next.has(idx)) {
    next.delete(idx)
  } else {
    next.add(idx)
  }
  expandedStepIndices.value = next
}

const isToolsStreaming = computed(() => {
  return !!props.isStreaming && !!props.toolCalls?.some((tc) => !tc.result)
})

const isToolsExpanded = computed({
  get() {
    if (toolsManualExpanded.value !== null) {
      return toolsManualExpanded.value
    }
    return isToolsStreaming.value
  },
  set(val: boolean) {
    toolsManualExpanded.value = val
  },
})

function toggleTools() {
  isToolsExpanded.value = !isToolsExpanded.value
}

watch(
  () => props.messageId,
  () => {
    refsExpanded.value = false
    toolsManualExpanded.value = null
    expandedStepIndices.value = new Set()
  },
)
</script>

<style scoped>
/* 工具调用折叠卡片 */
.tool-card {
  margin: 4px 0 12px 0;
  background: var(--mf-surface-muted, rgba(248, 250, 252, 0.6));
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  border-left: 3px solid var(--mf-success, #16a34a);
  border-radius: var(--mf-radius-md, 8px);
  overflow: hidden;
}

.tool-card-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 12px;
  cursor: pointer;
  user-select: none;
  transition: background 0.15s ease;
}

.tool-card-header:hover {
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.03));
}

.tool-card-left {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12.5px;
  font-weight: 500;
  color: var(--mf-text-secondary);
  flex-wrap: wrap;
  flex: 1;
}

.tool-card-icon {
  font-size: 15px;
  color: var(--mf-success, #16a34a);
  flex-shrink: 0;
}

.spinning-sparkle {
  animation: sparkle-rotate 2s linear infinite;
}

@keyframes sparkle-rotate {
  0% {
    transform: rotate(0deg) scale(0.9);
  }
  50% {
    transform: rotate(180deg) scale(1.1);
  }
  100% {
    transform: rotate(360deg) scale(0.9);
  }
}

.tool-card-status {
  color: var(--mf-text-main);
  font-weight: 500;
  flex-shrink: 0;
}

.tool-steps-preview {
  display: flex;
  align-items: center;
  gap: 5px;
  margin-left: 4px;
  flex-wrap: wrap;
}

.tool-step-pill {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 1px 7px;
  font-size: 11px;
  border-radius: 9999px;
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.04));
  color: var(--mf-text-secondary);
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  line-height: 1.4;
}

.tool-step-pill.pill-pending {
  color: var(--mf-primary);
  background: rgba(59, 130, 246, 0.08);
  border-color: rgba(59, 130, 246, 0.25);
}

.tool-step-pill.pill-done {
  color: var(--mf-success, #16a34a);
  background: rgba(22, 163, 74, 0.08);
  border-color: rgba(22, 163, 74, 0.2);
}

.pill-icon {
  font-size: 11px;
}

.tool-card-caret {
  font-size: 14px;
  color: var(--mf-text-secondary);
  flex-shrink: 0;
  margin-left: 8px;
}

.tool-card-body {
  padding: 10px 14px 12px;
  border-top: 1px dashed var(--mf-border-subtle, #e2e8f0);
  display: flex;
  flex-direction: column;
  gap: 8px;
  max-height: 400px;
  overflow-y: auto;
  scrollbar-width: thin;
  background: var(--mf-surface, #ffffff);
}

.tool-timeline-step {
  position: relative;
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  border-radius: 6px;
  background: var(--mf-surface-muted, rgba(248, 250, 252, 0.5));
  transition: all 0.15s ease;
  overflow: hidden;
}

.tool-timeline-step:hover {
  border-color: var(--mf-border, #cbd5e1);
}

.tool-timeline-step.step-expanded {
  background: var(--mf-surface, #ffffff);
  border-color: var(--mf-border, #cbd5e1);
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.03);
}

.tool-step-header {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 10px;
  cursor: pointer;
  user-select: none;
}

.tool-step-header:hover {
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.02));
}

.step-badge {
  display: flex;
  align-items: center;
  gap: 5px;
  flex-shrink: 0;
}

.step-num {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 17px;
  height: 17px;
  border-radius: 50%;
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.06));
  font-size: 10px;
  font-weight: 600;
  color: var(--mf-text-secondary);
}

.tool-item-icon {
  font-size: 13px;
  color: var(--mf-success, #16a34a);
}

.step-title-area {
  display: flex;
  align-items: baseline;
  gap: 6px;
  flex: 1;
  min-width: 0;
}

.tool-step-label {
  font-size: 12.5px;
  font-weight: 500;
  color: var(--mf-text-main);
  white-space: nowrap;
}

.tool-call-name {
  font-family: var(--font-mono, monospace);
  font-size: 11px;
  color: var(--mf-text-muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.step-status-area {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-left: auto;
  flex-shrink: 0;
}

.tool-item-pending {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  font-size: 11.5px;
  color: var(--mf-primary);
}

.tool-item-done {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  font-size: 11.5px;
  color: var(--mf-success, #16a34a);
}

.tool-step-toggle {
  display: inline-flex;
  align-items: center;
  gap: 2px;
  padding: 2px 6px;
  font-size: 11px;
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  border-radius: 4px;
  background: var(--mf-surface, #ffffff);
  color: var(--mf-text-secondary);
  cursor: pointer;
  transition: all 0.15s ease;
}

.tool-step-toggle:hover {
  color: var(--mf-primary);
  border-color: var(--mf-primary);
  background: rgba(59, 130, 246, 0.05);
}

.toggle-caret {
  font-size: 11px;
}

.tool-step-details {
  padding: 6px 10px 10px;
  border-top: 1px dashed var(--mf-border-subtle, #e2e8f0);
  background: var(--mf-surface-muted, rgba(248, 250, 252, 0.4));
}

.tool-detail-section {
  margin-top: 6px;
}

.tool-detail-section:first-child {
  margin-top: 2px;
}

.tool-detail-label {
  font-size: 11px;
  font-weight: 500;
  color: var(--mf-text-muted);
  margin-bottom: 2px;
}

.tool-call-args,
.tool-call-result {
  margin: 4px 0 0;
  padding: 8px;
  font-size: 11.5px;
  line-height: 1.5;
  font-family: var(--font-mono, monospace);
  white-space: pre-wrap;
  word-break: break-word;
  color: var(--mf-text-secondary);
  background: rgba(0, 0, 0, 0.03);
  border-radius: 4px;
  max-height: 160px;
  overflow-y: auto;
}

.tool-call-result {
  color: var(--mf-text-main);
}

.memory-saved-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  margin-bottom: 10px;
}

.memory-saved-pill {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 5px 10px;
  border-radius: 999px;
  background: var(--el-color-primary-light-9);
  border: 1px solid var(--el-color-primary-light-7);
  color: var(--el-color-primary);
  font-size: 12px;
  width: fit-content;
  max-width: 100%;
}

.memory-saved-pill.is-undone {
  background: var(--mf-surface-muted);
  border-color: var(--mf-border);
  color: var(--mf-text-secondary);
}

.memory-pill-icon {
  font-size: 14px;
  flex-shrink: 0;
}

.memory-pill-text {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.memory-refs-wrap {
  margin-bottom: 8px;
}

.memory-refs-trigger {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 4px 10px;
  border-radius: 999px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-muted, rgba(148, 163, 184, 0.08));
  color: var(--mf-text-secondary);
  font-size: 12px;
  cursor: pointer;
}

.memory-refs-trigger:hover {
  border-color: var(--el-color-primary-light-5);
  color: var(--el-color-primary);
}

.memory-refs-list {
  margin-top: 6px;
  padding: 8px 10px;
  border-radius: 8px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card, var(--el-bg-color));
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.memory-ref-row {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12px;
}

.ref-kind-tag {
  padding: 1px 6px;
  border-radius: 4px;
  background: var(--el-color-info-light-9);
  color: var(--el-color-info);
  font-size: 11px;
  flex-shrink: 0;
}

.ref-title {
  color: var(--mf-text-main);
  flex: 1;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.ref-mode-tag {
  font-size: 11px;
  color: var(--mf-text-muted);
  flex-shrink: 0;
}
</style>
