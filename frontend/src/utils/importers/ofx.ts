import type { BillImportTarget } from '@/api/billImport'
import {
  cleanSignedDecimalString,
  cleanUnsignedDecimalString,
  normalizeDateString,
} from './encoding'
import type { BillParseResult, ParsedBillRow } from './types'

export function isOfxText(text: string): boolean {
  return /OFXHEADER:/i.test(text) || /<OFX>/i.test(text) || /<STMTTRN>/i.test(text)
}

function extractOfxTag(block: string, tag: string): string {
  // XML closed tag first
  const xml = block.match(new RegExp(`<${tag}>([^<]*)</${tag}>`, 'i'))
  if (xml?.[1]) return xml[1].trim()
  // SGML unclosed tag (terminated by next '<' or newline)
  const sgml = block.match(new RegExp(`<${tag}>([^<\\r\\n]+)`, 'i'))
  return sgml?.[1]?.trim() ?? ''
}

function extractOfxBlocks(text: string, tag: string): string[] {
  const closedRe = new RegExp(`<${tag}>([\\s\\S]*?)</${tag}>`, 'gi')
  const closedMatches = Array.from(text.matchAll(closedRe))
  if (closedMatches.length > 0) {
    return closedMatches.map((m) => m[1] ?? '')
  }
  // SGML fallback: split by <TAG> until next sibling/container tag
  const openRe = new RegExp(
    `<${tag}>([\\s\\S]*?)(?=<${tag}>|</BANKTRANLIST>|</INVTRANLIST>|</OFX>|$)`,
    'gi',
  )
  return Array.from(text.matchAll(openRe)).map((m) => m[1] ?? '')
}

export function parseOfxText(
  text: string,
  target: BillImportTarget,
): Omit<BillParseResult, 'encoding'> {
  const currency = extractOfxTag(text, 'CURDEF') || 'USD'
  const rows: ParsedBillRow[] = []
  let skippedCount = 0

  // 1. Bank / CreditCard STMTTRN blocks
  for (const blk of extractOfxBlocks(text, 'STMTTRN')) {
    const dt = normalizeDateString(extractOfxTag(blk, 'DTPOSTED'))
    const signedAmt = cleanSignedDecimalString(extractOfxTag(blk, 'TRNAMT'))
    if (!dt || !signedAmt) {
      skippedCount += 1
      continue
    }
    const isIncome = !signedAmt.startsWith('-') && Number(signedAmt) > 0
    const amount = cleanUnsignedDecimalString(signedAmt)
    const name = extractOfxTag(blk, 'NAME')
    const memo = extractOfxTag(blk, 'MEMO')
    const trnType = extractOfxTag(blk, 'TRNTYPE')
    const fitId = extractOfxTag(blk, 'FITID')

    const type =
      target === 'transactions'
        ? isIncome
          ? 'deposit'
          : 'withdraw'
        : isIncome
          ? 'income'
          : 'expense'

    rows.push({
      row_index: rows.length,
      date: dt,
      amount,
      currency,
      type,
      source_type: isIncome ? 'income' : 'expense',
      counterparty: name,
      note: [name, memo && memo !== name ? memo : '', trnType].filter(Boolean).join(' · '),
      external_id: fitId,
    })
  }

  // 2. Investment blocks (BUYSTOCK / SELLSTOCK / BUYMF / SELLMF / INCOME)
  const invTags = ['BUYSTOCK', 'SELLSTOCK', 'BUYMF', 'SELLMF', 'INCOME'] as const
  for (const tag of invTags) {
    for (const blk of extractOfxBlocks(text, tag)) {
      const dt = normalizeDateString(
        extractOfxTag(blk, 'DTTRADE') || extractOfxTag(blk, 'DTSETTLE'),
      )
      const symbol = extractOfxTag(blk, 'UNIQUEID') || extractOfxTag(blk, 'TICKER')
      const units = cleanUnsignedDecimalString(extractOfxTag(blk, 'UNITS'))
      const unitPrice = cleanUnsignedDecimalString(extractOfxTag(blk, 'UNITPRICE'))
      const total = cleanUnsignedDecimalString(extractOfxTag(blk, 'TOTAL'))
      const comm = cleanUnsignedDecimalString(extractOfxTag(blk, 'COMMISSION'))
      const fees = cleanUnsignedDecimalString(extractOfxTag(blk, 'FEES'))
      const fitId = extractOfxTag(blk, 'FITID')
      const memo = extractOfxTag(blk, 'MEMO')
      if (!dt || (!total && (!units || !unitPrice))) {
        skippedCount += 1
        continue
      }
      const isSell = tag.startsWith('SELL')
      const isDiv = tag === 'INCOME'
      const type = isDiv ? 'dividend' : isSell ? 'sell' : 'buy'
      const sourceType: 'income' | 'expense' = isDiv || isSell ? 'income' : 'expense'
      const amount = total || (Number(units) * Number(unitPrice)).toFixed(2)
      const feeNum = (Number(comm || 0) + Number(fees || 0)).toString()

      rows.push({
        row_index: rows.length,
        date: dt,
        amount,
        currency,
        type,
        source_type: sourceType,
        symbol,
        asset_name: symbol,
        price: unitPrice || undefined,
        quantity: units || undefined,
        fee: feeNum !== '0' ? feeNum : undefined,
        note: memo || `OFX ${tag} ${symbol}`.trim(),
        external_id: fitId,
      })
    }
  }

  return {
    format: 'ofx',
    rows,
    skippedCount,
    warnings: rows.length === 0 ? ['未在 OFX/QFX 文件中检测到有效交易节点'] : [],
  }
}
