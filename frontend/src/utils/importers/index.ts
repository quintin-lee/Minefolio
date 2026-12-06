import type { BillImportTarget } from '@/api/billImport'
import { findAlipayHeaderRow, parseAlipayCsv } from './alipay'
import { isBeancountText, parseBeancountText } from './beancount'
import {
  findEastmoneyHeaderRow,
  findFutuHeaderRow,
  findIbkrHeaderRow,
  parseEastmoneyCsv,
  parseFutuCsv,
  parseIbkrCsv,
} from './brokers'
import {
  inferDefaultMapping,
  isMinefolioCsv,
  parseCustomMappedCsv,
  parseMinefolioCsv,
} from './custom'
import { decodeBillBuffer, parseCsvMatrix } from './encoding'
import { isOfxText, parseOfxText } from './ofx'
import type { BillParseResult, CustomColumnMapping, ImportFormatId } from './types'
import { findWechatHeaderRow, parseWechatCsv } from './wechat'

export * from './types'
export {
  loadMappingPresets,
  saveMappingPreset,
  deleteMappingPreset,
  inferDefaultMapping,
} from './custom'

export interface ImportFormatOption {
  id: ImportFormatId
  label: string
  hint: string
}

export const IMPORT_FORMAT_OPTIONS: ImportFormatOption[] = [
  { id: 'alipay', label: '支付宝账单 CSV', hint: '自动识别 GBK/UTF-8 编码与交易单号去重' },
  { id: 'wechat', label: '微信支付账单 CSV', hint: '自动跳过表头注释并提取微信交易单号' },
  { id: 'ibkr', label: '盈透证券 (IBKR)', hint: '支持 Activity Statement 与 Flex Query CSV' },
  { id: 'futu', label: '富途牛牛成交记录', hint: '自动识别港美股买卖方向与代码' },
  { id: 'eastmoney', label: '东方财富交割单', hint: '精确汇总佣金/印花税/过户费' },
  { id: 'ofx', label: 'OFX / QFX 标准账单', hint: '兼容 SGML 1.x 与 XML 2.x 银行/投资账单' },
  { id: 'beancount', label: 'Beancount 账本', hint: '支持 .beancount / .bean 复式记账文件' },
  { id: 'minefolio_csv', label: 'Minefolio 标准 CSV', hint: '兼容 Minefolio 导出与标准模板格式' },
  { id: 'custom', label: '自定义列映射 CSV', hint: '任意 CSV 手动指定列映射并保存复用模板' },
]

export function detectImportFormat(
  text: string,
  fileName: string,
  target: BillImportTarget,
): { format: ImportFormatId; matrix?: string[][] } {
  const lowerName = fileName.toLowerCase()
  if (lowerName.endsWith('.ofx') || lowerName.endsWith('.qfx') || isOfxText(text)) {
    return { format: 'ofx' }
  }
  if (lowerName.endsWith('.beancount') || lowerName.endsWith('.bean') || isBeancountText(text)) {
    return { format: 'beancount' }
  }

  const matrix = parseCsvMatrix(text)
  if (findWechatHeaderRow(matrix) >= 0) return { format: 'wechat', matrix }
  if (findAlipayHeaderRow(matrix) >= 0) return { format: 'alipay', matrix }
  if (findIbkrHeaderRow(matrix).headerIdx >= 0) return { format: 'ibkr', matrix }
  if (findFutuHeaderRow(matrix) >= 0) return { format: 'futu', matrix }
  if (findEastmoneyHeaderRow(matrix) >= 0) return { format: 'eastmoney', matrix }
  if (isMinefolioCsv(matrix, target)) return { format: 'minefolio_csv', matrix }
  return { format: 'custom', matrix }
}

export function parseBillBuffer(
  buffer: ArrayBuffer,
  fileName: string,
  target: BillImportTarget,
  options?: {
    formatOverride?: ImportFormatId
    customMapping?: CustomColumnMapping
  },
): BillParseResult {
  const { text, encoding } = decodeBillBuffer(buffer)
  const detected = detectImportFormat(text, fileName, target)
  const format = options?.formatOverride ?? detected.format

  if (format === 'ofx') {
    return { encoding, ...parseOfxText(text, target) }
  }
  if (format === 'beancount') {
    return { encoding, ...parseBeancountText(text, target) }
  }

  const matrix = detected.matrix ?? parseCsvMatrix(text)
  switch (format) {
    case 'alipay':
      return { encoding, ...parseAlipayCsv(matrix, target) }
    case 'wechat':
      return { encoding, ...parseWechatCsv(matrix, target) }
    case 'ibkr':
      return { encoding, ...parseIbkrCsv(matrix) }
    case 'futu':
      return { encoding, ...parseFutuCsv(matrix) }
    case 'eastmoney':
      return { encoding, ...parseEastmoneyCsv(matrix) }
    case 'minefolio_csv':
      return { encoding, ...parseMinefolioCsv(matrix, target) }
    case 'custom': {
      const mapping = options?.customMapping ?? inferDefaultMapping(matrix, target)
      return { encoding, ...parseCustomMappedCsv(matrix, mapping, target) }
    }
  }
}
