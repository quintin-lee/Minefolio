import { isLiabilityAsset } from '@/composables/useRecurringBills'
import { convertCurrency } from '@/utils/fx'
import type { Asset, Transaction, TransactionType } from '@/types'

export interface BuyOverdraftPreview {
  willOverdraft: boolean
  assetName: string
  currency: string
  currentBalance: number
  requiredDebit: number
  projectedBalance: number
}

export interface BuyOverdraftInput {
  transactionType: TransactionType | string
  linkedAsset?: Pick<Asset, 'id' | 'name' | 'currency' | 'current_value' | 'asset_type'> | null
  amount: number
  fee?: number
  currency?: string
  rates?: Record<string, number>
  editingRecord?: Pick<
    Transaction,
    'transaction_type' | 'linked_asset_id' | 'amount' | 'fee' | 'currency'
  > | null
}

/**
 * 预计算买入交易对非负债资金账户的扣款后余额与透支风险。
 * 信用卡/贷款等负债账户及非买入交易返回 null。
 */
export function computeBuyOverdraftPreview(input: BuyOverdraftInput): BuyOverdraftPreview | null {
  const {
    transactionType,
    linkedAsset,
    amount,
    fee = 0,
    currency,
    rates = {},
    editingRecord,
  } = input
  if (transactionType !== 'buy' || !linkedAsset || isLiabilityAsset(linkedAsset)) {
    return null
  }

  const debitTxCur = Math.max(0, Number(amount) || 0) + Math.max(0, Number(fee) || 0)
  if (debitTxCur <= 0) {
    return null
  }

  const linkedCur = linkedAsset.currency || 'CNY'
  const txCur = currency || linkedCur
  const requiredDebit = convertCurrency(debitTxCur, txCur, linkedCur, rates)

  let effectiveBalance = Number(linkedAsset.current_value) || 0
  if (
    editingRecord &&
    editingRecord.transaction_type === 'buy' &&
    Number(editingRecord.linked_asset_id) === Number(linkedAsset.id)
  ) {
    const oldDebitTxCur =
      Math.max(0, Number(editingRecord.amount) || 0) + Math.max(0, Number(editingRecord.fee) || 0)
    const oldCur = editingRecord.currency || linkedCur
    effectiveBalance += convertCurrency(oldDebitTxCur, oldCur, linkedCur, rates)
  }

  const projectedBalance = effectiveBalance - requiredDebit
  return {
    willOverdraft: projectedBalance < -1e-6,
    assetName: linkedAsset.name,
    currency: linkedCur,
    currentBalance: effectiveBalance,
    requiredDebit,
    projectedBalance,
  }
}
