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
