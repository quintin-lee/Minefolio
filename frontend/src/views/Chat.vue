<template>
  <div class="chat-page">
    <div class="chat-layout">
      <!-- Sidebar overlay backdrop (mobile & tablet drawer) -->
      <div
        v-if="showSidebar && isSidebarDrawer"
        class="sidebar-overlay"
        @click="showSidebar = false"
      ></div>

      <!-- Sidebar: session list -->
      <ChatSidebar
        :show-sidebar="showSidebar"
        :loading-sessions="loadingSessions"
        @close="showSidebar = false"
        @new-chat="handleNewChat"
        @select-session="selectSession"
        @export-current="exportToMarkdown"
      />

      <!-- Main chat area -->
      <main class="chat-main">
        <!-- Integrated Chat Toolbar -->
        <ChatHeaderBar
          :show-sidebar="showSidebar"
          :panel-visible="panelVisible"
          :panel-items-count="panelItems.length"
          :session-metrics="sessionMetrics"
          @open-sidebar="showSidebar = true"
          @toggle-panel="panelVisible = !panelVisible"
          @open-memory="memoryDrawerVisible = true"
          @new-chat="handleNewChat"
          @export-markdown="exportToMarkdown"
          @copy-all="copyAllChat"
          @clear-chat="handleClearChat"
          @go-to-traces="goToTraces"
          @stop="handleStop"
        />

        <!-- Messages stream container -->
        <div class="messages-container">
          <div
            ref="messagesRef"
            v-loading="loadingMessages"
            class="messages"
            role="log"
            aria-live="polite"
            :aria-label="t('viewsAi.chat.messagesAriaLabel')"
            @scroll.passive="handleScroll"
            @wheel.passive="handleWheel"
            @touchstart.passive="handleTouchStart"
            @touchmove.passive="handleTouchMove"
          >
            <!-- Load more trigger (invisible sentinel at top) -->
            <div ref="loadMoreTrigger" class="load-more-sentinel"></div>
            <div v-if="chat.loadingMoreMessages" class="load-more-spinner">
              <span class="spinner-dot"></span><span class="spinner-dot"></span
              ><span class="spinner-dot"></span>
            </div>
            <!-- Empty state: Quick prompts -->
            <PromptStarters v-if="chat.messages.length === 0" @select="handleQuickPrompt" />

            <!-- Message list -->
            <template v-else>
              <div
                v-for="(msg, idx) in chat.messages"
                :key="msg.id"
                :ref="
                  (el) => {
                    if (idx === chat.messages.length - 1) onLastMessageRef(el as HTMLElement | null)
                  }
                "
                v-memo="[
                  msg.content,
                  msg.thinking_content || '',
                  msg.role,
                  msg.images?.length || 0,
                  idx === chat.messages.length - 1 ? 1 : 0,
                  chat.isStreaming ? 1 : 0,
                  editingUserIdx === idx ? editDraft : null,
                  msg.workflowData?.status || '',
                  msg.workflowData?.progress ?? -1,
                  msg.workflowData?.steps?.map((s) => s.status).join(',') || '',
                  msg.tool_calls?.length || 0,
                  msg.tool_calls
                    ?.map((tc) => `${tc.name}:${tc.args?.length || 0}:${tc.result?.length || 0}`)
                    .join(',') || '',
                  msg.workflowConfig ? 1 : 0,
                  msg.error || '',
                  msg.usage?.total_tokens ?? -1,
                  extractedSegmentIdMap[msg.id]?.join(',') || '',
                  idx === chat.messages.length - 1
                    ? followUpSuggestions.map((s) => s.text).join('|')
                    : '',
                  msg.memory_refs?.length ?? 0,
                  chat.enableTypewriterBuffer ? 1 : 0,
                ]"
                class="message-row"
                :class="[
                  msg.role,
                  { 'streaming-active-row': chat.isStreaming && idx === chat.messages.length - 1 },
                ]"
              >
                <ChatMessageItem
                  :msg="msg"
                  :is-last="idx === chat.messages.length - 1"
                  :is-global-streaming="chat.isStreaming"
                  :is-row-streaming="
                    chat.isStreaming && idx === chat.messages.length - 1 && msg.role === 'assistant'
                  "
                  :is-editing="editingUserIdx === idx"
                  :edit-draft="editDraft"
                  :enable-buffer="chat.enableTypewriterBuffer"
                  :extracted-item-ids="extractedSegmentIdMap[msg.id] || []"
                  :follow-up-suggestions="followUpSuggestions"
                  @update:edit-draft="editDraft = $event"
                  @start-edit="startEdit(idx, $event)"
                  @cancel-edit="cancelEdit"
                  @confirm-edit="confirmEdit(idx)"
                  @copy="copyText"
                  @regenerate="handleRegenerate"
                  @retry="handleRetryMessage"
                  @open-panel-item="handleOpenPanelItem"
                  @entity-hover="handleEntityHover"
                  @entity-leave="handleEntityLeave"
                  @entity-click="handleEntityClick"
                  @action-executed="handleActionExecuted(msg, $event)"
                  @select-followup="handleSelectFollowup"
                />
              </div>
            </template>
          </div>

          <button
            v-show="chat.messages.length > 0 && showScrollBottomBtn"
            ref="scrollBtnRef"
            class="scroll-bottom-btn"
            :class="{ 'has-new-stream': chat.isStreaming }"
            :title="t('viewsAi.chat.scrollBottom')"
            @click="forceScrollToBottom"
          >
            <span v-if="chat.isStreaming" class="btn-streaming-dot"></span>
            <Icon icon="ph:arrow-down-bold" />
            <span>{{
              chat.isStreaming
                ? t('viewsAi.chat.scrollBottomNewStream')
                : t('viewsAi.chat.scrollBottom')
            }}</span>
          </button>
        </div>

        <!-- Input Area -->
        <div ref="inputAreaRef" class="chat-input-area">
          <ChatComposer
            ref="composerRef"
            v-model:input-text="inputText"
            v-model:is-drag-over="isDragOver"
            v-model:show-slash-menu="showSlashMenu"
            v-model:show-mention-menu="showMentionMenu"
            :attached-image="attachedImage"
            :is-scanning-receipt="isScanningReceipt"
            :is-workflow-collapsed="isWorkflowCollapsed"
            :slash-query="slashQuery"
            :mention-query="mentionQuery"
            :is-streaming="chat.isStreaming"
            :enable-thinking="chat.enableThinking"
            @paste="handlePaste"
            @drop="handleDrop"
            @file-select="handleFileSelect"
            @remove-attachment="removeAttachment"
            @toggle-thinking="chat.toggleThinking()"
            @send="handleSend"
            @stop="handleStop"
            @input="handleInput"
            @keydown="handleTextareaKeyDown"
            @select-workflow="handleSelectWorkflow"
            @select-mention="handleSelectMention"
          />
        </div>
      </main>

      <!-- Panel Overlay Backdrop (Tablet drawer mode) -->
      <div
        v-if="panelOverlay && panelVisible && !isMobile"
        class="panel-overlay-backdrop"
        @click="panelVisible = false"
      ></div>

      <!-- Analysis Result Panel (Desktop & Tablet) -->
      <AnalysisPanel
        v-if="!isMobile"
        :visible="panelVisible"
        :items="panelItems"
        :active-tab-id="activeTabId"
        :overlay="panelOverlay"
        :width="panelWidth"
        @close="panelVisible = false"
        @update:active-tab-id="(id) => (activeTabId = id)"
        @remove-tab="handleRemovePanelTab"
        @resize-start="startPanelResize"
        @action-executed="handlePanelActionExecuted"
      />

      <!-- Mobile Bottom Sheet Drawer for Analysis Panel -->
      <el-drawer
        v-if="isMobile"
        v-model="panelVisible"
        direction="btt"
        size="82%"
        :with-header="false"
        class="analysis-mobile-drawer"
        append-to-body
      >
        <div class="mobile-drawer-sheet">
          <div class="drawer-drag-handle-bar" @click="panelVisible = false">
            <div class="drawer-drag-indicator"></div>
          </div>
          <AnalysisPanel
            :visible="true"
            :items="panelItems"
            :active-tab-id="activeTabId"
            :overlay="false"
            width="100%"
            @close="panelVisible = false"
            @update:active-tab-id="(id) => (activeTabId = id)"
            @remove-tab="handleRemovePanelTab"
            @action-executed="handlePanelActionExecuted"
          />
        </div>
      </el-drawer>

      <!-- Global Financial Entity Popover -->
      <FinancialEntityPopover
        :visible="popoverVisible"
        :target-rect="popoverTargetRect"
        :detail="popoverDetail"
        :collision="popoverCollision"
        @close="popoverVisible = false"
        @mouseenter="clearPopoverLeaveTimer"
        @mouseleave="handleEntityLeave"
        @navigate="handlePopoverNavigate"
      />
      <el-drawer
        v-model="memoryDrawerVisible"
        :title="t('viewsAi.chat.memoryDrawerTitle')"
        size="460px"
        append-to-body
      >
        <AiMemoryManager />
      </el-drawer>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted, onUnmounted, nextTick, watch, computed } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useChatStore } from '@/stores/chat'
import { useI18n } from '@/composables/useI18n'
import { receiptsApi } from '@/api/receipts'
import type { AiMessage } from '@/api/ai'
import ChatSidebar from '@/components/chat/ChatSidebar.vue'
import ChatHeaderBar from '@/components/chat/ChatHeaderBar.vue'
import ChatComposer from '@/components/chat/ChatComposer.vue'
import ChatMessageItem from '@/components/chat/ChatMessageItem.vue'
import PromptStarters from '@/components/PromptStarters.vue'
import FinancialEntityPopover from '@/components/FinancialEntityPopover.vue'
import AnalysisPanel from '@/components/AnalysisPanel.vue'
import AiMemoryManager from '@/components/settings/AiMemoryManager.vue'
import { useChatEntityPopover } from '@/composables/chat/useChatEntityPopover'
import { useChatAttachments } from '@/composables/chat/useChatAttachments'
import { useChatAnalysisPanel } from '@/composables/chat/useChatAnalysisPanel'
import { useChatInputController } from '@/composables/chat/useChatInputController'
import { useChatScrollController } from '@/composables/chat/useChatScrollController'
import { buildTranscriptMarkdown, downloadMarkdownFile } from '@/composables/chat/useChatExport'
import { localToday } from '@/utils/format'
import { isMobileMode } from '@/utils/http'
import { markMessageActionExecuted, markPanelItemsActionExecuted } from '@/utils/chat-action-state'

const { t } = useI18n()
const router = useRouter()
const chat = useChatStore()
const memoryDrawerVisible = ref(false)
const composerRef = ref<InstanceType<typeof ChatComposer> | null>(null)

function goToTraces() {
  if (isMobileMode()) {
    ElMessage.info(t('viewsAi.chat.tracesDesktopOnly'))
    return
  }
  router.push('/ai-traces')
}

const {
  loadEntities,
  popoverVisible,
  popoverTargetRect,
  popoverDetail,
  popoverCollision,
  clearPopoverLeaveTimer,
  closePopover,
  handleEntityHover,
  handleEntityLeave,
  handleEntityClick,
  handlePopoverNavigate,
} = useChatEntityPopover({
  onNavigate: (payload) => {
    router.push({
      path: isMobileMode() ? '/m/assets' : '/assets',
      query: payload.type === 'asset' ? { asset_id: payload.id } : { account_id: payload.id },
    })
  },
})

function handlePanelActionExecuted(payload: { messageId?: number; draftToken: string }) {
  markPanelItemsActionExecuted(panelItems.value, payload.draftToken, payload.messageId)
  const msg = payload.messageId
    ? chat.messages.find((m) => m.id === payload.messageId)
    : chat.messages.find((m) => payload.draftToken && m.content?.includes(payload.draftToken))
  if (msg) {
    markMessageActionExecuted(msg, payload.draftToken)
  }
}

function handleActionExecuted(msg: AiMessage, payload: { draftToken: string }) {
  if (!payload?.draftToken) return
  markMessageActionExecuted(msg, payload.draftToken)
  markPanelItemsActionExecuted(panelItems.value, payload.draftToken, msg?.id)
}

const {
  attachedImage,
  isDragOver,
  isScanningReceipt,
  handlePaste,
  handleDrop,
  handleFileSelect,
  removeAttachment,
  prepareMultimodalPayload,
} = useChatAttachments({
  scanReceipt: (payload, scanOptions) => receiptsApi.scan(payload, scanOptions),
})

const {
  inputText,
  textareaRef,
  slashMenuRef,
  showSlashMenu,
  slashQuery,
  mentionMenuRef,
  showMentionMenu,
  mentionQuery,
  isWorkflowCollapsed,
  followUpSuggestions,
  adjustTextareaHeight,
  loadDraft,
  handleInput,
  handleTextareaKeyDown,
  handleSelectMention,
  handleSelectWorkflow,
  handleSelectFollowup,
} = useChatInputController({
  chat,
  attachedImage,
  onSend: () => handleSend(),
  onStop: () => handleStop(),
})

watch(
  () =>
    [
      composerRef.value,
      composerRef.value?.textareaRef,
      composerRef.value?.slashMenuRef,
      composerRef.value?.mentionMenuRef,
    ] as const,
  ([comp]) => {
    textareaRef.value = comp?.textareaRef ?? null
    slashMenuRef.value = comp?.slashMenuRef ?? null
    mentionMenuRef.value = comp?.mentionMenuRef ?? null
  },
  { immediate: true },
)

const sessionMetrics = computed(() => {
  let totalTokens = 0
  let totalCostUsd = 0
  for (const m of chat.messages) {
    if (m.usage) {
      totalTokens += m.usage.total_tokens || 0
      totalCostUsd += m.usage.cost_usd || 0
    }
  }
  return { totalTokens, totalCostUsd, msgCount: chat.messages.length }
})

const {
  messagesRef,
  scrollBtnRef,
  loadMoreTrigger,
  inputAreaRef,
  autoStickToBottom,
  showScrollBottomBtn,
  scrollToBottom,
  forceScrollToBottom,
  handleScroll,
  handleWheel,
  handleTouchStart,
  handleTouchMove,
  onLastMessageRef,
  updateMessagesBottomPadding,
  setupInputAreaObserver,
  setupContainerResizeObserver,
  setupInfiniteScroll,
} = useChatScrollController({ chat, closePopover })

const showSidebar = ref(typeof window !== 'undefined' ? window.innerWidth > 1024 : true)
const isSidebarDrawer = ref(typeof window !== 'undefined' ? window.innerWidth <= 1024 : false)
const loadingSessions = ref(false)
const loadingMessages = ref(false)
const editingUserIdx = ref<number | null>(null)
const editDraft = ref('')
const isMobile = ref(typeof window !== 'undefined' ? window.innerWidth < 768 : false)

const {
  panelVisible,
  panelItems,
  activeTabId,
  panelOverlay,
  panelWidth,
  loadPanelWidth,
  startPanelResize,
  checkPanelMode,
  extractedSegmentIdMap,
  handleOpenPanelItem,
  handleRemovePanelTab,
  syncLatestAssistantMessage,
  resetPanel,
} = useChatAnalysisPanel({
  messages: () => chat.messages,
  isMobile,
})

function checkMobile() {
  const wasDrawer = isSidebarDrawer.value
  isSidebarDrawer.value = window.innerWidth <= 1024
  if (!wasDrawer && isSidebarDrawer.value) {
    showSidebar.value = false
  }
  isMobile.value = window.innerWidth < 768
  updateMessagesBottomPadding()
  checkPanelMode()
}

function formatChatMarkdown(): string {
  const session = chat.sessions.find((s) => s.id === chat.currentSessionId)
  return buildTranscriptMarkdown({
    title: session?.title,
    sessionId: chat.currentSessionId,
    model: chat.currentModel,
    provider: chat.currentProvider,
    messages: chat.messages,
  })
}

function exportToMarkdown() {
  if (chat.messages.length === 0) {
    ElMessage.info(t('viewsAi.chat.noExportContent'))
    return
  }
  downloadMarkdownFile(`Minefolio-AI-Chat-${localToday()}.md`, formatChatMarkdown())
  ElMessage.success(t('viewsAi.chat.exportSuccess'))
}

async function copyAllChat() {
  if (chat.messages.length === 0) {
    ElMessage.info(t('viewsAi.chat.noCopyContent'))
    return
  }
  const md = formatChatMarkdown()
  try {
    await navigator.clipboard.writeText(md)
    ElMessage.success(t('viewsAi.chat.copyAllSuccess'))
  } catch {
    ElMessage.error(t('viewsAi.chat.copyAllFailed'))
  }
}

async function copyText(text: string) {
  try {
    await navigator.clipboard.writeText(text)
    ElMessage.success(t('viewsAi.chat.copySuccess'))
  } catch {
    ElMessage.error(t('viewsAi.chat.copyFailed'))
  }
}

async function fetchSessions() {
  loadingSessions.value = true
  try {
    await chat.fetchSessions()
  } catch {
    ElMessage.error(t('viewsAi.chat.fetchSessionsFailed'))
  } finally {
    loadingSessions.value = false
  }
}

async function fetchModels() {
  try {
    await chat.fetchModels()
  } catch {
    /* optional */
  }
}

async function fetchSettings() {
  try {
    await chat.fetchSettings()
  } catch {
    /* optional */
  }
}

let selectSessionSeq = 0

async function selectSession(id: number) {
  const seq = ++selectSessionSeq
  loadingMessages.value = true
  try {
    await chat.selectSession(id)
    if (seq !== selectSessionSeq) return
    autoStickToBottom.value = true
    showScrollBottomBtn.value = false
    nextTick(() => scrollToBottom(false))
  } finally {
    if (seq === selectSessionSeq) {
      loadingMessages.value = false
    }
  }
}

function handleNewChat() {
  chat.clearCurrentSession()
  inputText.value = ''
  adjustTextareaHeight()
  nextTick(() => {
    if (messagesRef.value) messagesRef.value.scrollTop = 0
  })
}

async function handleClearChat() {
  try {
    await ElMessageBox.confirm(
      t('viewsAi.chat.clearConfirmMessage'),
      t('viewsAi.chat.clearConfirmTitle'),
      { type: 'warning' },
    )
    chat.clearMessages()
  } catch {
    /* cancelled */
  }
}

function handleQuickPrompt(promptText: string) {
  inputText.value = promptText
  handleSend()
}

async function handleSend() {
  if (chat.isStreaming || isScanningReceipt.value) return
  const rawText = inputText.value.trim()
  if (rawText.length > 2000) {
    ElMessage.warning(t('viewsAi.chat.inputTooLong'))
    return
  }
  const img = attachedImage.value
  if (!rawText && !img) return

  inputText.value = ''
  attachedImage.value = null
  adjustTextareaHeight()
  autoStickToBottom.value = true
  showScrollBottomBtn.value = false
  nextTick(() => scrollToBottom(false))

  const payload = img
    ? prepareMultimodalPayload(img, rawText)
    : { content: rawText, images: undefined }

  try {
    if (payload.images) {
      await chat.sendMessage(payload.content, { images: payload.images })
    } else {
      await chat.sendMessage(payload.content)
    }
  } catch (err) {
    console.error('[chat] sendMessage failed', err)
  }
  nextTick(() => scrollToBottom(false))
  fetchSessions()
}

async function handleRegenerate() {
  if (chat.isStreaming) return
  autoStickToBottom.value = true
  showScrollBottomBtn.value = false
  await chat.regenerateLastMessage()
  nextTick(() => scrollToBottom(false))
}

function handleStop() {
  if (!chat.isStreaming) return
  chat.abortCurrentStream()
  if (autoStickToBottom.value) {
    nextTick(() => scrollToBottom(false))
  }
}

function startEdit(idx: number, content: string) {
  if (chat.isStreaming) return
  editingUserIdx.value = idx
  editDraft.value = content
}

function cancelEdit() {
  editingUserIdx.value = null
  editDraft.value = ''
}

async function confirmEdit(idx: number) {
  const text = editDraft.value.trim()
  if (!text || chat.isStreaming) return
  editingUserIdx.value = null
  editDraft.value = ''
  autoStickToBottom.value = true
  showScrollBottomBtn.value = false
  await chat.editAndResend(idx, text)
  nextTick(() => scrollToBottom(false))
  fetchSessions()
}

async function handleRetryMessage(msgId: number) {
  const idx = chat.messages.findIndex((m) => m.id === msgId)
  if (idx < 0) return
  let userIdx = -1
  for (let i = idx - 1; i >= 0; i--) {
    if (chat.messages[i]?.role === 'user') {
      userIdx = i
      break
    }
  }
  if (userIdx < 0) {
    ElMessage.error(t('viewsAi.chat.retryUserNotFound'))
  } else {
    const userMsg = chat.messages[userIdx]!
    await chat.editAndResend(userIdx, userMsg.content)
    nextTick(() => scrollToBottom(false))
  }
}

const lastMessageId = computed(() => {
  const msgs = chat.messages
  return msgs.length > 0 ? (msgs[msgs.length - 1]?.id ?? null) : null
})

watch(lastMessageId, (id, prevId) => {
  if (id === null || id === prevId) return
  autoStickToBottom.value = true
  nextTick(() => scrollToBottom(false))
})

watch(
  () => chat.currentSessionId,
  () => {
    resetPanel()
    loadDraft()
    nextTick(() => setupInfiniteScroll())
  },
)

let isUnmounted = false
let scrollStickTimer: ReturnType<typeof setTimeout> | null = null

watch(
  () => chat.isStreaming,
  (streaming, prevStreaming) => {
    if (!streaming && prevStreaming) {
      if (autoStickToBottom.value) {
        nextTick(() => {
          if (isUnmounted) return
          scrollToBottom(false)
          if (scrollStickTimer) {
            clearTimeout(scrollStickTimer)
          }
          scrollStickTimer = setTimeout(() => {
            scrollStickTimer = null
            if (!isUnmounted && autoStickToBottom.value) scrollToBottom(false)
          }, 80)
        })
      }
      const msgs = chat.messages
      if (msgs.length > 0) {
        syncLatestAssistantMessage(msgs[msgs.length - 1])
      }
    }
  },
)

function onGlobalKeydown(e: KeyboardEvent) {
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') {
    if (isMobileMode()) {
      e.preventDefault()
      textareaRef.value?.focus()
    }
  } else if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'n') {
    e.preventDefault()
    handleNewChat()
  } else if (e.key === 'Escape' && chat.isStreaming) {
    handleStop()
  }
}

onMounted(async () => {
  loadPanelWidth()
  checkMobile()
  window.addEventListener('resize', checkMobile)
  window.addEventListener('keydown', onGlobalKeydown)
  loadEntities()
  await Promise.allSettled([fetchSessions(), fetchSettings(), fetchModels()])
  if (isUnmounted) return
  if (!chat.currentModel) {
    if (chat.settings?.default_provider) {
      chat.setModel(chat.currentModel, chat.settings.default_provider)
    }
    if (chat.settings?.default_model) {
      chat.setModel(chat.settings.default_model, chat.currentProvider)
    } else if (chat.availableModels.length > 0) {
      const firstProvider = chat.availableModels[0]!
      const firstModel = firstProvider.models?.[0]
      if (firstModel) {
        chat.setModel(firstModel, firstProvider.provider_id)
      }
    }
  }
  const rawQuerySid =
    router.currentRoute?.value?.query?.session ??
    (typeof window !== 'undefined'
      ? new URLSearchParams(window.location.search).get('session')
      : null)
  const querySid = Number(rawQuerySid)
  if (querySid > 0) {
    await selectSession(querySid)
    if (isUnmounted) return
  } else if (!chat.currentSessionId) {
    handleNewChat()
  }
  loadDraft()
  nextTick(() => {
    if (isUnmounted) return
    scrollToBottom(false)
    setupInfiniteScroll()
    setupInputAreaObserver()
    setupContainerResizeObserver()
    textareaRef.value?.focus()
  })
})

onUnmounted(() => {
  isUnmounted = true
  if (scrollStickTimer) {
    clearTimeout(scrollStickTimer)
    scrollStickTimer = null
  }
  window.removeEventListener('keydown', onGlobalKeydown)
  window.removeEventListener('resize', checkMobile)
  chat.abortCurrentStream()
})
</script>

<style scoped src="@/styles/chat/chat-shell.css"></style>
<style scoped src="@/styles/chat/chat-messages.css"></style>
<style scoped src="@/styles/chat/chat-input.css"></style>

<style scoped>
.message-row.streaming-active-row,
.message-row:last-child {
  content-visibility: visible;
  contain-intrinsic-size: auto;
}
</style>
