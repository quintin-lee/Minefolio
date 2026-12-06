import type { BillImportTarget } from '@/api/billImport'
import { cleanUnsignedDecimalString, normalizeDateString } from './encoding'
import type {
  BillParseResult,
  CustomColumnMapping,
  ParsedBillRow,
  SavedMappingPreset,
} from './types'

const PRESET_STORAGE_KEY = 'minefolio_import_mapping_presets_v1'

export function isMinefolioCsv(matrix: string[][], target: BillImportTarget): boolean {
  const h = matrix[0]
  if (!h || h.length < 5) return false
  const lower = h.map((c) => c.toLowerCase())
  if (target === 'daily_expenses') {
    return (
      (lower[0] === 'date' || lower[0] === '日期') &&
      (lower.includes('expense_type') || lower.includes('type') || lower.includes('类型')) &&
      (lower.includes('amount') || lower.includes('金额'))
    )
  }
  return (
    (lower[0] === 'date' || lower[0] === 'transaction_date' || lower[0] === '日期') &&
    (lower.includes('transaction_type') || lower.includes('交易类型')) &&
    (lower.includes('amount') || lower.includes('金额'))
  )
}

export function parseMinefolioCsv(
  matrix: string[][],
  target: BillImportTarget,
): Omit<BillParseResult, 'encoding'> {
  const rows: ParsedBillRow[] = []
  let skippedCount = 0

  for (let i = 1; i < matrix.length; i++) {
    const f = matrix[i]!
    if (target === 'daily_expenses') {
      if (f.length < 5) {
        skippedCount += 1
        continue
      }
      const date = normalizeDateString(f[0] ?? '')
      const amount = cleanUnsignedDecimalString(f[4] ?? '')
      if (!date || !amount) {
        skippedCount += 1
        continue
      }
      const rawType = (f[3] ?? 'expense').trim().toLowerCase()
      const type = rawType === 'income' ? 'income' : 'expense'
      rows.push({
        row_index: rows.length,
        date,
        asset_name: (f[1] ?? '').trim(),
        category_name: (f[2] ?? '').trim(),
        type,
        source_type: type,
        amount,
        currency: (f[5] ?? '').trim() || 'CNY',
        note: (f[6] ?? '').trim(),
      })
    } else {
      if (f.length < 6) {
        skippedCount += 1
        continue
      }
      const has12 = f.length >= 12
      const date = normalizeDateString(f[0] ?? '')
      const amount = cleanUnsignedDecimalString(f[5] ?? '')
      if (!date || !amount) {
        skippedCount += 1
        continue
      }
      const txType = (f[3] ?? '').trim()
      const srcType = (f[4] ?? 'expense').trim() === 'income' ? 'income' : 'expense'
      const price = cleanUnsignedDecimalString(f[6] ?? '')
      const qty = cleanUnsignedDecimalString(f[7] ?? '')
      const fee = has12 ? cleanUnsignedDecimalString(f[8] ?? '') : ''
      const currency = (has12 ? f[9] : f[8])?.trim() || 'CNY'
      const linked = (has12 ? f[10] : f[9])?.trim() || ''
      const note = (has12 ? f[11] : f[10])?.trim() || ''
      rows.push({
        row_index: rows.length,
        date,
        asset_name: (f[1] ?? '').trim(),
        category_name: (f[2] ?? '').trim(),
        type: txType,
        source_type: srcType,
        amount,
        price: price || undefined,
        quantity: qty || undefined,
        fee: fee || undefined,
        currency,
        linked_asset_name: linked || undefined,
        note,
      })
    }
  }

  return {
    format: 'minefolio_csv',
    rows,
    skippedCount,
    warnings: [],
    csvMatrix: matrix,
    headerRowIndex: 0,
  }
}

function findHeaderCol(header: string[], keywords: string[]): number {
  for (const kw of keywords) {
    const exact = header.findIndex((h) => h.toLowerCase() === kw.toLowerCase())
    if (exact >= 0) return exact
  }
  for (const kw of keywords) {
    const partial = header.findIndex((h) => h.toLowerCase().includes(kw.toLowerCase()))
    if (partial >= 0) return partial
  }
  return -1
}

export function inferDefaultMapping(
  matrix: string[][],
  target: BillImportTarget,
): CustomColumnMapping {
  const header = matrix[0] ?? []
  return {
    headerRowIndex: 0,
    dateCol: findHeaderCol(header, ['日期', '时间', '发生日', '交易日', 'date', 'time']),
    amountCol: findHeaderCol(header, ['金额', '发生额', 'amount', 'total']),
    typeCol: findHeaderCol(header, ['类型', '收/支', '方向', 'type', 'side']),
    assetCol: findHeaderCol(header, ['资产', '账户', '支付方式', 'account', 'asset']),
    symbolCol: findHeaderCol(header, ['代码', '标的', 'symbol', 'ticker']),
    categoryCol: findHeaderCol(header, ['分类', '类别', 'category']),
    priceCol: findHeaderCol(header, ['单价', '成交价', '价格', 'price']),
    quantityCol: findHeaderCol(header, ['数量', '份额', 'quantity', 'qty']),
    feeCol: findHeaderCol(header, ['手续费', '佣金', '费用', 'fee', 'commission']),
    currencyCol: findHeaderCol(header, ['币种', '货币', 'currency']),
    counterpartyCol: findHeaderCol(header, ['交易对方', '对方', '商户', 'payee', 'merchant']),
    noteCol: findHeaderCol(header, ['备注', '说明', '商品', '摘要', 'note', 'memo', 'description']),
    externalIdCol: findHeaderCol(header, ['单号', '流水号', '编号', 'id', 'fitid']),
    defaultType: target === 'daily_expenses' ? 'expense' : 'buy',
    defaultCurrency: 'CNY',
  }
}

function mapCustomType(raw: string, fallback: string, target: BillImportTarget): string {
  const s = raw.trim().toLowerCase()
  if (!s) return fallback
  if (s.includes('收入') || s === 'income' || s === 'credit' || s === 'deposit') {
    return target === 'transactions' ? 'deposit' : 'income'
  }
  if (s.includes('支出') || s === 'expense' || s === 'debit' || s === 'withdraw') {
    return target === 'transactions' ? 'withdraw' : 'expense'
  }
  if (s.includes('买') || s === 'buy') return 'buy'
  if (s.includes('卖') || s === 'sell') return 'sell'
  if (s.includes('分红') || s.includes('股息') || s === 'dividend') return 'dividend'
  return s
}

export function parseCustomMappedCsv(
  matrix: string[][],
  mapping: CustomColumnMapping,
  target: BillImportTarget,
): Omit<BillParseResult, 'encoding'> {
  const rows: ParsedBillRow[] = []
  let skippedCount = 0
  const startRow = Math.max(0, mapping.headerRowIndex) + 1

  const cell = (r: string[], colIdx: number): string =>
    colIdx >= 0 && colIdx < r.length ? (r[colIdx] ?? '').trim() : ''

  for (let i = startRow; i < matrix.length; i++) {
    const r = matrix[i]!
    const date = normalizeDateString(cell(r, mapping.dateCol))
    const amount = cleanUnsignedDecimalString(cell(r, mapping.amountCol))
    if (!date || !amount) {
      skippedCount += 1
      continue
    }
    const type = mapCustomType(cell(r, mapping.typeCol), mapping.defaultType, target)
    const isIncome =
      type === 'income' || type === 'deposit' || type === 'sell' || type === 'dividend'
    const price = cleanUnsignedDecimalString(cell(r, mapping.priceCol))
    const qty = cleanUnsignedDecimalString(cell(r, mapping.quantityCol))
    const fee = cleanUnsignedDecimalString(cell(r, mapping.feeCol))

    rows.push({
      row_index: rows.length,
      date,
      amount,
      currency: cell(r, mapping.currencyCol) || mapping.defaultCurrency || 'CNY',
      type,
      source_type: isIncome ? 'income' : 'expense',
      asset_name: cell(r, mapping.assetCol),
      symbol: cell(r, mapping.symbolCol),
      category_name: cell(r, mapping.categoryCol),
      price: price || undefined,
      quantity: qty || undefined,
      fee: fee || undefined,
      counterparty: cell(r, mapping.counterpartyCol),
      note: cell(r, mapping.noteCol),
      external_id: cell(r, mapping.externalIdCol),
    })
  }

  return {
    format: 'custom',
    rows,
    skippedCount,
    warnings: [],
    csvMatrix: matrix,
    headerRowIndex: mapping.headerRowIndex,
  }
}

export function loadMappingPresets(target?: BillImportTarget): SavedMappingPreset[] {
  if (typeof localStorage === 'undefined') return []
  try {
    const raw = localStorage.getItem(PRESET_STORAGE_KEY)
    if (!raw) return []
    const parsed = JSON.parse(raw)
    if (!Array.isArray(parsed)) return []
    return target ? parsed.filter((p) => p?.target === target) : parsed
  } catch {
    return []
  }
}

export function saveMappingPreset(preset: SavedMappingPreset): void {
  if (typeof localStorage === 'undefined') return
  const all = loadMappingPresets().filter((p) => p.id !== preset.id)
  all.push(preset)
  localStorage.setItem(PRESET_STORAGE_KEY, JSON.stringify(all))
}

export function deleteMappingPreset(id: string): void {
  if (typeof localStorage === 'undefined') return
  const all = loadMappingPresets().filter((p) => p.id !== id)
  localStorage.setItem(PRESET_STORAGE_KEY, JSON.stringify(all))
}
