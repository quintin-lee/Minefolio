export type CategoryType = 'asset' | 'income' | 'expense' | 'transaction'

export interface Category {
  id: number
  name: string
  parent_id: number | null
  type: CategoryType
  asset_type?: string
  currency: string
  icon?: string
  sort_order: number
  children?: Category[]
}

export interface Asset {
  id: number
  user_id: number
  category_id: number
  name: string
  account_no?: string
  symbol?: string
  quote_source?: string
  last_sync_at?: string
  current_value: number
  currency: string
  note?: string
  created_at: string
  updated_at: string
  category_name?: string
  asset_type?: string
  quantity?: number
  cost_basis?: number
  net_value?: number
  /** 归属账户 ID (可选) */
  account_id?: number | null
  /** 归属账户名称 (列表/详情 JOIN 返回) */
  account_name?: string
  /** 归属账户机构类型 (列表/详情 JOIN 返回) */
  institution?: string
}

/** 账户 (accounts 表；现金/银行卡/平台等资金账户维度) */
export interface Account {
  id: number
  ledger_id: number
  name: string
  institution: string
  account_no?: string
  currency: string
  icon?: string
  note?: string
  sort_order: number
  archived: number
  created_at: string
  updated_at: string
  /** 该账户下资产数量 */
  asset_count: number
  /** 该账户下资产市值合计 */
  total_value: number
  /** 账户细粒度 RBAC 权限级别（当前用户的有效权限或配置） */
  permission_level?: 'inherit' | 'none' | 'viewer' | 'operator' | 'manager'
  /** 是否已脱敏余额 (mask_balance) */
  is_balance_masked?: boolean
  /** 是否已脱敏卡号 (mask_account_no) */
  is_account_no_masked?: boolean
}

/** 账户细粒度 RBAC 权限条目 (account_permissions) */
export interface AccountPermission {
  id?: number
  ledger_id: number
  account_id: number
  user_id: number
  username?: string
  account_name?: string
  permission_level: 'inherit' | 'none' | 'viewer' | 'operator' | 'manager'
  mask_balance: number | boolean
  mask_account_no: number | boolean
  created_at?: string
  updated_at?: string
}

/** 批量设置账户权限请求载荷条目 */
export interface AccountPermissionBatchItem {
  account_id?: number
  user_id?: number
  permission_level: 'inherit' | 'none' | 'viewer' | 'operator' | 'manager'
  mask_balance?: boolean | number
  mask_account_no?: boolean | number
}

/** 创建账户请求载荷 (POST /api/accounts) */
export interface AccountInput {
  name: string
  institution: string
  account_no?: string
  currency?: string
  icon?: string
  note?: string
  sort_order?: number
  ledger_id?: number
}

/** 更新账户请求载荷 (PUT /api/accounts/:id；省略字段不更新) */
export interface AccountUpdate {
  name?: string
  institution?: string
  account_no?: string
  currency?: string
  icon?: string
  note?: string
  sort_order?: number
  archived?: boolean
}

export type Direction = 'in' | 'out' | 'neutral'

export type TransactionType =
  | 'deposit'
  | 'withdrawal'
  | 'buy'
  | 'sell'
  | 'transfer_in'
  | 'transfer_out'
  | 'fee'
  | 'income'
  | 'loss'
  | 'interest'

export interface Transaction {
  id: number
  asset_id: number
  linked_asset_id?: number | null
  category_id: number
  transaction_type: TransactionType
  source_type?: 'income' | 'expense'
  direction?: Direction
  linked_direction?: Direction
  amount: number
  price_per_unit?: number
  quantity?: number
  fee?: number
  currency: string
  transaction_date: string
  note?: string
  is_opening?: boolean
  asset_name?: string
  linked_asset_name?: string
  category_name?: string
}

/** 创建/更新交易流水时的请求载荷 (POST/PUT /api/transactions) */
export interface TransactionInput {
  /** 主资产账户 ID */
  asset_id: number
  /** 关联出资/目标资产 ID (转账、买入出资等) */
  linked_asset_id?: number | null
  /** 交易分类 ID */
  category_id?: number | null
  /** 交易类型 */
  transaction_type: TransactionType
  /** 交易总金额 */
  amount: number
  /** 成交单价 (投资类型交易) */
  price_per_unit?: number
  /** 成交数量/份额 (投资类型交易) */
  quantity?: number
  /** 手续费金额 (大于 0 时服务端自动写入子交易) */
  fee?: number
  /** 币种 (如 'CNY', 'USD')，缺省由服务端按资产币种处理 */
  currency?: string
  /** 交易发生时间 (YYYY-MM-DD) */
  transaction_date: string
  /** 备注说明 */
  note?: string
  /** 收支方向 (创建时可选，缺省 'expense') */
  source_type?: 'income' | 'expense'
  /** 是否为历史期初持仓补录（仅买入生效，不将历史价差计入当日盈亏） */
  is_opening?: boolean
}

export type ExpenseType = 'income' | 'expense'

/** 创建/更新分类时的请求载荷 (POST/PUT /api/categories) */
export interface CategoryInput {
  /** 分类名称 */
  name: string
  /** 分类用途类型 */
  type: CategoryType
  /** 币种代码 (如 'CNY') */
  currency: string
  /** 资产细分类型 (仅 type='asset' 时有效) */
  asset_type?: string
  /** 父分类 ID (可选，未指定则为根分类) */
  parent_id?: number | null
  /** 图标名称 (可选，null 表示清除图标) */
  icon?: string | null
  /** 排序序号 (可选) */
  sort_order?: number
}

/** 创建/更新资产时的请求载荷 (POST/PUT /api/assets) */
export interface AssetInput {
  /** 资产名称 */
  name: string
  /** 所属分类 ID */
  category_id: number
  /** 币种代码 (如 'CNY') */
  currency: string
  /** 账户编号 (可选) */
  account_no?: string
  /** 证券代码 (投资类资产，可选) */
  symbol?: string
  /** 行情源 (投资类资产，可选) */
  quote_source?: string
  /** 当前估值 (非投资类资产，可选) */
  current_value?: number
  /** 持有数量/份额 (投资类资产，可选) */
  quantity?: number
  /** 成本价 (投资类资产，可选) */
  cost_basis?: number
  /** 最新净值 (基金类资产，可选) */
  net_value?: number
  /** 备注说明 (可选) */
  note?: string
  /** 归属账户 ID (可选) */
  account_id?: number | null
}

export interface Tag {
  id: number
  user_id: number
  name: string
  color: string
  created_at: string
}

export interface DailyExpense {
  id: number
  user_id: number
  category_id: number
  asset_id: number
  asset_name?: string
  expense_type: ExpenseType
  amount: number
  currency: string
  expense_date: string
  note?: string
  tags?: Tag[]
  category_name?: string
  created_at: string
  updated_at: string
}

/** 创建/更新日常收支记录时的请求载荷 (POST/PUT /api/daily-expenses) */
export interface DailyExpenseInput {
  /** 分类 ID (null 表示未指定) */
  category_id: number | null
  /** 扣款/入账资产账户 ID (null 表示未指定) */
  asset_id: number | null
  /** 收支类型 */
  expense_type: ExpenseType
  /** 金额 */
  amount: number
  /** 发生日期 (YYYY-MM-DD) */
  expense_date: string
  /** 币种代码 (缺省 CNY) */
  currency?: string
  /** 备注说明 (可选) */
  note?: string
  /** 关联标签列表 (可选) */
  tags?: Array<{ id?: number; name: string; color: string }>
}

export interface Summary {
  total_assets: number
  total_liabilities: number
  net_worth: number
  /** 按资产分类的市值汇总 (服务端 /api/summary 返回 { category, value } 列表) */
  category_breakdown: { category: string; value: number }[]
  trend: { date: string; net_worth: number }[]
}

export interface ExpenseMonthly {
  year: number
  month: number
  total_income: number
  total_expense: number
  balance: number
  by_category: { name: string; type: ExpenseType; amount: number; pct: number }[]
  by_tag: { tag_name: string; amount: number; count: number }[]
  daily_breakdown: { date: string; income: number; expense: number }[]
}

export interface PageResult<T> {
  list: T[]
  total: number
  page: number
  page_size: number
}

export interface TransactionMonthly {
  total_volume: number
  inflows: number
  outflows: number
  count: number
}

export interface ApiResponse<T> {
  code: number
  message: string
  data: T
}

export interface AssetBalanceLog {
  id: number
  asset_id: number
  asset_name?: string
  user_id: number
  delta: number
  balance_after: number
  source_type: string
  source_id: number
  note?: string
  created_at: string
}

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

export interface MarketSearchItem {
  symbol: string
  name: string
  source: string
  market_desc: string
  current_price: number
  currency: string
}

export interface MarketQuote {
  symbol: string
  name: string
  source: string
  current_price: number
  change_percent: number
  currency: string
  quote_time: string
}

export interface PriceHistoryItem {
  id: number
  asset_id: number
  price_date: string
  price: number
  currency: string
  created_at: string
}

export interface MarketSettings {
  market_proxy: string
  market_auto_sync: boolean
  market_sync_interval_min: number
  market_sync_mode?: 'trading_hours' | 'interval' | 'manual'
}

export interface TestProxyResult {
  success: boolean
  message: string
  latency_ms: number
}

/* DCA Plans */
export interface DcaPlan {
  id: number
  user_id: number
  target_asset_id: number
  funding_asset_id: number
  name: string
  frequency: 'weekly' | 'biweekly' | 'monthly'
  day_of_period: number
  amount: number
  target_profit_rate: number
  target_total_amount: number
  target_total_periods: number
  status: 'active' | 'paused' | 'completed'
  note?: string
  created_at: string
  updated_at: string
  target_asset_name?: string
  target_symbol?: string
  target_net_value?: number
  target_quantity?: number
  target_cost_basis?: number
  target_current_value?: number
  target_quote_source?: string
  target_currency?: string
  funding_asset_name?: string
  funding_currency?: string
  executed_periods?: number
  total_invested_amount?: number
  profit_rate?: number
  profit_target_reached?: boolean
}

export interface DcaPlanSummary {
  total_plans: number
  active_count: number
  total_invested: number
  total_current_value: number
  total_pnl: number
  total_pnl_pct: number
}

export interface DcaPlanListParams {
  page?: number
  page_size?: number
  status?: string
}

export interface DcaPlanPageResult extends PageResult<DcaPlan> {
  summary?: DcaPlanSummary
}

export interface DcaExecution {
  id: number
  plan_id: number
  user_id: number
  period_date: string
  planned_amount: number
  actual_amount: number
  executed_price: number
  executed_quantity: number
  transaction_id?: number
  status: 'pending' | 'confirmed' | 'skipped'
  created_at: string
  updated_at?: string
  plan_name?: string
  target_asset_id?: number
  funding_asset_id?: number
  target_profit_rate?: number
  target_asset_name?: string
  target_symbol?: string
  target_net_value?: number
  target_currency?: string
  funding_asset_name?: string
  funding_currency?: string
}

/* Cashflow Schedules & Calendar */
export interface CashflowSchedule {
  id: number
  user_id: number
  source_asset_id: number
  target_asset_id: number
  name: string
  flow_type: 'dividend' | 'interest' | 'rent' | 'maturity' | string
  frequency: 'once' | 'monthly' | 'quarterly' | 'semi_annual' | 'annual'
  start_date: string
  end_date?: string
  expected_amount: number
  status: 'active' | 'completed' | 'cancelled'
  note?: string
  created_at: string
  updated_at?: string
  source_asset_name?: string
  source_symbol?: string
  target_asset_name?: string
  target_currency?: string
}

export interface CashflowCalendarEvent {
  id?: number
  schedule_id?: number
  source_asset_id?: number
  target_asset_id?: number
  date: string
  name: string
  source_asset_name?: string
  target_asset_name?: string
  flow_type: string
  amount: number
  currency: string
  is_actual: boolean
  status: 'confirmed' | 'projected'
}

export interface MonthlyCashflowSummary {
  year: number
  month: number
  year_month: string
  actual_total: number
  projected_total: number
  annual_projected_total: number
  events: CashflowCalendarEvent[]
}

/* Multi-Ledger Spaces */
export interface Ledger {
  id: number
  owner_id: number
  name: string
  description?: string
  currency: string
  icon?: string
  color?: string
  is_default: boolean | number
  invite_code?: string
  invite_expires_at?: string
  created_at: string
  updated_at?: string
  my_role: 'owner' | 'editor' | 'viewer'
  owner_username?: string
  member_count?: number
  total_assets?: number
}

export interface LedgerMember {
  id: number
  ledger_id: number
  user_id: number
  username: string
  role: 'owner' | 'editor' | 'viewer'
  joined_at: string
}

export interface LedgerInviteResult {
  invite_code: string
  expires_at: string
}

/** 单币种资产池聚合数据 */
export interface CurrencyBucket {
  /** 币种代码 (如 "USD", "CNY", "HKD") */
  currency: string
  /** 该币种下的资产及负债账户数 */
  asset_count: number
  /** 原币计价的资产总额 */
  original_assets: number
  /** 原币计价的负债总额 */
  original_liabilities: number
  /** 原币计价的净资产总额 (original_assets - original_liabilities) */
  original_net_worth: number
  /** 该币种折合基准币种的汇率 */
  rate_to_base: number
  /** 折合为基准币种后的净资产额 */
  converted_net_worth: number
  /** 占全盘折算净资产的百分比 (0-100) */
  percentage: number
}

/** 多币种汇总与基准币种统一折算报表模型 */
export interface MultiCurrencySummary {
  /** 当前报表计算采用的基准币种 (默认 "CNY") */
  base_currency: string
  /** 全盘统一折算后的净资产总额 (CNY) */
  total_net_worth: number
  /** 全盘统一折算后的总资产规模 (CNY) */
  total_assets: number
  /** 全盘统一折算后的总负债规模 (CNY) */
  total_liabilities: number
  /** 各币种分桶统计明细列表 */
  currencies: CurrencyBucket[]
}

/** OAuth2 / OIDC 第三方单点登录服务商信息 */
export interface OAuthProvider {
  /** 服务商标识 (如 "github", "oidc") */
  id: string
  /** 显示名称 (如 "GitHub", "企业统一认证") */
  name: string
  /** 图标名称 (Iconify 格式) */
  icon?: string
  /** 触发授权跳转的前端入口或 API 授权地址 */
  auth_url: string
}

/** 外汇汇率历史每日走势快照点 */
export interface FxHistoryPoint {
  /** 快照日期 (YYYY-MM-DD) */
  rate_date: string
  /** 对基准币种汇率数值 */
  rate: number
  /** 基准币种 (如 "CNY") */
  base_currency: string
  /** 目标外币 (如 "USD") */
  target_currency: string
}

/** 外币资产「价格涨跌 vs 汇率损益」双因子拆解明细条目 */
export interface FxPnlAssetItem {
  /** 资产 ID */
  asset_id: number
  /** 资产名称 (如 "苹果股票", "标普500 ETF") */
  asset_name: string
  /** 计价币种 (如 "USD", "HKD") */
  currency: string
  /** 所属分类名称 */
  category_name: string
  /** 原币持仓成本 */
  cost_basis_orig: number
  /** 原币当前市值 */
  current_value_orig: number
  /** 当前对基准币的实时汇率 */
  current_fx_rate: number
  /** 买入建仓时的历史加权汇率 */
  cost_fx_rate: number
  /** 资产标的自身价格盈亏 (折合基准币 CNY): (current_value - cost_basis) * current_fx_rate */
  asset_pnl_base: number
  /** 纯外汇汇率波动汇兑损益 (折合基准币 CNY): cost_basis * (current_fx_rate - cost_fx_rate) */
  fx_pnl_base: number
  /** 综合总回报 (折合基准币 CNY): asset_pnl_base + fx_pnl_base */
  combined_pnl_base: number
  /** 汇率回报率百分比: ((current_fx_rate - cost_fx_rate) / cost_fx_rate) * 100 */
  fx_return_rate: number
}

/** 外汇与汇兑损益综合分析报表模型 */
export interface FxPnlReport {
  /** 基准币种 (默认 "CNY") */
  base_currency: string
  /** 境外外币资产按买入成本折算基准币总额 */
  total_foreign_cost_base: number
  /** 境外外币资产按当前市值折算基准币总额 */
  total_foreign_market_base: number
  /** 所有外币资产的标的价格总盈亏 (CNY) */
  total_asset_pnl_base: number
  /** 所有外币资产的纯汇率变动总汇兑损益 (CNY) */
  total_fx_pnl_base: number
  /** 境外资产综合总回报 (CNY) */
  total_combined_pnl_base: number
  /** 外币资产明细列表 */
  assets: FxPnlAssetItem[]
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

/** 全球交易所时区交易钟模型 */
export interface MarketClockItem {
  market: string
  name: string
  timezone: string
  status: 'open' | 'closed' | 'pre' | 'after'
  open_time: string
  close_time: string
}

/** 全球宏观大盘指数模型 */
export interface GlobalIndexItem {
  symbol: string
  name: string
  category: 'cn' | 'us' | 'hk' | 'global' | 'crypto'
  region_flag: string
  current_price: number
  change_amount: number
  change_percent: number
  open_price: number
  high_price: number
  low_price: number
  prev_close: number
  currency: string
  quote_time: string
  sparkline: number[]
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

/** 全球大盘实时聚合响应数据模型 */
export interface GlobalIndicesData {
  updated_at: string
  market_clocks: MarketClockItem[]
  indices: GlobalIndexItem[]
}

/* ── 持仓总览 (对标支付宝/天天基金) ─────────────────────────── */

/** 持仓总览 API 响应模型 */
export interface PositionOverview {
  /** 非负债资产合计市值 (CNY 折算) */
  total_assets: number
  /** 负债合计市值 */
  total_liabilities: number
  /** 净资产 (total_assets − total_liabilities) */
  net_worth: number
  /** 总成本基础 */
  total_cost: number
  /** 累计总盈亏 */
  total_pnl: number
  /** 总回报率 (%) */
  total_return_pct: number
  /** 当日盈亏 (按最新净值计算的持仓当日盈亏) */
  daily_pnl: number
  /** 当日盈亏率 (%) */
  daily_pnl_pct?: number
  /** 当日盈亏对应净值日期 */
  daily_pnl_date?: string
  /** 今日已确认更新标的数 */
  updated_today_count?: number
  /** 今日盘中估算标的数 */
  estimated_today_count?: number
  /** 活跃持仓总数 */
  active_holding_count?: number
  /** 赫芬达尔集中度指数 HHI (0~1，越接近 1 越集中) */
  hhi: number
  /** 最大单一持仓占比 (0~1) */
  max_holding_weight: number
  /** 最大持仓资产 ID */
  max_holding_asset_id: number
  /** 最大持仓资产名称 */
  max_holding_name: string
  /** 非负债资产数量 */
  asset_count: number
  /** 分类聚合 (饼图数据) */
  by_category: { name: string; value: number; pct: number }[]
}

/** 区间收益率 (单只资产) */
export interface IntervalReturns {
  ret_1m: number
  valid_1m: number
  ret_3m: number
  valid_3m: number
  ret_6m: number
  valid_6m: number
  ret_1y: number
  valid_1y: number
  ret_all: number
  valid_all: number
}

/** 当日涨跌 (单只资产) */
export interface DailyChange {
  /** 涨跌额 (绝对值，CNY 折算) */
  change: string
  /** 涨跌幅 (%) */
  pct: number
}

/** 单只资产详情扩展字段 (asset_usecase_get 响应) */
export interface AssetDetailResponse {
  id: number
  name: string
  asset_type: string
  currency: string
  quantity: number
  cost_basis: number
  net_value: number
  current_value: number
  /** 占组合总市值权重 (0-1) */
  portfolio_weight?: number
  /** 区间收益率 */
  interval_returns?: IntervalReturns
  /** 当日涨跌 */
  daily_change?: DailyChange
  /** 上一净值日净值 */
  prev_net_value?: number
  /** 最新净值日期 */
  nav_date?: string
  /** 是否盘中估算净值 */
  is_estimated?: boolean
  /** 当日盈亏金额 */
  daily_pnl?: number
  /** 当日盈亏率 (%) */
  daily_pnl_pct?: number
  /** 是否为建仓日/含期初补录 */
  is_opening_day?: boolean
  /** 交易流水 */
  transactions: {
    id: number
    transaction_type: string
    amount: number
    quantity: number
    price_per_unit: number
    currency: string
    transaction_date: string
    note: string
    is_opening?: boolean
  }[]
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

export * from './chat-panel'
export * from './skill'
export * from './scheduler'

export type NotificationCategory =
  | 'scheduler'
  | 'market_pulse'
  | 'insight'
  | 'dca'
  | 'task'
  | 'ledger'
  | 'system'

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
