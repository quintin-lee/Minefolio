/**
 * @file AI 助手与智能工作流 API 接口模块
 * @description 提供 AI 模型获取、会话管理、流式对话 (SSE)、设置配置、工作流执行与连通性测试等功能
 */

// frontend/src/api/ai.ts
import http, { getCookie, buildApiUrl, handleAuthError } from '@/utils/http'
import { decryptSseFrame, fetchEncryptedStreamResponse } from '@/utils/payload-crypto'
import { useAuthStore } from '@/stores/auth'
import type { WorkflowDef, WorkflowRunState, WorkflowConfigState } from '@/types'
import type { OaAiSession, OaAiSessionUpdateRequest, OaIdResult } from '@/types/openapi.generated'
import type { AiPageContext } from '@/stores/copilot'

/**
 * AI 模型配置选项 (按模型提供商分组)
 */
export interface AiModelOption {
  /** 模型提供商唯一标识 (如 openai, anthropic, ollama 等) */
  provider_id: string
  /** 模型提供商可读名称 */
  provider_name: string
  /** 该提供商支持的模型名称列表 */
  models: string[]
}

/**
 * AI 对话会话信息
 */
export type AiSession = OaAiSession

/**
 * AI 对话单条消息结构
 */
export interface ToolCallInfo {
  id: string
  name: string
  args?: string
  result?: string
}

export interface AiMessage {
  /** 消息唯一标识 ID (本地生成或服务端加载) */
  id: number
  /**
   * 服务端数据库真实 ID。
   * 本次会话新发送的消息本地 id 为 Date.now() 占位，落库后由 SSE
   * `user_message_id` / `assistant_message_id` 事件回填此字段，
   * 编辑重发需用它向服务端截断历史。
   */
  server_id?: number
  /** 所属会话 ID */
  session_id: number
  /** 发送者角色 ('user': 用户, 'assistant': AI 助手) */
  role: 'user' | 'assistant'
  /** 消息正文 Markdown 文本 */
  content: string
  /** 随该条用户消息发送的多模态图片附件列表（仅本地会话态展示，不入库保存 base64） */
  images?: string[]
  /** 思考推理过程文本 (具备思考能力的模型输出，可选) */
  thinking_content?: string
  /** 工具调用记录 (AI 调用的工具及结果) */
  tool_calls?: ToolCallInfo[]
  /** 本轮回答注入参考的长期记忆溯源列表 */
  memory_refs?: AiMemoryRefItem[]
  /** 生成该回答的模型名称 (可选) */
  model?: string
  /** 消息生成时间 (ISO 8601 字符串) */
  created_at: string
  /**
   * 流式生成失败原因（可选）。
   * 与 content 解耦：失败时保留已流式输出的正文，由界面单独渲染错误条，
   * 并提供"重试"入口。
   */
  error?: string
  /** 本次生成的用量统计（随 done 事件回传，本地消息不持久化） */
  usage?: {
    prompt_tokens: number
    completion_tokens: number
    total_tokens: number
    cost_usd: number
    elapsed_ms: number
    finish_reason: string
  }
  /** 关联的工作流运行时状态数据 (若该消息触发了工作流执行) */
  workflowData?: WorkflowRunState
  /** 关联的工作流配置就绪状态数据 (若该消息内嵌工作流配置卡片) */
  workflowConfig?: WorkflowConfigState
}

/**
 * AI 提供商配置项
 */
export type AiProviderDriver = 'auto' | 'openai' | 'anthropic' | 'ollama'

export interface AiProviderConfig {
  /** 提供商标识 (如 'openai', 'anthropic', 'custom' 等) */
  id: string
  /** 提供商显示名称 */
  name: string
  /** API 基础服务地址 (Base URL) */
  base_url: string
  /**
   * 协议驱动类型：请求体中字段缺失时由后端继承旧值；
   * 显式 "auto" 为重置契约（清空旧驱动，按 provider id / base_url 重新推断）；
   * 显式 "" 同样清空驱动
   */
  driver?: AiProviderDriver
  /** 明文 API Key (仅前端提交时携带) */
  api_key?: string
  /** 加密存储的 API Key (后端返回脱敏或加密后的值) */
  api_key_enc?: string
  /** 是否已配置 API Key */
  has_api_key?: boolean
  /** 该提供商下启用的模型列表 */
  models: string[]
}

export type AiPrivacyMode = 'full' | 'quantized' | 'ratio_only'

export interface AiMemoryRefItem {
  id: number
  kind: 'profile' | 'preference' | 'rule' | 'fact'
  title: string
  memory_key: string
  ledger_id: number
  pinned: boolean
  match_mode: string
}

export interface AiVectorSettings {
  driver: 'none' | 'qdrant'
  endpoint: string
  api_key?: string
  api_key_enc?: string
  has_api_key?: boolean
  collection: string
  embedding_provider: string
  embedding_base_url: string
  embedding_api_key?: string
  embedding_api_key_enc?: string
  has_embedding_api_key?: boolean
  embedding_model: string
  embedding_dim: number
  effective_driver?: string
  effective_endpoint?: string
  effective_collection?: string
  effective_embedding_model?: string
}

/**
 * AI 系统全局设置
 */
export interface AiSettings {
  /** 各模型提供商配置列表 */
  providers: AiProviderConfig[]
  /** 默认选中的提供商 ID */
  default_provider: string
  /** 默认选中的模型名称 */
  default_model: string
  /** 携带的历史上下文消息轮数 */
  context_size: number
  /** 全局系统提示词 (System Prompt) */
  system_prompt: string
  /** 配置的数据隐私脱敏模式 */
  privacy_mode?: AiPrivacyMode
  /** 服务端实际生效的隐私模式（受环境变量与配置单调取严） */
  effective_privacy_mode?: AiPrivacyMode
  /** 外部向量库与 Embedding 混合检索配置 */
  vector?: AiVectorSettings
}

/**
 * 获取系统所有已配置的 AI 模型列表 (按提供商分组)
 * @route GET /api/ai/models
 * @returns 模型配置选项数组
 */
export async function getModels(): Promise<AiModelOption[]> {
  const r = await http.get<AiModelOption[]>('/ai/models')
  return Array.isArray(r) ? r : []
}

/**
 * 分页获取用户的 AI 对话会话列表
 * @route GET /api/ai/sessions
 * @param params 分页参数
 * @param params.page 当前页码
 * @param params.page_size 每页数量
 * @returns 分页会话列表响应
 */
export async function listSessions(params?: { page?: number; page_size?: number }) {
  return http.get<{ list: AiSession[]; total?: number }>('/ai/sessions', { params })
}

/**
 * 创建新的 AI 对话会话
 * @route POST /api/ai/sessions
 * @param model 初始指定的模型名称 (可选)
 * @param provider 初始指定的提供商标识 (可选)
 * @returns 创建成功后的会话信息
 */
export async function createSession(
  model?: string,
  provider?: string,
): Promise<OaIdResult | OaAiSession> {
  return http.post<OaIdResult | OaAiSession>('/ai/sessions', { model, provider })
}

/**
 * 获取指定 ID 的会话详情
 * @route GET /api/ai/sessions/:id
 * @param id 会话 ID
 * @returns 会话详情数据
 */
export async function getSession(id: number) {
  return http.get<OaAiSession>(`/ai/sessions/${id}`)
}

/**
 * 更新指定会话的属性 (如重命名标题、切换模型)
 * @route PUT /api/ai/sessions/:id
 * @param id 会话 ID
 * @param data 更新内容
 * @param data.title 新的会话标题
 * @param data.model 新的模型名称
 * @returns 更新结果
 */
export async function updateSession(id: number, data: OaAiSessionUpdateRequest): Promise<void> {
  return http.put<void>(`/ai/sessions/${id}`, data)
}

/**
 * 删除指定的会话及所有历史消息
 * @route DELETE /api/ai/sessions/:id
 * @param id 会话 ID
 * @returns 删除操作结果
 */
export async function deleteSession(id: number) {
  return http.delete<void>(`/ai/sessions/${id}`)
}

/**
 * 分页获取指定会话下的历史消息记录
 * @route GET /api/ai/sessions/:sessionId/messages
 * @param sessionId 会话 ID
 * @param page 当前页码 (默认 1)
 * @param page_size 每页条数 (默认 50)
 * @returns 分页消息列表
 */
export async function getMessages(sessionId: number, page = 1, page_size = 50) {
  return http.get<{ list: AiMessage[]; total: number }>(`/ai/sessions/${sessionId}/messages`, {
    params: { page, page_size },
  })
}

/**
 * 流式对话返回的数据分块 (SSE Chunk)
 */
export interface ChatStreamChunk {
  /** 消息分块类型: 'delta' (增量文本), 'thinking' (思考过程文本), 'tool_call' (工具调用), 'tool_result' (工具结果), 'done' (生成结束), 'error' (发生错误), 'user_message_id' / 'assistant_message_id' (服务端落库 ID 回传) */
  type:
    | 'delta'
    | 'thinking'
    | 'tool_call'
    | 'tool_result'
    | 'memory_context'
    | 'done'
    | 'error'
    | 'user_message_id'
    | 'assistant_message_id'
  /** 增量文本内容 (当 type 为 'delta' 或 'thinking' 时) */
  content?: string
  /** 本轮参考的长期记忆列表 (当 type 为 'memory_context' 时) */
  items?: AiMemoryRefItem[]
  /** 工具调用 ID (当 type 为 'tool_call' / 'tool_result' 时) */
  id?: string
  /** 工具名称 (当 type 为 'tool_call' / 'tool_result' 时) */
  name?: string
  /** 工具参数 JSON (当 type 为 'tool_call' 时) */
  args?: string
  /** 工具执行结果 JSON (当 type 为 'tool_result' 时) */
  result?: string
  /** 生成结束原因 (如 'stop', 'budget', 'length' 等；type 为 'done' 时) */
  finish_reason?: string
  /** 输入 Token 数 (type 为 'done' 时) */
  prompt_tokens?: number
  /** 输出 Token 数 (type 为 'done' 时) */
  completion_tokens?: number
  /** 总 Token 数 (type 为 'done' 时) */
  total_tokens?: number
  /** 预估成本 (USD, type 为 'done' 时) */
  cost_usd?: number
  /** 本次运行耗时 (毫秒, type 为 'done' 时) */
  elapsed_ms?: number
  /** 错误信息 (当 type 为 'error' 时) */
  message?: string
  /** 错误码 (当 type 为 'error' 时；对应 Runtime 错误分类) */
  code?: number
}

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
 * 发起流式 AI 对话请求 (Server-Sent Events)
 * @route POST /api/ai/chat
 * @param params 对话请求参数
 * @param params.session_id 会话 ID (若未传则在后端新建)
 * @param params.content 用户输入的提示词文本
 * @param params.model 使用的模型名称 (可选)
 * @param params.provider 使用的模型提供商 (可选)
 * @param params.regenerate 是否为重新生成上一轮回答 (可选)
 * @param params.enable_thinking 是否开启思考推理模式 (可选，针对 Agnes / DeepSeek R1 / o1 等具备推理链的模型)
 * @param params.truncate_from_id 编辑重发：服务端截断此消息 ID（含）之后的全部历史 (可选)
 * @param params.ledger_id 账本 ID (可选)
 * @param params.page_context 当前页面结构化上下文 (可选)
 * @param params.privacy_mode 隐私脱敏模式 (可选)
 * @param params.images 多模态图片附件 data URL 列表 (最多 3 张, 可选)
 * @param signal 用于中断流式请求的 AbortSignal
 * @returns 异步可迭代的数据分块生成器 AsyncIterable<ChatStreamChunk>
 */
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
 * 获取系统 AI 配置设置 (提供商、API Key、默认模型、上下文轮数等)
 * @route GET /api/settings/ai
 * @returns AI 系统配置设置对象
 */
export async function getSettings(): Promise<AiSettings> {
  return http.get<AiSettings>('/settings/ai')
}

/**
 * 更新系统 AI 配置设置
 * @route PUT /api/settings/ai
 * @param settings 部分或全部更新的 AI 设置
 * @returns 更新操作结果
 */
export async function updateSettings(settings: Partial<AiSettings>) {
  return http.put<void>('/settings/ai', settings)
}

/**
 * AI 服务连通性测试返回结果
 */
export interface AiTestConnectionResult {
  /** 连通测试是否成功 */
  success: boolean
  /** 响应延迟耗时 (毫秒) */
  latency_ms: number
  /** 结果描述或错误提示信息 */
  message: string
}

/**
 * 测试指定 AI 提供商的 API 连通性
 * @route POST /api/settings/ai/test
 * @param data 提供商测试参数
 * @param data.id 提供商标识
 * @param data.base_url 自定义基础地址 (可选)
 * @param data.api_key 明文 API Key (可选)
 * @param data.api_key_enc 加密后的 API Key (可选)
 * @param data.model 测试用的模型名称 (可选)
 * @returns 连通性测试结果对象
 */
export async function testAiConnection(data: {
  id: string
  base_url?: string
  driver?: string
  api_key?: string
  api_key_enc?: string
  model?: string
}): Promise<AiTestConnectionResult> {
  const r = await http.post<AiTestConnectionResult>('/settings/ai/test', data)
  return r || { success: false, latency_ms: 0, message: '测试失败' }
}

/**
 * 远程从提供商服务拉取其支持的模型列表 (如从 Ollama 或 OpenAI 拉取)
 * @route POST /api/settings/ai/fetch-models
 * @param data 请求参数 (包含提供商地址与 Key)
 * @returns 该提供商支持的模型名称列表
 */
export async function fetchAiModels(data: {
  id: string
  base_url?: string
  driver?: string
  api_key?: string
  api_key_enc?: string
}): Promise<string[]> {
  const res = await http.post<{ models?: string[] }>('/settings/ai/fetch-models', data)
  return Array.isArray(res?.models) ? res.models : []
}

/**
 * 用户确认执行 AI 拟录入动作（记账/转账/创建分类/创建标签/储蓄目标/投资交易）
 * @route POST /api/ai/actions/confirm
 * @param payload.action_type 动作类型
 * @param payload.draft_token 服务端 propose 工具签发的 HMAC 令牌
 * @returns 工具执行结果（{success:true,id,message} 或 {error}）
 */
export async function confirmAction(payload: {
  action_type: import('@/utils/normalize-action').ActionType
  draft_token: string
  session_id?: number
  amount?: number
  type?: string
  date?: string
  category_id?: number
  asset_id?: number
  from_asset_id?: number
  to_asset_id?: number
  note?: string
  [key: string]: unknown
}) {
  return http.post<{ success?: boolean; id?: number; message?: string; error?: string }>(
    '/ai/actions/confirm',
    payload,
  )
}

/**
 * 用户确认执行 AI 批量拟录入动作（原子执行，任一失败整批回滚）
 * @route POST /api/ai/actions/confirm-batch
 * @param payload.draft_token 服务端 propose_batch_actions 工具签发的复合 HMAC 令牌
 * @param payload.actions 动作数组（与拟录入草案完全一致）
 */
export async function confirmBatchActions(payload: {
  draft_token: string
  session_id?: number
  actions: Array<{
    action_type: 'daily_expense' | 'transfer'
    amount: number
    type?: string
    date?: string
    category_id?: number
    asset_id?: number
    from_asset_id?: number
    to_asset_id?: number
    note?: string
  }>
}) {
  return http.post<{ success?: boolean; error?: string; message?: string }>(
    '/ai/actions/confirm-batch',
    payload,
  )
}

/**
 * 获取可用的预定义智能财务工作流列表
 * @route GET /api/ai/workflows
 * @returns 工作流定义对象数组
 */
export async function getWorkflows(): Promise<WorkflowDef[]> {
  const r = await http.get<WorkflowDef[]>('/ai/workflows')
  return Array.isArray(r) ? r : []
}

/**
 * 工作流流式执行返回的数据分块 (SSE Chunk)
 */
export interface WorkflowStreamChunk {
  /** 分块事件类型 */
  type:
    | 'workflow_start'
    | 'step_start'
    | 'step_progress'
    | 'step_complete'
    | 'step_skipped'
    | 'step_compensated'
    | 'workflow_cancelled'
    | 'delta'
    | 'thinking'
    | 'tool_call'
    | 'tool_result'
    | 'memory_context'
    | 'workflow_complete'
    | 'done'
    | 'error'
    | 'user_message_id'
    | 'assistant_message_id'
  items?: AiMemoryRefItem[]
  id?: number | string
  workflow_id?: string
  title?: string
  total_steps?: number
  step_index?: number
  step_id?: string
  progress?: number
  status?: string
  summary?: string
  content?: string
  name?: string
  args?: string
  result?: string
  result_summary?: string
  ok?: boolean
  duration_ms?: number
  finish_reason?: string
  prompt_tokens?: number
  completion_tokens?: number
  total_tokens?: number
  cost_usd?: number
  elapsed_ms?: number
  usage?: {
    prompt_tokens?: number
    completion_tokens?: number
    total_tokens?: number
    cost_usd?: number
    elapsed_ms?: number
    finish_reason?: string
  }
  action?: Record<string, unknown>
  session_id?: number
  message?: string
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
