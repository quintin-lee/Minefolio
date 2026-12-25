// frontend/src/api/ai-stream.ts
import { getCookie, buildApiUrl, handleAuthError } from '@/utils/http'
import { decryptSseFrame, fetchEncryptedStreamResponse } from '@/utils/payload-crypto'
import { useAuthStore } from '@/stores/auth'
import type { AiPageContext } from '@/stores/copilot'
import type {
  AiMemoryRefItem,
  AiPrivacyMode,
  ChatStreamChunk,
  WorkflowStreamChunk,
} from './ai-types'

/**
 * 构造用于 SSE 流式请求的公共请求头 (包含 Token、CSRF 与当前激活账本上下文)
 */
function getStreamHeaders(): Record<string, string> {
  let token = ''
  try {
    const auth = useAuthStore()
    token = auth.token || ''
  } catch {
    // outside reactive context
  }
  if (!token && typeof localStorage !== 'undefined') {
    token = localStorage.getItem('token') || ''
  }
  const csrf = getCookie('csrf_token')
  const activeLedgerId =
    typeof localStorage !== 'undefined' ? localStorage.getItem('minefolio_active_ledger_id') : null
  const headers: Record<string, string> = {
    'Content-Type': 'application/json',
    Authorization: `Bearer ${token}`,
  }
  if (csrf) {
    headers['X-CSRF-Token'] = csrf
  }
  if (activeLedgerId) {
    headers['X-Ledger-Id'] = activeLedgerId
  }
  return headers
}

/**
 * 校验 SSE 响应头与状态：拦截 HTTP 401 以及网关/后端在 HTTP 200 下返回 JSON `{ code: 1001 }` 的鉴权失效场景
 */
export async function assertStreamResponseOk(
  resp: Response,
  preParsedBody?: Record<string, unknown> | null,
): Promise<ReadableStream<Uint8Array>> {
  if (resp.status === 401) {
    handleAuthError()
    throw new Error('HTTP 401: Unauthorized')
  }
  const contentType = resp.headers?.get('content-type') || ''
  const isJsonContentType =
    contentType.includes('application/json') ||
    contentType.includes('application/vnd.minefolio.enc+json')
  if (isJsonContentType || (!resp.ok && typeof resp.json === 'function')) {
    const body =
      preParsedBody !== undefined
        ? (preParsedBody as { code?: number; message?: string; error?: string } | null)
        : ((await resp.json().catch(() => null)) as {
            code?: number
            message?: string
            error?: string
          } | null)
    if (body && typeof body.code === 'number') {
      if (body.code === 1001) {
        handleAuthError()
        throw new Error(body.message || body.error || 'HTTP 401: Unauthorized')
      }
      if (body.code !== 0) {
        throw new Error(body.message || body.error || `API Error (${body.code})`)
      }
    }
    if (body?.error) {
      throw new Error(body.error)
    }
    if (!resp.ok) {
      throw new Error(body?.message || `HTTP ${resp.status}`)
    }
    if (isJsonContentType) {
      throw new Error(body?.message || '服务端返回非流式 JSON 响应，无法建立 SSE 连接')
    }
  }
  if (!resp.ok || !resp.body) {
    throw new Error(`HTTP ${resp.status}`)
  }
  return resp.body
}

/**
 * 统一解析 SSE `event:` / `data:` 帧并保证在流结束或取消时释放 reader 锁
 */
async function* readSseJsonEvents(
  path: string,
  payload: unknown,
  signal?: AbortSignal,
): AsyncIterable<{ event: string; data: Record<string, unknown> }> {
  const url = buildApiUrl(path)
  const { resp, enc, preParsedJson } = await fetchEncryptedStreamResponse(
    url,
    payload,
    getStreamHeaders,
    signal,
  )
  const streamBody = await assertStreamResponseOk(resp, preParsedJson)
  const isEncryptedStream = Boolean(enc && resp.headers?.get('x-enc-version') === '1')
  if (enc && enc.encMode === 'required' && !isEncryptedStream) {
    throw new Error('Unexpected unencrypted SSE response in required encryption mode')
  }
  let expectedSeq = 1
  const reader = streamBody.getReader()
  const decoder = new TextDecoder()
  let buffer = ''
  let currentEvent = 'delta'
  const parseLine = (line: string): { event: string; data: Record<string, unknown> } | null => {
    const trimmed = line.trim()
    if (!trimmed) {
      currentEvent = 'delta'
      return null
    }
    if (trimmed.startsWith('event:')) {
      currentEvent = trimmed.slice(6).trim() || 'delta'
      return null
    }
    if (trimmed.startsWith('data:')) {
      const dataStr = trimmed.slice(5).trim()
      if (!dataStr) return null
      try {
        const parsed = JSON.parse(dataStr) as Record<string, unknown>
        if (!parsed || typeof parsed !== 'object') return null
        return { event: currentEvent || 'delta', data: parsed }
      } catch {
        return null
      }
    }
    return null
  }
  try {
    while (true) {
      let readResult: ReadableStreamReadResult<Uint8Array> | null = null
      try {
        readResult = await reader.read()
      } catch (err) {
        if (!(err instanceof TypeError) || signal?.aborted) throw err
      }
      if (!readResult) {
        throw new Error('流式输出中途连接中断（服务端提前关闭或代理超时），请重试')
      }
      const { done, value } = readResult
      if (done) break
      buffer += decoder.decode(value, { stream: true })
      const lines = buffer.split('\n')
      buffer = lines.pop() ?? ''
      for (const line of lines) {
        const frame = parseLine(line)
        if (!frame) continue
        if (isEncryptedStream) {
          if (frame.event !== 'enc') throw new Error('SSE 收到未加密事件帧，已中止流')
          yield await decryptSseFrame(enc!, frame.data, expectedSeq++)
        } else {
          yield frame
        }
      }
    }
    buffer += decoder.decode()
    if (buffer.trim()) {
      for (const line of buffer.split('\n')) {
        const frame = parseLine(line)
        if (!frame) continue
        if (isEncryptedStream) {
          if (frame.event !== 'enc') throw new Error('SSE 收到未加密事件帧，已中止流')
          yield await decryptSseFrame(enc!, frame.data, expectedSeq++)
        } else {
          yield frame
        }
      }
    }
  } finally {
    await reader.cancel().catch(() => {})
    reader.releaseLock()
  }
}

function mapStreamTelemetryFields(parsed: Record<string, unknown>) {
  return {
    content: typeof parsed.content === 'string' ? parsed.content : undefined,
    items: Array.isArray(parsed.items)
      ? (parsed.items as AiMemoryRefItem[])
      : Array.isArray(parsed.memory_refs)
        ? (parsed.memory_refs as AiMemoryRefItem[])
        : undefined,
    name: typeof parsed.name === 'string' ? parsed.name : undefined,
    args:
      typeof parsed.arguments === 'string'
        ? parsed.arguments
        : typeof parsed.args === 'string'
          ? parsed.args
          : undefined,
    result:
      parsed.result !== undefined
        ? typeof parsed.result === 'string'
          ? parsed.result
          : JSON.stringify(parsed.result)
        : undefined,
    finish_reason: typeof parsed.finish_reason === 'string' ? parsed.finish_reason : undefined,
    prompt_tokens: typeof parsed.prompt_tokens === 'number' ? parsed.prompt_tokens : undefined,
    completion_tokens:
      typeof parsed.completion_tokens === 'number' ? parsed.completion_tokens : undefined,
    total_tokens: typeof parsed.total_tokens === 'number' ? parsed.total_tokens : undefined,
    cost_usd: typeof parsed.cost_usd === 'number' ? parsed.cost_usd : undefined,
    elapsed_ms: typeof parsed.elapsed_ms === 'number' ? parsed.elapsed_ms : undefined,
    message: typeof parsed.message === 'string' ? parsed.message : undefined,
  }
}

/**
 * 发起流式 AI 对话请求 (Server-Sent Events)
 * @route POST /api/ai/chat
 */
export async function* chatStream(
  params: {
    session_id?: number
    content: string
    model?: string
    provider?: string
    regenerate?: boolean
    enable_thinking?: boolean
    truncate_from_id?: number
    ledger_id?: number
    page_context?: AiPageContext
    privacy_mode?: AiPrivacyMode
    images?: string[]
  },
  signal?: AbortSignal,
): AsyncIterable<ChatStreamChunk> {
  for await (const { event, data: parsed } of readSseJsonEvents('/ai/chat', params, signal)) {
    yield {
      type: event as ChatStreamChunk['type'],
      ...mapStreamTelemetryFields(parsed),
      id:
        typeof parsed.id === 'string'
          ? parsed.id
          : typeof parsed.tool_call_id === 'string'
            ? parsed.tool_call_id
            : undefined,
      code: typeof parsed.code === 'number' ? parsed.code : undefined,
    }
  }
}

/**
 * 启动并流式执行指定的智能财务工作流 (Server-Sent Events)
 * @route POST /api/ai/workflows/run
 */
export async function* runWorkflowStream(
  params: {
    workflow_id: string
    session_id?: number
    content?: string
    params?: Record<string, unknown>
    privacy_mode?: AiPrivacyMode
  },
  signal?: AbortSignal,
): AsyncIterable<WorkflowStreamChunk> {
  for await (const { event, data: parsed } of readSseJsonEvents(
    '/ai/workflows/run',
    params,
    signal,
  )) {
    yield {
      type: event as WorkflowStreamChunk['type'],
      ...mapStreamTelemetryFields(parsed),
      id:
        typeof parsed.id === 'number' || typeof parsed.id === 'string'
          ? parsed.id
          : typeof parsed.tool_call_id === 'string'
            ? parsed.tool_call_id
            : undefined,
      workflow_id: typeof parsed.workflow_id === 'string' ? parsed.workflow_id : undefined,
      title: typeof parsed.title === 'string' ? parsed.title : undefined,
      total_steps: typeof parsed.total_steps === 'number' ? parsed.total_steps : undefined,
      step_index: typeof parsed.step_index === 'number' ? parsed.step_index : undefined,
      step_id: typeof parsed.step_id === 'string' ? parsed.step_id : undefined,
      progress: typeof parsed.progress === 'number' ? parsed.progress : undefined,
      status: typeof parsed.status === 'string' ? parsed.status : undefined,
      summary: typeof parsed.summary === 'string' ? parsed.summary : undefined,
      result_summary: typeof parsed.result_summary === 'string' ? parsed.result_summary : undefined,
      ok: typeof parsed.ok === 'boolean' ? parsed.ok : undefined,
      duration_ms: typeof parsed.duration_ms === 'number' ? parsed.duration_ms : undefined,
      usage:
        parsed.usage && typeof parsed.usage === 'object'
          ? (parsed.usage as WorkflowStreamChunk['usage'])
          : undefined,
      action:
        parsed.action && typeof parsed.action === 'object'
          ? (parsed.action as Record<string, unknown>)
          : undefined,
      session_id: typeof parsed.session_id === 'number' ? parsed.session_id : undefined,
    }
  }
}
