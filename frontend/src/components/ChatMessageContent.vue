<template>
  <div
    class="chat-message-content"
    :class="{ 'is-compact': compact }"
    @mouseover="handleMouseOver"
    @mouseout="handleMouseOut"
    @click="handleClick"
    @keydown.enter="handleKeydown"
  >
    <!-- Inline Workflow Config Card (if staged) -->
    <template v-if="workflowConfig">
      <div
        v-if="isExtracted('wf-config')"
        class="panel-ref-pill"
        @click="$emit('open-panel-item', `msg-${messageId}-wf-config`)"
      >
        <div class="ref-pill-left">
          <Icon icon="ph:sliders-horizontal-bold" class="ref-pill-icon" />
          <span class="ref-pill-label">工作流参数配置</span>
        </div>
        <div class="ref-pill-right">
          <span class="ref-pill-hint">查看分析详情</span>
          <Icon icon="ph:arrow-right-bold" class="ref-pill-arrow" />
        </div>
      </div>
      <WorkflowConfigCard v-else :message-id="messageId" :config="workflowConfig" />
    </template>

    <!-- Workflow Pipeline Progress Card (if present) -->
    <template v-else-if="workflowData">
      <div
        v-if="isExtracted('wf-progress')"
        class="panel-ref-pill"
        @click="$emit('open-panel-item', `msg-${messageId}-wf-progress`)"
      >
        <div class="ref-pill-left">
          <Icon icon="ph:git-fork-bold" class="ref-pill-icon" />
          <span class="ref-pill-label">工作流执行进度</span>
        </div>
        <div class="ref-pill-right">
          <span class="ref-pill-hint">查看分析详情</span>
          <Icon icon="ph:arrow-right-bold" class="ref-pill-arrow" />
        </div>
      </div>
      <WorkflowProgressCard v-else :workflow-data="workflowData" />
    </template>

    <!-- Thinking Mode Collapsible Card -->
    <MessageThinkingPanel
      :message-id="messageId"
      :content="content"
      :thinking-content="thinkingContent"
      :is-streaming="isStreaming"
    />

    <!-- Tool Calls & Memory Saved Feedback -->
    <MessageActionSegments
      :message-id="messageId"
      :is-streaming="isStreaming"
      :tool-calls="toolCalls"
      :memory-refs="memoryRefs"
    />

    <template v-for="seg in segments" :key="seg.id">
      <!-- 若该段已被抽到面板中且非流式状态，呈现紧凑胶囊入口 -->
      <div
        v-if="isExtracted(seg.id)"
        class="panel-ref-pill"
        @click="$emit('open-panel-item', getPanelItemId(seg.id))"
      >
        <div class="ref-pill-left">
          <Icon :icon="getSegmentIcon(seg)" class="ref-pill-icon" />
          <span class="ref-pill-label">{{ getSegmentLabel(seg) }}</span>
        </div>
        <div class="ref-pill-right">
          <span class="ref-pill-hint">查看分析详情</span>
          <Icon icon="ph:arrow-right-bold" class="ref-pill-arrow" />
        </div>
      </div>

      <template v-else>
        <!-- Markdown Segment -->
        <!-- eslint-disable vue/no-v-html -- rendered via renderSafeMarkdown (DOMPurify) -->
        <div v-if="seg.type === 'markdown'" class="markdown-part" v-html="seg.renderedHtml"></div>
        <!-- eslint-enable vue/no-v-html -->

        <!-- Streaming plain-text segment: append-only, no markdown re-parse per frame -->
        <div v-else-if="seg.type === 'streaming-text'" class="markdown-part streaming-text">
          <!-- eslint-disable-next-line vue/no-v-html -- renderInlineMarkdown HTML-escapes text before formatting -->
          <span v-html="renderInlineMarkdown(seg.content)"></span>
        </div>

        <!-- Action Card Block -->
        <ActionCard
          v-else-if="seg.type === 'action' && seg.actionData"
          :action-data="seg.actionData"
          @executed="onActionExecuted(seg, $event)"
        />

        <!-- Batch Action Card Block -->
        <BatchActionCard
          v-else-if="seg.type === 'batch-action' && seg.batchActionData"
          :draft_token="seg.batchActionData.draft_token"
          :draft_args_json="seg.batchActionData.draft_args_json"
          :actions="seg.batchActionData.actions"
          :status="seg.batchActionData.status"
          @executed="onBatchActionExecuted(seg)"
        />

        <!-- Mermaid Diagram Block -->
        <MermaidBlock
          v-else-if="seg.type === 'mermaid'"
          :code="seg.content"
          :is-streaming="isStreaming"
        />

        <!-- Streaming Mermaid Code Block (in progress before closing ```) -->
        <div v-else-if="seg.type === 'streaming-mermaid'" class="streaming-mermaid-placeholder">
          <div class="placeholder-header">
            <div class="header-left">
              <Icon icon="ph:projector-screen-chart" class="placeholder-icon" />
              <span>Mermaid 图表生成中...</span>
            </div>
            <span class="streaming-pulse-dot"></span>
          </div>
          <pre class="streaming-code"><code>{{ seg.content }}</code></pre>
        </div>

        <!-- Generic Code Block with Syntax Highlighting & Copy -->
        <CodeBlock v-else-if="seg.type === 'code'" :code="seg.content" :lang="seg.lang" />
      </template>
    </template>
    <span v-if="showTrailingCursor" class="typing-cursor-inline"></span>
  </div>
</template>

<script lang="ts">
import { sharedMdCache, linkedMdCache } from '@/utils/chat-md-cache'
</script>

<script setup lang="ts">
import { computed, ref, watch, defineAsyncComponent, onUnmounted } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { renderSafeMarkdown } from '@/utils/markdown'
import { resolveInternalLink } from '@/utils/copilot-links'
import {
  buildChatSegments,
  getSegmentIcon,
  getSegmentLabel,
  renderInlineMarkdown,
  type ChatSegment,
} from '@/utils/chat-segments'
import { useFinancialEntities } from '@/composables/useFinancialEntities'
import ActionCard from '@/components/ActionCard.vue'
import type { ProposedAction } from '@/components/ActionCard.vue'
import BatchActionCard from '@/components/BatchActionCard.vue'
import WorkflowProgressCard from '@/components/WorkflowProgressCard.vue'
import WorkflowConfigCard from '@/components/WorkflowConfigCard.vue'
import MessageThinkingPanel from '@/components/chat/MessageThinkingPanel.vue'
import MessageActionSegments from '@/components/chat/MessageActionSegments.vue'
import type { AiMemoryRefItem } from '@/api/ai'
import type { WorkflowRunState, WorkflowConfigState } from '@/types'

const MermaidBlock = defineAsyncComponent(() => import('@/components/MermaidBlock.vue'))
const CodeBlock = defineAsyncComponent(() => import('@/components/CodeBlock.vue'))

const { linkFinancialEntities, entitiesVersion } = useFinancialEntities()
const router = useRouter()

const props = defineProps<{
  messageId?: number
  content: string
  thinkingContent?: string
  isStreaming?: boolean
  toolCalls?: { id: string; name: string; args?: string; result?: string }[]
  memoryRefs?: AiMemoryRefItem[]
  workflowData?: WorkflowRunState
  workflowConfig?: WorkflowConfigState
  enableBuffer?: boolean
  extractedItemIds?: string[]
  compact?: boolean
}>()

const emit = defineEmits<{
  (e: 'open-panel-item', itemId: string): void
  (
    e: 'entity-hover',
    payload: {
      el: HTMLElement
      type: 'asset' | 'account'
      id: string
      name: string
      rect: DOMRect
    },
  ): void
  (e: 'entity-leave'): void
  (
    e: 'entity-click',
    payload: {
      el: HTMLElement
      type: 'asset' | 'account'
      id: string
      name: string
      rect: DOMRect
    },
  ): void
  (e: 'action-executed', payload: { draftToken: string }): void
}>()

function isExtracted(segId: string): boolean {
  if (
    props.compact ||
    props.isStreaming ||
    !props.extractedItemIds ||
    props.extractedItemIds.length === 0
  ) {
    return false
  }
  return (
    props.extractedItemIds.includes(segId) ||
    (props.messageId !== undefined &&
      props.extractedItemIds.includes(`msg-${props.messageId}-${segId}`))
  )
}

function getPanelItemId(segId: string): string {
  return props.messageId !== undefined ? `msg-${props.messageId}-${segId}` : segId
}

const debouncedContent = ref(props.content || '')
let debounceTimer: number | null = null
watch(
  () => props.content,
  (v) => {
    const val = v || ''
    if (props.isStreaming && props.enableBuffer !== false) {
      debouncedContent.value = val
    } else {
      if (debounceTimer) clearTimeout(debounceTimer)
      debounceTimer = window.setTimeout(() => {
        debounceTimer = null
        debouncedContent.value = val
      }, 40)
    }
  },
  { immediate: true },
)
watch(
  () => props.isStreaming,
  (streaming) => {
    if (!streaming) {
      if (debounceTimer) {
        clearTimeout(debounceTimer)
        debounceTimer = null
      }
      debouncedContent.value = props.content || ''
    }
  },
)

onUnmounted(() => {
  if (debounceTimer) clearTimeout(debounceTimer)
})

const executedTokens = ref(new Set<string>())

function onActionExecuted(seg: ChatSegment, action: ProposedAction) {
  if (seg.actionData) {
    seg.actionData.status = 'executed'
  }
  const token = action.data?.draft_token
  if (token) {
    executedTokens.value = new Set([...executedTokens.value, token])
    emit('action-executed', { draftToken: token })
  }
}

function onBatchActionExecuted(seg: ChatSegment) {
  const token = seg.batchActionData?.draft_token
  if (token) {
    executedTokens.value = new Set([...executedTokens.value, token])
    if (seg.batchActionData) {
      seg.batchActionData.status = 'executed'
    }
    emit('action-executed', { draftToken: token })
  }
}

const showTrailingCursor = computed(() => props.isStreaming && props.enableBuffer !== false)

const MD_CACHE_LIMIT = 120

function renderMarkdown(text?: string): string {
  if (!text) return ''
  const linkedKey = `${entitiesVersion.value}::${text}`
  const cachedLinked = linkedMdCache.get(linkedKey)
  if (cachedLinked !== undefined) return cachedLinked

  let html = sharedMdCache.get(text)
  if (html === undefined) {
    html = renderSafeMarkdown(text)
    if (sharedMdCache.size >= MD_CACHE_LIMIT) {
      const firstKey = sharedMdCache.keys().next().value as string
      sharedMdCache.delete(firstKey)
    }
    sharedMdCache.set(text, html)
  }
  const linked = linkFinancialEntities(html)
  if (linkedMdCache.size >= MD_CACHE_LIMIT) {
    const firstKey = linkedMdCache.keys().next().value as string
    linkedMdCache.delete(firstKey)
  }
  linkedMdCache.set(linkedKey, linked)
  return linked
}

function handleMouseOver(e: MouseEvent) {
  const target = (e.target as HTMLElement)?.closest('.mf-entity-badge') as HTMLElement | null
  if (target) {
    const type = target.getAttribute('data-entity-type') as 'asset' | 'account'
    const id = target.getAttribute('data-entity-id')
    const name = target.getAttribute('data-entity-name') || target.textContent || ''
    if (type && id) {
      emit('entity-hover', {
        el: target,
        type,
        id,
        name,
        rect: target.getBoundingClientRect(),
      })
    }
  }
}

function handleMouseOut(e: MouseEvent) {
  const target = (e.target as HTMLElement)?.closest('.mf-entity-badge')
  if (target) {
    emit('entity-leave')
  }
}

function navigateInternalChip(el: HTMLElement | null) {
  const linkEl = el?.closest('.mf-copilot-link') as HTMLElement | null
  if (!linkEl) return false
  const href = linkEl.getAttribute('data-copilot-href') || ''
  const target = resolveInternalLink(href)
  if (target && router) {
    void router.push(target)
    return true
  }
  return false
}

function handleKeydown(e: KeyboardEvent) {
  if (e.key === 'Enter' && navigateInternalChip(e.target as HTMLElement | null)) {
    e.preventDefault()
  }
}

function handleClick(e: MouseEvent) {
  if (navigateInternalChip(e.target as HTMLElement | null)) {
    e.preventDefault()
    return
  }
  const target = (e.target as HTMLElement)?.closest('.mf-entity-badge') as HTMLElement | null
  if (target) {
    const type = target.getAttribute('data-entity-type') as 'asset' | 'account'
    const id = target.getAttribute('data-entity-id')
    const name = target.getAttribute('data-entity-name') || target.textContent || ''
    if (type && id) {
      emit('entity-click', {
        el: target,
        type,
        id,
        name,
        rect: target.getBoundingClientRect(),
      })
    }
  }
}

const segments = computed<ChatSegment[]>(() =>
  buildChatSegments(debouncedContent.value || '', {
    isStreaming: !!props.isStreaming,
    useStreamingBuffer: !!props.isStreaming && props.enableBuffer !== false,
    executedTokens: executedTokens.value,
    toolCalls: props.toolCalls,
    renderMarkdown,
  }),
)
</script>

<style scoped>
.chat-message-content {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

[data-theme='light'] .chat-message-content .workflow-config-card,
[data-theme='light'] .chat-message-content .workflow-card-wrapper {
  color: var(--mf-text-main);
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
}
[data-theme='light'] .chat-message-content .wf-title,
[data-theme='light'] .chat-message-content .wf-subtitle,
[data-theme='light'] .chat-message-content .result-title,
[data-theme='light'] .chat-message-content .result-item,
[data-theme='light'] .chat-message-content .step-content,
[data-theme='light'] .chat-message-content .step-title,
[data-theme='light'] .chat-message-content .step-desc,
[data-theme='light'] .chat-message-content .param-label {
  color: var(--mf-text-main);
}
[data-theme='light'] .chat-message-content .status-tag.running,
[data-theme='light'] .chat-message-content .status-tag.completed,
[data-theme='light'] .chat-message-content .status-tag.error {
  color: var(--mf-text-main);
}
[data-theme='light'] .chat-message-content .el-slider__runway,
[data-theme='light'] .chat-message-content .el-input-number {
  color: var(--mf-text-main);
}
.markdown-part {
  width: 100%;
  line-height: 1.65;
  word-break: break-word;
}

.streaming-text {
  white-space: pre-wrap;
}

.typing-cursor-inline {
  display: inline-block;
  width: 5px;
  height: 1.1em;
  background: var(--mf-primary);
  margin-left: 3px;
  vertical-align: -2px;
  border-radius: 2px;
  animation: cursor-blink 0.8s steps(1) infinite;
}

@keyframes cursor-blink {
  0%,
  49% {
    opacity: 1;
  }
  50%,
  100% {
    opacity: 0;
  }
}

.markdown-part :deep(p) {
  margin: 0 0 8px;
}
.markdown-part :deep(p:last-child) {
  margin-bottom: 0;
}
.markdown-part :deep(h1),
.markdown-part :deep(h2),
.markdown-part :deep(h3),
.markdown-part :deep(h4) {
  color: var(--mf-text-main);
  margin: 14px 0 8px;
  font-weight: 600;
  letter-spacing: -0.2px;
}
.markdown-part :deep(ul),
.markdown-part :deep(ol) {
  margin: 6px 0 10px;
  padding-left: 20px;
}
.markdown-part :deep(li) {
  margin-bottom: 4px;
}
.markdown-part :deep(code) {
  font-family: var(--mf-font-mono, monospace);
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  padding: 2px 6px;
  border-radius: 4px;
  font-size: 12px;
  border: 1px solid var(--mf-primary-border);
}
.markdown-part :deep(pre) {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  padding: 12px 16px;
  overflow-x: auto;
  margin: 12px 0;
}
.markdown-part :deep(pre code) {
  background: transparent;
  padding: 0;
  border: none;
  color: var(--mf-text-main);
}
.markdown-part :deep(blockquote) {
  margin: 12px 0;
  padding: 10px 16px;
  border-left: 3px solid var(--mf-primary);
  background: var(--mf-primary-light);
  border-radius: 0 8px 8px 0;
  color: var(--mf-text-regular);
  font-size: 13.5px;
  line-height: 1.6;
}
.markdown-part :deep(table) {
  width: 100%;
  border-collapse: separate;
  border-spacing: 0;
  margin: 14px 0;
  font-size: 13px;
  border-radius: 10px;
  overflow: hidden;
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
}
.markdown-part :deep(th),
.markdown-part :deep(td) {
  border-right: 1px solid var(--mf-border);
  border-bottom: 1px solid var(--mf-border);
  padding: 9px 14px;
  text-align: left;
}
.markdown-part :deep(th:last-child),
.markdown-part :deep(td:last-child) {
  border-right: none;
}
.markdown-part :deep(tr:last-child td) {
  border-bottom: none;
}
.markdown-part :deep(th) {
  background: var(--mf-surface-muted);
  font-weight: 600;
  color: var(--mf-text-main);
  letter-spacing: 0.02em;
}
.markdown-part :deep(tbody tr:nth-child(even)) {
  background: rgba(125, 125, 125, 0.03);
}
.markdown-part :deep(tbody tr:hover) {
  background: var(--mf-surface-hover);
}

/* Streaming Mermaid Placeholder */
.streaming-mermaid-placeholder {
  margin: 10px 0;
  background: var(--mf-surface-muted);
  border: 1px dashed var(--mf-border-hover);
  border-radius: var(--mf-radius-md);
  overflow: hidden;
}

.placeholder-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 12px;
  background: var(--mf-primary-light);
  border-bottom: 1px solid var(--mf-primary-border);
  font-size: 12px;
  color: var(--mf-primary);
  font-weight: 500;
}

.header-left {
  display: flex;
  align-items: center;
  gap: 6px;
}

.placeholder-icon {
  font-size: 14px;
}

.streaming-pulse-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background: var(--mf-primary);
  box-shadow: 0 0 8px var(--mf-primary);
  animation: pulse-dot 1.2s infinite;
}

@keyframes pulse-dot {
  0%,
  100% {
    opacity: 1;
    transform: scale(1);
  }
  50% {
    opacity: 0.4;
    transform: scale(0.8);
  }
}

.streaming-code {
  margin: 0;
  padding: 10px 14px;
  background: var(--mf-surface);
  color: var(--mf-text-main);
  font-family: var(--mf-font-mono, monospace);
  font-size: 11px;
  line-height: 1.5;
  overflow-x: auto;
  max-height: 160px;
}

/* 面板引用紧凑胶囊 */
.panel-ref-pill {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 8px 14px;
  margin: 4px 0;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-primary-border);
  border-radius: 12px;
  cursor: pointer;
  box-shadow: 0 2px 8px rgba(0, 0, 0, 0.04);
  transition: all 0.2s cubic-bezier(0.4, 0, 0.2, 1);
}

.panel-ref-pill:hover {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary);
  transform: translateY(-1px);
  box-shadow: 0 4px 14px rgba(var(--mf-primary-rgb), 0.12);
}

.ref-pill-left {
  display: flex;
  align-items: center;
  gap: 8px;
}

.ref-pill-icon {
  font-size: 16px;
  color: var(--mf-primary);
}

.ref-pill-label {
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.ref-pill-right {
  display: flex;
  align-items: center;
  gap: 4px;
  color: var(--mf-primary);
  font-size: 11.5px;
  font-weight: 500;
}

.ref-pill-arrow {
  font-size: 13px;
  transition: transform 0.15s;
}

.panel-ref-pill:hover .ref-pill-arrow {
  transform: translateX(3px);
}

:deep(.mf-entity-badge) {
  display: inline-flex;
  align-items: center;
  padding: 0 5px;
  margin: 0 2px;
  border-radius: 4px;
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  font-weight: 500;
  cursor: pointer;
  transition: all 0.15s ease;
  border: 1px solid var(--mf-primary-border);
  vertical-align: baseline;
  user-select: none;
}

:deep(.mf-entity-badge:hover) {
  background: var(--mf-primary);
  color: var(--mf-on-primary);
}

:deep(.mf-amount-pill) {
  font-family: var(--mf-font-mono, monospace);
  font-weight: 600;
  letter-spacing: -0.2px;
}

:deep(.mf-copilot-link) {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 1px 7px;
  border-radius: 6px;
  background: var(--el-color-primary-light-9);
  color: var(--el-color-primary);
  font-weight: 500;
  cursor: pointer;
  border: 1px solid var(--el-color-primary-light-7);
  transition:
    background-color 0.15s ease,
    border-color 0.15s ease;
}

:deep(.mf-copilot-link:hover),
:deep(.mf-copilot-link:focus-visible) {
  background: var(--el-color-primary-light-8);
  border-color: var(--el-color-primary-light-5);
  outline: none;
}

.chat-message-content.is-compact {
  font-size: 13.5px;
  line-height: 1.55;
}
</style>
