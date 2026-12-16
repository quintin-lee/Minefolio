<template>
  <div ref="listRef" class="message-list" @scroll.passive="onListScroll">
    <!-- 历史消息加载哨兵: 触顶时通过 IntersectionObserver 拉取更早 50 条 -->
    <div ref="loadMoreTrigger" class="load-more-trigger" aria-hidden="true"></div>
    <div v-if="loadingMoreMessages" class="load-more-spinner">
      <span class="spinner-dot"></span><span class="spinner-dot"></span>
      <span class="spinner-dot"></span>
    </div>
    <PromptStarters v-if="messages.length === 0" @select="emit('quick-prompt', $event)" />
    <template v-else>
      <div v-for="(msg, idx) in messages" :key="msg.id" class="message-row" :class="msg.role">
        <div v-if="msg.role === 'user' && msg.images?.length" class="mobile-user-images">
          <img
            v-for="(imgSrc, imgIdx) in msg.images"
            :key="imgIdx"
            :src="imgSrc"
            :alt="t('viewsMobileCore.chat.userImageAlt', { index: imgIdx + 1 })"
            class="mobile-user-thumb"
          />
        </div>
        <ChatMessageContent
          :message-id="msg.id"
          :content="msg.content"
          :thinking-content="msg.thinking_content"
          :tool-calls="msg.tool_calls"
          :memory-refs="msg.memory_refs"
          :workflow-data="msg.workflowData"
          :workflow-config="msg.workflowConfig"
          :is-streaming="isStreaming && idx === messages.length - 1 && msg.role === 'assistant'"
          :enable-buffer="Boolean(enableTypewriterBuffer)"
          @action-executed="emit('action-executed', msg, $event)"
        />
        <div v-if="msg.error" class="message-error">{{ msg.error }}</div>
        <div
          v-if="!isStreaming && (msg.content || msg.thinking_content || msg.error)"
          class="message-actions"
        >
          <button
            v-if="msg.content || msg.thinking_content"
            type="button"
            class="msg-action-btn"
            :aria-label="t('viewsMobileCore.chat.copyMessageAria')"
            @click="emit('copy-message', msg.content || msg.thinking_content || '')"
          >
            <Icon icon="ph:copy" />
            <span>{{ t('viewsMobileCore.chat.copyBtn') }}</span>
          </button>
          <button
            v-if="msg.role === 'assistant' && idx === messages.length - 1 && canRegenerate"
            type="button"
            class="msg-action-btn"
            :aria-label="t('viewsMobileCore.chat.regenerateAria')"
            @click="emit('regenerate')"
          >
            <Icon icon="ph:arrows-clockwise" />
            <span>{{ t('viewsMobileCore.chat.regenerateBtn') }}</span>
          </button>
        </div>
      </div>
    </template>
  </div>
</template>

<script setup lang="ts">
import { nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { Icon } from '@iconify/vue'
import { AiMessage } from '@/api/ai'
import { useI18n } from '@/composables/useI18n'
import ChatMessageContent from '@/components/ChatMessageContent.vue'
import PromptStarters from '@/components/PromptStarters.vue'

const { t } = useI18n()

const props = defineProps<{
  messages: AiMessage[]
  isStreaming: boolean
  loadingMoreMessages: boolean
  hasMoreMessages?: boolean
  enableTypewriterBuffer: boolean
  canRegenerate: boolean
}>()

const emit = defineEmits<{
  (e: 'load-more'): void
  (e: 'scroll'): void
  (e: 'action-executed', msg: AiMessage, payload: { draftToken: string }): void
  (e: 'copy-message', text: string): void
  (e: 'regenerate'): void
  (e: 'quick-prompt', prompt: string): void
}>()

const listRef = ref<HTMLElement | null>(null)
const loadMoreTrigger = ref<HTMLElement | null>(null)
/* 流式输出时是否保持贴底: 用户上滑则暂停自动滚底, 回到底部恢复 */
const stickToBottom = ref(true)
let loadMoreObserver: IntersectionObserver | null = null

function onListScroll() {
  const el = listRef.value
  if (!el) return
  stickToBottom.value = el.scrollHeight - el.scrollTop - el.clientHeight < 60
}

function scrollToBottom() {
  nextTick(() => {
    const el = listRef.value
    if (!el) return
    el.scrollTop = props.messages.length === 0 ? 0 : el.scrollHeight
  })
}

// 只监听最后一条消息 ID，避免历史分页前置加载触发误滚动
watch(
  () => props.messages[props.messages.length - 1]?.id,
  () => {
    stickToBottom.value = true
    scrollToBottom()
  },
)

// 流式自动滚底: 最后一条消息内容/思考/工具帧增长时, 若流式中且用户贴底则跟随
watch(
  () => {
    const last = props.messages[props.messages.length - 1]
    if (!last) return 0
    const thinking = last.thinking_content?.length ?? 0
    const tools = last.tool_calls?.length ?? 0
    return last.content.length + thinking + tools
  },
  () => {
    if (props.isStreaming && stickToBottom.value) scrollToBottom()
  },
)

// 历史前置加载: 保持视口不跳变 (记录前置前高度, 前置后补偿 scrollTop)
watch(
  () =>
    [
      props.messages.length,
      props.messages[0]?.id,
      props.messages[props.messages.length - 1]?.id,
    ] as const,
  async ([len, firstId, lastId], prev) => {
    if (!prev) return
    const [prevLen, prevFirstId, prevLastId] = prev
    if (len <= prevLen || firstId === prevFirstId || lastId !== prevLastId) return
    const el = listRef.value
    if (!el) return
    const prevHeight = el.scrollHeight
    await nextTick()
    el.scrollTop += el.scrollHeight - prevHeight
  },
)

/* 会话切换单调纪元由父组件管理, 此处只负责滚动 */
onMounted(() => {
  if (loadMoreTrigger.value && listRef.value && typeof IntersectionObserver !== 'undefined') {
    loadMoreObserver = new IntersectionObserver(
      (entries) => {
        const hit = entries.some((en) => en.isIntersecting)
        if (
          hit &&
          props.hasMoreMessages !== false &&
          !props.isStreaming &&
          !props.loadingMoreMessages
        ) {
          emit('load-more')
        }
      },
      { root: listRef.value, rootMargin: '200px 0px 0px 0px' },
    )
    loadMoreObserver.observe(loadMoreTrigger.value)
  }
})

onUnmounted(() => {
  loadMoreObserver?.disconnect()
  loadMoreObserver = null
})
</script>

<style scoped>
.message-list {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  padding: 12px;
  overscroll-behavior: contain;
}
.load-more-trigger {
  height: 1px;
}
.load-more-spinner {
  display: flex;
  justify-content: center;
  gap: 4px;
  padding: 6px 0;
}
.spinner-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background: var(--mf-text-muted);
  animation: mf-spin-pulse 1s ease-in-out infinite;
}
.spinner-dot:nth-child(2) {
  animation-delay: 0.15s;
}
.spinner-dot:nth-child(3) {
  animation-delay: 0.3s;
}
@keyframes mf-spin-pulse {
  0%,
  100% {
    opacity: 0.3;
    transform: scale(0.8);
  }
  50% {
    opacity: 1;
    transform: scale(1);
  }
}
.message-row {
  margin-bottom: 14px;
}
.message-row.user {
  padding-left: 14%;
}
.mobile-user-images {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 6px;
  justify-content: flex-end;
}
.mobile-user-thumb {
  max-width: 140px;
  max-height: 140px;
  border-radius: 8px;
  object-fit: cover;
  border: 1px solid var(--mf-border);
}
.message-row.assistant {
  padding-right: 4%;
}
.message-error {
  margin-top: 4px;
  font-size: 12px;
  color: var(--mf-danger);
}
.message-actions {
  display: flex;
  gap: 8px;
  margin-top: 6px;
}
.msg-action-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 3px 8px;
  border-radius: 6px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface);
  color: var(--mf-text-muted);
  font-size: 11px;
  cursor: pointer;
}
</style>
