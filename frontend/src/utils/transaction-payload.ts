import type { TransactionInput, TransactionType } from '@/types'
import { allowsZeroAmountType, isCorporateActionType } from '@/utils/transaction-types'

export interface TransactionPayloadForm {
  asset_id: number | null
  linked_asset_id: number | null
  transaction_type: TransactionType
  amount: number
  quantity: number
  price_per_unit: number
  fee: number
  transaction_date: string
  note: string
  category_id: number | null
  currency: string
  is_opening: boolean
}

/**
 * 构建创建/编辑交易的请求载荷。
 * 编辑 (PUT) 显式发送可清空字段 (0 / '') 以匹配后端语义，防止清空操作被服务端保留旧值；
 * 创建 (POST) 维持省略零值可选项。
 */
export function buildTransactionRequestPayload(
  form: TransactionPayloadForm,
  isEdit: boolean,
  allowOverdraft = false,
): TransactionInput {
  const isCorp = isCorporateActionType(form.transaction_type)
  const zeroAmt = allowsZeroAmountType(form.transaction_type)
  const payload: TransactionInput = {
    asset_id: Number(form.asset_id),
    transaction_type: form.transaction_type,
    amount: zeroAmt ? 0 : Number(form.amount),
    transaction_date: form.transaction_date,
  }
  if (form.currency) payload.currency = form.currency
  if (isEdit) {
    if (form.category_id) payload.category_id = Number(form.category_id)
    payload.linked_asset_id = isCorp ? 0 : Number(form.linked_asset_id || 0)
    payload.quantity = Number(form.quantity || 0)
    payload.price_per_unit = zeroAmt ? 0 : Number(form.price_per_unit || 0)
    payload.fee = zeroAmt ? 0 : Number(form.fee || 0)
    payload.note = form.note ?? ''
  } else {
    if (form.category_id) payload.category_id = Number(form.category_id)
    if (!isCorp && form.linked_asset_id) payload.linked_asset_id = Number(form.linked_asset_id)
    if (form.quantity) payload.quantity = Number(form.quantity)
    if (!zeroAmt && form.price_per_unit) payload.price_per_unit = Number(form.price_per_unit)
    if (!zeroAmt && form.fee) payload.fee = Number(form.fee)
    if (form.note) payload.note = form.note
  }
  if (form.transaction_type === 'buy') {
    payload.is_opening = Boolean(form.is_opening)
    if (allowOverdraft) payload.allow_overdraft = true
  }
  return payload
}
