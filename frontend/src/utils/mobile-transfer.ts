import { offlineApi } from '@/utils/offline-http'
import type { Asset } from '@/types'

export const INVESTMENT_ASSET_TYPES = new Set(['stock', 'fund', 'bond', 'crypto'])

/**
 * 判断资产是否支持账户间直接转账（投资持仓资产须走买入/卖出交易）。
 * 缺失/空 asset_type 视为可转账，以兼容历史记录与简化的测试数据。
 */
export function isTransferableAsset(asset: Pick<Asset, 'asset_type'> | null | undefined): boolean {
  return !INVESTMENT_ASSET_TYPES.has(asset?.asset_type || '')
}

export function isTransferTransactionType(type: string | null | undefined): boolean {
  return type === 'transfer_out' || type === 'transfer_in'
}

export function normalizeTransferDate(date: string): string {
  const trimmed = date.trim()
  return trimmed.length === 10 ? `${trimmed} 12:00:00` : trimmed
}

export interface MobileTransferInput {
  from_asset_id: number
  to_asset_id: number
  amount: number
  currency?: string
  transfer_date: string
  note?: string
  ledger_id?: number
}

/**
 * 统一提交移动端账户间转账：
 * - 统一经由 `offlineApi.post('/transfers', ...)` 提交，确保从首次在线请求到断网重试
 *   以及后续 SyncEngine.pushLocal() 推送全程复用同一个持久化 `Idempotency-Key`；
 * - 鉴权错误与服务端 4xx/5xx 业务校验错误由 `offlineApi` 直接抛出，不静默吞错。
 */
export async function submitMobileTransfer(
  input: MobileTransferInput,
): Promise<{ offline: boolean }> {
  const transferDate = normalizeTransferDate(input.transfer_date)
  const currency = input.currency || 'CNY'
  const note = (input.note || '').trim()

  const offlinePayload: Record<string, unknown> = {
    from_asset_id: input.from_asset_id,
    to_asset_id: input.to_asset_id,
    amount: input.amount,
    currency,
    transfer_date: transferDate,
    ...(note ? { note } : {}),
    ...(input.ledger_id ? { ledger_id: input.ledger_id } : {}),
  }

  const res = await offlineApi.post('/transfers', offlinePayload)
  return { offline: Boolean(res?.offline) }
}
