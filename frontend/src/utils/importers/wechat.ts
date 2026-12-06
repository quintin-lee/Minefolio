import type { BillImportTarget } from '@/api/billImport'
import { cleanUnsignedDecimalString, normalizeDateString } from './encoding'
import type { BillParseResult, ParsedBillRow } from './types'

export function findWechatHeaderRow(matrix: string[][]): number {
  for (let i = 0; i < Math.min(matrix.length, 40); i++) {
    const row = matrix[i]!
    const hasTime = row.some((c) => c === '交易时间')
    const hasType = row.some((c) => c === '交易类型')
    const hasDir = row.some((c) => c === '收/支')
    const hasAmt = row.some((c) => c === '金额(元)' || c === '金额')
    if (hasTime && hasType && hasDir && hasAmt) return i
  }
  return -1
}

function colIndex(header: string[], names: string[]): number {
  for (const n of names) {
    const idx = header.findIndex((h) => h === n)
    if (idx >= 0) return idx
  }
  return -1
}

export function parseWechatCsv(
  matrix: string[][],
  target: BillImportTarget,
): Omit<BillParseResult, 'encoding'> {
  const headerIdx = findWechatHeaderRow(matrix)
  if (headerIdx < 0) {
    return {
      format: 'wechat',
      rows: [],
      skippedCount: 0,
      warnings: ['未检测到微信支付账单表头（需包含 交易时间、交易类型、收/支、金额(元) 等列）'],
      csvMatrix: matrix,
    }
  }

  const header = matrix[headerIdx]!
  const cTime = colIndex(header, ['交易时间'])
  const cType = colIndex(header, ['交易类型'])
  const cPeer = colIndex(header, ['交易对方'])
  const cGoods = colIndex(header, ['商品'])
  const cDir = colIndex(header, ['收/支'])
  const cAmt = colIndex(header, ['金额(元)', '金额'])
  const cMethod = colIndex(header, ['支付方式'])
  const cStatus = colIndex(header, ['当前状态'])
  const cOrderId = colIndex(header, ['交易单号'])
  const cNote = colIndex(header, ['备注'])

  const rows: ParsedBillRow[] = []
  let skippedCount = 0

  for (let i = headerIdx + 1; i < matrix.length; i++) {
    const r = matrix[i]!
    const timeRaw = cTime >= 0 ? (r[cTime] ?? '') : ''
    if (!timeRaw || timeRaw.startsWith('---')) continue

    const dirRaw = cDir >= 0 ? (r[cDir] ?? '') : ''
    const statusRaw = cStatus >= 0 ? (r[cStatus] ?? '') : ''
    if (
      dirRaw === '/' ||
      dirRaw === '不计收支' ||
      statusRaw.includes('已全额退款') ||
      statusRaw.includes('已退款') ||
      statusRaw.includes('关闭')
    ) {
      skippedCount += 1
      continue
    }

    const amt = cleanUnsignedDecimalString(cAmt >= 0 ? (r[cAmt] ?? '') : '')
    const date = normalizeDateString(timeRaw)
    if (!amt || !date) {
      skippedCount += 1
      continue
    }

    const isIncome = dirRaw.includes('收入')
    const type =
      target === 'transactions'
        ? isIncome
          ? 'deposit'
          : 'withdraw'
        : isIncome
          ? 'income'
          : 'expense'
    const counterparty = cPeer >= 0 ? (r[cPeer] ?? '') : ''
    const goods = cGoods >= 0 ? (r[cGoods] ?? '') : ''
    const txCat = cType >= 0 ? (r[cType] ?? '') : ''
    const extraNote = cNote >= 0 ? (r[cNote] ?? '') : ''
    const noteParts = [
      goods && goods !== '/' ? goods : '',
      counterparty && counterparty !== '/' && counterparty !== goods ? counterparty : '',
      extraNote && extraNote !== '/' ? extraNote : '',
    ].filter(Boolean)

    const methodRaw = cMethod >= 0 ? (r[cMethod] ?? '').trim() : ''
    const assetName = methodRaw && methodRaw !== '/' ? methodRaw : ''

    rows.push({
      row_index: rows.length,
      date,
      amount: amt,
      currency: 'CNY',
      type,
      source_type: isIncome ? 'income' : 'expense',
      asset_name: assetName,
      category_name: txCat !== '/' ? txCat : '',
      counterparty: counterparty !== '/' ? counterparty : '',
      note: noteParts.join(' · '),
      external_id: cOrderId >= 0 ? (r[cOrderId] ?? '').trim() : '',
      raw_status: statusRaw,
      raw_category: txCat,
    })
  }

  return {
    format: 'wechat',
    rows,
    skippedCount,
    warnings: [],
    csvMatrix: matrix,
    headerRowIndex: headerIdx,
  }
}
