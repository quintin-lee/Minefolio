/**
 * @file 账单文件编码探测、RFC-4180 CSV 解析与定点十进制字符串清洗工具
 */

export function decodeBillBuffer(buffer: ArrayBuffer): {
  text: string
  encoding: 'utf-8' | 'gb18030'
} {
  let text: string
  let encoding: 'utf-8' | 'gb18030' = 'utf-8'
  try {
    text = new TextDecoder('utf-8', { fatal: true }).decode(buffer)
  } catch {
    try {
      text = new TextDecoder('gb18030').decode(buffer)
      encoding = 'gb18030'
    } catch {
      text = new TextDecoder('utf-8').decode(buffer)
    }
  }
  if (text.charCodeAt(0) === 0xfeff) {
    text = text.slice(1)
  }
  return { text, encoding }
}

export function parseCsvMatrix(text: string): string[][] {
  const rows: string[][] = []
  let row: string[] = []
  let field = ''
  let inQuotes = false
  let i = 0

  while (i < text.length) {
    const ch = text[i]!
    if (inQuotes) {
      if (ch === '"') {
        if (text[i + 1] === '"') {
          field += '"'
          i += 2
          continue
        }
        inQuotes = false
        i += 1
        continue
      }
      field += ch
      i += 1
      continue
    }

    if (ch === '"' && field.length === 0) {
      inQuotes = true
      i += 1
      continue
    }
    if (ch === ',') {
      row.push(field.trim())
      field = ''
      i += 1
      continue
    }
    if (ch === '\r' || ch === '\n') {
      row.push(field.trim())
      if (row.some((c) => c.length > 0)) {
        rows.push(row)
      }
      row = []
      field = ''
      if (ch === '\r' && text[i + 1] === '\n') {
        i += 2
      } else {
        i += 1
      }
      continue
    }
    field += ch
    i += 1
  }

  if (field.length > 0 || row.length > 0) {
    row.push(field.trim())
    if (row.some((c) => c.length > 0)) {
      rows.push(row)
    }
  }
  return rows
}

export function cleanSignedDecimalString(raw: string): string {
  if (!raw) return ''
  let s = raw
    .trim()
    .replace(/^(HK\$|US\$|CN¥|RMB|USD|HKD|CNY)\s*/i, '')
    .replace(/[¥￥$€£,\s]/g, '')
  if (s.startsWith('+')) s = s.slice(1)
  if (!/^-?\d+(\.\d+)?$/.test(s)) return ''
  return s
}

export function cleanUnsignedDecimalString(raw: string): string {
  const signed = cleanSignedDecimalString(raw)
  if (!signed) return ''
  return signed.startsWith('-') ? signed.slice(1) : signed
}

export function normalizeDateString(raw: string): string {
  if (!raw) return ''
  const s = raw.trim()
  // YYYY-MM-DD HH:mm:ss or YYYY/MM/DD HH:mm:ss or IBKR "2026-11-20, 09:30:00"
  const full = s.match(/^(\d{4})[-/](\d{1,2})[-/](\d{1,2})(?:[,\sT]+(\d{1,2}:\d{2}(?::\d{2})?))?/)
  if (full) {
    const y = full[1]
    const m = full[2]!.padStart(2, '0')
    const d = full[3]!.padStart(2, '0')
    if (full[4]) {
      const time = full[4].length === 5 ? `${full[4]}:00` : full[4]
      return `${y}-${m}-${d} ${time}`
    }
    return `${y}-${m}-${d}`
  }
  // Compact YYYYMMDD or OFX YYYYMMDDHHMMSS
  const compact = s.match(/^(\d{4})(\d{2})(\d{2})(?:(\d{2})(\d{2})(\d{2}))?/)
  if (compact) {
    const base = `${compact[1]}-${compact[2]}-${compact[3]}`
    if (compact[4] && compact[5] && compact[6]) {
      return `${base} ${compact[4]}:${compact[5]}:${compact[6]}`
    }
    return base
  }
  return s
}

function parseScaledBigInt(s: string): { value: bigint; scale: number } | null {
  const cleaned = cleanUnsignedDecimalString(s)
  if (!cleaned) return null
  const [intPart, fracPart = ''] = cleaned.split('.')
  const digits = `${intPart}${fracPart}`
  if (!/^\d+$/.test(digits)) return null
  return { value: BigInt(digits), scale: fracPart.length }
}

/** 精确十进制非负小数字符串相加（避免 IEEE-754 浮点漂移） */
export function addDecimalStrings(a: string, b: string): string {
  const pa = parseScaledBigInt(a)
  const pb = parseScaledBigInt(b)
  if (!pa && !pb) return '0'
  if (!pa) return cleanUnsignedDecimalString(b) || '0'
  if (!pb) return cleanUnsignedDecimalString(a) || '0'

  const maxScale = Math.max(pa.scale, pb.scale)
  const va = pa.value * 10n ** BigInt(maxScale - pa.scale)
  const vb = pb.value * 10n ** BigInt(maxScale - pb.scale)
  const sum = va + vb
  if (maxScale === 0) return sum.toString()

  const raw = sum.toString().padStart(maxScale + 1, '0')
  const intPart = raw.slice(0, raw.length - maxScale)
  const fracPart = raw.slice(raw.length - maxScale).replace(/0+$/, '')
  return fracPart.length > 0 ? `${intPart}.${fracPart}` : intPart
}
