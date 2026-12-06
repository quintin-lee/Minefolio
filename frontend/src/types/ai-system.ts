export interface WorkflowStepDef {
  step_id: string
  title: string
  description: string
}

export interface WorkflowDef {
  id: string
  title: string
  description: string
  icon: string
  step_count: number
  steps: WorkflowStepDef[]
}

export interface WorkflowStepState {
  step_index: number
  step_id: string
  title: string
  status: 'pending' | 'running' | 'completed' | 'skipped' | 'error'
  summary?: string
}

export interface WorkflowRunState {
  workflow_id: string
  title: string
  total_steps: number
  status: 'running' | 'completed' | 'cancelled' | 'error'
  steps: WorkflowStepState[]
  /** 整体执行进度 (0~1)，由 step_progress 事件更新 */
  progress?: number
}

export interface WorkflowConfigState {
  workflow_id: string
  title: string
  icon: string
  description: string
  initialParams?: Record<string, unknown>
}

/**
 * MCP 服务器传输层类型
 * - http: 走 libcurl 短连接 + JSON-RPC 2.0 streamable-HTTP transport
 * - stdio: 后端 fork 子进程 + 换行分隔 JSON-RPC 帧
 */
export type McpTransport = 'http' | 'stdio'

/**
 * MCP 服务器风险等级 (MCP 工具默认 medium, 策略 R-MCP 按此评估)
 */
export type McpRiskLevel = 'low' | 'medium' | 'high'

/**
 * 用户配置的外部 MCP 服务器
 * @see 后端 `backend/src/domain/mcp/entity.h` mf_mcp_server_t
 */
export interface McpServer {
  /** 服务器唯一标识 ID */
  id: number
  /** 所属用户 ID */
  user_id: number
  /** 用户侧展示名 (^[a-z0-9_-]{1,64}$, 同用户内唯一) */
  name: string
  /** 传输层类型 */
  transport: McpTransport
  /** 完整 URL (http transport 必填, 末尾不带 /) */
  url?: string
  /** 可执行文件路径 (stdio transport 必填, 不走 shell) */
  command?: string
  /** JSON 数组字符串, 如 '["--verbose"]' (stdio) */
  args?: string
  /** JSON 对象字符串, 继承宿主 env 并 override (stdio) */
  env?: string
  /** JSON 对象字符串, 可含 Authorization / X-Api-Key (http) */
  headers?: string
  /** 非空时实际凭证存 secret 表, 此处是 ref 名 */
  secret_ref?: string
  /** 是否启用 (0/1), 停用后工具不进入 LLM 工具集 */
  enabled: number
  /** 单次 tools/call 超时 (毫秒, 默认 30000) */
  timeout_ms: number
  /** 最近一次 tools/list 成功时间 (ISO 8601) */
  discovered_at?: string
  /** 创建时间 (ISO 8601) */
  created_at?: string
  /** 更新时间 (ISO 8601) */
  updated_at?: string
  /** 该服务器已缓存的工具数量 (list 接口附带统计) */
  tool_count?: number
}

/**
 * MCP 创建/更新入参 (部分字段可选)
 */
export interface McpServerInput {
  /** 服务器展示名 (^[a-z0-9_-]{1,64}$) */
  name: string
  /** 传输层类型 */
  transport: McpTransport
  /** 完整 URL (transport=http 时必填) */
  url?: string
  /** 可执行文件路径 (transport=stdio 时必填) */
  command?: string
  /** 启动参数 JSON 数组字符串 */
  args?: string
  /** 环境变量 JSON 对象字符串 */
  env?: string
  /** 请求头 JSON 对象字符串 */
  headers?: string
  /** 凭证引用名 */
  secret_ref?: string
  /** 是否启用 */
  enabled?: number
  /** 超时毫秒数 */
  timeout_ms?: number
}

/**
 * MCP 服务器工具缓存条目
 * @see 后端 `backend/src/domain/mcp/entity.h` mf_mcp_server_tool_t
 */
export interface McpServerTool {
  /** 工具缓存唯一标识 ID */
  id: number
  /** 归属服务器 ID */
  server_id: number
  /** 远端原始工具名 */
  tool_name: string
  /** 前缀化全名 (mcp:<serverId>:<toolName>), LLM 看到的名字 */
  qualified_name: string
  /** 远端 inputSchema.description */
  description?: string
  /** 远端 inputSchema 原文 (JSON 字符串) */
  input_schema: string
  /** 是否写操作 (从 description/注解推断, 默认 false) */
  is_mutation: number
  /** 风险等级 (low/medium/high, 默认 medium) */
  risk_level: McpRiskLevel
  /** 拉取时间 (ISO 8601) */
  fetched_at?: string
}

/**
 * MCP 探活 (initialize + tools/list) 结果
 */
export interface McpTestResult {
  /** 探活是否成功 */
  success: boolean
  /** 结果状态 ("ok" 或错误描述) */
  status: string
  /** 拉取到的工具列表 (成功时) */
  tools?: McpServerTool[]
  /** 工具总数 */
  tool_count?: number
  /** 响应延迟耗时 (毫秒) */
  latency_ms?: number
  /** 错误提示信息 */
  message?: string
}

/**
 * MCP 用户自定义脚本项 (stdio transport 辅助)
 */
export interface McpScriptItem {
  filename: string
  path: string
  command: string
  size: number
  updated_at?: number
}

/** AI 每日市场脉搏报告 */
export interface AiNewsReport {
  id: number
  user_id?: number
  ledger_id?: number
  digest_id?: number
  report_date: string
  title: string
  summary: string
  /** 列表轻量投影不含 analysis/sources; 仅展开单条按需取回后存在 */
  analysis?: string
  holdings_snapshot?: string
  affected_assets: string
  sources?: string
  model_used: string
  token_cost: number
  status: 'pending' | 'done' | 'error'
  error_msg: string
  created_at: string
}

/** 市场脉搏列表分页响应信封 */
export interface AiNewsListResponse {
  list: AiNewsReport[]
  total: number
  page: number
  page_size: number
  has_more: boolean
}

export type ImBotInstanceStatus =
  | 'pending_login'
  | 'qr_ready'
  | 'scanned'
  | 'need_verifycode'
  | 'active'
  | 'session_expired'
  | 'expired'
  | 'error'
  | 'disabled'

export interface ImBotInstance {
  id: number
  mf_user_id?: number
  platform: string
  adapter: string
  ilink_bot_id: string | null
  ilink_user_id: string | null
  im_user_id: string | null
  status: ImBotInstanceStatus
  qr_content: string | null
  qr_expires_at?: string | null
  login_epoch: number
  /** 能力档：readonly（仅查账）或 query+confirm（可微信对话记账并短码确认） */
  capability?: 'readonly' | 'query+confirm' | string
  enabled: number | boolean
  last_error: string | null
  last_seen_at: string | null
  created_at: string
  updated_at: string
}

export type NotificationCategory =
  'scheduler' | 'market_pulse' | 'insight' | 'dca' | 'task' | 'ledger' | 'system'

export type NotificationSeverity = 'info' | 'success' | 'warning' | 'error'

export interface NotificationItem {
  id: number
  user_id: number
  ledger_id: number
  ledger_name: string
  category: NotificationCategory
  severity: NotificationSeverity
  title: string
  content: string
  action_url: string
  is_read: number | boolean
  read_at: string | null
  created_at: string
}

export interface NotificationListResponse {
  list: NotificationItem[]
  total: number
  page: number
  page_size: number
  unread_count: number
}
