import { nextTick, watch, onMounted, onUnmounted, type Ref } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import { useChatStore } from '@/stores/chat'
import { buildTranscriptMarkdown, downloadMarkdownFile } from '@/composables/chat/useChatExport'
import type { AttachedImageInfo } from '@/composables/chat/useChatAttachments'
import type { AiMessage } from '@/api/ai'
import { localToday } from '@/utils/format'
import { isMobileMode } from '@/utils/http'

interface ChatPageLifecycleOptions {
  chat: ReturnType<typeof useChatStore>
  t: (key: string) => string
  router: ReturnType<typeof useRouter>
  inputText: Ref<string>
  attachedImage: Ref<AttachedImageInfo | null>
  isScanningReceipt: Ref<boolean>
  prepareMultimodalPayload: (
    img: AttachedImageInfo,
    rawText: string,
  ) => { content: string; images?: string[] }
  adjustTextareaHeight: () => void
  loadDraft: () => void
  textareaRef: Ref<HTMLTextAreaElement | null>
  messagesRef: Ref<HTMLElement | null>
  autoStickToBottom: Ref<boolean>
  showScrollBottomBtn: Ref<boolean>
  scrollToBottom: (smooth?: boolean) => void
  updateMessagesBottomPadding: () => void
  setupInputAreaObserver: () => void
  setupContainerResizeObserver: () => void
  setupInfiniteScroll: () => void
  checkPanelMode: () => void
  loadPanelWidth: () => void
  syncLatestAssistantMessage: (lastMsg: AiMessage | undefined) => void
  resetPanel: () => void
  loadEntities: () => void
  showSidebar: Ref<boolean>
  isSidebarDrawer: Ref<boolean>
  isMobile: Ref<boolean>
  loadingSessions: Ref<boolean>
  loadingMessages: Ref<boolean>
  editingUserIdx: Ref<number | null>
  editDraft: Ref<string>
}

export function useChatPageLifecycle(opts: ChatPageLifecycleOptions) {
  const {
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
  } = opts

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

  watch(
    () => chat.currentSessionId,
    () => {
      resetPanel()
      loadDraft()
      nextTick(() => setupInfiniteScroll())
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

  return {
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
  }
}
