// frontend/src/api/ai-types.ts
import type { OaAiSession } from '@/types/openapi.generated'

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
  workflowData?: import('@/types').WorkflowRunState
  /** 关联的工作流配置就绪状态数据 (若该消息内嵌工作流配置卡片) */
  workflowConfig?: import('@/types').WorkflowConfigState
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
 * 流式对话返回的数据分块 (SSE Chunk)
 */
export interface ChatStreamChunk {
  /** 消息分块类型 */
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
  content?: string
  items?: AiMemoryRefItem[]
  id?: string
  name?: string
  args?: string
  result?: string
  finish_reason?: string
  prompt_tokens?: number
  completion_tokens?: number
  total_tokens?: number
  cost_usd?: number
  elapsed_ms?: number
  message?: string
  code?: number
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
 * 工作流流式执行返回的数据分块 (SSE Chunk)
 */
export interface WorkflowStreamChunk {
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
