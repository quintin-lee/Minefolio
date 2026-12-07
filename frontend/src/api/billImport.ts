/**
 * @file 结构化多源账单导入 API 模块
 */

import http from '@/utils/http'
import type {
  OaBillImportCommitResult,
  OaBillImportPreviewResult,
  OaBillImportPreviewRow,
  OaBillImportSource,
  OaBillImportTarget,
} from '@/types/openapi.generated'

export type BillImportTarget = OaBillImportTarget

export type BillImportSource = OaBillImportSource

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

export type BillImportPreviewRow = OaBillImportPreviewRow

export type BillImportPreviewResult = OaBillImportPreviewResult

export type BillImportCommitResult = OaBillImportCommitResult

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
