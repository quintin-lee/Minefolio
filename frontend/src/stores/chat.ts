/**
 * @file AI 智能财务助理与工作流对话状态管理 Store
 * @description 管理多轮 AI 对话会话、流式打字机渲染 (SSE Smooth Typing Buffer)、历史消息分页加载、智能财务工作流调度与卡片交互
 */

// frontend/src/stores/chat.ts
import { defineStore } from 'pinia'
import { ref, computed } from 'vue'
import type { AiMessage, AiSession, AiModelOption, AiSettings, AiPrivacyMode } from '@/api/ai'
import type { WorkflowDef, WorkflowRunState } from '@/types'
import { createChatSessionActions } from '@/composables/chat/useChatSessionActions'
import { createChatStreamActions } from '@/stores/chat-stream'

/**
 * AI 对话与智能工作流 Pinia Store
 */
export const useChatStore = defineStore('chat', () => {
  const sessions = ref<AiSession[]>([])
  const currentSessionId = ref<number | null>(null)
  const messages = ref<AiMessage[]>([])
  const isStreaming = ref(false)
  const currentModel = ref('')
  const currentProvider = ref('')
  const availableModels = ref<AiModelOption[]>([])
  const settings = ref<AiSettings | null>(null)
  const workflows = ref<WorkflowDef[]>([])
  const activeWorkflow = ref<WorkflowRunState | null>(null)

  const PINNED_STORAGE_KEY = 'minefolio_pinned_workflows'
  const DEFAULT_PINNED_IDS = [
    'wf_monthly_review',
    'wf_portfolio_rebalance',
    'wf_payday_split',
    'wf_budget_guard',
  ]
  const pinnedWorkflowIds = ref<string[]>(
    (() => {
      try {
        const raw = localStorage.getItem(PINNED_STORAGE_KEY)
        return raw ? JSON.parse(raw) : DEFAULT_PINNED_IDS
      } catch {
        return DEFAULT_PINNED_IDS
      }
    })(),
  )

  function togglePinWorkflow(id: string) {
    const idx = pinnedWorkflowIds.value.indexOf(id)
    if (idx >= 0) {
      pinnedWorkflowIds.value.splice(idx, 1)
    } else {
      pinnedWorkflowIds.value.push(id)
    }
    localStorage.setItem(PINNED_STORAGE_KEY, JSON.stringify(pinnedWorkflowIds.value))
  }

  const PINNED_SESSIONS_STORAGE_KEY = 'minefolio_pinned_sessions'
  const pinnedSessionIds = ref<number[]>(
    (() => {
      try {
        const raw = localStorage.getItem(PINNED_SESSIONS_STORAGE_KEY)
        if (!raw) return []
        const parsed = JSON.parse(raw)
        return Array.isArray(parsed)
          ? parsed.filter((id): id is number => typeof id === 'number' && Number.isFinite(id))
          : []
      } catch {
        return []
      }
    })(),
  )

  function isSessionPinned(id: number): boolean {
    return pinnedSessionIds.value.includes(id)
  }

  function togglePinSession(id: number) {
    const idx = pinnedSessionIds.value.indexOf(id)
    if (idx >= 0) {
      pinnedSessionIds.value.splice(idx, 1)
    } else {
      pinnedSessionIds.value.push(id)
    }
    try {
      localStorage.setItem(PINNED_SESSIONS_STORAGE_KEY, JSON.stringify(pinnedSessionIds.value))
    } catch {
      // ignore localStorage quota errors
    }
  }

  const messageTotal = ref(0)
  const loadedMessagePage = ref(1)
  const loadingMoreMessages = ref(false)
  const enableTypewriterBuffer = ref(true)

  const THINKING_STORAGE_KEY = 'minefolio_chat_enable_thinking'
  const enableThinking = ref<boolean>(
    (() => {
      try {
        const saved = localStorage.getItem(THINKING_STORAGE_KEY)
        return saved !== null ? saved === 'true' : true
      } catch {
        return true
      }
    })(),
  )

  function toggleThinking() {
    enableThinking.value = !enableThinking.value
    try {
      localStorage.setItem(THINKING_STORAGE_KEY, String(enableThinking.value))
    } catch {
      // ignore
    }
  }

  const PRIVACY_STORAGE_KEY = 'minefolio_ai_privacy_mode'
  const PRIVACY_RANK: Record<AiPrivacyMode, number> = {
    full: 0,
    quantized: 1,
    ratio_only: 2,
  }

  function parsePrivacyMode(val: unknown): AiPrivacyMode {
    if (val === 'ratio_only' || val === 'quantized' || val === 'full') {
      return val
    }
    return 'full'
  }

  const privacyMode = ref<AiPrivacyMode>(
    (() => {
      try {
        return parsePrivacyMode(localStorage.getItem(PRIVACY_STORAGE_KEY))
      } catch {
        return 'full'
      }
    })(),
  )

  const serverPrivacyMode = ref<AiPrivacyMode>('full')

  const effectivePrivacyMode = computed<AiPrivacyMode>(() => {
    return PRIVACY_RANK[serverPrivacyMode.value] >= PRIVACY_RANK[privacyMode.value]
      ? serverPrivacyMode.value
      : privacyMode.value
  })

  const isRatioOnlyLockedByServer = computed(() => serverPrivacyMode.value === 'ratio_only')

  function setPrivacyMode(mode: AiPrivacyMode) {
    privacyMode.value = parsePrivacyMode(mode)
    try {
      localStorage.setItem(PRIVACY_STORAGE_KEY, privacyMode.value)
    } catch {
      // ignore
    }
  }

  function setServerPrivacyMode(mode: AiPrivacyMode) {
    serverPrivacyMode.value = parsePrivacyMode(mode)
  }

  function toggleRatioOnlyMode() {
    if (isRatioOnlyLockedByServer.value) {
      return
    }
    setPrivacyMode(privacyMode.value === 'ratio_only' ? 'full' : 'ratio_only')
  }

  let abortCurrentStreamFn: (resetStreaming?: boolean) => void = () => {}

  const sessionActions = createChatSessionActions({
    sessions,
    currentSessionId,
    messages,
    isStreaming,
    currentModel,
    currentProvider,
    availableModels,
    settings,
    messageTotal,
    loadedMessagePage,
    loadingMoreMessages,
    pinnedSessionIds,
    pinnedWorkflowIds,
    defaultPinnedWorkflowIds: DEFAULT_PINNED_IDS,
    pinnedSessionsStorageKey: PINNED_SESSIONS_STORAGE_KEY,
    activeWorkflow,
    workflows,
    enableTypewriterBuffer,
    parsePrivacyMode,
    setServerPrivacyMode,
    resetPrefs: () => {
      privacyMode.value = 'full'
      serverPrivacyMode.value = 'full'
      enableThinking.value = true
      try {
        localStorage.removeItem(PRIVACY_STORAGE_KEY)
        localStorage.removeItem(THINKING_STORAGE_KEY)
      } catch {
        // ignore
      }
    },
    abortCurrentStream: (resetStreaming = true) => abortCurrentStreamFn(resetStreaming),
  })

  const streamActions = createChatStreamActions({
    sessions,
    currentSessionId,
    messages,
    isStreaming,
    currentModel,
    currentProvider,
    workflows,
    activeWorkflow,
    enableTypewriterBuffer,
    enableThinking,
    effectivePrivacyMode,
    ensureNewSession: sessionActions.ensureNewSession,
  })
  abortCurrentStreamFn = streamActions.abortCurrentStream

  return {
    sessions,
    currentSessionId,
    messages,
    isStreaming,
    currentModel,
    currentProvider,
    availableModels,
    settings,
    workflows,
    activeWorkflow,
    pinnedWorkflowIds,
    pinnedSessionIds,
    isSessionPinned,
    togglePinSession,
    fetchSessions: sessionActions.fetchSessions,
    fetchModels: sessionActions.fetchModels,
    fetchSettings: sessionActions.fetchSettings,
    fetchWorkflowsList: streamActions.fetchWorkflowsList,
    createNewSession: sessionActions.createNewSession,
    selectSession: sessionActions.selectSession,
    deleteSessionById: sessionActions.deleteSessionById,
    renameSession: sessionActions.renameSession,
    sendMessage: streamActions.sendMessage,
    regenerateLastMessage: streamActions.regenerateLastMessage,
    editAndResend: streamActions.editAndResend,
    runWorkflow: streamActions.runWorkflow,
    switchModel: sessionActions.switchModel,
    abortCurrentStream: streamActions.abortCurrentStream,
    clearMessages: sessionActions.clearMessages,
    clearCurrentSession: sessionActions.clearCurrentSession,
    resetState: sessionActions.resetState,
    setModel: sessionActions.setModel,
    loadMoreMessages: sessionActions.loadMoreMessages,
    togglePinWorkflow,
    stageWorkflow: streamActions.stageWorkflow,
    cancelStagedWorkflow: streamActions.cancelStagedWorkflow,
    startStagedWorkflow: streamActions.startStagedWorkflow,
    messageTotal,
    loadedMessagePage,
    loadingMoreMessages,
    enableTypewriterBuffer,
    enableThinking,
    toggleThinking,
    privacyMode,
    serverPrivacyMode,
    effectivePrivacyMode,
    isRatioOnlyLockedByServer,
    setPrivacyMode,
    setServerPrivacyMode,
    toggleRatioOnlyMode,
  }
})
