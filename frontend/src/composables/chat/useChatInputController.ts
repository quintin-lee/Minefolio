import { computed, nextTick, ref, watch, type Ref } from 'vue'
import type { MentionItem } from '@/components/AssetMentionMenu.vue'
import type WorkflowSlashMenu from '@/components/WorkflowSlashMenu.vue'
import type AssetMentionMenu from '@/components/AssetMentionMenu.vue'
import type { AiMessage } from '@/api/ai'
import type { WorkflowDef } from '@/types'
import { isDirectRunWorkflow } from '@/utils/workflow-meta'

export interface FollowupChip {
  text: string
  icon?: string
}

interface ChatStoreLike {
  currentSessionId: number | null
  isStreaming: boolean
  messages: AiMessage[]
  runWorkflow: (id: string) => unknown
  stageWorkflow: (id: string) => unknown
}

export function useChatInputController(options: {
  chat: ChatStoreLike
  attachedImage: Ref<unknown | null>
  onSend: () => void | Promise<void>
  onStop: () => void
}) {
  const { chat, attachedImage, onSend, onStop } = options
  const DRAFT_PREFIX = 'minefolio:chat:draft:'

  const inputText = ref('')
  const textareaRef = ref<HTMLTextAreaElement | null>(null)
  const slashMenuRef = ref<InstanceType<typeof WorkflowSlashMenu> | null>(null)
  const showSlashMenu = ref(false)
  const slashQuery = ref('')
  const mentionMenuRef = ref<InstanceType<typeof AssetMentionMenu> | null>(null)
  const showMentionMenu = ref(false)
  const mentionQuery = ref('')

  const isWorkflowCollapsed = computed(() => {
    return inputText.value.trim().length > 0 || attachedImage.value !== null
  })

  function adjustTextareaHeight() {
    if (textareaRef.value) {
      textareaRef.value.style.height = 'auto'
      const nextH = Math.min(Math.max(textareaRef.value.scrollHeight, 44), 160)
      textareaRef.value.style.height = `${nextH}px`
    }
  }

  function draftKey(): string {
    return `${DRAFT_PREFIX}${chat.currentSessionId ?? 'new'}`
  }

  function loadDraft() {
    try {
      const v = localStorage.getItem(draftKey())
      inputText.value = v !== null ? v : ''
    } catch {
      /* ignore */
    }
    nextTick(() => adjustTextareaHeight())
  }

  function persistDraft() {
    try {
      localStorage.setItem(draftKey(), inputText.value)
    } catch {
      /* ignore */
    }
  }

  function handleInput() {
    adjustTextareaHeight()
    const text = inputText.value
    const cursor = textareaRef.value?.selectionStart ?? text.length
    const textBeforeCursor = text.slice(0, cursor)

    const slashMatch = textBeforeCursor.match(/(?:^|\s)\/([^\s/]*)$/)
    if (slashMatch) {
      showSlashMenu.value = true
      slashQuery.value = slashMatch[1] ?? ''
      showMentionMenu.value = false
      return
    }
    showSlashMenu.value = false
    slashQuery.value = ''

    const mentionMatch = textBeforeCursor.match(/(?:^|\s)@([^\s@]*)$/)
    if (mentionMatch) {
      showMentionMenu.value = true
      mentionQuery.value = mentionMatch[1] ?? ''
    } else {
      showMentionMenu.value = false
      mentionQuery.value = ''
    }
  }

  function handleTextareaKeyDown(e: KeyboardEvent) {
    if (showSlashMenu.value && slashMenuRef.value) {
      if (slashMenuRef.value.handleKeyDown(e)) return
    }
    if (showMentionMenu.value && mentionMenuRef.value) {
      if (mentionMenuRef.value.handleKeyDown(e)) return
    }
    if (e.key === 'Enter' && !e.shiftKey) {
      e.preventDefault()
      onSend()
    } else if (e.key === 'Escape') {
      if (showSlashMenu.value) {
        showSlashMenu.value = false
      } else if (showMentionMenu.value) {
        showMentionMenu.value = false
      } else {
        onStop()
      }
    }
  }

  function handleSelectMention(item: MentionItem) {
    showMentionMenu.value = false
    const text = inputText.value
    const cursor = textareaRef.value?.selectionStart ?? text.length
    const textBeforeCursor = text.slice(0, cursor)
    const atIdx = textBeforeCursor.lastIndexOf('@')
    if (atIdx >= 0) {
      const replacement = `[@${item.name}] `
      inputText.value = text.slice(0, atIdx) + replacement + text.slice(cursor)
      nextTick(() => {
        adjustTextareaHeight()
        const nextCursor = atIdx + replacement.length
        textareaRef.value?.setSelectionRange(nextCursor, nextCursor)
        textareaRef.value?.focus()
      })
    }
  }

  function handleSelectWorkflow(wf: WorkflowDef) {
    showSlashMenu.value = false
    const text = inputText.value
    const cursor = textareaRef.value?.selectionStart ?? text.length
    const textBeforeCursor = text.slice(0, cursor)
    const slashIdx = textBeforeCursor.lastIndexOf('/')
    if (slashIdx >= 0) {
      inputText.value = (text.slice(0, slashIdx) + text.slice(cursor)).trim()
      nextTick(() => adjustTextareaHeight())
    }
    if (isDirectRunWorkflow(wf.id)) {
      chat.runWorkflow(wf.id)
    } else {
      chat.stageWorkflow(wf.id)
    }
  }

  const followUpSuggestions = computed<FollowupChip[]>(() => {
    if (chat.isStreaming || chat.messages.length === 0) return []
    const lastMsg = chat.messages[chat.messages.length - 1]
    if (
      !lastMsg ||
      lastMsg.role !== 'assistant' ||
      (!lastMsg.content && !lastMsg.tool_calls?.length)
    ) {
      return []
    }

    const content = (lastMsg.content || '').toLowerCase()
    const tools = (lastMsg.tool_calls || []).map((t) => t.name)
    const chips: FollowupChip[] = []

    if (
      content.includes('支出') ||
      content.includes('消费') ||
      content.includes('超支') ||
      tools.includes('get_daily_expenses') ||
      tools.includes('get_expense_by_category')
    ) {
      chips.push({ text: '查看超支商户与大额支出排行', icon: 'ph:ranking-bold' })
      chips.push({ text: '生成近30天收支环比对比图', icon: 'ph:chart-bar-bold' })
      chips.push({ text: '针对超支项目给出预算削减建议', icon: 'ph:lightbulb-bold' })
    } else if (
      content.includes('资产') ||
      content.includes('持仓') ||
      content.includes('投资') ||
      content.includes('收益') ||
      tools.includes('get_assets') ||
      tools.includes('analyze_financial_health')
    ) {
      chips.push({ text: '评估当前资产配置风险与回撤', icon: 'ph:shield-check-bold' })
      chips.push({ text: '分析不同资产大类的收益贡献', icon: 'ph:chart-pie-bold' })
      chips.push({ text: '如何进行下一阶段的组合再平衡？', icon: 'ph:git-merge-bold' })
    } else if (
      tools.includes('propose_daily_expense') ||
      tools.includes('propose_transfer') ||
      content.includes('记账') ||
      content.includes('转账')
    ) {
      chips.push({ text: '查看今日已入账的所有交易明细', icon: 'ph:receipt-bold' })
      chips.push({ text: '核对本月预算剩余额度', icon: 'ph:wallet-bold' })
    } else {
      chips.push({ text: '深入分析背后的核心财务原因', icon: 'ph:magnifying-glass-plus-bold' })
      chips.push({ text: '将该建议总结并转化为执行清单', icon: 'ph:check-square-bold' })
      chips.push({ text: '评估该方案对我现金流的影响', icon: 'ph:currency-cny-bold' })
    }

    return chips.slice(0, 3)
  })

  function handleSelectFollowup(chip: FollowupChip) {
    inputText.value = chip.text
    nextTick(() => {
      onSend()
    })
  }

  watch(inputText, () => {
    persistDraft()
  })

  return {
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
  }
}
