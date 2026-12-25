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
  | 'dividend'
  | 'interest'
  | 'split'
  | 'reverse_split'
  | 'stock_dividend'
  | 'drip'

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
  /** 资金账户余额不足时是否允许透支买入 */
  allow_overdraft?: boolean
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
