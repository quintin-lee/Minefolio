// frontend/src/api/transfers.ts
import http from '@/utils/http'
import type { AxiosRequestConfig } from 'axios'

export interface CreateTransferRequest {
  from_asset_id: number
  to_asset_id: number
  amount: number | string
  currency?: string
  transfer_date: string
  note?: string
}

/**
 * 账户间资金划转 API 服务对象
 */
export const transfersApi = {
  /**
   * 创建一笔账户间资金转账记录
   * @route POST /api/transfers
   */
  create: (data: CreateTransferRequest, config?: AxiosRequestConfig) =>
    http.post<void>('/transfers', data, config),
}
