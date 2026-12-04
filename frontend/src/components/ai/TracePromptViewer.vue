<template>
  <div class="workspace-split">
    <section class="pane prompt-pane">
      <div class="pane-header">
        <div class="pane-title">
          <Icon icon="ph:arrow-elbow-down-right-bold" class="pane-icon prompt" />
          <span>输入上下文</span>
          <span v-if="parsedMessages.length > 0" class="count-badge"
            >({{ parsedMessages.length }})</span
          >
        </div>
        <button class="pane-action-btn" title="复制所有输入提示词" @click="copyAllPrompts">
          <Icon icon="ph:copy" />
          <span>复制输入</span>
        </button>
      </div>

      <div class="pane-body messages-scroll">
        <template v-if="parsedMessages.length > 0">
          <div v-for="(msg, i) in parsedMessages" :key="i" class="message-card" :class="msg.role">
            <div class="card-header">
              <span class="role-badge" :class="msg.role">
                {{ msg.role.toUpperCase() }}
              </span>
              <span class="seq-tag">#{{ i + 1 }}</span>
              <button
                class="card-copy-btn"
                title="复制此条消息"
                @click="emit('copy', msg.content, `${msg.role} 消息`)"
              >
                <Icon icon="ph:copy" />
              </button>
            </div>
            <pre class="card-content mono-text">{{ msg.content }}</pre>
          </div>
        </template>
        <div v-else class="empty-hint">
          <Icon icon="ph:chat-circle-dots" class="empty-icon" />
          <span>无结构化输入上下文</span>
        </div>
      </div>
    </section>

    <section class="pane output-pane">
      <div class="pane-header">
        <div class="pane-title">
          <Icon icon="ph:sparkle-bold" class="pane-icon output" />
          <span>模型回复 (Completion)</span>
        </div>
        <div class="pane-actions">
          <div class="view-toggle">
            <button
              class="toggle-btn"
              :class="{ active: viewMode === 'markdown' }"
              @click="viewMode = 'markdown'"
            >
              <Icon icon="ph:article-bold" />
              <span>Markdown</span>
            </button>
            <button
              class="toggle-btn"
              :class="{ active: viewMode === 'raw' }"
              @click="viewMode = 'raw'"
            >
              <Icon icon="ph:code-bold" />
              <span>纯文本</span>
            </button>
          </div>
          <button
            class="pane-action-btn primary"
            title="复制回复正文"
            @click="emit('copy', detail.output_content, '模型回复')"
          >
            <Icon icon="ph:copy" />
            <span>复制回复</span>
          </button>
        </div>
      </div>

      <div class="pane-body output-scroll">
        <!-- eslint-disable vue/no-v-html -- rendered via renderSafeMarkdown (DOMPurify) -->
        <div
          v-if="viewMode === 'markdown'"
          class="rendered-markdown markdown-body"
          v-html="renderedOutput"
        ></div>
        <!-- eslint-enable vue/no-v-html -->
        <pre v-else class="raw-output mono-text">{{ detail.output_content || '(空输出)' }}</pre>
      </div>
    </section>
  </div>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { Icon } from '@iconify/vue'
import { renderSafeMarkdown } from '@/utils/markdown'
import type { AiTraceDetail } from '@/api/ai-trace'

const props = defineProps<{
  detail: AiTraceDetail
}>()

const emit = defineEmits<{
  copy: [text: string, label: string]
}>()

const viewMode = ref<'markdown' | 'raw'>('markdown')

const parsedMessages = computed(() => {
  const list: { role: string; content: string }[] = []
  let hasSystemInMessages = false

  if (props.detail.input_messages) {
    try {
      const parsed = JSON.parse(props.detail.input_messages)
      if (Array.isArray(parsed)) {
        for (const item of parsed) {
          if (item && typeof item === 'object') {
            const role = String(item.role || 'user').toLowerCase()
            const content =
              typeof item.content === 'string'
                ? item.content
                : JSON.stringify(item.content, null, 2)
            if (role === 'system') hasSystemInMessages = true
            list.push({ role, content })
          }
        }
      }
    } catch {
      list.push({ role: 'user', content: props.detail.input_messages })
    }
  }

  if (props.detail.system_prompt && !hasSystemInMessages) {
    list.unshift({ role: 'system', content: props.detail.system_prompt })
  }

  return list
})

const renderedOutput = computed(() => {
  const content = props.detail.output_content
  if (!content) return '<p class="text-muted">(空回复)</p>'
  return renderSafeMarkdown(content)
})

function copyAllPrompts() {
  if (!parsedMessages.value.length) return
  const text = parsedMessages.value
    .map((m, idx) => `[${m.role.toUpperCase()} #${idx + 1}]\n${m.content}`)
    .join('\n\n---\n\n')
  emit('copy', text, '全部输入提示词')
}
</script>

<style scoped>
.workspace-split {
  display: grid;
  grid-template-columns: 1fr 1fr;
  gap: 16px;
  height: 100%;
  min-height: 0;
}

@media (max-width: 992px) {
  .workspace-split {
    grid-template-columns: 1fr;
    height: auto;
    overflow-y: auto;
  }
}

.pane {
  display: flex;
  flex-direction: column;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  overflow: hidden;
  height: 100%;
  min-height: 0;
}

.pane-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 10px 14px;
  background: var(--mf-surface-muted);
  border-bottom: 1px solid var(--mf-border);
  flex-shrink: 0;
  gap: 8px;
}

.pane-title {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-main);
}
.pane-icon {
  font-size: 15px;
}
.pane-icon.prompt {
  color: var(--mf-violet);
}
.pane-icon.output {
  color: var(--mf-success);
}

.count-badge {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-weight: 400;
}

.pane-actions {
  display: flex;
  align-items: center;
  gap: 8px;
}

.pane-action-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 4px 8px;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 6px;
  font-size: 11px;
  color: var(--mf-text-main);
  cursor: pointer;
  transition: all 0.15s ease;
}
.pane-action-btn:hover {
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}
.pane-action-btn.primary {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}

.view-toggle {
  display: inline-flex;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 6px;
  padding: 2px;
  gap: 2px;
}
.toggle-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 2px 8px;
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  font-size: 11px;
  border-radius: 4px;
  cursor: pointer;
  transition: all 0.15s ease;
}
.toggle-btn.active {
  background: var(--mf-primary);
  color: #fff;
  font-weight: 500;
}

.pane-body {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  padding: 14px;
}

.messages-scroll {
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.message-card {
  background: var(--mf-background);
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  padding: 10px 12px;
  transition: border-color 0.15s ease;
}
.message-card:hover {
  border-color: var(--mf-border-hover);
}
.message-card.system {
  border-left: 3px solid var(--mf-violet);
}
.message-card.user {
  border-left: 3px solid var(--mf-primary);
}
.message-card.assistant {
  border-left: 3px solid var(--mf-success);
}
.message-card.tool {
  border-left: 3px solid var(--mf-warning);
}

.card-header {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-bottom: 6px;
}

.role-badge {
  font-size: 10px;
  font-weight: 700;
  padding: 2px 6px;
  border-radius: 4px;
  letter-spacing: 0.4px;
}
.role-badge.system {
  background: var(--mf-violet-light);
  color: var(--mf-violet);
}
.role-badge.user {
  background: rgba(var(--mf-primary-rgb), 0.12);
  color: var(--mf-primary);
}
.role-badge.assistant {
  background: rgba(var(--mf-success-rgb), 0.12);
  color: var(--mf-success);
}
.role-badge.tool {
  background: rgba(var(--mf-warning-rgb), 0.12);
  color: var(--mf-warning);
}

.seq-tag {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-family: 'JetBrains Mono', monospace;
}

.card-copy-btn {
  margin-left: auto;
  background: transparent;
  border: none;
  color: var(--mf-text-muted);
  cursor: pointer;
  padding: 2px 4px;
  border-radius: 4px;
  transition: all 0.15s ease;
}
.card-copy-btn:hover {
  background: var(--mf-surface-muted);
  color: var(--mf-text-main);
}

.card-content {
  margin: 0;
  font-size: 12.5px;
  line-height: 1.55;
  white-space: pre-wrap;
  word-break: break-word;
  color: var(--mf-text-main);
}

.mono-text {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
}

.output-scroll {
  background: var(--mf-background);
}

.rendered-markdown {
  font-size: 13.5px;
  line-height: 1.65;
  color: var(--mf-text-main);
}
.rendered-markdown :deep(h1),
.rendered-markdown :deep(h2),
.rendered-markdown :deep(h3) {
  margin-top: 14px;
  margin-bottom: 8px;
  color: var(--mf-text-main);
}
.rendered-markdown :deep(p) {
  margin-bottom: 10px;
}
.rendered-markdown :deep(table) {
  width: 100%;
  border-collapse: collapse;
  margin: 10px 0;
  font-size: 12.5px;
}
.rendered-markdown :deep(th),
.rendered-markdown :deep(td) {
  padding: 6px 10px;
  border: 1px solid var(--mf-border);
}
.rendered-markdown :deep(th) {
  background: var(--mf-surface-muted);
  font-weight: 600;
}
.rendered-markdown :deep(pre) {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  padding: 10px;
  border-radius: 6px;
  overflow-x: auto;
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-size: 12px;
}
.rendered-markdown :deep(code) {
  background: var(--mf-surface-muted);
  padding: 2px 5px;
  border-radius: 4px;
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-size: 12px;
}

.raw-output {
  margin: 0;
  font-size: 13px;
  line-height: 1.6;
  white-space: pre-wrap;
  word-break: break-all;
  color: var(--mf-text-main);
}

.empty-hint {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  padding: 40px 0;
  color: var(--mf-text-muted);
  font-size: 13px;
  gap: 8px;
}
.empty-icon {
  font-size: 28px;
}
</style>
