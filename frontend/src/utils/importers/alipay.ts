import type { BillImportTarget } from '@/api/billImport'
import { cleanUnsignedDecimalString, normalizeDateString } from './encoding'
import type { BillParseResult, ParsedBillRow } from './types'

export function findAlipayHeaderRow(matrix: string[][]): number {
  for (let i = 0; i < Math.min(matrix.length, 40); i++) {
    const row = matrix[i]!
    const hasTime = row.some((c) => c === '交易时间')
    const hasDir = row.some((c) => c === '收/支')
    const hasAlipayCol = row.some(
      (c) => c === '商品说明' || c === '交易分类' || c === '收/付款方式' || c === '交易订单号',
    )
    if (hasTime && hasDir && hasAlipayCol) return i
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

function cleanAlipayAssetName(raw: string): string {
  const s = raw.trim()
  if (!s) return ''
  // 例如 "招商银行储蓄卡(1234)&红包" -> 取主支付方式
  const firstPart = s.split('&')[0]?.trim() || s
  return firstPart.replace(/\(\d+\)$/, '').trim()
}

export function parseAlipayCsv(
  matrix: string[][],
  target: BillImportTarget,
): Omit<BillParseResult, 'encoding'> {
  const headerIdx = findAlipayHeaderRow(matrix)
  if (headerIdx < 0) {
    return {
      format: 'alipay',
      rows: [],
      skippedCount: 0,
      warnings: ['未检测到支付宝账单表头（需包含 交易时间、交易对方、收/支 等列）'],
      csvMatrix: matrix,
    }
  }

  const header = matrix[headerIdx]!
  const cTime = colIndex(header, ['交易时间'])
  const cCat = colIndex(header, ['交易分类'])
  const cPeer = colIndex(header, ['交易对方'])
  const cGoods = colIndex(header, ['商品说明', '商品名称'])
  const cDir = colIndex(header, ['收/支'])
  const cAmt = colIndex(header, ['金额', '金额(元)'])
  const cMethod = colIndex(header, ['收/付款方式', '资金渠道'])
  const cStatus = colIndex(header, ['交易状态'])
  const cOrderId = colIndex(header, ['交易订单号', '交易号'])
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
      dirRaw === '不计收支' ||
      dirRaw === '/' ||
      statusRaw.includes('关闭') ||
      statusRaw.includes('失败') ||
      statusRaw.includes('撤单') ||
      statusRaw.includes('退款成功')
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
    const extraNote = cNote >= 0 ? (r[cNote] ?? '') : ''
    const noteParts = [goods, counterparty && counterparty !== goods ? counterparty : '', extraNote]
      .map((p) => p.trim())
      .filter((p) => p && p !== '/')

    rows.push({
      row_index: rows.length,
      date,
      amount: amt,
      currency: 'CNY',
      type,
      source_type: isIncome ? 'income' : 'expense',
      asset_name: cleanAlipayAssetName(cMethod >= 0 ? (r[cMethod] ?? '') : ''),
      category_name: cCat >= 0 ? (r[cCat] ?? '') : '',
      counterparty,
      note: noteParts.join(' · '),
      external_id: cOrderId >= 0 ? (r[cOrderId] ?? '').trim() : '',
      raw_status: statusRaw,
      raw_category: cCat >= 0 ? (r[cCat] ?? '') : '',
    })
  }

  return {
    format: 'alipay',
    rows,
    skippedCount,
    warnings: [],
    csvMatrix: matrix,
    headerRowIndex: headerIdx,
  }
}
