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
import { ref, nextTick, watch, computed } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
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
import { useChatPageLifecycle } from '@/composables/chat/useChatPageLifecycle'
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

let triggerSend: () => void = () => {}
let triggerStop: () => void = () => {}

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
  onSend: () => triggerSend(),
  onStop: () => triggerStop(),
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

const {
  exportToMarkdown,
  copyAllChat,
  copyText,
  selectSession,
  handleNewChat,
  handleClearChat,
  handleQuickPrompt,
  handleSend,
  handleRegenerate,
  handleStop,
  startEdit,
  cancelEdit,
  confirmEdit,
  handleRetryMessage,
} = useChatPageLifecycle({
  chat,
  t,
  router,
  inputText,
  attachedImage,
  isScanningReceipt,
  prepareMultimodalPayload,
  adjustTextareaHeight,
  loadDraft,
  textareaRef,
  messagesRef,
  autoStickToBottom,
  showScrollBottomBtn,
  scrollToBottom,
  updateMessagesBottomPadding,
  setupInputAreaObserver,
  setupContainerResizeObserver,
  setupInfiniteScroll,
  checkPanelMode,
  loadPanelWidth,
  syncLatestAssistantMessage,
  resetPanel,
  loadEntities,
  showSidebar,
  isSidebarDrawer,
  isMobile,
  loadingSessions,
  loadingMessages,
  editingUserIdx,
  editDraft,
})

triggerSend = handleSend
triggerStop = handleStop

const lastMessageId = computed(() => {
  const msgs = chat.messages
  return msgs.length > 0 ? (msgs[msgs.length - 1]?.id ?? null) : null
})

watch(lastMessageId, (id, prevId) => {
  if (id === null || id === prevId) return
  autoStickToBottom.value = true
  nextTick(() => scrollToBottom(false))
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
