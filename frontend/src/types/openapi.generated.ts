// AUTO-GENERATED from docs/openapi/openapi.yaml — do not edit by hand.
// Regenerate with: python3 scripts/generate_openapi_types.py

export interface OaApiEnvelope {
  code: number
  message: string
  data?: Record<string, unknown> | unknown[] | string | number | boolean | null
}

export interface OaErrorEnvelope {
  code: number
  error_key?: string
  message: string
  data?: Record<string, unknown> | null
}

export type OaCategoryType = 'asset' | 'income' | 'expense' | 'transaction'

export type OaExpenseType = 'income' | 'expense'

export type OaDirection = 'in' | 'out' | 'neutral'

export type OaTransactionType =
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

export type OaRebalanceDimension = 'asset_class' | 'currency' | 'market'

export interface OaLoginRequest {
  username: string
  password: string
}

export interface OaLoginResponse {
  token?: string
  require_2fa?: boolean
  temp_token?: string
  user?: OaUserProfile
}

export interface OaUserProfile {
  id: number
  username: string
  role: 'admin' | 'user'
  email?: string
  two_factor_enabled?: boolean
}

export interface OaCategoryInput {
  name: string
  type: OaCategoryType
  currency: string
  asset_type?: string
  parent_id?: number | null
  icon?: string | null
  sort_order?: number
}

export interface OaCategory {
  id: number
  name: string
  parent_id: number | null
  type: OaCategoryType
  asset_type?: string
  currency: string
  icon?: string
  sort_order: number
  children?: OaCategory[]
}

export interface OaAccountInput {
  name: string
  institution: string
  account_no?: string
  currency?: string
  icon?: string
  note?: string
  sort_order?: number
  ledger_id?: number
}

export interface OaAccountUpdate {
  name?: string
  institution?: string
  account_no?: string
  currency?: string
  icon?: string
  note?: string
  sort_order?: number
  archived?: boolean
}

export interface OaAccount {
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
  asset_count: number
  total_value: number
  permission_level?: 'inherit' | 'none' | 'viewer' | 'operator' | 'manager'
  is_balance_masked?: boolean
  is_account_no_masked?: boolean
}

export interface OaAssetInput {
  name: string
  category_id: number
  currency: string
  account_no?: string
  symbol?: string
  quote_source?: string
  current_value?: number
  quantity?: number
  cost_basis?: number
  net_value?: number
  note?: string
  account_id?: number | null
}

export interface OaAsset {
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
  account_id?: number | null
  account_name?: string
  institution?: string
}

export interface OaTransactionInput {
  asset_id: number
  linked_asset_id?: number | null
  category_id?: number | null
  transaction_type: OaTransactionType
  amount: number
  price_per_unit?: number
  quantity?: number
  fee?: number
  currency?: string
  transaction_date: string
  note?: string
  source_type?: OaExpenseType
  is_opening?: boolean
  allow_overdraft?: boolean
}

export interface OaTransaction {
  id: number
  asset_id: number
  linked_asset_id?: number | null
  category_id: number
  transaction_type: OaTransactionType
  source_type?: OaExpenseType
  direction?: OaDirection
  linked_direction?: OaDirection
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

export interface OaTransferInput {
  from_asset_id: number
  to_asset_id: number
  amount: number
  to_amount?: number
  fee?: number
  transaction_date: string
  note?: string
}

export interface OaTag {
  id: number
  user_id: number
  name: string
  color: string
  created_at: string
}

export interface OaTagInputItem {
  id?: number
  name: string
  color: string
}

export interface OaDailyExpenseInput {
  category_id: number | null
  asset_id: number | null
  expense_type: OaExpenseType
  amount: number
  expense_date: string
  currency?: string
  note?: string
  tags?: OaTagInputItem[]
}

export interface OaDailyExpense {
  id: number
  user_id: number
  category_id: number
  asset_id: number
  asset_name?: string
  expense_type: OaExpenseType
  amount: number
  currency: string
  expense_date: string
  note?: string
  tags?: OaTag[]
  category_name?: string
  created_at: string
  updated_at: string
}

export interface OaHoldingsItem {
  asset_id: number
  name: string
  symbol?: string
  asset_type: string
  currency: string
  quantity: number
  net_value: number
  prev_net_value?: number
  nav_date?: string
  prev_nav_date?: string
  is_estimated?: boolean
  nav_updated_today?: boolean
  has_daily_pnl?: boolean
  daily_pnl?: number
  daily_pnl_pct?: number
  is_opening_day?: boolean
  cost_basis: number
  current_value: number
  floating_pnl: number
  floating_pct: number
  realized_pnl: number
}

export interface OaHoldingsSummary {
  total_market_value: number
  total_cost_basis: number
  total_floating_pnl: number
  total_realized_pnl: number
  floating_pct: number
  total_daily_pnl?: number
  daily_pnl_pct?: number
  updated_today_count?: number
  estimated_today_count?: number
  active_holding_count?: number
  latest_nav_date?: string
}

export interface OaHoldingsReport {
  summary: OaHoldingsSummary
  holdings: OaHoldingsItem[]
}

export interface OaPortfolioAnalyticsSeriesPoint {
  date: string
  nav_index: number
  cumulative_pct: number
  daily_return_pct: number
  drawdown_pct: number
  market_value: number
  benchmark_nav_index: number
  benchmark_pct: number
  excess_pct: number
}

export interface OaPortfolioAnalyticsMetrics {
  twrr_pct: number
  twrr_annualized_pct: number
  annualized_valid: boolean
  xirr_pct: number
  xirr_valid: boolean
  max_drawdown_pct: number
  max_drawdown_peak_date: string
  max_drawdown_trough_date: string
  annualized_volatility_pct: number
  sharpe_ratio: number
  trading_days: number
  start_market_value: number
  end_market_value: number
  net_inflow: number
}

export interface OaPortfolioAnalyticsBenchmark {
  symbol: string
  name: string
  has_data: boolean
  cumulative_pct: number
  excess_pct: number
}

export interface OaBenchmarkOption {
  symbol: string
  name: string
}

export interface OaPortfolioAnalyticsReport {
  period: string
  base_currency: string
  start_date: string
  end_date: string
  has_data: boolean
  metrics: OaPortfolioAnalyticsMetrics
  benchmark: OaPortfolioAnalyticsBenchmark
  series: OaPortfolioAnalyticsSeriesPoint[]
  available_benchmarks: OaBenchmarkOption[]
}

export interface OaPortfolioRebalanceBucket {
  bucket_key: string
  label: string
  current_value: number
  current_weight_pct: number
  target_weight_pct: number
  drift_pct: number
  target_value: number
  delta_amount: number
  action: 'buy' | 'sell' | 'hold'
  needs_rebalance: boolean
  asset_count: number
}

export interface OaPortfolioRebalanceSummary {
  total_value: number
  projected_total_value: number
  additional_cash: number
  drift_threshold_pct: number
  target_weight_sum_pct: number
  max_abs_drift_pct: number
  total_buy_amount: number
  total_sell_amount: number
  turnover_amount: number
  needs_rebalance_count: number
  has_targets: boolean
}

export interface OaPresetBucketItem {
  bucket_key: string
  label: string
}

export interface OaPortfolioRebalanceReport {
  dimension: OaRebalanceDimension
  base_currency: string
  has_data: boolean
  summary: OaPortfolioRebalanceSummary
  buckets: OaPortfolioRebalanceBucket[]
  preset_buckets: OaPresetBucketItem[]
}

export interface OaTargetAllocationInput {
  bucket_key: string
  target_weight_pct: number
}

export interface OaTargetAllocationsSaveRequest {
  dimension: OaRebalanceDimension
  items: OaTargetAllocationInput[]
}

export interface OaSaveTargetAllocationsResp {
  dimension: OaRebalanceDimension
  saved_count: number
  target_weight_sum_pct: number
}

export interface OaSummaryCategoryItem {
  category: string
  value: number
}

export interface OaSummaryTrendPoint {
  date: string
  net_worth: number
}

export interface OaSummaryReport {
  total_assets: number
  total_liabilities: number
  net_worth: number
  category_breakdown: OaSummaryCategoryItem[]
  trend: OaSummaryTrendPoint[]
}

export type OaDcaFrequency = 'weekly' | 'biweekly' | 'monthly'

export type OaDcaPlanStatus = 'active' | 'paused' | 'completed'

export interface OaDcaPlan {
  id: number
  user_id: number
  target_asset_id: number
  funding_asset_id: number
  name: string
  frequency: OaDcaFrequency
  day_of_period: number
  amount: number
  target_profit_rate: number
  target_total_amount: number
  target_total_periods: number
  status: OaDcaPlanStatus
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

export interface OaNotificationItem {
  id: number
  ledger_id?: number
  ledger_name?: string
  category: string
  severity: string
  title: string
  content?: string
  action_url?: string
  is_read: number
  created_at: string
}

export interface OaIdResult {
  id: number
}

export interface OaTagCreateInput {
  name: string
  color?: string
}

export interface OaTagUpdateInput {
  name?: string
  color?: string
}

export type OaReconcileAssetStatus =
  'matched' | 'needs_adjustment' | 'unsupported_investment' | 'invalid' | 'skipped_duplicate'

export interface OaReconcileAssetItem {
  asset_id: number
  asset_name: string
  asset_type: string
  currency: string
  reconcilable: boolean
  is_liability: boolean
  status: OaReconcileAssetStatus
  tx_type: string
  book_balance: string
  statement_balance: string
  delta: string
  abs_delta: string
  error?: string
}

export interface OaAccountReconcilePreviewRequest {
  reconcile_date?: string
  items?: Array<{
    asset_id: number
    statement_balance: string
  }>
}

export interface OaAccountReconcilePreviewResult {
  account_id: number
  reconcile_date: string
  needs_adjustment_count: number
  matched_count: number
  unsupported_count: number
  invalid_count: number
  items: OaReconcileAssetItem[]
}

export interface OaAccountReconcileCommitRequest {
  reconcile_date?: string
  note?: string
  batch_id?: string
  items: Array<{
    asset_id: number
    statement_balance: string
  }>
}

export interface OaAccountReconcileCommitResult {
  account_id: number
  reconcile_date: string
  reconciled_count: number
  matched_count: number
  skipped_count: number
  tx_ids: number[]
  items: OaReconcileAssetItem[]
}

export interface OaExpenseMonthlyCategoryItem {
  name: string
  type: OaExpenseType
  amount: number
  pct: number
}

export interface OaExpenseMonthlyTagItem {
  tag_name: string
  amount: number
  count: number
}

export interface OaExpenseMonthlyDailyItem {
  date: string
  income: number
  expense: number
}

export interface OaExpenseMonthly {
  year: number
  month: number
  total_income: number
  total_expense: number
  balance: number
  by_category: OaExpenseMonthlyCategoryItem[]
  by_tag: OaExpenseMonthlyTagItem[]
  daily_breakdown: OaExpenseMonthlyDailyItem[]
}

export interface OaTransactionMonthly {
  total_volume: number
  inflows: number
  outflows: number
  count: number
}

export interface OaDcaPlanSummary {
  total_plans: number
  active_count: number
  total_invested: number
  total_current_value: number
  total_pnl: number
  total_pnl_pct: number
}

export type OaDcaExecutionStatus = 'pending' | 'confirmed' | 'skipped'

export interface OaDcaExecution {
  id: number
  plan_id: number
  user_id: number
  period_date: string
  planned_amount: number
  actual_amount: number
  executed_price: number
  executed_quantity: number
  transaction_id?: number
  status: OaDcaExecutionStatus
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

export interface OaDcaConfirmRequest {
  actual_amount?: number
  executed_price?: number
}

export interface OaDcaConfirmResult {
  transaction_id: number
  actual_amount: number
  executed_price: number
  executed_quantity: number
}

export type OaCashflowFrequency = 'once' | 'monthly' | 'quarterly' | 'semi_annual' | 'annual'

export type OaCashflowScheduleStatus = 'active' | 'completed' | 'cancelled'

export interface OaCashflowSchedule {
  id: number
  user_id: number
  source_asset_id: number
  target_asset_id: number
  name: string
  flow_type: string
  frequency: OaCashflowFrequency
  start_date: string
  end_date?: string
  expected_amount: number
  status: OaCashflowScheduleStatus
  note?: string
  created_at: string
  updated_at?: string
  source_asset_name?: string
  source_symbol?: string
  target_asset_name?: string
  target_currency?: string
}

export type OaCashflowEventStatus = 'confirmed' | 'projected'

export interface OaCashflowCalendarEvent {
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
  status: OaCashflowEventStatus
}

export interface OaMonthlyCashflowSummary {
  year: number
  month: number
  year_month: string
  actual_total: number
  projected_total: number
  annual_projected_total: number
  events: OaCashflowCalendarEvent[]
  outflows?: OaCashflowOutflowEvent[]
  outflow_projected_total?: string
  net_projected_total?: string
  shortfall_warnings?: OaRecurringShortfallWarning[]
}

export interface OaCashflowConfirmRequest {
  target_asset_id: number
  source_asset_id?: number
  amount: number
  date: string
  name?: string
  note?: string
}

export interface OaCashflowConfirmResult {
  transaction_id: number
  amount: number
}

export interface OaAiSession {
  id: number
  user_id: number
  title: string
  model: string
  provider: string
  created_at: string
  updated_at: string
}

export interface OaAiSessionCreateRequest {
  title?: string
  model?: string
  provider?: string
}

export interface OaAiSessionUpdateRequest {
  title?: string
  model?: string
}

export interface OaSyncTombstone {
  table_name: string
  record_id: number
  deleted_at: string
}

export interface OaSyncTombstonesResponse {
  server_time: string
  tombstones: OaSyncTombstone[]
  truncated?: boolean
  retention_cutoff?: string
}

export interface OaSystemStatus {
  initialized: boolean
  user_count: number
  version: string
}

export interface OaBackupItem {
  filename: string
  size: number
  created_at: number
}

export interface OaBackupStatus {
  db_driver: string
  db_size: number
  wal_size: number
  disk_free: number
  backups: OaBackupItem[]
}

export type OaAsyncTaskStatus = 'pending' | 'running' | 'completed' | 'failed'

export interface OaAsyncTaskSubmission {
  task_id: number
  task_type?: string
  status: OaAsyncTaskStatus
  deduplicated?: boolean
}

export interface OaTwoFactorSetupResponse {
  secret: string
  otpauth_url: string
}

export interface OaTwoFactorEnableResponse {
  backup_codes: string[]
}

export type OaSystemUserRole = 'admin' | 'user'

export interface OaAdminUserItem {
  id: number
  username: string
  role: OaSystemUserRole
  is_admin: boolean
  disabled: boolean
  totp_enabled: boolean
  oauth_provider: string
  created_at: string
}

export interface OaAdminUserStats {
  total_users: number
  active_users: number
  admin_users: number
  active_admin_users: number
  disabled_users: number
}

export interface OaAdminUsersListResponse {
  list: OaAdminUserItem[]
  total: number
  page: number
  page_size: number
  stats: OaAdminUserStats
}

export type OaInsightSeverity = 'critical' | 'warning' | 'info'

export interface OaInsightPushPref {
  enabled: boolean
  min_severity: 'warning' | 'critical'
  last_push_date?: string
}

export interface OaAssetBalanceLog {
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

export interface OaReceiptScanResult {
  date: string
  amount: number
  type: 'expense' | 'income'
  category_id: number
  category_name: string
  counterparty: string
  description: string
  currency: string
  confidence: number
}

export interface OaReceiptScanPayload {
  image: string
  model?: string
  provider?: string
}

export interface OaAiNewsTriggerResult {
  report_id: number
  message: string
}

export interface OaAiNewsDeleteResult {
  deleted: boolean
  id: number
}

export interface OaAiTrace {
  id: number
  user_id: number
  session_id: number
  provider: string
  model: string
  prompt_tokens: number
  completion_tokens: number
  total_tokens: number
  latency_ms: number
  first_token_ms: number
  tokens_per_sec: number
  cost_usd: number
  temperature: number
  max_tokens: number
  top_p: number
  status: string
  error_message: string
  created_at: string
}

export interface OaAiTraceDetail {
  id: number
  user_id: number
  session_id: number
  provider: string
  model: string
  prompt_tokens: number
  completion_tokens: number
  total_tokens: number
  latency_ms: number
  first_token_ms: number
  tokens_per_sec: number
  cost_usd: number
  temperature: number
  max_tokens: number
  top_p: number
  status: string
  error_message: string
  created_at: string
  input_messages: string
  output_content: string
  system_prompt: string
  metadata: string
}

export interface OaAiTraceStats {
  total_traces: number
  total_tokens: number
  avg_latency_ms: number
  avg_first_token_ms: number
  avg_tokens_per_sec: number
  total_cost_usd: number
}

export type OaAiMemoryKind = 'profile' | 'preference' | 'rule' | 'fact'

export interface OaAiMemoryStatusCounts {
  active: number
  candidate: number
  archived: number
}

export interface OaAiMemoryBatchResult {
  action: string
  succeeded: number
  failed: number
  failed_ids: number[]
}

export interface OaAiMemoryImportResult {
  created: number
  updated: number
  skipped: number
  failed: number
  errors: string[]
}

export type OaBillImportTarget = 'daily_expenses' | 'transactions'

export type OaBillImportSource =
  | 'alipay'
  | 'wechat'
  | 'ibkr'
  | 'futu'
  | 'eastmoney'
  | 'ofx'
  | 'beancount'
  | 'minefolio_csv'
  | 'custom'

export interface OaBillImportPreviewRow {
  row_index: number
  status: 'ready' | 'duplicate' | 'invalid'
  duplicate_reason?: 'database' | 'batch'
  existing_id?: number
  idempotency_key: string
  resolved_asset_id: number
  resolved_linked_asset_id: number
  resolved_category_id: number
  resolved_type: string
  matched_rule: boolean
  error?: string
}

export interface OaBillImportPreviewResult {
  total: number
  ready_count: number
  duplicate_count: number
  invalid_count: number
  matched_rules_count: number
  rows: OaBillImportPreviewRow[]
}

export interface OaBillImportCommitResult {
  imported: number
  skipped_duplicates: number
  errors: number
  matched_rules: number
  errors_detail?: string
}

export interface OaHoldingScanCandidate {
  symbol: string
  name: string
  source: string
  score: number
}

export type OaHoldingVerifyStatus = 'ok' | 'warn' | 'mismatch' | 'unverified'

export type OaHoldingImportAction =
  | 'create_investment'
  | 'reconcile_buy'
  | 'reconcile_sell'
  | 'update_cost_or_nav_only'
  | 'create_cash'
  | 'update_value'
  | 'unchanged'
  | 'skip'

export interface OaImBindTokenResult {
  bind_token: string
  ttl_sec: number
}

export interface OaMarketBackfillParams {
  days?: number
  start_date?: string
  end_date?: string
}

export interface OaMarketBackfillSingleResult {
  asset_id: number
  symbol: string
  start_date: string
  end_date: string
  bars_fetched: number
  days_rebuilt: number
}

export interface OaMarketBackfillAllResult {
  assets_processed: number
  assets_failed: number
  total_bars_fetched: number
  total_days_rebuilt: number
}

export interface OaSchedulerJobToggleResult {
  id: number
  enabled: boolean
}

export interface OaCashflowOutflowEvent {
  bill_id: number
  date: string
  name: string
  bill_type: string
  amount: string
  currency: string
  direction: string
  status: string
}

export interface OaRecurringShortfallWarning {
  asset_id: number
  asset_name: string
  currency: string
  bill_count: number
  masked: boolean
  available_balance: string
  due_total: string
  shortfall: string
}

export interface OaRecurringBill {
  id: number
  user_id: number
  ledger_id: number
  name: string
  bill_type: 'subscription' | 'recurring_expense' | 'loan' | 'installment' | 'credit_card_bill'
  funding_asset_id: number
  funding_asset_name: string
  liability_asset_id: number | null
  liability_asset_name: string
  category_id: number | null
  category_name: string
  tag_ids: number[]
  currency: string
  amount: string
  remaining_principal: string
  amortization_method: string
  annual_rate_pct: string
  total_periods: number
  completed_periods: number
  frequency: string
  day_of_period: number
  statement_day: number
  start_date: string
  end_date: string
  next_due_date: string
  lead_days: number
  auto_post: boolean
  status: string
  note: string
  created_at: string
  updated_at: string
}

export interface OaRecurringBillCreateRequest {
  name: string
  bill_type: 'subscription' | 'recurring_expense' | 'loan' | 'installment' | 'credit_card_bill'
  funding_asset_id: number
  liability_asset_id?: number
  category_id?: number
  tag_ids?: number[]
  currency?: string
  amount: string | number
  remaining_principal?: string | number
  amortization_method?: string
  annual_rate_pct?: string | number
  total_periods?: number
  completed_periods?: number
  frequency: string
  day_of_period: number
  statement_day?: number
  start_date: string
  end_date?: string
  lead_days?: number
  auto_post?: boolean
  note?: string
}

export interface OaRecurringBillUpdateRequest {
  name?: string
  bill_type?: string
  funding_asset_id?: number
  liability_asset_id?: number
  category_id?: number
  tag_ids?: number[]
  currency?: string
  amount?: string | number
  remaining_principal?: string | number
  amortization_method?: string
  annual_rate_pct?: string | number
  total_periods?: number
  completed_periods?: number
  frequency?: string
  day_of_period?: number
  statement_day?: number
  start_date?: string
  end_date?: string
  lead_days?: number
  auto_post?: boolean
  status?: string
  note?: string
}

export interface OaRecurringPeriodPreview {
  period_no: number
  principal_amount: string
  interest_amount: string
  fee_amount: string
  total_amount: string
}

export interface OaRecurringBillCreateResponse {
  id: number
  next_due_date: string
  remaining_principal: string
  next_period_preview?: unknown
}

export interface OaAmortizationPreviewRequest {
  principal: string | number
  currency?: string
  amortization_method: string
  annual_rate_pct: string | number
  total_periods: number
  start_date: string
  frequency?: string
  day_of_period?: number
}

export interface OaAmortizationSummary {
  principal_total: string
  interest_total: string
  fee_total: string
  repayment_total: string
  first_period_amount: string
  last_period_amount: string
}

export interface OaAmortizationScheduleItem {
  period_no: number
  due_date: string
  principal_amount: string
  interest_amount: string
  fee_amount: string
  total_amount: string
  remaining_principal: string
}

export interface OaAmortizationPreviewResponse {
  summary: OaAmortizationSummary
  schedule: OaAmortizationScheduleItem[]
}

export interface OaRecurringOccurrence {
  id: number
  bill_id: number
  period_no: number
  period_date: string
  principal_amount: string
  interest_amount: string
  fee_amount: string
  total_amount: string
  actual_amount?: string
  status: string
  expense_id: number | null
  transfer_id: number | null
  last_error: string
  executed_at?: string
  bill_name?: string
  bill_type?: string
  currency?: string
  funding_asset_id?: number
  funding_asset_name?: string
  liability_asset_id?: number | null
  liability_asset_name?: string
}

export interface OaRecurringPendingResponse {
  items: OaRecurringOccurrence[]
  shortfall_warnings: OaRecurringShortfallWarning[]
}

export interface OaRecurringConfirmRequest {
  actual_date?: string
  actual_principal?: string | number
  actual_interest?: string | number
  actual_fee?: string | number
  funding_asset_id?: number
  note?: string
}

export interface OaRecurringConfirmResponse {
  occurrence_id: number
  status: string
  transfer_id: number | null
  expense_id: number | null
  remaining_principal: string
  next_due_date: string
}

export interface OaRecurringSkipResponse {
  occurrence_id: number
  status: string
  next_due_date: string
}

export type OpenApiHttpMethod = 'GET' | 'POST' | 'PUT' | 'PATCH' | 'DELETE'

export interface OpenApiPaths {
  '/api/accounts': 'GET' | 'POST'
  '/api/accounts/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/accounts/{id}/reconcile/commit': 'POST'
  '/api/accounts/{id}/reconcile/preview': 'POST'
  '/api/admin/users': 'GET' | 'POST'
  '/api/admin/users/{id}': 'PUT' | 'DELETE'
  '/api/admin/users/{id}/disable-2fa': 'POST'
  '/api/admin/users/{id}/reset-password': 'POST'
  '/api/ai/actions/confirm': 'POST'
  '/api/ai/actions/confirm-batch': 'POST'
  '/api/ai/chat': 'POST'
  '/api/ai/insights': 'GET'
  '/api/ai/insights/dismiss': 'POST' | 'DELETE'
  '/api/ai/insights/push-pref': 'GET' | 'PUT'
  '/api/ai/mcp/scripts': 'GET' | 'POST'
  '/api/ai/mcp/scripts/{filename}': 'DELETE'
  '/api/ai/mcp/servers': 'GET' | 'POST'
  '/api/ai/mcp/servers/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/ai/mcp/servers/{id}/refresh': 'POST'
  '/api/ai/mcp/servers/{id}/test': 'POST'
  '/api/ai/mcp/servers/{id}/tools': 'GET'
  '/api/ai/memories': 'GET' | 'POST'
  '/api/ai/memories/batch': 'POST'
  '/api/ai/memories/check-stale': 'POST'
  '/api/ai/memories/consolidate': 'POST'
  '/api/ai/memories/distill': 'POST'
  '/api/ai/memories/export': 'GET'
  '/api/ai/memories/import': 'POST'
  '/api/ai/memories/vector/reindex': 'POST'
  '/api/ai/memories/vector/reset-collection': 'POST'
  '/api/ai/memories/vector/retry-failed': 'POST'
  '/api/ai/memories/vector/status': 'GET'
  '/api/ai/memories/vector/test': 'POST'
  '/api/ai/memories/{id}': 'PUT' | 'DELETE'
  '/api/ai/memories/{id}/approve': 'POST'
  '/api/ai/memories/{id}/restore': 'POST'
  '/api/ai/models': 'GET'
  '/api/ai/news': 'GET'
  '/api/ai/news/trigger': 'POST'
  '/api/ai/news/{id}': 'GET' | 'DELETE'
  '/api/ai/sessions': 'GET' | 'POST'
  '/api/ai/sessions/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/ai/sessions/{id}/messages': 'GET'
  '/api/ai/skills': 'GET' | 'POST'
  '/api/ai/skills/import': 'POST'
  '/api/ai/skills/reset-defaults': 'POST'
  '/api/ai/skills/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/ai/skills/{id}/export': 'GET'
  '/api/ai/skills/{id}/test': 'POST'
  '/api/ai/skills/{id}/toggle': 'POST'
  '/api/ai/traces': 'GET'
  '/api/ai/traces/stats': 'GET'
  '/api/ai/traces/{id}': 'GET'
  '/api/ai/workflows': 'GET'
  '/api/ai/workflows/run': 'POST'
  '/api/asset-balance-logs': 'GET'
  '/api/assets': 'GET' | 'POST'
  '/api/assets/rebuild': 'POST'
  '/api/assets/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/assets/{id}/rebuild': 'POST'
  '/api/auth/2fa/disable': 'POST'
  '/api/auth/2fa/enable': 'POST'
  '/api/auth/2fa/setup': 'POST'
  '/api/auth/2fa/status': 'GET'
  '/api/auth/2fa/verify-login': 'POST'
  '/api/auth/login': 'POST'
  '/api/auth/logout': 'POST'
  '/api/auth/me': 'GET'
  '/api/auth/mobile/biometric/register': 'POST'
  '/api/auth/mobile/biometric/revoke': 'POST'
  '/api/auth/mobile/refresh': 'POST'
  '/api/auth/oauth/callback': 'POST'
  '/api/auth/oauth/providers': 'GET'
  '/api/auth/password': 'PUT'
  '/api/auth/public-key': 'GET'
  '/api/auth/register': 'POST'
  '/api/budgets': 'GET' | 'PUT'
  '/api/budgets/{id}': 'DELETE'
  '/api/cashflow/calendar': 'GET'
  '/api/cashflow/confirm': 'POST'
  '/api/cashflow/schedules': 'GET' | 'POST'
  '/api/cashflow/schedules/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/categories': 'GET' | 'POST'
  '/api/categories/{id}': 'PUT' | 'DELETE'
  '/api/categories/{id}/children': 'GET'
  '/api/daily-expenses': 'GET' | 'POST'
  '/api/daily-expenses/monthly': 'GET'
  '/api/daily-expenses/{id}': 'PUT' | 'DELETE'
  '/api/dca/executions/pending': 'GET'
  '/api/dca/executions/{id}/confirm': 'POST'
  '/api/dca/executions/{id}/skip': 'POST'
  '/api/dca/plans': 'GET' | 'POST'
  '/api/dca/plans/summary': 'GET'
  '/api/dca/plans/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/dca/plans/{id}/executions': 'GET'
  '/api/dca/plans/{id}/status': 'PUT'
  '/api/export/daily-expenses': 'GET'
  '/api/export/transactions': 'GET'
  '/api/files/upload': 'POST'
  '/api/gateway/im/bindings/tasks/{id}': 'GET'
  '/api/gateway/im/bindings/{platform}/bind': 'POST'
  '/api/gateway/im/bindings/{platform}/cancel': 'POST'
  '/api/gateway/im/bindings/{platform}/chat': 'POST'
  '/api/gateway/im/bindings/{platform}/confirm': 'POST'
  '/api/gateway/im/bindings/{platform}/pending': 'GET'
  '/api/gateway/im/instances': 'GET'
  '/api/gateway/im/instances/{id}': 'GET'
  '/api/gateway/im/instances/{id}/cancel': 'POST'
  '/api/gateway/im/instances/{id}/chat': 'POST'
  '/api/gateway/im/instances/{id}/confirm': 'POST'
  '/api/gateway/im/instances/{id}/heartbeat': 'POST'
  '/api/gateway/im/instances/{id}/pending': 'GET'
  '/api/gateway/im/instances/{id}/pushes/claim': 'POST'
  '/api/gateway/im/instances/{id}/pushes/{push_id}/ack': 'POST'
  '/api/gateway/im/instances/{id}/status': 'PATCH'
  '/api/gateway/im/instances/{id}/tasks/{task_id}': 'GET'
  '/api/holdings/import/commit': 'POST'
  '/api/holdings/import/scan': 'POST'
  '/api/im/bindings': 'GET' | 'DELETE'
  '/api/im/bindings/capability': 'PUT'
  '/api/im/bindings/token': 'POST'
  '/api/im/instances': 'GET' | 'POST'
  '/api/im/instances/{id}': 'GET' | 'DELETE'
  '/api/im/instances/{id}/capability': 'POST'
  '/api/im/instances/{id}/disable': 'POST'
  '/api/im/instances/{id}/enable': 'POST'
  '/api/im/instances/{id}/relogin': 'POST'
  '/api/im/instances/{id}/verify-code': 'POST'
  '/api/im/pending-actions': 'GET'
  '/api/im/pending-actions/{code}/cancel': 'POST'
  '/api/im/pending-actions/{code}/confirm': 'POST'
  '/api/im/tasks/{id}': 'GET'
  '/api/im/{platform}/bind': 'POST'
  '/api/im/{platform}/bind-auth': 'POST'
  '/api/im/{platform}/cancel': 'POST'
  '/api/im/{platform}/chat': 'POST'
  '/api/im/{platform}/confirm': 'POST'
  '/api/im/{platform}/pending': 'GET'
  '/api/import-rules': 'GET' | 'POST'
  '/api/import-rules/reset-defaults': 'POST'
  '/api/import-rules/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/import/commit': 'POST'
  '/api/import/daily-expenses': 'POST'
  '/api/import/preview-dedup': 'POST'
  '/api/import/transactions': 'POST'
  '/api/ledgers': 'GET' | 'POST'
  '/api/ledgers/join': 'POST'
  '/api/ledgers/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/ledgers/{id}/invite-code': 'POST'
  '/api/ledgers/{id}/members': 'GET' | 'POST'
  '/api/ledgers/{id}/members/{user_id}': 'PUT' | 'DELETE'
  '/api/ledgers/{ledger_id}/accounts/{id}/permissions': 'GET' | 'PUT'
  '/api/ledgers/{ledger_id}/accounts/{id}/permissions/{user_id}': 'DELETE'
  '/api/ledgers/{ledger_id}/members/{user_id}/account-permissions': 'GET' | 'PUT'
  '/api/market/exchange-rates': 'GET' | 'POST'
  '/api/market/exchange-rates/sync': 'POST'
  '/api/market/fx-history': 'GET'
  '/api/market/fx-rates': 'GET' | 'POST'
  '/api/market/fx-rates/sync': 'POST'
  '/api/market/history/backfill': 'POST'
  '/api/market/history/{asset_id}': 'GET'
  '/api/market/history/{asset_id}/backfill': 'POST'
  '/api/market/history/{asset_id}/correct': 'POST'
  '/api/market/indices': 'GET'
  '/api/market/quote': 'GET'
  '/api/market/search': 'GET'
  '/api/market/settings': 'GET' | 'PUT'
  '/api/market/sources': 'GET'
  '/api/market/sources/health': 'GET'
  '/api/market/sources/prefs': 'GET' | 'POST'
  '/api/market/sources/prefs/{id}': 'DELETE'
  '/api/market/sync': 'POST'
  '/api/market/sync/{asset_id}': 'POST'
  '/api/market/test-proxy': 'POST'
  '/api/notifications': 'GET'
  '/api/notifications/read': 'DELETE'
  '/api/notifications/read-all': 'POST'
  '/api/notifications/unread-count': 'GET'
  '/api/notifications/{id}': 'DELETE'
  '/api/notifications/{id}/read': 'POST'
  '/api/receipts/scan': 'POST'
  '/api/recurring-bills': 'GET' | 'POST'
  '/api/recurring-bills/occurrences/{occ_id}/confirm': 'POST'
  '/api/recurring-bills/occurrences/{occ_id}/skip': 'POST'
  '/api/recurring-bills/pending': 'GET'
  '/api/recurring-bills/preview-amortization': 'POST'
  '/api/recurring-bills/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/recurring-bills/{id}/occurrences': 'GET'
  '/api/reports/asset/breakdown': 'GET'
  '/api/reports/asset/summary': 'GET'
  '/api/reports/asset/trend': 'GET'
  '/api/reports/currency-summary': 'GET'
  '/api/reports/expense/category': 'GET'
  '/api/reports/expense/monthly': 'GET'
  '/api/reports/expense/tag': 'GET'
  '/api/reports/expense/trend': 'GET'
  '/api/reports/expense/yearly': 'GET'
  '/api/reports/fx-pnl': 'GET'
  '/api/reports/holdings': 'GET'
  '/api/reports/holdings/daily-pnl': 'GET'
  '/api/reports/multi-currency-summary': 'GET'
  '/api/reports/portfolio/analytics': 'GET'
  '/api/reports/portfolio/rebalance': 'GET'
  '/api/reports/portfolio/target-allocations': 'PUT'
  '/api/reports/position-overview': 'GET'
  '/api/reports/transaction/performance': 'GET'
  '/api/scheduler/channel': 'GET' | 'PUT'
  '/api/scheduler/channel/test': 'POST'
  '/api/scheduler/dashboard': 'GET'
  '/api/scheduler/jobs': 'GET' | 'POST'
  '/api/scheduler/jobs/{id}': 'GET' | 'PUT' | 'DELETE'
  '/api/scheduler/jobs/{id}/logs': 'GET'
  '/api/scheduler/jobs/{id}/run': 'POST'
  '/api/scheduler/jobs/{id}/toggle': 'POST'
  '/api/settings/ai': 'GET' | 'PUT'
  '/api/settings/ai/fetch-models': 'POST'
  '/api/settings/ai/test': 'POST'
  '/api/summary': 'GET'
  '/api/sync/tombstones': 'GET'
  '/api/system/backup/create': 'POST'
  '/api/system/backup/download/{filename}': 'GET'
  '/api/system/backup/status': 'GET'
  '/api/system/backup/{filename}': 'DELETE'
  '/api/system/setup': 'POST'
  '/api/system/status': 'GET'
  '/api/tags': 'GET' | 'POST'
  '/api/tags/suggestions': 'GET'
  '/api/tags/{id}': 'PUT' | 'DELETE'
  '/api/tasks': 'GET'
  '/api/tasks/{id}': 'GET'
  '/api/transactions': 'GET' | 'POST'
  '/api/transactions/monthly': 'GET'
  '/api/transactions/{id}': 'PUT' | 'DELETE'
  '/api/transfers': 'POST'
}
