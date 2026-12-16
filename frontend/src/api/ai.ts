/**
 * @file AI 助手与智能工作流 API 接口模块
 * @description 提供 AI 模型获取、会话管理、流式对话 (SSE)、设置配置、工作流执行与连通性测试等功能
 */

// frontend/src/api/ai.ts
import http from '@/utils/http'
import type { WorkflowDef } from '@/types'
import type { OaAiSession, OaAiSessionUpdateRequest, OaIdResult } from '@/types/openapi.generated'
import type { AiModelOption, AiSession, AiSettings, AiTestConnectionResult } from './ai-types'

export * from './ai-types'
export * from './ai-stream'

/**
 * 获取系统所有已配置的 AI 模型列表 (按提供商分组)
 * @route GET /api/ai/models
 */
export async function getModels(): Promise<AiModelOption[]> {
  const r = await http.get<AiModelOption[]>('/ai/models')
  return Array.isArray(r) ? r : []
}

/**
 * 分页获取用户的 AI 对话会话列表
 * @route GET /api/ai/sessions
 */
export async function listSessions(params?: { page?: number; page_size?: number }) {
  return http.get<{ list: AiSession[]; total?: number }>('/ai/sessions', { params })
}

/**
 * 创建新的 AI 对话会话
 * @route POST /api/ai/sessions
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
 */
export async function getSession(id: number) {
  return http.get<OaAiSession>(`/ai/sessions/${id}`)
}

/**
 * 更新指定会话的属性 (如重命名标题、切换模型)
 * @route PUT /api/ai/sessions/:id
 */
export async function updateSession(id: number, data: OaAiSessionUpdateRequest): Promise<void> {
  return http.put<void>(`/ai/sessions/${id}`, data)
}

/**
 * 删除指定的会话及所有历史消息
 * @route DELETE /api/ai/sessions/:id
 */
export async function deleteSession(id: number) {
  return http.delete<void>(`/ai/sessions/${id}`)
}

/**
 * 分页获取指定会话下的历史消息记录
 * @route GET /api/ai/sessions/:sessionId/messages
 */
export async function getMessages(sessionId: number, page = 1, page_size = 50) {
  return http.get<{ list: import('./ai-types').AiMessage[]; total: number }>(
    `/ai/sessions/${sessionId}/messages`,
    {
      params: { page, page_size },
    },
  )
}

/**
 * 获取系统 AI 配置设置
 * @route GET /api/settings/ai
 */
export async function getSettings(): Promise<AiSettings> {
  return http.get<AiSettings>('/settings/ai')
}

/**
 * 更新系统 AI 配置设置
 * @route PUT /api/settings/ai
 */
export async function updateSettings(settings: Partial<AiSettings>) {
  return http.put<void>('/settings/ai', settings)
}

/**
 * 测试指定 AI 提供商的 API 连通性
 * @route POST /api/settings/ai/test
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
 * 远程从提供商服务拉取其支持的模型列表
 * @route POST /api/settings/ai/fetch-models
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
 * 用户确认执行 AI 拟录入动作
 * @route POST /api/ai/actions/confirm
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
 * 用户确认执行 AI 批量拟录入动作
 * @route POST /api/ai/actions/confirm-batch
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
 */
export async function getWorkflows(): Promise<WorkflowDef[]> {
  const r = await http.get<WorkflowDef[]>('/ai/workflows')
  return Array.isArray(r) ? r : []
}
