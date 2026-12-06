import type { BillImportRowInput, BillImportSource, BillImportTarget } from '@/api/billImport'

export type ImportFormatId = BillImportSource

export interface ParsedBillRow extends BillImportRowInput {
  raw_status?: string
  raw_category?: string
}

export interface BillParseResult {
  format: ImportFormatId
  encoding: 'utf-8' | 'gb18030'
  rows: ParsedBillRow[]
  skippedCount: number
  warnings: string[]
  csvMatrix?: string[][]
  headerRowIndex?: number
}

export interface CustomColumnMapping {
  headerRowIndex: number
  dateCol: number
  amountCol: number
  typeCol: number
  assetCol: number
  symbolCol: number
  categoryCol: number
  priceCol: number
  quantityCol: number
  feeCol: number
  currencyCol: number
  counterpartyCol: number
  noteCol: number
  externalIdCol: number
  defaultType: string
  defaultCurrency: string
}

export interface SavedMappingPreset {
  id: string
  name: string
  target: BillImportTarget
  mapping: CustomColumnMapping
}
