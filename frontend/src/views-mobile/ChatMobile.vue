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

    <ChatMobileMessageList
      :messages="chat.messages"
      :is-streaming="chat.isStreaming"
      :loading-more-messages="chat.loadingMoreMessages"
      :has-more-messages="chat.messages.length < chat.messageTotal"
      :enable-typewriter-buffer="chat.enableTypewriterBuffer"
      :can-regenerate="typeof chat.regenerateLastMessage === 'function'"
      @load-more="chat.loadMoreMessages"
      @action-executed="handleActionExecuted"
      @copy-message="copyMessage"
      @regenerate="handleRegenerate"
      @quick-prompt="onQuickPrompt"
    />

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

    <ChatMobileSessionDrawer
      v-model="sessionDrawer"
      :sessions="chat.sessions"
      :current-session-id="chat.currentSessionId"
      :can-rename="typeof chat.renameSession === 'function'"
      :can-delete="typeof chat.deleteSessionById === 'function'"
      @select="selectSession"
      @rename="handleRenameSession"
      @delete="handleDeleteSession"
    />

    <MobileMemoryDrawer v-model="memoryDrawer" :session-id="chat.currentSessionId" />
  </div>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useChatStore } from '@/stores/chat'
import { receiptsApi } from '@/api/receipts'
import { useChatAttachments } from '@/composables/chat/useChatAttachments'
import { loadDraft, saveDraft, clearDraft } from '@/utils/chat-draft'
import { useOnlineStatus } from '@/composables/useOnlineStatus'
import { markMessageActionExecuted } from '@/utils/chat-action-state'
import WorkflowBar from '@/components/WorkflowBar.vue'
import MobileMemoryDrawer from '@/components/mobile/MobileMemoryDrawer.vue'
import ChatMobileMessageList from '@/components/mobile/ChatMobileMessageList.vue'
import ChatMobileSessionDrawer from '@/components/mobile/ChatMobileSessionDrawer.vue'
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
/* 会话切换单调纪元: 流式中切会话/新建时, 旧的异步返回不得清空目标会话草稿 */
let sessionEpoch = 0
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
}

function handleStop() {
  if (!chat.isStreaming) return
  chat.abortCurrentStream()
}

async function handleRenameSession(s: { id: number; title?: string }) {
  try {
    const title = s.title
    if (!title) return
    await chat.renameSession?.(s.id, title)
    ElMessage.success(t('viewsMobileCore.chat.renameSuccess'))
  } catch {
    /* rename failed */
  }
}

async function handleDeleteSession(id: number) {
  try {
    await chat.deleteSessionById?.(id)
    ElMessage.success(t('viewsMobileCore.chat.deleteSuccess'))
  } catch {
    /* delete failed */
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
}

function onQuickPrompt(prompt: string) {
  inputText.value = prompt
}

async function send() {
  const epoch = sessionEpoch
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
    if (isUnmounted || epoch !== sessionEpoch) return
    await new Promise((resolve) => setTimeout(resolve, 50))
  }
  if (isUnmounted || epoch !== sessionEpoch) return
  const assistant = chat.messages.slice(beforeLen).find((m) => m.role === 'assistant')
  const failed = !assistant || Boolean(assistant.error)
  if (!failed) {
    clearDraft(oldScope)
    clearDraft(currentScopeKey.value)
    inputText.value = ''
  }
}

async function handleSendAction() {
  if (chat.isStreaming || isScanningReceipt.value || !isOnline.value) return
  const img = attachedImage.value
  if (!img) {
    await send()
    return
  }
  const epoch = sessionEpoch
  const rawText = inputText.value.trim()
  const oldScope = currentScopeKey.value
  if (draftTimer) {
    clearTimeout(draftTimer)
    draftTimer = null
  }
  /* 发送前保留 attachedImage: 发送失败时图片附件不丢失, 用户可直接重发 */
  const payload = prepareMultimodalPayload(img, rawText)
  if (isUnmounted || epoch !== sessionEpoch) return
  const beforeLen = chat.messages.length
  await chat.sendMessage(payload.content, { images: payload.images })
  while (chat.isStreaming) {
    if (isUnmounted || epoch !== sessionEpoch) return
    await new Promise((resolve) => setTimeout(resolve, 50))
  }
  if (isUnmounted || epoch !== sessionEpoch) return
  const assistant = chat.messages.slice(beforeLen).find((m) => m.role === 'assistant')
  const failed = !assistant || Boolean(assistant.error)
  if (!failed) {
    attachedImage.value = null
    clearDraft(oldScope)
    clearDraft(currentScopeKey.value)
    inputText.value = ''
  }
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
  inputText.value = loadDraft(currentScopeKey.value)
})

onBeforeUnmount(() => {
  isUnmounted = true
  try {
    flushDraft()
  } catch {
    // 确保草稿持久化异常不阻断中止流式响应
  }
  chat.abortCurrentStream()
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
</style>
