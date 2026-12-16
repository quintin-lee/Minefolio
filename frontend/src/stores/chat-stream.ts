import { reactive } from 'vue'
import type { ComputedRef, Ref } from 'vue'
import { getSession, chatStream, getWorkflows, runWorkflowStream } from '@/api/ai'
import type {
  AiMessage,
  AiMemoryRefItem,
  AiSession,
  AiPrivacyMode,
  ChatStreamChunk,
  WorkflowStreamChunk,
} from '@/api/ai'
import type { WorkflowDef, WorkflowRunState, WorkflowStepState } from '@/types'
import { SmoothStreamWriter } from '@/utils/typewriter'
import { emitDataUpdated } from '@/utils/data-events'
import { useLedgerStore } from '@/stores/ledger'
import type { AiPageContext } from '@/stores/copilot'

/**
 * 将流式请求异常转换为可诊断的用户提示文本，避免吞掉网络/HTTP/CORS 根因信息
 */
export function formatStreamError(
  err: unknown,
  fallback: string,
  hasReceivedChunk = false,
): string {
  if (err && typeof err === 'object') {
    const msg =
      typeof (err as { message?: unknown }).message === 'string'
        ? (err as { message: string }).message.trim()
        : ''
    if (msg === 'Failed to fetch' || err instanceof TypeError) {
      return hasReceivedChunk
        ? '流式输出中途连接中断（服务端提前关闭或代理超时），请重试'
        : '无法连接服务端（请检查网络、服务端地址或跨域配置）'
    }
    if (msg) return msg
  }
  return fallback
}

function isAbortError(err: unknown): boolean {
  return Boolean(
    err &&
    typeof err === 'object' &&
    'name' in err &&
    (err as { name?: unknown }).name === 'AbortError',
  )
}

export interface ChatStreamContext {
  sessions: Ref<AiSession[]>
  currentSessionId: Ref<number | null>
  messages: Ref<AiMessage[]>
  isStreaming: Ref<boolean>
  currentModel: Ref<string>
  currentProvider: Ref<string>
  workflows: Ref<WorkflowDef[]>
  activeWorkflow: Ref<WorkflowRunState | null>
  enableTypewriterBuffer: Ref<boolean>
  enableThinking: Ref<boolean>
  effectivePrivacyMode: ComputedRef<AiPrivacyMode>
  ensureNewSession: () => Promise<boolean>
}

/**
 * 构建 AI 流式对话、重生成、编辑重发及智能工作流 SSE 消费 Actions
 */
export function createChatStreamActions(ctx: ChatStreamContext) {
  /** 当前活动的流式请求中断控制器 */
  let activeAbortController: AbortController | null = null
  /** 当前活动的打字机写入器 */
  let activeWriter: SmoothStreamWriter | null = null
  /** stageWorkflow 在途标记: ensureNewSession 的 await 窗口内防止二次入队重复卡片 */
  let stagingInFlight = false

  function abortCurrentStream(resetStreaming = true) {
    if (activeAbortController) {
      activeAbortController.abort()
      activeAbortController = null
    }
    if (activeWriter) {
      activeWriter.abort()
      activeWriter = null
    }
    if (resetStreaming) {
      ctx.isStreaming.value = false
    }
  }

  async function refreshSessionTitle(sessionId: number | null) {
    if (!sessionId) return
    try {
      const r = (await getSession(sessionId)) as unknown
      const payload = r && typeof r === 'object' && 'data' in r ? (r as { data: unknown }).data : r
      const raw = (Array.isArray(payload) ? payload[0] : payload) as
        Record<string, unknown> | null | undefined
      if (raw && raw.id) {
        const numId = Number(raw.id)
        const idx = ctx.sessions.value.findIndex((s) => Number(s.id) === numId)
        const existing = idx >= 0 ? ctx.sessions.value[idx] : undefined
        if (existing) {
          ctx.sessions.value[idx] = {
            ...existing,
            title: String(raw.title || existing.title),
            updated_at: String(raw.updated_at || new Date().toISOString()),
          }
        }
      }
    } catch {
      // 非致命操作：流式回答已完成后，标题刷新失败不应将回答标记为异常
    }
  }

  function adoptServerMessageId(
    targetMsg: AiMessage,
    chunk: ChatStreamChunk | WorkflowStreamChunk,
  ) {
    if (chunk.type !== 'user_message_id' && chunk.type !== 'assistant_message_id') return
    const targetRole = chunk.type === 'user_message_id' ? 'user' : 'assistant'
    const serverId = Number(chunk.id)
    if (!serverId) return
    /* 仅回填本次流携带的目标消息自身: 消息引用即本次流占位符, 不反扫 ctx.messages,
       避免会话切换/历史前置加载后新消息 ID 被错绑到同角色的其他消息上 */
    if (targetMsg.role !== targetRole) return
    targetMsg.server_id = serverId
  }

  function applyCommonAiChunk(
    chunk: ChatStreamChunk | WorkflowStreamChunk,
    targetMsg: AiMessage,
    writer: SmoothStreamWriter,
    errFallback: string,
    ownerMsg?: AiMessage,
  ): boolean {
    if (chunk.type === 'user_message_id' || chunk.type === 'assistant_message_id') {
      /* user_message_id 绑定发起本次流的用户消息 (ownerMsg, 由 sendMessage/editAndResend 捕获); */
      /* assistant_message_id 绑定目标消息自身, 二者均不反扫消息列表 */
      const owner = chunk.type === 'user_message_id' ? (ownerMsg ?? targetMsg) : targetMsg
      adoptServerMessageId(owner, chunk)
      return true
    }
    if (chunk.type === 'memory_context') {
      if (Array.isArray(chunk.items)) {
        targetMsg.memory_refs = chunk.items as AiMemoryRefItem[]
      }
      return true
    }
    if (chunk.type === 'thinking') {
      if (chunk.content) {
        if (!targetMsg.thinking_content) {
          targetMsg.thinking_content = ''
        }
        targetMsg.thinking_content += chunk.content
      }
      return true
    }
    if (chunk.type === 'tool_call') {
      if (!targetMsg.tool_calls) targetMsg.tool_calls = []
      targetMsg.tool_calls.push({
        id: chunk.id != null ? String(chunk.id) : '',
        name: chunk.name || '',
        args: chunk.args,
      })
      return true
    }
    if (chunk.type === 'tool_result') {
      if (!targetMsg.tool_calls) targetMsg.tool_calls = []
      const tcId = chunk.id != null ? String(chunk.id) : ''
      const tc =
        (tcId ? targetMsg.tool_calls.find((t) => t.id === tcId) : undefined) ||
        targetMsg.tool_calls[targetMsg.tool_calls.length - 1]
      if (tc) {
        const wfRes = (chunk as WorkflowStreamChunk).result_summary
        tc.result = chunk.result ?? wfRes
        if (tc.name === 'save_user_memory' || tc.name === 'delete_user_memory') {
          emitDataUpdated(['ai_memory'], 'copilot')
        }
      }
      return true
    }
    if (chunk.type === 'delta') {
      if (chunk.content) {
        writer.push(chunk.content)
      }
      return true
    }
    if (chunk.type === 'done') {
      const wfUsage = (chunk as WorkflowStreamChunk).usage
      targetMsg.usage = {
        prompt_tokens: chunk.prompt_tokens ?? wfUsage?.prompt_tokens ?? 0,
        completion_tokens: chunk.completion_tokens ?? wfUsage?.completion_tokens ?? 0,
        total_tokens: chunk.total_tokens ?? wfUsage?.total_tokens ?? 0,
        cost_usd: chunk.cost_usd ?? wfUsage?.cost_usd ?? 0,
        elapsed_ms: chunk.elapsed_ms ?? wfUsage?.elapsed_ms ?? 0,
        finish_reason: chunk.finish_reason ?? wfUsage?.finish_reason ?? 'stop',
      }
      return true
    }
    if (chunk.type === 'error') {
      writer.flushNow()
      targetMsg.error = chunk.message || errFallback
      return true
    }
    return false
  }

  /**
   * 共享 chatStream SSE 消费循环：统一驱动打字机缓冲、thinking/tool_call/usage 状态及中止清理
   */
  async function consumeChatStream(
    assistantMsg: AiMessage,
    streamFactory: (signal: AbortSignal) => AsyncIterable<ChatStreamChunk>,
    onComplete?: () => Promise<void>,
    ownerMsg?: AiMessage,
  ) {
    abortCurrentStream(false)
    activeAbortController = new AbortController()
    const signal = activeAbortController.signal
    const myCtrl = activeAbortController /* 捕获控制器身份，finally 据此判断是否仍为当前流 */
    ctx.isStreaming.value = true
    ctx.enableTypewriterBuffer.value = true
    const writer = new SmoothStreamWriter(assistantMsg)
    activeWriter = writer

    let receivedChunk = false
    try {
      for await (const chunk of streamFactory(signal)) {
        if (signal.aborted || activeAbortController !== myCtrl) break
        receivedChunk = true
        /* 传 ownerMsg: user_message_id 绑定发起本次流的用户消息而非 assistant 占位符 */
        applyCommonAiChunk(chunk, assistantMsg, writer, '请求失败', ownerMsg)
      }
      await writer.finish()
      if (signal.aborted || activeAbortController !== myCtrl) {
        /* 本流已被中止或被新流顶替: 不再执行 onComplete, 避免取消的流误触发会话标题等副作用 */
        return
      }
      if (onComplete) {
        await onComplete()
      }
    } catch (err: unknown) {
      if (!isAbortError(err)) {
        writer.flushNow()
        assistantMsg.error = formatStreamError(err, '请求发生异常', receivedChunk)
      }
    } finally {
      if (activeWriter === writer) activeWriter = null
      writer.flushNow()
      if (activeAbortController === myCtrl) {
        /* 仅本控制器仍为当前流时才关闭打字机缓冲: 会话已切走/新流接管时,
           打字机开关归新流的 consume* 所有, 防止取消/切会话误关新流的缓冲 */
        ctx.enableTypewriterBuffer.value = false
        ctx.isStreaming.value = false
        activeAbortController = null
      }
    }
  }

  function pushAssistantPlaceholder(): AiMessage {
    const assistantMsg: AiMessage = {
      id: Date.now() + 1,
      session_id: ctx.currentSessionId.value!,
      role: 'assistant',
      content: '',
      created_at: new Date().toISOString(),
    }
    ctx.messages.value.push(assistantMsg)
    return ctx.messages.value[ctx.messages.value.length - 1]!
  }

  async function editAndResend(targetIdx: number, newContent: string) {
    const trimmed = newContent.trim()
    if (!trimmed || ctx.isStreaming.value) return
    ctx.isStreaming.value = true
    if (targetIdx < 0 || targetIdx >= ctx.messages.value.length) {
      ctx.isStreaming.value = false
      return
    }
    const target = ctx.messages.value[targetIdx]
    if (!target || target.role !== 'user') {
      ctx.isStreaming.value = false
      return
    }
    ctx.messages.value = ctx.messages.value.slice(0, targetIdx + 1)
    ctx.messages.value[targetIdx]!.content = trimmed

    const assistantMsg = pushAssistantPlaceholder()
    let activeLedgerId: number | null = null
    try {
      activeLedgerId = useLedgerStore().currentLedgerId
    } catch {
      activeLedgerId = null
    }
    const targetImages = target.images && target.images.length > 0 ? target.images : undefined
    await consumeChatStream(
      assistantMsg,
      (signal) =>
        chatStream(
          {
            session_id: ctx.currentSessionId.value ?? undefined,
            content: trimmed,
            model: ctx.currentModel.value,
            provider: ctx.currentProvider.value,
            enable_thinking: ctx.enableThinking.value,
            privacy_mode: ctx.effectivePrivacyMode.value,
            truncate_from_id:
              typeof target.server_id === 'number' && target.server_id > 0
                ? target.server_id
                : undefined,
            ...(activeLedgerId ? { ledger_id: activeLedgerId } : {}),
            ...(targetImages ? { images: targetImages } : {}),
          },
          signal,
        ),
      undefined,
      target,
    )
  }

  async function regenerateLastMessage() {
    if (ctx.isStreaming.value || ctx.messages.value.length === 0) return
    ctx.isStreaming.value = true
    let lastUserIdx = -1
    for (let i = ctx.messages.value.length - 1; i >= 0; i--) {
      if (ctx.messages.value[i]?.role === 'user') {
        lastUserIdx = i
        break
      }
    }
    if (lastUserIdx < 0) {
      ctx.isStreaming.value = false
      return
    }
    const userMsg = ctx.messages.value[lastUserIdx]!
    ctx.messages.value = ctx.messages.value.slice(0, lastUserIdx + 1)

    const assistantMsg = pushAssistantPlaceholder()
    let activeLedgerId: number | null = null
    try {
      activeLedgerId = useLedgerStore().currentLedgerId
    } catch {
      activeLedgerId = null
    }
    const userImages = userMsg.images && userMsg.images.length > 0 ? userMsg.images : undefined
    await consumeChatStream(
      assistantMsg,
      (signal) =>
        chatStream(
          {
            session_id: ctx.currentSessionId.value ?? undefined,
            content: userMsg.content,
            model: ctx.currentModel.value,
            provider: ctx.currentProvider.value,
            regenerate: true,
            enable_thinking: ctx.enableThinking.value,
            privacy_mode: ctx.effectivePrivacyMode.value,
            ...(activeLedgerId ? { ledger_id: activeLedgerId } : {}),
            ...(userImages ? { images: userImages } : {}),
          },
          signal,
        ),
      undefined,
      userMsg,
    )
  }

  async function sendMessage(
    content: string,
    options?: { pageContext?: AiPageContext | null; images?: string[] },
  ) {
    const hasImages = Boolean(options?.images && options.images.length > 0)
    if ((!content.trim() && !hasImages) || ctx.isStreaming.value) return
    ctx.isStreaming.value = true
    try {
      await doSendMessage(content, options?.pageContext ?? null, options?.images)
    } finally {
      if (!activeAbortController) ctx.isStreaming.value = false
    }
  }

  async function doSendMessage(
    content: string,
    pageContext: AiPageContext | null = null,
    images?: string[],
  ) {
    if (!ctx.currentSessionId.value && !(await ctx.ensureNewSession())) return

    const effectiveContent =
      content.trim() ||
      (images && images.length > 0 ? '请分析这张图片的内容，并结合我的财务情况给出建议。' : '')

    const userMsg: AiMessage = {
      id: Date.now(),
      session_id: ctx.currentSessionId.value!,
      role: 'user',
      content: effectiveContent,
      ...(images && images.length > 0 ? { images } : {}),
      created_at: new Date().toISOString(),
    }
    ctx.messages.value.push(userMsg)
    const assistantMsg = pushAssistantPlaceholder()
    const originSessionId = ctx.currentSessionId.value

    let activeLedgerId: number | null = null
    try {
      activeLedgerId = useLedgerStore().currentLedgerId
    } catch {
      activeLedgerId = null
    }

    await consumeChatStream(
      assistantMsg,
      (signal) =>
        chatStream(
          {
            session_id: originSessionId ?? undefined,
            content: effectiveContent,
            model: ctx.currentModel.value,
            provider: ctx.currentProvider.value,
            enable_thinking: ctx.enableThinking.value,
            privacy_mode: ctx.effectivePrivacyMode.value,
            ...(activeLedgerId ? { ledger_id: activeLedgerId } : {}),
            ...(pageContext ? { page_context: pageContext } : {}),
            ...(images && images.length > 0 ? { images } : {}),
          },
          signal,
        ),
      () => refreshSessionTitle(originSessionId),
      userMsg,
    )
  }

  async function fetchWorkflowsList() {
    try {
      const list = await getWorkflows()
      ctx.workflows.value = list
    } catch {
      // ignore
    }
  }

  function createWorkflowState(workflowId: string, wfTitle: string, targetWf?: WorkflowDef) {
    const initialSteps: WorkflowStepState[] = targetWf
      ? targetWf.steps.map((st, idx) => ({
          step_index: idx,
          step_id: st.step_id,
          title: st.title,
          status: 'pending' as const,
        }))
      : []

    return reactive<WorkflowRunState>({
      workflow_id: workflowId,
      title: wfTitle,
      total_steps: targetWf ? targetWf.step_count : 4,
      status: 'running',
      steps: initialSteps,
    })
  }

  /**
   * 共享工作流流消费循环
   */
  async function consumeWorkflowStream(
    activeMsg: AiMessage,
    wfState: WorkflowRunState,
    originSessionId: number | null,
    streamFactory: (signal: AbortSignal) => AsyncIterable<WorkflowStreamChunk>,
    ownerMsg?: AiMessage,
  ) {
    abortCurrentStream(false)
    activeAbortController = new AbortController()
    const signal = activeAbortController.signal
    const myCtrl = activeAbortController
    ctx.isStreaming.value = true
    ctx.enableTypewriterBuffer.value = true
    const writer = new SmoothStreamWriter(activeMsg)
    activeWriter = writer

    let receivedChunk = false
    try {
      for await (const chunk of streamFactory(signal)) {
        receivedChunk = true
        /* 循环内每帧检查控制器身份与中止信号: 本流被 abortCurrentStream/新流顶替后,
           继续消费残留帧会把取消的工作流误标 completed */
        if (signal.aborted || activeAbortController !== myCtrl) break
        if (chunk.type === 'error') {
          wfState.status = 'error'
        }
        if (applyCommonAiChunk(chunk, activeMsg, writer, '工作流执行失败', ownerMsg)) {
          continue
        }
        if (chunk.type === 'workflow_start') {
          if (chunk.title) wfState.title = chunk.title
          if (chunk.total_steps) wfState.total_steps = chunk.total_steps
        } else if (chunk.type === 'step_start' && typeof chunk.step_index === 'number') {
          const idx = chunk.step_index
          while (wfState.steps.length <= idx) {
            wfState.steps.push({
              step_index: wfState.steps.length,
              step_id: chunk.step_id || `step_${wfState.steps.length}`,
              title: chunk.title || `步骤 ${wfState.steps.length + 1}`,
              status: 'pending',
            })
          }
          const curStep = wfState.steps[idx]
          if (curStep) {
            curStep.status = 'running'
            if (chunk.title) curStep.title = chunk.title
          }
        } else if (chunk.type === 'step_progress' && typeof chunk.progress === 'number') {
          wfState.progress = chunk.progress
          const pidx = typeof chunk.step_index === 'number' ? chunk.step_index : -1
          if (pidx >= 0 && wfState.steps[pidx]) {
            wfState.steps[pidx].status = 'running'
          }
        } else if (chunk.type === 'step_complete' && typeof chunk.step_index === 'number') {
          const curStep = wfState.steps[chunk.step_index]
          if (curStep) {
            curStep.status = 'completed'
            if (chunk.summary) curStep.summary = chunk.summary
          }
        } else if (chunk.type === 'step_skipped' && typeof chunk.step_index === 'number') {
          const idx = chunk.step_index
          while (wfState.steps.length <= idx) {
            wfState.steps.push({
              step_index: wfState.steps.length,
              step_id: chunk.step_id || `step_${wfState.steps.length}`,
              title: chunk.title || `步骤 ${wfState.steps.length + 1}`,
              status: 'pending',
            })
          }
          const curStep = wfState.steps[idx]
          if (curStep) {
            curStep.status = 'skipped'
            curStep.summary = chunk.summary || '前置条件未满足，已跳过'
          }
        } else if (chunk.type === 'step_compensated' && typeof chunk.step_index === 'number') {
          const curStep = wfState.steps[chunk.step_index]
          if (curStep) {
            curStep.status = 'error'
            if (chunk.summary) curStep.summary = chunk.summary
          }
        } else if (chunk.type === 'workflow_cancelled') {
          wfState.status = 'cancelled'
          writer.flushNow()
        } else if (chunk.type === 'workflow_complete') {
          wfState.status = 'completed'
          wfState.progress = 1
          wfState.steps.forEach((st) => {
            if (st.status === 'pending' || st.status === 'running') {
              st.status = 'completed'
            }
          })
        }
      }
      await writer.finish()
      if (signal.aborted || activeAbortController !== myCtrl) {
        /* 本流已被中止或顶替: 不将残留 running 标记为 completed, 交由 finally 归 cancelled */
        return
      }
      if (wfState.status === 'running') {
        wfState.status = 'completed'
        wfState.steps.forEach((st) => {
          if (st.status === 'pending' || st.status === 'running') {
            st.status = 'completed'
          }
        })
      }
      await refreshSessionTitle(originSessionId)
    } catch (err: unknown) {
      if (isAbortError(err)) {
        wfState.status = 'cancelled'
      } else {
        wfState.status = 'error'
        writer.flushNow()
        activeMsg.error = formatStreamError(err, '工作流执行发生异常', receivedChunk)
      }
    } finally {
      if (activeWriter === writer) activeWriter = null
      writer.flushNow()
      if (wfState.status === 'running') {
        wfState.status = 'cancelled'
      }
      if (activeAbortController === myCtrl) {
        /* 仅本控制器仍为当前流时才关闭打字机缓冲, 避免取消/切会话误关新流缓冲 */
        ctx.enableTypewriterBuffer.value = false
        ctx.isStreaming.value = false
        activeAbortController = null
      }
    }
  }

  async function runWorkflow(workflowId: string, params?: Record<string, unknown>) {
    if (ctx.isStreaming.value) return
    ctx.isStreaming.value = true
    try {
      await doRunWorkflow(workflowId, params)
    } finally {
      if (!activeAbortController) ctx.isStreaming.value = false
    }
  }

  async function doRunWorkflow(workflowId: string, params?: Record<string, unknown>) {
    const targetWf = ctx.workflows.value.find((w) => w.id === workflowId)
    const wfTitle = targetWf ? targetWf.title : '智能财务工作流'
    if (!ctx.currentSessionId.value && !(await ctx.ensureNewSession())) return

    const userMsg: AiMessage = {
      id: Date.now(),
      session_id: ctx.currentSessionId.value!,
      role: 'user',
      content: `🪄 启动工作流：【${wfTitle}】`,
      created_at: new Date().toISOString(),
    }
    ctx.messages.value.push(userMsg)

    const wfState = createWorkflowState(workflowId, wfTitle, targetWf)
    ctx.activeWorkflow.value = wfState

    const assistantMsg: AiMessage = reactive({
      id: Date.now() + 1,
      session_id: ctx.currentSessionId.value!,
      role: 'assistant',
      content: '',
      workflowData: wfState,
      created_at: new Date().toISOString(),
    })
    ctx.messages.value.push(assistantMsg)
    const activeMsg = ctx.messages.value[ctx.messages.value.length - 1]!
    const originSessionId = ctx.currentSessionId.value

    await consumeWorkflowStream(
      activeMsg,
      wfState,
      originSessionId,
      (signal) =>
        runWorkflowStream(
          {
            workflow_id: workflowId,
            session_id: originSessionId ?? undefined,
            content: userMsg.content,
            params,
            privacy_mode: ctx.effectivePrivacyMode.value,
          },
          signal,
        ),
      userMsg,
    )
  }

  async function stageWorkflow(workflowId: string, initialParams?: Record<string, unknown>) {
    if (ctx.isStreaming.value || stagingInFlight) return
    const targetWf = ctx.workflows.value.find((w) => w.id === workflowId)
    if (!targetWf) return
    /* 防重入锁: ensureNewSession 的 await 窗口内同步的第二次调用不得再入队重复卡片 */
    stagingInFlight = true
    try {
      if (!ctx.currentSessionId.value && !(await ctx.ensureNewSession())) return
    } finally {
      stagingInFlight = false
    }

    const configMsg: AiMessage = reactive({
      id: Date.now(),
      session_id: ctx.currentSessionId.value!,
      role: 'assistant',
      content: '',
      workflowConfig: {
        workflow_id: targetWf.id,
        title: targetWf.title,
        icon: targetWf.icon || 'ph:sparkle',
        description: targetWf.description,
        initialParams,
      },
      created_at: new Date().toISOString(),
    })
    ctx.messages.value.push(configMsg)
  }

  function cancelStagedWorkflow(messageId: number) {
    const idx = ctx.messages.value.findIndex((m) => m.id === messageId)
    if (idx !== -1) {
      ctx.messages.value.splice(idx, 1)
    }
  }

  async function startStagedWorkflow(messageId: number, params?: Record<string, unknown>) {
    const msg = ctx.messages.value.find((m) => m.id === messageId)
    if (!msg || !msg.workflowConfig || ctx.isStreaming.value) return
    const workflowId = msg.workflowConfig.workflow_id
    const targetWf = ctx.workflows.value.find((w) => w.id === workflowId)
    const wfTitle = targetWf ? targetWf.title : msg.workflowConfig.title

    const userPrompt = `🪄 启动工作流：【${wfTitle}】`
    const msgIdx = ctx.messages.value.indexOf(msg)
    let stagedUserMsg: AiMessage | undefined
    if (msgIdx >= 0) {
      stagedUserMsg = {
        id: Date.now(),
        session_id: ctx.currentSessionId.value!,
        role: 'user',
        content: userPrompt,
        created_at: new Date().toISOString(),
      }
      ctx.messages.value.splice(msgIdx, 0, stagedUserMsg)
    }

    const wfState = createWorkflowState(workflowId, wfTitle, targetWf)
    delete msg.workflowConfig
    msg.workflowData = wfState
    ctx.activeWorkflow.value = wfState
    const originSessionId = ctx.currentSessionId.value

    await consumeWorkflowStream(
      msg,
      wfState,
      originSessionId,
      (signal) =>
        runWorkflowStream(
          {
            workflow_id: workflowId,
            session_id: originSessionId ?? undefined,
            content: userPrompt,
            params,
            privacy_mode: ctx.effectivePrivacyMode.value,
          },
          signal,
        ),
      stagedUserMsg,
    )
  }

  return {
    abortCurrentStream,
    sendMessage,
    editAndResend,
    regenerateLastMessage,
    fetchWorkflowsList,
    runWorkflow,
    stageWorkflow,
    cancelStagedWorkflow,
    startStagedWorkflow,
  }
}
