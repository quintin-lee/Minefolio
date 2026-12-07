import type { PageResult } from './core'
import type {
  OaAmortizationPreviewRequest,
  OaAmortizationPreviewResponse,
  OaAmortizationScheduleItem,
  OaAmortizationSummary,
  OaCashflowOutflowEvent,
  OaRecurringBill,
  OaRecurringBillCreateRequest,
  OaRecurringBillCreateResponse,
  OaRecurringBillUpdateRequest,
  OaRecurringConfirmRequest,
  OaRecurringConfirmResponse,
  OaRecurringOccurrence,
  OaRecurringPendingResponse,
  OaRecurringShortfallWarning,
  OaRecurringSkipResponse,
} from './openapi.generated'

export type RecurringBill = OaRecurringBill
export type RecurringBillCreateRequest = OaRecurringBillCreateRequest
export type RecurringBillUpdateRequest = OaRecurringBillUpdateRequest
export type RecurringBillCreateResponse = OaRecurringBillCreateResponse
export type AmortizationPreviewRequest = OaAmortizationPreviewRequest
export type AmortizationPreviewResponse = OaAmortizationPreviewResponse
export type AmortizationSummary = OaAmortizationSummary
export type AmortizationScheduleItem = OaAmortizationScheduleItem
export type RecurringOccurrence = OaRecurringOccurrence
export type RecurringPendingResponse = OaRecurringPendingResponse
export type RecurringConfirmRequest = OaRecurringConfirmRequest
export type RecurringConfirmResponse = OaRecurringConfirmResponse
export type RecurringSkipResponse = OaRecurringSkipResponse
export type RecurringShortfallWarning = OaRecurringShortfallWarning
export type CashflowOutflowEvent = OaCashflowOutflowEvent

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
  outflows?: OaCashflowOutflowEvent[]
  outflow_projected_total?: string
  net_projected_total?: string
  shortfall_warnings?: OaRecurringShortfallWarning[]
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
