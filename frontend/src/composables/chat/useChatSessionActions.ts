import type { Ref } from 'vue'
import {
  listSessions,
  createSession,
  deleteSession,
  updateSession,
  getMessages,
  getModels,
  getSettings,
} from '@/api/ai'
import type {
  AiMessage,
  AiMemoryRefItem,
  AiSession,
  AiModelOption,
  AiSettings,
  AiPrivacyMode,
  ToolCallInfo,
} from '@/api/ai'

/**
 * 将历史消息行中的 tool_calls 字段 (JSON 数组字符串或已解析数组) 规范化为
 * 流式渲染使用的 ToolCallInfo[] (字段名 arguments → args)，无效/空返回 undefined。
 */
export function parseToolCalls(raw: unknown): ToolCallInfo[] | undefined {
  if (!raw) return undefined
  let arr: unknown = raw
  if (typeof raw === 'string') {
    if (!raw.trim()) return undefined
    try {
      arr = JSON.parse(raw)
    } catch {
      return undefined
    }
  }
  if (!Array.isArray(arr)) return undefined
  const out = (arr as Record<string, unknown>[]).map((r) => ({
    id: String(r.id || ''),
    name: String(r.name || ''),
    args: r.arguments ? String(r.arguments) : undefined,
    result: r.result != null && String(r.result) !== '' ? String(r.result) : undefined,
  }))
  return out.length ? out : undefined
}

export function parseMemoryRefs(raw: unknown): AiMemoryRefItem[] | undefined {
  if (!raw) return undefined
  let arr: unknown = raw
  if (typeof raw === 'string') {
    if (!raw.trim()) return undefined
    try {
      arr = JSON.parse(raw)
    } catch {
      return undefined
    }
  }
  if (!Array.isArray(arr)) return undefined
  const out = (arr as Record<string, unknown>[])
    .filter((r) => r && (Number(r.id) > 0 || String(r.memory_key || '').trim() !== ''))
    .map((r) => ({
      id: Number(r.id || 0),
      ledger_id: Number(r.ledger_id || 0),
      kind: (r.kind === 'profile' ||
      r.kind === 'preference' ||
      r.kind === 'rule' ||
      r.kind === 'fact'
        ? r.kind
        : 'fact') as AiMemoryRefItem['kind'],
      memory_key: String(r.memory_key || ''),
      title: String(r.title || ''),
      pinned: Boolean(r.pinned),
      match_mode: String(r.match_mode || 'default'),
    }))
  return out.length ? out : undefined
}

export function mapRawMessages(rawList: Record<string, unknown>[]): AiMessage[] {
  return rawList.map((m) => ({
    id: Number(m.id),
    server_id: Number(m.id),
    session_id: Number(m.session_id),
    role: (m.role === 'user' ? 'user' : 'assistant') as 'user' | 'assistant',
    content: String(m.content || ''),
    thinking_content: m.thinking_content ? String(m.thinking_content) : undefined,
    tool_calls: parseToolCalls(m.tool_calls),
    memory_refs: parseMemoryRefs(m.memory_refs),
    created_at: String(m.created_at || ''),
  }))
}

export interface ChatSessionContext {
  sessions: Ref<AiSession[]>
  currentSessionId: Ref<number | null>
  messages: Ref<AiMessage[]>
  isStreaming: Ref<boolean>
  currentModel: Ref<string>
  currentProvider: Ref<string>
  availableModels: Ref<AiModelOption[]>
  settings: Ref<AiSettings | null>
  messageTotal: Ref<number>
  loadedMessagePage: Ref<number>
  loadingMoreMessages: Ref<boolean>
  pinnedSessionIds: Ref<number[]>
  pinnedWorkflowIds: Ref<string[]>
  defaultPinnedWorkflowIds: string[]
  pinnedSessionsStorageKey: string
  activeWorkflow: Ref<unknown>
  workflows: Ref<unknown[]>
  enableTypewriterBuffer: Ref<boolean>
  parsePrivacyMode: (val: unknown) => AiPrivacyMode
  setServerPrivacyMode: (mode: AiPrivacyMode) => void
  resetPrefs?: () => void
  abortCurrentStream: (resetStreaming?: boolean) => void
}

/**
 * 构建 AI 对话会话管理、模型与设置拉取 Actions（携带 sessionSwitchSeq 竞态保护）
 */
export function createChatSessionActions(ctx: ChatSessionContext) {
  /** 会话列表请求序号：防止登出 resetState() 或并发刷新后过期列表响应覆盖当前账号状态 */
  let sessionListSeq = 0
  /** 会话切换请求序号：用于丢弃切走后返回的过期/乱序 selectSession 与 loadMoreMessages 结果 */
  let sessionSwitchSeq = 0

  async function fetchSessions() {
    const seq = ++sessionListSeq
    const r = (await listSessions({ page_size: 50 })) as unknown
    if (seq !== sessionListSeq) return
    const rawList =
      r && typeof r === 'object' && 'list' in r && Array.isArray((r as { list: unknown }).list)
        ? (r as { list: Record<string, unknown>[] }).list
        : []
    ctx.sessions.value = rawList.map((s) => ({
      id: Number(s.id),
      user_id: Number(s.user_id),
      title: String(s.title || '新对话'),
      model: String(s.model || ''),
      provider: String(s.provider || ''),
      created_at: String(s.created_at || ''),
      updated_at: String(s.updated_at || ''),
    }))
  }

  async function fetchModels() {
    const r = await getModels()
    ctx.availableModels.value = r
  }

  async function fetchSettings() {
    try {
      const r = (await getSettings()) as unknown
      const s = (
        r && typeof r === 'object' && 'data' in r ? (r as { data: AiSettings }).data : r
      ) as AiSettings
      if (s) {
        ctx.settings.value = s
        if (s.effective_privacy_mode || s.privacy_mode) {
          ctx.setServerPrivacyMode(ctx.parsePrivacyMode(s.effective_privacy_mode || s.privacy_mode))
        }
        if (!ctx.currentProvider.value && s.default_provider) {
          ctx.currentProvider.value = s.default_provider
        }
        if (!ctx.currentModel.value && s.default_model) {
          ctx.currentModel.value = s.default_model
        }
      }
    } catch {
      // ignore
    }
  }

  async function createSessionInternal(abortActive: boolean): Promise<AiSession> {
    if (abortActive) {
      ctx.abortCurrentStream()
    }
    // 自增会话切换序号：在途的 selectSession/loadMoreMessages 结果据此丢弃，
    // 防止 createNewSession 的 await 窗口内旧 selectSession 结果污染新会话（P1-9）
    const seq = ++sessionSwitchSeq
    const r = (await createSession(ctx.currentModel.value, ctx.currentProvider.value)) as unknown
    const raw = (
      r && typeof r === 'object' && 'data' in r ? (r as { data: Record<string, unknown> }).data : r
    ) as Record<string, unknown>
    const session: AiSession = {
      id: Number(raw?.id || Date.now()),
      user_id: Number(raw?.user_id || 1),
      title: String(raw?.title || '新对话'),
      model: String(raw?.model || ctx.currentModel.value),
      provider: String(raw?.provider || ctx.currentProvider.value),
      created_at: String(raw?.created_at || new Date().toISOString()),
      updated_at: String(raw?.updated_at || new Date().toISOString()),
    }
    if (seq !== sessionSwitchSeq) return session
    ctx.sessions.value.unshift(session)
    ctx.currentSessionId.value = session.id
    ctx.messageTotal.value = 0
    ctx.loadedMessagePage.value = 1
    ctx.loadingMoreMessages.value = false
    ctx.messages.value = []
    return session
  }

  async function createNewSession() {
    return createSessionInternal(true)
  }

  async function ensureNewSession(): Promise<boolean> {
    const seqBefore = sessionSwitchSeq
    const created = await createSessionInternal(false)
    return sessionSwitchSeq === seqBefore + 1 && ctx.currentSessionId.value === created.id
  }

  async function selectSession(id: number) {
    ctx.abortCurrentStream()
    const numId = Number(id)
    const seq = ++sessionSwitchSeq
    ctx.currentSessionId.value = numId
    ctx.messageTotal.value = 0
    ctx.loadedMessagePage.value = 1
    ctx.loadingMoreMessages.value = false
    ctx.messages.value = []
    const r = (await getMessages(numId, 1, 50)) as unknown
    if (seq !== sessionSwitchSeq || ctx.currentSessionId.value !== numId) return
    const rawList =
      r && typeof r === 'object' && 'list' in r && Array.isArray((r as { list: unknown }).list)
        ? (r as { list: Record<string, unknown>[] }).list
        : []
    const total =
      r && typeof r === 'object' && 'total' in r
        ? Number((r as { total: unknown }).total)
        : (rawList.length ?? 0)
    ctx.messageTotal.value = total
    ctx.messages.value = mapRawMessages(rawList)
  }

  async function loadMoreMessages() {
    if (ctx.loadingMoreMessages.value || !ctx.currentSessionId.value) return
    const nextPage = ctx.loadedMessagePage.value + 1
    if (ctx.messageTotal.value > 0 && ctx.loadedMessagePage.value * 50 >= ctx.messageTotal.value) {
      return
    }
    const seq = sessionSwitchSeq
    const sid = ctx.currentSessionId.value
    ctx.loadingMoreMessages.value = true
    try {
      const r = (await getMessages(sid, nextPage, 50)) as unknown
      if (seq !== sessionSwitchSeq || ctx.currentSessionId.value !== sid) return
      const rawList =
        r && typeof r === 'object' && 'list' in r && Array.isArray((r as { list: unknown }).list)
          ? (r as { list: Record<string, unknown>[] }).list
          : []
      const total =
        r && typeof r === 'object' && 'total' in r
          ? Number((r as { total: unknown }).total)
          : (rawList.length ?? 0)
      ctx.messageTotal.value = total
      ctx.loadedMessagePage.value = nextPage
      const newMsgs = mapRawMessages(rawList)
      ctx.messages.value = [...newMsgs, ...ctx.messages.value]
    } finally {
      if (seq === sessionSwitchSeq && ctx.currentSessionId.value === sid) {
        ctx.loadingMoreMessages.value = false
      }
    }
  }

  async function deleteSessionById(id: number) {
    const numId = Number(id)
    if (Number(ctx.currentSessionId.value) === numId) {
      ctx.abortCurrentStream()
    }
    await deleteSession(numId)
    ctx.sessions.value = ctx.sessions.value.filter((s) => Number(s.id) !== numId)
    if (Number(ctx.currentSessionId.value) === numId) {
      ctx.currentSessionId.value = null
      ctx.messages.value = []
    }
    const pinIdx = ctx.pinnedSessionIds.value.indexOf(numId)
    if (pinIdx >= 0) {
      ctx.pinnedSessionIds.value.splice(pinIdx, 1)
      try {
        localStorage.setItem(
          ctx.pinnedSessionsStorageKey,
          JSON.stringify(ctx.pinnedSessionIds.value),
        )
      } catch {
        /* ignore */
      }
    }
  }

  async function renameSession(id: number, newTitle: string) {
    const numId = Number(id)
    const trimmed = newTitle.trim()
    if (!trimmed) return
    await updateSession(numId, { title: trimmed })
    const idx = ctx.sessions.value.findIndex((s) => Number(s.id) === numId)
    if (idx >= 0) {
      const existing = ctx.sessions.value[idx]!
      ctx.sessions.value[idx] = {
        ...existing,
        title: trimmed,
      }
    }
  }

  function clearMessages() {
    sessionSwitchSeq++
    ctx.abortCurrentStream()
    ctx.messageTotal.value = 0
    ctx.loadedMessagePage.value = 1
    ctx.loadingMoreMessages.value = false
    ctx.messages.value = []
  }

  function clearCurrentSession() {
    sessionSwitchSeq++
    ctx.abortCurrentStream()
    ctx.currentSessionId.value = null
    ctx.messageTotal.value = 0
    ctx.loadedMessagePage.value = 1
    ctx.loadingMoreMessages.value = false
    ctx.messages.value = []
  }

  function resetState() {
    sessionSwitchSeq++
    sessionListSeq++
    ctx.abortCurrentStream()
    ctx.sessions.value = []
    ctx.currentSessionId.value = null
    ctx.messages.value = []
    ctx.isStreaming.value = false
    ctx.activeWorkflow.value = null
    ctx.currentModel.value = ''
    ctx.currentProvider.value = ''
    ctx.availableModels.value = []
    ctx.settings.value = null
    ctx.workflows.value = []
    ctx.messageTotal.value = 0
    ctx.loadedMessagePage.value = 1
    ctx.loadingMoreMessages.value = false
    ctx.enableTypewriterBuffer.value = true
    ctx.pinnedSessionIds.value = []
    ctx.pinnedWorkflowIds.value = [...ctx.defaultPinnedWorkflowIds]
    ctx.resetPrefs?.()
  }

  function setModel(model: string, provider?: string) {
    ctx.currentModel.value = model
    if (provider !== undefined) {
      ctx.currentProvider.value = provider
    }
  }

  function switchModel(model: string, provider: string) {
    ctx.currentModel.value = model
    ctx.currentProvider.value = provider
  }

  return {
    fetchSessions,
    fetchModels,
    fetchSettings,
    createNewSession,
    ensureNewSession,
    selectSession,
    loadMoreMessages,
    deleteSessionById,
    renameSession,
    clearMessages,
    clearCurrentSession,
    resetState,
    setModel,
    switchModel,
  }
}
