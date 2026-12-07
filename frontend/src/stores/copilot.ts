import { defineStore } from 'pinia'
import { computed, ref } from 'vue'
import { useChatStore } from '@/stores/chat'

export type CopilotPageKey =
  | 'dashboard'
  | 'assets'
  | 'asset_detail'
  | 'holdings'
  | 'transactions'
  | 'daily_expenses'
  | 'plans'
  | 'reports'
  | 'market'
  | 'categories'
  | 'news'

export type CopilotEntityType = 'asset' | 'account' | 'category' | 'tag' | 'ledger' | 'plan'

export interface AiPageContext {
  page_key: CopilotPageKey
  entity_type?: CopilotEntityType
  entity_id?: number
  month?: string
  date_from?: string
  date_to?: string
  tab?: string
  filters?: {
    asset_type?: string
    tx_type?: 'income' | 'expense' | ''
    period?: string
    account_id?: number
    category_id?: number
    tag_id?: number
    keyword?: string
  }
}

export interface CopilotSuggestion {
  id: string
  label: string
  mode: 'send' | 'prefill' | 'workflow'
  prompt?: string
  workflowId?: string
  workflowParams?: Record<string, unknown>
}

export interface PageCopilotRegistration {
  context: AiPageContext
  label: string
  suggestions: CopilotSuggestion[]
}

const WIDTH_STORAGE_KEY = 'minefolio_copilot_width'
const DEFAULT_WIDTH = 400
const MIN_WIDTH = 340
const MAX_WIDTH = 560

function readPersistedWidth(): number {
  if (typeof localStorage === 'undefined') return DEFAULT_WIDTH
  const raw = Number(localStorage.getItem(WIDTH_STORAGE_KEY))
  if (!Number.isFinite(raw) || raw <= 0) return DEFAULT_WIDTH
  return Math.min(MAX_WIDTH, Math.max(MIN_WIDTH, Math.round(raw)))
}

export const useCopilotStore = defineStore('copilot', () => {
  const isOpen = ref(false)
  const panelWidth = ref<number>(readPersistedWidth())
  const attachPageContext = ref(true)
  const draftText = ref('')
  const focusSeq = ref(0)

  const pageRegistration = ref<PageCopilotRegistration | null>(null)
  const fallbackRegistration = ref<PageCopilotRegistration | null>(null)
  let activeToken = 0

  const activeRegistration = computed(() => pageRegistration.value ?? fallbackRegistration.value)
  const pageContext = computed(() => activeRegistration.value?.context ?? null)
  const contextLabel = computed(() => activeRegistration.value?.label ?? '')
  const suggestions = computed(() => activeRegistration.value?.suggestions ?? [])

  function open(opts?: { focus?: boolean }) {
    isOpen.value = true
    if (opts?.focus !== false) {
      focusSeq.value++
    }
  }

  function close() {
    isOpen.value = false
  }

  function toggle() {
    if (isOpen.value) {
      close()
    } else {
      open()
    }
  }

  function setPanelWidth(width: number) {
    const clamped = Math.min(MAX_WIDTH, Math.max(MIN_WIDTH, Math.round(width)))
    panelWidth.value = clamped
    if (typeof localStorage !== 'undefined') {
      localStorage.setItem(WIDTH_STORAGE_KEY, String(clamped))
    }
  }

  function setPageRegistration(token: number, reg: PageCopilotRegistration | null) {
    activeToken = token
    pageRegistration.value = reg
  }

  function clearPageRegistration(token: number) {
    if (activeToken === token) {
      pageRegistration.value = null
    }
  }

  function setFallbackRegistration(reg: PageCopilotRegistration | null) {
    fallbackRegistration.value = reg
  }

  function prefillComposer(text: string) {
    draftText.value = text
    open({ focus: true })
  }

  function consumeDraftText(): string {
    const val = draftText.value
    draftText.value = ''
    return val
  }

  async function askWithContext(
    prompt: string,
    options?: { overrideContext?: AiPageContext; newSession?: boolean },
  ) {
    const chat = useChatStore()
    const trimmed = prompt.trim()
    if (!trimmed) return

    open({ focus: true })
    if (chat.isStreaming) {
      draftText.value = trimmed
      return
    }

    if (options?.newSession) {
      await chat.createNewSession()
    }

    attachPageContext.value = true
    const ctxToSend = options?.overrideContext ?? pageContext.value
    await chat.sendMessage(trimmed, {
      pageContext: attachPageContext.value ? ctxToSend : null,
    })
  }

  async function sendFromSidebar(content: string) {
    const chat = useChatStore()
    const trimmed = content.trim()
    if (!trimmed || chat.isStreaming) return
    await chat.sendMessage(trimmed, {
      pageContext: attachPageContext.value ? pageContext.value : null,
    })
  }

  async function runContextualWorkflow(workflowId: string, params?: Record<string, unknown>) {
    const chat = useChatStore()
    open({ focus: false })
    if (chat.isStreaming) return
    await chat.runWorkflow(workflowId, params)
  }

  function triggerSuggestion(s: CopilotSuggestion) {
    if (s.mode === 'workflow' && s.workflowId) {
      return runContextualWorkflow(s.workflowId, s.workflowParams)
    }
    if (s.mode === 'prefill') {
      prefillComposer(s.prompt ?? '')
      return Promise.resolve()
    }
    return askWithContext(s.prompt ?? s.label)
  }

  function reset() {
    isOpen.value = false
    attachPageContext.value = true
    draftText.value = ''
    pageRegistration.value = null
    fallbackRegistration.value = null
    activeToken = 0
  }

  return {
    isOpen,
    panelWidth,
    attachPageContext,
    draftText,
    focusSeq,
    pageContext,
    contextLabel,
    suggestions,
    open,
    close,
    toggle,
    setPanelWidth,
    setPageRegistration,
    clearPageRegistration,
    setFallbackRegistration,
    prefillComposer,
    consumeDraftText,
    askWithContext,
    sendFromSidebar,
    runContextualWorkflow,
    triggerSuggestion,
    reset,
  }
})
