<template>
  <div class="chat-mobile">
    <header class="chat-header">
      <el-button text @click="sessionDrawer = true">{{
        t('viewsMobileCore.chat.sessionsBtn')
      }}</el-button>
      <span class="chat-title">{{
        currentSession?.title || t('viewsMobileCore.chat.defaultTitle')
      }}</span>
      <div class="chat-head-right">
        <el-button text @click="memoryDrawer = true">{{
          t('viewsMobileCore.chat.memoryBtn')
        }}</el-button>
        <el-button text type="primary" @click="newSession">{{
          t('viewsMobileCore.chat.newBtn')
        }}</el-button>
      </div>
    </header>

    <div ref="listRef" class="message-list" @scroll.passive="handleListScroll">
      <!-- 历史消息加载哨兵: 触顶时通过 IntersectionObserver 拉取更早 50 条 -->
      <div ref="loadMoreTrigger" class="load-more-trigger" aria-hidden="true"></div>
      <div v-if="chat.loadingMoreMessages" class="load-more-spinner">
        <span class="spinner-dot"></span><span class="spinner-dot"></span>
        <span class="spinner-dot"></span>
      </div>
      <PromptStarters v-if="chat.messages.length === 0" @select="onQuickPrompt" />
      <template v-else>
        <div
          v-for="(msg, idx) in chat.messages"
          :key="msg.id"
          class="message-row"
          :class="msg.role"
        >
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
            :is-streaming="
              chat.isStreaming && idx === chat.messages.length - 1 && msg.role === 'assistant'
            "
            :enable-buffer="Boolean(chat.enableTypewriterBuffer)"
            @action-executed="handleActionExecuted(msg, $event)"
          />
          <div v-if="msg.error" class="message-error">{{ msg.error }}</div>
          <div
            v-if="!chat.isStreaming && (msg.content || msg.thinking_content || msg.error)"
            class="message-actions"
          >
            <button
              v-if="msg.content || msg.thinking_content"
              type="button"
              class="msg-action-btn"
              :aria-label="t('viewsMobileCore.chat.copyMessageAria')"
              @click="copyMessage(msg.content || msg.thinking_content || '')"
            >
              <Icon icon="ph:copy" />
              <span>{{ t('viewsMobileCore.chat.copyBtn') }}</span>
            </button>
            <button
              v-if="
                msg.role === 'assistant' &&
                idx === chat.messages.length - 1 &&
                typeof chat.regenerateLastMessage === 'function'
              "
              type="button"
              class="msg-action-btn"
              :aria-label="t('viewsMobileCore.chat.regenerateAria')"
              @click="handleRegenerate"
            >
              <Icon icon="ph:arrows-clockwise" />
              <span>{{ t('viewsMobileCore.chat.regenerateBtn') }}</span>
            </button>
          </div>
        </div>
      </template>
    </div>

    <div
      v-if="isOnline && !isWorkflowCollapsed && Array.isArray(chat.workflows)"
      class="mobile-workflow-wrap"
    >
      <WorkflowBar />
    </div>

    <div class="input-bar" @paste="handlePaste">
      <div v-if="!isOnline" class="offline-hint">
        {{ t('viewsMobileCore.chat.offlineDraftHint') }}
      </div>

      <div v-if="attachedImage" class="attachment-pill">
        <img
          :src="attachedImage.dataUrl"
          class="attachment-thumb"
          :alt="t('viewsMobileCore.chat.attachmentImgAlt')"
        />
        <div class="attachment-meta">
          <span class="attachment-name">{{ attachedImage.name }}</span>
          <span class="attachment-size">{{
            t('viewsMobileCore.chat.pendingMultimodalHint', { size: attachedImage.sizeText })
          }}</span>
        </div>
        <button
          type="button"
          class="attachment-remove-btn"
          :aria-label="t('viewsMobileCore.chat.removeImageAria')"
          @click="removeAttachment"
        >
          <Icon icon="ph:x-bold" />
        </button>
      </div>

      <textarea
        ref="textareaRef"
        v-model="inputText"
        class="input-field"
        rows="2"
        :placeholder="t('viewsMobileCore.chat.inputPlaceholder')"
        :disabled="chat.isStreaming || isScanningReceipt"
        @keydown.enter.exact.prevent="handleSendAction"
      />

      <div class="input-actions-row">
        <div class="input-tools-left">
          <label
            class="tool-pill-btn"
            :class="{ active: !!attachedImage }"
            :title="t('viewsMobileCore.chat.uploadImageTitle')"
          >
            <Icon icon="ph:image-square-bold" />
            <span>{{
              attachedImage
                ? t('viewsMobileCore.chat.replaceImageBtn')
                : t('viewsMobileCore.chat.imageBtn')
            }}</span>
            <input type="file" accept="image/*" style="display: none" @change="handleFileSelect" />
          </label>
          <button
            v-if="typeof chat.toggleThinking === 'function'"
            type="button"
            class="tool-pill-btn"
            :class="{ active: Boolean(chat.enableThinking) }"
            :aria-label="t('viewsMobileCore.chat.toggleThinkingAria')"
            @click="chat.toggleThinking?.()"
          >
            <Icon :icon="chat.enableThinking ? 'ph:brain-fill' : 'ph:brain'" />
            <span>{{ t('viewsMobileCore.chat.deepThinkingBtn') }}</span>
          </button>
        </div>

        <el-button v-if="chat.isStreaming" type="danger" @click="handleStop">
          {{ t('viewsMobileCore.chat.stopBtn') }}
        </el-button>
        <el-button
          v-else
          type="primary"
          :loading="isScanningReceipt"
          :disabled="!isOnline || isScanningReceipt || (!inputText.trim() && !attachedImage)"
          @click="handleSendAction"
        >
          {{
            isScanningReceipt
              ? t('viewsMobileCore.chat.scanningBtn')
              : t('viewsMobileCore.chat.sendBtn')
          }}
        </el-button>
      </div>
    </div>

    <el-drawer v-model="sessionDrawer" direction="ltr" size="82%" :with-header="false">
      <div class="session-head">
        <strong>{{ t('viewsMobileCore.chat.historySessionsTitle') }}</strong>
        <el-button text @click="sessionDrawer = false">{{
          t('viewsMobileCore.chat.closeBtn')
        }}</el-button>
      </div>
      <div
        v-for="s in chat.sessions"
        :key="s.id"
        class="session-item"
        :class="{ active: s.id === chat.currentSessionId }"
        @click="selectSession(s.id)"
      >
        <span class="session-title">{{
          s.title || t('viewsMobileCore.chat.sessionFallbackTitle', { id: s.id })
        }}</span>
        <div class="session-item-actions" @click.stop>
          <button
            v-if="typeof chat.renameSession === 'function'"
            type="button"
            class="session-act-btn"
            :aria-label="t('viewsMobileCore.chat.renameSessionAria')"
            @click="handleRenameSession(s)"
          >
            <Icon icon="ph:pencil-simple" />
          </button>
          <button
            v-if="typeof chat.deleteSessionById === 'function'"
            type="button"
            class="session-act-btn danger"
            :aria-label="t('viewsMobileCore.chat.deleteSessionAria')"
            @click="handleDeleteSession(s.id)"
          >
            <Icon icon="ph:trash" />
          </button>
        </div>
      </div>
      <div v-if="chat.sessions.length === 0" class="session-empty">
        {{ t('viewsMobileCore.chat.emptySessions') }}
      </div>
    </el-drawer>

    <MobileMemoryDrawer v-model="memoryDrawer" :session-id="chat.currentSessionId" />
  </div>
</template>

<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useChatStore } from '@/stores/chat'
import { receiptsApi } from '@/api/receipts'
import { useChatAttachments } from '@/composables/chat/useChatAttachments'
import { loadDraft, saveDraft, clearDraft } from '@/utils/chat-draft'
import { useOnlineStatus } from '@/composables/useOnlineStatus'
import { markMessageActionExecuted } from '@/utils/chat-action-state'
import ChatMessageContent from '@/components/ChatMessageContent.vue'
import PromptStarters from '@/components/PromptStarters.vue'
import WorkflowBar from '@/components/WorkflowBar.vue'
import MobileMemoryDrawer from '@/components/mobile/MobileMemoryDrawer.vue'
import { useI18n } from '@/composables/useI18n'
import type { AiMessage } from '@/api/ai'

const { t } = useI18n()
const chat = useChatStore()
const currentScopeKey = computed(() =>
  chat.currentSessionId ? `session:${chat.currentSessionId}` : 'new',
)
const inputText = ref(loadDraft('new'))
let draftTimer: ReturnType<typeof setTimeout> | null = null
let isUnmounted = false
const sessionDrawer = ref(false)
const memoryDrawer = ref(false)
const { isOnline } = useOnlineStatus()
const listRef = ref<HTMLElement | null>(null)
const textareaRef = ref<HTMLTextAreaElement | null>(null)
const loadMoreTrigger = ref<HTMLElement | null>(null)
/* 会话切换单调纪元: 流式中切会话/新建时, 旧的异步返回不得清空目标会话草稿 */
let sessionEpoch = 0
let loadMoreObserver: IntersectionObserver | null = null
/* 流式输出时是否保持贴底: 用户上滑则暂停自动滚底, 回到底部恢复 */
const stickToBottom = ref(true)
function handleListScroll() {
  const el = listRef.value
  if (!el) return
  stickToBottom.value = el.scrollHeight - el.scrollTop - el.clientHeight < 60
}
const currentSession = computed(
  () => chat.sessions.find((s) => s.id === chat.currentSessionId) ?? null,
)

const {
  attachedImage,
  isScanningReceipt,
  handlePaste,
  handleFileSelect,
  removeAttachment,
  prepareMultimodalPayload,
} = useChatAttachments({
  scanReceipt: (payload, scanOptions) => receiptsApi.scan(payload, scanOptions),
})

const isWorkflowCollapsed = computed(() => {
  return inputText.value.trim().length > 0 || attachedImage.value !== null
})

function flushDraft() {
  if (draftTimer) {
    clearTimeout(draftTimer)
    draftTimer = null
  }
  try {
    saveDraft(currentScopeKey.value, inputText.value)
  } catch {
    // localDb 不可用时静默降级
  }
}

// 输入防抖 300ms 写本地草稿；切换会话前先 flush，避免写入错误 scope
watch(inputText, () => {
  if (isUnmounted) return
  if (draftTimer) clearTimeout(draftTimer)
  draftTimer = setTimeout(() => {
    draftTimer = null
    if (!isUnmounted) {
      saveDraft(currentScopeKey.value, inputText.value)
    }
  }, 300)
})

function scrollToBottom() {
  nextTick(() => {
    const el = listRef.value
    if (!el) return
    el.scrollTop = chat.messages.length === 0 ? 0 : el.scrollHeight
  })
}

// 只监听最后一条消息 ID，避免历史分页前置加载触发误滚动（AGENTS.md 第 12 条）
watch(
  () => chat.messages[chat.messages.length - 1]?.id,
  () => {
    stickToBottom.value = true
    scrollToBottom()
  },
)

// 流式自动滚底: 最后一条消息内容/思考/工具帧增长时, 若流式中且用户贴底则跟随
watch(
  () => {
    const last = chat.messages[chat.messages.length - 1]
    if (!last) return 0
    const thinking = last.thinking_content?.length ?? 0
    const tools = last.tool_calls?.length ?? 0
    return last.content.length + thinking + tools
  },
  () => {
    if (chat.isStreaming && stickToBottom.value) scrollToBottom()
  },
)

// 历史前置加载: 保持视口不跳变 (记录前置前高度, 前置后补偿 scrollTop)
watch(
  () => chat.messages.length,
  async (len, prevLen) => {
    if (prevLen === undefined || len <= prevLen) return
    const el = listRef.value
    if (!el) return
    const prevHeight = el.scrollHeight
    await nextTick()
    el.scrollTop += el.scrollHeight - prevHeight
  },
)

function handleActionExecuted(msg: AiMessage, payload: { draftToken: string }) {
  if (!msg || !payload?.draftToken) return
  markMessageActionExecuted(msg, payload.draftToken)
}

async function copyMessage(text: string) {
  try {
    await navigator.clipboard.writeText(text)
    ElMessage.success(t('viewsMobileCore.chat.copySuccess'))
  } catch {
    ElMessage.error(t('viewsMobileCore.chat.copyFailed'))
  }
}

async function handleRegenerate() {
  if (chat.isStreaming) return
  await chat.regenerateLastMessage?.()
  scrollToBottom()
}

function handleStop() {
  if (!chat.isStreaming) return
  chat.abortCurrentStream()
}

async function handleRenameSession(s: { id: number; title?: string }) {
  try {
    const res = await ElMessageBox.prompt(
      t('viewsMobileCore.chat.renamePromptMessage'),
      t('viewsMobileCore.chat.renamePromptTitle'),
      {
        confirmButtonText: t('viewsMobileCore.chat.confirmBtn'),
        cancelButtonText: t('viewsMobileCore.chat.cancelBtn'),
        inputValue: s.title || '',
      },
    )
    const title = res.value?.trim()
    if (title) {
      await chat.renameSession?.(s.id, title)
      ElMessage.success(t('viewsMobileCore.chat.renameSuccess'))
    }
  } catch {
    /* cancelled */
  }
}

async function handleDeleteSession(id: number) {
  try {
    await ElMessageBox.confirm(
      t('viewsMobileCore.chat.deleteConfirmMessage'),
      t('viewsMobileCore.chat.deleteConfirmTitle'),
      { type: 'warning' },
    )
    await chat.deleteSessionById?.(id)
    ElMessage.success(t('viewsMobileCore.chat.deleteSuccess'))
  } catch {
    /* cancelled */
  }
}

async function newSession() {
  const epoch = ++sessionEpoch
  flushDraft()
  /* 离线保护: 不发起网络建会话, 保留当前草稿, 仅提示 */
  if (!isOnline.value) {
    ElMessage.warning(t('viewsMobileCore.chat.offlineNewSessionHint'))
    return
  }
  try {
    await chat.createNewSession()
  } catch {
    if (isUnmounted || epoch !== sessionEpoch) return
    ElMessage.error(t('viewsMobileCore.chat.newSessionError'))
    return
  }
  /* 异步窗口内已切走/再次新建: 不得用旧会话的草稿清空目标会话输入框 */
  if (isUnmounted || epoch !== sessionEpoch) return
  inputText.value = loadDraft(currentScopeKey.value)
  sessionDrawer.value = false
  scrollToBottom()
}

async function selectSession(id: number) {
  const epoch = ++sessionEpoch
  flushDraft()
  if (!isOnline.value) {
    ElMessage.warning(t('viewsMobileCore.chat.offlineSelectSessionHint'))
    return
  }
  try {
    await chat.selectSession(id)
  } catch {
    if (isUnmounted || epoch !== sessionEpoch) return
    ElMessage.error(t('viewsMobileCore.chat.selectSessionError'))
    return
  }
  if (isUnmounted || epoch !== sessionEpoch) return
  inputText.value = loadDraft(currentScopeKey.value)
  sessionDrawer.value = false
  scrollToBottom()
}

function onQuickPrompt(prompt: string) {
  inputText.value = prompt
  nextTick(() => textareaRef.value?.focus())
}

async function send() {
  const text = inputText.value.trim()
  if (!text || chat.isStreaming || !isOnline.value) return
  const oldScope = currentScopeKey.value
  if (draftTimer) {
    clearTimeout(draftTimer)
    draftTimer = null
  }
  const beforeLen = chat.messages.length
  await chat.sendMessage(text)
  // doSendMessage 把流式异常写入 assistant.error 且不 reject（stores/chat.ts:798-804），
  // 因此必须等 isStreaming 归 false 后按 assistant 消息判定成功。
  while (chat.isStreaming) {
    if (isUnmounted) return
    await new Promise((resolve) => setTimeout(resolve, 50))
  }
  if (isUnmounted) return
  const assistant = chat.messages.slice(beforeLen).find((m) => m.role === 'assistant')
  const failed = !assistant || Boolean(assistant.error)
  if (!failed) {
    clearDraft(oldScope)
    clearDraft(currentScopeKey.value)
    inputText.value = ''
  }
  scrollToBottom()
}

async function handleSendAction() {
  if (chat.isStreaming || isScanningReceipt.value || !isOnline.value) return
  const img = attachedImage.value
  if (!img) {
    await send()
    return
  }
  const rawText = inputText.value.trim()
  const oldScope = currentScopeKey.value
  if (draftTimer) {
    clearTimeout(draftTimer)
    draftTimer = null
  }
  /* 发送前保留 attachedImage: 发送失败时图片附件不丢失, 用户可直接重发 */
  const payload = prepareMultimodalPayload(img, rawText)
  if (isUnmounted) return
  const beforeLen = chat.messages.length
  await chat.sendMessage(payload.content, { images: payload.images })
  while (chat.isStreaming) {
    if (isUnmounted) return
    await new Promise((resolve) => setTimeout(resolve, 50))
  }
  if (isUnmounted) return
  const assistant = chat.messages.slice(beforeLen).find((m) => m.role === 'assistant')
  const failed = !assistant || Boolean(assistant.error)
  if (!failed) {
    attachedImage.value = null
    clearDraft(oldScope)
    clearDraft(currentScopeKey.value)
    inputText.value = ''
  }
  scrollToBottom()
}

onMounted(async () => {
  try {
    await Promise.allSettled([
      chat.fetchSessions(),
      chat.fetchModels(),
      chat.fetchSettings?.(),
      chat.fetchWorkflowsList?.(),
    ])
  } catch (e) {
    console.error('[ChatMobile] init failed:', e)
  }
  if (isUnmounted) return
  /* 历史消息加载: 哨兵进入滚动容器顶部 200px 内且未触底时拉取下一页 */
  if (loadMoreTrigger.value && listRef.value && typeof IntersectionObserver !== 'undefined') {
    loadMoreObserver = new IntersectionObserver(
      (entries) => {
        const hit = entries.some((en) => en.isIntersecting)
        if (hit && chat.currentSessionId && !chat.isStreaming && !chat.loadingMoreMessages) {
          void chat.loadMoreMessages()
        }
      },
      { root: listRef.value, rootMargin: '200px 0px 0px 0px' },
    )
    loadMoreObserver.observe(loadMoreTrigger.value)
  }
  inputText.value = loadDraft(currentScopeKey.value)
  scrollToBottom()
})

onBeforeUnmount(() => {
  isUnmounted = true
  try {
    flushDraft()
  } catch {
    // 确保草稿持久化异常不阻断中止流式响应
  }
  chat.abortCurrentStream()
  loadMoreObserver?.disconnect()
  loadMoreObserver = null
})
</script>

<style scoped>
.chat-mobile {
  display: flex;
  flex-direction: column;
  height: 100%;
  min-height: 0;
}
.chat-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-shrink: 0;
  padding: 8px 12px;
  border-bottom: 1px solid var(--mf-border);
  gap: 8px;
}
.chat-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-primary);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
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
.mobile-workflow-wrap {
  padding: 4px 10px 0;
  flex-shrink: 0;
}
.input-bar {
  flex-shrink: 0;
  display: flex;
  flex-direction: column;
  gap: 8px;
  padding: 8px 12px;
  border-top: 1px solid var(--mf-border);
  background: var(--mf-surface);
}
.offline-hint {
  font-size: 11px;
  color: var(--mf-warning);
}
.attachment-pill {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 6px 8px;
  border-radius: 8px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
}
.attachment-thumb {
  width: 34px;
  height: 34px;
  border-radius: 6px;
  object-fit: cover;
  flex-shrink: 0;
}
.attachment-meta {
  flex: 1;
  min-width: 0;
  display: flex;
  flex-direction: column;
}
.attachment-name {
  font-size: 12px;
  color: var(--mf-text-main);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.attachment-size {
  font-size: 11px;
  color: var(--mf-text-muted);
}
.attachment-remove-btn {
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  cursor: pointer;
  padding: 4px;
}
.input-field {
  width: 100%;
  box-sizing: border-box;
  resize: none;
  border-radius: 8px;
  padding: 8px 10px;
  background: var(--mf-surface-muted);
  color: var(--mf-text-primary);
  border: 1px solid var(--mf-border);
  font-size: 14px;
}
.input-actions-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}
.input-tools-left {
  display: flex;
  align-items: center;
  gap: 6px;
}
.tool-pill-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 5px 10px;
  border-radius: 999px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-muted);
  color: var(--mf-text-muted);
  font-size: 12px;
  cursor: pointer;
}
.tool-pill-btn.active {
  color: var(--mf-primary);
  border-color: var(--mf-primary-border);
  background: var(--mf-primary-light);
}
.session-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 0 12px;
}
.session-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 11px 8px;
  border-bottom: 1px solid var(--mf-border);
  font-size: 13px;
  cursor: pointer;
}
.session-title {
  flex: 1;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.session-item.active {
  color: var(--mf-primary);
  font-weight: 600;
}
.session-item-actions {
  display: flex;
  align-items: center;
  gap: 4px;
  flex-shrink: 0;
}
.session-act-btn {
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  padding: 4px 6px;
  cursor: pointer;
  font-size: 14px;
}
.session-act-btn.danger {
  color: var(--mf-danger);
}
.session-empty {
  padding: 24px 0;
  text-align: center;
  color: var(--mf-text-secondary);
  font-size: 13px;
}
</style>
