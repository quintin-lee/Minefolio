import {
  addDecimalStrings,
  cleanSignedDecimalString,
  cleanUnsignedDecimalString,
  normalizeDateString,
} from './encoding'
import type { BillParseResult, ParsedBillRow } from './types'

function col(header: string[], names: string[]): number {
  for (const n of names) {
    const idx = header.findIndex((h) => h.toLowerCase() === n.toLowerCase())
    if (idx >= 0) return idx
  }
  return -1
}

function mapBrokerCurrency(raw: string, fallback = 'CNY'): string {
  const s = raw.trim().toUpperCase()
  if (!s) return fallback
  if (s === '人民币' || s === 'RMB') return 'CNY'
  if (s === '港币' || s === '港元') return 'HKD'
  if (s === '美元' || s === '美金') return 'USD'
  if (s === '欧元') return 'EUR'
  return s
}

export function findIbkrHeaderRow(matrix: string[][]): {
  headerIdx: number
  isActivity: boolean
} {
  for (let i = 0; i < Math.min(matrix.length, 50); i++) {
    const r = matrix[i]!
    if (r[0] === 'Trades' && r[1] === 'Header' && r.includes('Symbol')) {
      return { headerIdx: i, isActivity: true }
    }
    const hasSym = r.some((c) => c === 'Symbol')
    const hasQty = r.some((c) => c === 'Quantity')
    const hasDate = r.some((c) => c === 'Date/Time' || c === 'TradeDate')
    const hasPrice = r.some((c) => c === 'T. Price' || c === 'TradePrice')
    if (hasSym && hasQty && hasDate && hasPrice) {
      return { headerIdx: i, isActivity: false }
    }
  }
  return { headerIdx: -1, isActivity: false }
}

export function parseIbkrCsv(matrix: string[][]): Omit<BillParseResult, 'encoding'> {
  const { headerIdx, isActivity } = findIbkrHeaderRow(matrix)
  if (headerIdx < 0) {
    return {
      format: 'ibkr',
      rows: [],
      skippedCount: 0,
      warnings: ['未检测到盈透证券 (IBKR) Activity / Flex 交易表头'],
      csvMatrix: matrix,
    }
  }

  const h = matrix[headerIdx]!
  const cSym = col(h, ['Symbol'])
  const cDate = col(h, ['Date/Time', 'TradeDate'])
  const cQty = col(h, ['Quantity'])
  const cPrice = col(h, ['T. Price', 'TradePrice'])
  const cProceeds = col(h, ['Proceeds'])
  const cFee = col(h, ['Comm/Fee', 'IBCommission'])
  const cCur = col(h, ['Currency', 'CurrencyPrimary'])
  const cId = col(h, ['TradeID', 'IBOrderID', 'ExecID'])
  const cAssetCat = col(h, ['Asset Category', 'AssetClass'])

  const rows: ParsedBillRow[] = []
  let skippedCount = 0

  for (let i = headerIdx + 1; i < matrix.length; i++) {
    const r = matrix[i]!
    if (isActivity) {
      if (r[0] !== 'Trades' || r[1] !== 'Data') continue
      if (r[2] && (r[2].includes('Total') || r[2].includes('SubTotal'))) {
        skippedCount += 1
        continue
      }
    }
    const symbol = cSym >= 0 ? (r[cSym] ?? '').trim() : ''
    const date = normalizeDateString(cDate >= 0 ? (r[cDate] ?? '') : '')
    const signedQty = cleanSignedDecimalString(cQty >= 0 ? (r[cQty] ?? '') : '')
    const price = cleanUnsignedDecimalString(cPrice >= 0 ? (r[cPrice] ?? '') : '')
    if (!symbol || !date || !signedQty || !price) {
      skippedCount += 1
      continue
    }

    const isSell = signedQty.startsWith('-')
    const quantity = cleanUnsignedDecimalString(signedQty)
    const proceeds = cleanUnsignedDecimalString(cProceeds >= 0 ? (r[cProceeds] ?? '') : '')
    const amount = proceeds || (Number(quantity) * Number(price)).toFixed(2)
    const fee = cleanUnsignedDecimalString(cFee >= 0 ? (r[cFee] ?? '') : '')
    const currency = mapBrokerCurrency(cCur >= 0 ? (r[cCur] ?? '') : '', 'USD')
    const assetCat = cAssetCat >= 0 ? (r[cAssetCat] ?? '') : ''

    rows.push({
      row_index: rows.length,
      date,
      amount,
      currency,
      type: isSell ? 'sell' : 'buy',
      source_type: isSell ? 'income' : 'expense',
      symbol,
      asset_name: symbol,
      price,
      quantity,
      fee: fee || '0',
      note: assetCat ? `IBKR ${assetCat} ${symbol}` : `IBKR ${symbol}`,
      external_id: cId >= 0 ? (r[cId] ?? '').trim() : '',
    })
  }

  return {
    format: 'ibkr',
    rows,
    skippedCount,
    warnings: [],
    csvMatrix: matrix,
    headerRowIndex: headerIdx,
  }
}

export function findFutuHeaderRow(matrix: string[][]): number {
  for (let i = 0; i < Math.min(matrix.length, 40); i++) {
    const r = matrix[i]!
    const hasSide = r.some((c) => c === '方向' || c === '买卖方向' || c === 'Side')
    const hasCode = r.some((c) => c === '代码' || c === '股票代码' || c === 'Symbol')
    const hasQty = r.some((c) => c === '成交数量' || c === '数量' || c === 'Filled Qty')
    const hasPrice = r.some((c) => c === '成交价格' || c === '成交均价' || c === 'Fill Price')
    if (hasSide && hasCode && hasQty && hasPrice) return i
  }
  return -1
}

export function parseFutuCsv(matrix: string[][]): Omit<BillParseResult, 'encoding'> {
  const headerIdx = findFutuHeaderRow(matrix)
  if (headerIdx < 0) {
    return {
      format: 'futu',
      rows: [],
      skippedCount: 0,
      warnings: ['未检测到富途证券成交记录表头'],
      csvMatrix: matrix,
    }
  }

  const h = matrix[headerIdx]!
  const cSide = col(h, ['方向', '买卖方向', 'Side'])
  const cCode = col(h, ['代码', '股票代码', 'Symbol'])
  const cName = col(h, ['名称', '股票名称', 'Name'])
  const cQty = col(h, ['成交数量', '数量', 'Filled Qty'])
  const cPrice = col(h, ['成交价格', '成交均价', 'Fill Price'])
  const cAmt = col(h, ['成交金额', '金额', 'Amount'])
  const cFee = col(h, ['合计费用', '手续费', '佣金', 'Total Fee'])
  const cCur = col(h, ['币种', '货币', 'Currency'])
  const cDate = col(h, ['成交时间', '交易时间', '成交日期', 'Filled Time'])
  const cId = col(h, ['订单号', '成交编号', 'Order ID'])

  const rows: ParsedBillRow[] = []
  let skippedCount = 0

  for (let i = headerIdx + 1; i < matrix.length; i++) {
    const r = matrix[i]!
    const sideRaw = cSide >= 0 ? (r[cSide] ?? '').trim() : ''
    const symbol = cCode >= 0 ? (r[cCode] ?? '').trim() : ''
    const date = normalizeDateString(cDate >= 0 ? (r[cDate] ?? '') : '')
    const quantity = cleanUnsignedDecimalString(cQty >= 0 ? (r[cQty] ?? '') : '')
    const price = cleanUnsignedDecimalString(cPrice >= 0 ? (r[cPrice] ?? '') : '')
    if (!symbol || !date || !quantity || !price) {
      skippedCount += 1
      continue
    }

    const isSell = sideRaw.includes('卖') || sideRaw.toLowerCase().includes('sell')
    const amount =
      cleanUnsignedDecimalString(cAmt >= 0 ? (r[cAmt] ?? '') : '') ||
      (Number(quantity) * Number(price)).toFixed(2)
    const fee = cleanUnsignedDecimalString(cFee >= 0 ? (r[cFee] ?? '') : '') || '0'
    const name = cName >= 0 ? (r[cName] ?? '').trim() : ''
    const currency = mapBrokerCurrency(cCur >= 0 ? (r[cCur] ?? '') : '', 'HKD')

    rows.push({
      row_index: rows.length,
      date,
      amount,
      currency,
      type: isSell ? 'sell' : 'buy',
      source_type: isSell ? 'income' : 'expense',
      symbol,
      asset_name: name || symbol,
      price,
      quantity,
      fee,
      note: name ? `富途 ${name} (${symbol})` : `富途 ${symbol}`,
      external_id: cId >= 0 ? (r[cId] ?? '').trim() : '',
    })
  }

  return {
    format: 'futu',
    rows,
    skippedCount,
    warnings: [],
    csvMatrix: matrix,
    headerRowIndex: headerIdx,
  }
}

export function findEastmoneyHeaderRow(matrix: string[][]): number {
  for (let i = 0; i < Math.min(matrix.length, 40); i++) {
    const r = matrix[i]!
    const hasDate = r.some((c) => c === '成交日期' || c === '发生日期')
    const hasCode = r.some((c) => c === '证券代码')
    const hasOp = r.some((c) => c === '买卖标志' || c === '操作' || c === '业务名称')
    if (hasDate && hasCode && hasOp) return i
  }
  return -1
}

export function parseEastmoneyCsv(matrix: string[][]): Omit<BillParseResult, 'encoding'> {
  const headerIdx = findEastmoneyHeaderRow(matrix)
  if (headerIdx < 0) {
    return {
      format: 'eastmoney',
      rows: [],
      skippedCount: 0,
      warnings: ['未检测到东方财富交割单表头（需包含 成交日期、证券代码、买卖标志/操作）'],
      csvMatrix: matrix,
    }
  }

  const h = matrix[headerIdx]!
  const cDate = col(h, ['成交日期', '发生日期'])
  const cTime = col(h, ['成交时间'])
  const cCode = col(h, ['证券代码'])
  const cName = col(h, ['证券名称'])
  const cOp = col(h, ['买卖标志', '操作', '业务名称'])
  const cQty = col(h, ['成交数量'])
  const cPrice = col(h, ['成交均价', '成交价格'])
  const cAmt = col(h, ['成交金额', '发生金额'])
  const cComm = col(h, ['手续费', '佣金', '净佣金'])
  const cStamp = col(h, ['印花税'])
  const cTransfer = col(h, ['过户费'])
  const cOtherFee = col(h, ['其他费'])
  const cId = col(h, ['合同编号', '成交编号', '委托编号'])
  const cCur = col(h, ['币种'])

  const rows: ParsedBillRow[] = []
  let skippedCount = 0

  for (let i = headerIdx + 1; i < matrix.length; i++) {
    const r = matrix[i]!
    const datePart = normalizeDateString(cDate >= 0 ? (r[cDate] ?? '') : '')
    const timePart = cTime >= 0 ? (r[cTime] ?? '').trim() : ''
    const date =
      timePart && /^\d{2}:\d{2}:\d{2}$/.test(timePart) ? `${datePart} ${timePart}` : datePart
    const symbol = cCode >= 0 ? (r[cCode] ?? '').trim() : ''
    const opRaw = cOp >= 0 ? (r[cOp] ?? '').trim() : ''
    if (!datePart || !symbol || !opRaw) {
      skippedCount += 1
      continue
    }

    let type = 'buy'
    let sourceType: 'income' | 'expense' = 'expense'
    if (opRaw.includes('卖')) {
      type = 'sell'
      sourceType = 'income'
    } else if (opRaw.includes('红利') || opRaw.includes('股息') || opRaw.includes('派息')) {
      type = 'dividend'
      sourceType = 'income'
    } else if (!opRaw.includes('买')) {
      skippedCount += 1
      continue
    }

    const quantity = cleanUnsignedDecimalString(cQty >= 0 ? (r[cQty] ?? '') : '')
    const price = cleanUnsignedDecimalString(cPrice >= 0 ? (r[cPrice] ?? '') : '')
    const amount = cleanUnsignedDecimalString(cAmt >= 0 ? (r[cAmt] ?? '') : '')
    if (!amount || ((type === 'buy' || type === 'sell') && (!quantity || !price))) {
      skippedCount += 1
      continue
    }

    let fee = addDecimalStrings(
      cComm >= 0 ? (r[cComm] ?? '') : '',
      cStamp >= 0 ? (r[cStamp] ?? '') : '',
    )
    fee = addDecimalStrings(fee, cTransfer >= 0 ? (r[cTransfer] ?? '') : '')
    fee = addDecimalStrings(fee, cOtherFee >= 0 ? (r[cOtherFee] ?? '') : '')

    const name = cName >= 0 ? (r[cName] ?? '').trim() : ''
    const currency = mapBrokerCurrency(cCur >= 0 ? (r[cCur] ?? '') : '', 'CNY')

    rows.push({
      row_index: rows.length,
      date,
      amount,
      currency,
      type,
      source_type: sourceType,
      symbol,
      asset_name: name || symbol,
      price: price || undefined,
      quantity: quantity || undefined,
      fee,
      note: name ? `东财 ${opRaw} ${name}(${symbol})` : `东财 ${opRaw} ${symbol}`,
      external_id: cId >= 0 ? (r[cId] ?? '').trim() : '',
    })
  }

  return {
    format: 'eastmoney',
    rows,
    skippedCount,
    warnings: [],
    csvMatrix: matrix,
    headerRowIndex: headerIdx,
  }
}
