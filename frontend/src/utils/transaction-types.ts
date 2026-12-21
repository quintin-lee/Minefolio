import type { Direction, TransactionType } from '@/types'

export interface TransactionTypeOption {
  value: TransactionType
  label: string
  direction: Direction
  isTrading: boolean
  tagType: 'success' | 'warning' | 'danger' | 'info' | 'primary'
}

// 单源类型注册表：与后端 TX_TYPES 保持同序同步
export const TRANSACTION_TYPES: TransactionTypeOption[] = [
  { value: 'deposit', label: '存入', direction: 'in', isTrading: false, tagType: 'success' },
  { value: 'withdrawal', label: '取出', direction: 'out', isTrading: false, tagType: 'danger' },
  { value: 'buy', label: '买入', direction: 'out', isTrading: true, tagType: 'primary' },
  { value: 'sell', label: '卖出', direction: 'in', isTrading: true, tagType: 'warning' },
  { value: 'transfer_in', label: '转入', direction: 'in', isTrading: false, tagType: 'success' },
  { value: 'transfer_out', label: '转出', direction: 'out', isTrading: false, tagType: 'danger' },
  { value: 'fee', label: '手续费', direction: 'out', isTrading: false, tagType: 'info' },
  { value: 'income', label: '收益', direction: 'in', isTrading: false, tagType: 'success' },
  { value: 'loss', label: '亏损', direction: 'out', isTrading: false, tagType: 'danger' },
  { value: 'interest', label: '利息', direction: 'in', isTrading: false, tagType: 'success' },
  { value: 'split', label: '拆股', direction: 'in', isTrading: false, tagType: 'primary' },
  { value: 'reverse_split', label: '合股', direction: 'out', isTrading: false, tagType: 'warning' },
  {
    value: 'stock_dividend',
    label: '送股',
    direction: 'in',
    isTrading: false,
    tagType: 'success',
  },
  { value: 'drip', label: '分红再投', direction: 'in', isTrading: false, tagType: 'success' },
]

const EXTRA_TRANSACTION_TYPE_META: Record<
  string,
  { label: string; tagType: TransactionTypeOption['tagType'] }
> = {
  withdraw: { label: '取出', tagType: 'danger' },
  expense: { label: '支出', tagType: 'danger' },
  tax: { label: '税金', tagType: 'info' },
  adjustment: { label: '调整', tagType: 'info' },
  dividend: { label: '分红', tagType: 'success' },
}

const CORPORATE_ACTION_TYPES = new Set<string>(['split', 'reverse_split', 'stock_dividend', 'drip'])

const ZERO_AMOUNT_TYPES = new Set<string>(['split', 'reverse_split', 'stock_dividend'])

export function getTransactionTypeOption(t: string): TransactionTypeOption | undefined {
  return TRANSACTION_TYPES.find((x) => x.value === t)
}

export function getTransactionTypeLabel(type: string, translate?: (key: string) => string): string {
  const fallback = getTransactionTypeOption(type)?.label ?? EXTRA_TRANSACTION_TYPE_META[type]?.label
  if (!fallback) return type
  if (translate) {
    const key = `transactions.types.${type}`
    const translated = translate(key)
    if (translated && translated !== key) return translated
  }
  return fallback
}

export function getTransactionTypeTagType(type: string): TransactionTypeOption['tagType'] {
  return (
    getTransactionTypeOption(type)?.tagType ?? EXTRA_TRANSACTION_TYPE_META[type]?.tagType ?? 'info'
  )
}

export function isTradingType(t: string): boolean {
  return getTransactionTypeOption(t)?.isTrading ?? false
}

export function isCorporateActionType(t: string): boolean {
  return CORPORATE_ACTION_TYPES.has(t)
}

export function isInvestmentPositionType(t: string): boolean {
  return isTradingType(t) || isCorporateActionType(t)
}

export function allowsZeroAmountType(t: string): boolean {
  return ZERO_AMOUNT_TYPES.has(t)
}
