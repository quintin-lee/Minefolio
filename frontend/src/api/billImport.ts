/**
 * @file 结构化多源账单导入 API 模块
 */

import http from '@/utils/http'

export type BillImportTarget = 'daily_expenses' | 'transactions'

export type BillImportSource =
  | 'alipay'
  | 'wechat'
  | 'ibkr'
  | 'futu'
  | 'eastmoney'
  | 'ofx'
  | 'beancount'
  | 'minefolio_csv'
  | 'custom'

export interface BillImportRowInput {
  row_index: number
  date: string
  amount: string
  currency?: string
  type: string
  source_type?: 'income' | 'expense'
  asset_id?: number
  asset_name?: string
  symbol?: string
  linked_asset_id?: number
  linked_asset_name?: string
  category_id?: number
  category_name?: string
  price?: string
  quantity?: string
  fee?: string
  counterparty?: string
  note?: string
  external_id?: string
  idempotency_key?: string
}

export interface BillImportPreviewRow {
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

export interface BillImportPreviewResult {
  total: number
  ready_count: number
  duplicate_count: number
  invalid_count: number
  matched_rules_count: number
  rows: BillImportPreviewRow[]
}

export interface BillImportCommitResult {
  imported: number
  skipped_duplicates: number
  errors: number
  matched_rules: number
  errors_detail?: string
}

export interface BillImportPreviewRequest {
  target: BillImportTarget
  source: BillImportSource
  default_asset_id?: number
  default_category_id?: number
  rows: BillImportRowInput[]
}

export interface BillImportCommitRequest extends BillImportPreviewRequest {
  skip_duplicates?: boolean
}

export const billImportApi = {
  previewDedup: (payload: BillImportPreviewRequest) =>
    http.post<BillImportPreviewResult>('/import/preview-dedup', payload),

  commit: (payload: BillImportCommitRequest) =>
    http.post<BillImportCommitResult>('/import/commit', payload),
}
