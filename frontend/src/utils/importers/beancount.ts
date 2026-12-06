import type { BillImportTarget } from '@/api/billImport'
import { cleanSignedDecimalString, cleanUnsignedDecimalString } from './encoding'
import type { BillParseResult, ParsedBillRow } from './types'

const TX_HEADER_RE = /^(\d{4}-\d{2}-\d{2})\s+[*!]\s+(?:"([^"]*)"\s+)?"([^"]*)"/

export function isBeancountText(text: string): boolean {
  return /^\d{4}-\d{2}-\d{2}\s+[*!]\s+"/m.test(text) || /^option\s+"operating_currency"/m.test(text)
}

interface BeanPosting {
  account: string
  amount: string
  signedAmount: string
  currency: string
  unitPrice?: string
}

function parsePostingLine(line: string): BeanPosting | null {
  const trimmed = line.replace(/;.*$/, '').trim()
  if (!trimmed) return null
  // Account  -123.45 USD [{100 USD}] [@ 150.00 USD]
  const m = trimmed.match(
    /^([A-Za-z][A-Za-z0-9:_-]+)\s+([-+]?\d+(?:\.\d+)?)\s+([A-Za-z0-9._-]+)(.*)$/,
  )
  if (!m) return null
  const account = m[1]!
  const signedAmount = cleanSignedDecimalString(m[2]!)
  const amount = cleanUnsignedDecimalString(signedAmount)
  const currency = m[3]!
  const tail = m[4] || ''

  let unitPrice: string | undefined
  const atMatch = tail.match(/@{1,2}\s*([-+]?\d+(?:\.\d+)?)\s+[A-Za-z0-9._-]+/)
  const costMatch = tail.match(/\{\s*([-+]?\d+(?:\.\d+)?)\s+[A-Za-z0-9._-]+/)
  if (atMatch?.[1]) unitPrice = cleanUnsignedDecimalString(atMatch[1])
  else if (costMatch?.[1]) unitPrice = cleanUnsignedDecimalString(costMatch[1])

  return { account, amount, signedAmount, currency, unitPrice }
}

function lastSegment(account: string): string {
  const parts = account.split(':')
  return parts[parts.length - 1] || account
}

export function parseBeancountText(
  text: string,
  target: BillImportTarget,
): Omit<BillParseResult, 'encoding'> {
  const opCurMatch = text.match(/^option\s+"operating_currency"\s+"([^"]+)"/m)
  const defaultCurrency = opCurMatch?.[1] || 'CNY'
  const lines = text.split(/\r?\n/)
  const rows: ParsedBillRow[] = []
  let skippedCount = 0

  let i = 0
  while (i < lines.length) {
    const headerMatch = lines[i]!.match(TX_HEADER_RE)
    if (!headerMatch) {
      i += 1
      continue
    }
    const date = headerMatch[1]!
    const payee = headerMatch[2] || ''
    const narration = headerMatch[3] || ''
    const postings: BeanPosting[] = []
    i += 1
    while (i < lines.length && (/^\s+\S/.test(lines[i]!) || lines[i]!.trim() === '')) {
      if (lines[i]!.trim()) {
        const p = parsePostingLine(lines[i]!)
        if (p) postings.push(p)
      }
      i += 1
    }
    if (postings.length === 0) {
      skippedCount += 1
      continue
    }

    const note = [payee, narration].filter(Boolean).join(' · ')
    const expPosting = postings.find((p) => p.account.startsWith('Expenses:'))
    const incPosting = postings.find((p) => p.account.startsWith('Income:'))
    const assetPosting = postings.find(
      (p) => p.account.startsWith('Assets:') || p.account.startsWith('Liabilities:'),
    )
    const invPosting = postings.find(
      (p) =>
        p.account.startsWith('Assets:') &&
        (p.unitPrice !== undefined || !/^(CNY|USD|HKD|EUR|GBP|JPY)$/i.test(p.currency)),
    )

    if (target === 'transactions' && invPosting) {
      const isSell = invPosting.signedAmount.startsWith('-')
      const qty = invPosting.amount
      const price = invPosting.unitPrice || '1'
      const cashPosting = postings.find(
        (p) =>
          p !== invPosting &&
          (p.account.startsWith('Assets:') || p.account.startsWith('Liabilities:')),
      )
      const amount = cashPosting?.amount || (Number(qty) * Number(price)).toFixed(2)
      const cur = cashPosting?.currency || defaultCurrency

      rows.push({
        row_index: rows.length,
        date,
        amount,
        currency: cur,
        type: isSell ? 'sell' : 'buy',
        source_type: isSell ? 'income' : 'expense',
        symbol: invPosting.currency,
        asset_name: lastSegment(invPosting.account),
        linked_asset_name: cashPosting ? lastSegment(cashPosting.account) : undefined,
        price,
        quantity: qty,
        note: note || `Beancount ${invPosting.currency}`,
      })
      continue
    }

    if (expPosting || incPosting) {
      const targetPosting = expPosting ?? incPosting!
      const isIncome = Boolean(!expPosting && incPosting)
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
        date,
        amount: targetPosting.amount,
        currency: targetPosting.currency || defaultCurrency,
        type,
        source_type: isIncome ? 'income' : 'expense',
        asset_name: assetPosting ? lastSegment(assetPosting.account) : '',
        category_name: lastSegment(targetPosting.account),
        counterparty: payee,
        note,
      })
    } else {
      skippedCount += 1
    }
  }

  return {
    format: 'beancount',
    rows,
    skippedCount,
    warnings: rows.length === 0 ? ['未解析出有效的 Beancount 交易记录'] : [],
  }
}
