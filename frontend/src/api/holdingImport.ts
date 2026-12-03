import http from '@/utils/http'
import { resolveMaybeAsync, type AsyncTaskSubmission, type PollTaskOptions } from './tasks'

export interface HoldingScanCandidate {
  symbol: string
  name: string
  source: string
  score: number
}

export type HoldingVerifyStatus = 'ok' | 'warn' | 'mismatch' | 'unverified'

export type HoldingImportAction =
  | 'create_investment'
  | 'reconcile_buy'
  | 'reconcile_sell'
  | 'update_cost_or_nav_only'
  | 'create_cash'
  | 'update_value'
  | 'unchanged'
  | 'skip'

export interface HoldingScanItem {
  index: number
  raw_name: string
  matched_asset_id: number
  matched_asset_name: string
  category_id: number
  symbol: string
  quote_source: string
  asset_type: string
  currency: string
  latest_nav: string
  nav_date: string
  target_quantity: string
  target_cost_basis: string
  target_market_value: string
  current_quantity: string
  current_cost_basis: string
  delta_quantity: string
  delta_cost_basis: string
  action: HoldingImportAction
  verify_status: HoldingVerifyStatus
  verify_error_pct: string
  selected: boolean
  needs_symbol_confirm: boolean
  cost_fallback_warn: boolean
  cost_drift_readonly_warn: boolean
  merged_duplicate: boolean
  confidence: number
  derived_fields: string[]
  candidates: HoldingScanCandidate[]
}

export interface HoldingScanResult {
  batch_id: string
  detected_platform: string
  snapshot_date: string
  account_id: number
  warnings: string[]
  items: HoldingScanItem[]
}

export interface HoldingScanPayload {
  images: string[]
  account_id?: number
  ledger_id?: number
  platform_hint?: string
  model?: string
  provider?: string
}

export interface HoldingCommitItem {
  index: number
  selected: boolean
  action: HoldingImportAction
  matched_asset_id: number
  category_id: number
  name: string
  symbol: string
  quote_source: string
  asset_type: string
  currency: string
  target_quantity: string
  target_cost_basis: string
  target_market_value: string
  latest_nav: string
}

export interface HoldingCommitPayload {
  batch_id: string
  account_id: number
  ledger_id?: number
  snapshot_date: string
  items: HoldingCommitItem[]
}

export interface HoldingCommitResult {
  created: number
  reconciled: number
  updated_cash: number
  skipped: number
  asset_ids: number[]
}

export const holdingImportApi = {
  scan: async (payload: HoldingScanPayload, options?: PollTaskOptions) => {
    const res = await http.post<HoldingScanResult | AsyncTaskSubmission>(
      '/holdings/import/scan',
      payload,
      options?.signal ? { signal: options.signal } : undefined,
    )
    return resolveMaybeAsync<HoldingScanResult>(res, {
      timeoutMs: 90000,
      ...options,
    })
  },

  commit: (payload: HoldingCommitPayload) =>
    http.post<HoldingCommitResult>('/holdings/import/commit', payload),
}
