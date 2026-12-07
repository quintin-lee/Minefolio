/**
 * @file 周期账单、订阅与贷款分期摊还 API 模块
 */

import http from '@/utils/http'
import type { PageResult } from '@/types'
import type {
  OaAmortizationPreviewRequest,
  OaAmortizationPreviewResponse,
  OaRecurringBill,
  OaRecurringBillCreateRequest,
  OaRecurringBillCreateResponse,
  OaRecurringBillUpdateRequest,
  OaRecurringConfirmRequest,
  OaRecurringConfirmResponse,
  OaRecurringOccurrence,
  OaRecurringPendingResponse,
  OaRecurringSkipResponse,
} from '@/types/openapi.generated'

export interface RecurringBillListParams {
  page?: number
  page_size?: number
  bill_type?: string
  status?: string
}

export const recurringApi = {
  listBills: (params?: RecurringBillListParams) =>
    http.get<PageResult<OaRecurringBill>>('/recurring-bills', { params }),

  getBill: (id: number) => http.get<OaRecurringBill>(`/recurring-bills/${id}`),

  createBill: (data: OaRecurringBillCreateRequest, idempotencyKey?: string) =>
    http.post<OaRecurringBillCreateResponse>('/recurring-bills', data, {
      headers: idempotencyKey ? { 'Idempotency-Key': idempotencyKey } : undefined,
    }),

  updateBill: (id: number, data: OaRecurringBillUpdateRequest) =>
    http.put<void>(`/recurring-bills/${id}`, data),

  deleteBill: (id: number) => http.delete<void>(`/recurring-bills/${id}`),

  previewAmortization: (data: OaAmortizationPreviewRequest) =>
    http.post<OaAmortizationPreviewResponse>('/recurring-bills/preview-amortization', data),

  listOccurrences: (billId: number, params?: { page?: number; page_size?: number }) =>
    http.get<PageResult<OaRecurringOccurrence>>(`/recurring-bills/${billId}/occurrences`, {
      params,
    }),

  listPending: () => http.get<OaRecurringPendingResponse>('/recurring-bills/pending'),

  confirmOccurrence: (occId: number, data?: OaRecurringConfirmRequest) =>
    http.post<OaRecurringConfirmResponse>(
      `/recurring-bills/occurrences/${occId}/confirm`,
      data ?? {},
    ),

  skipOccurrence: (occId: number) =>
    http.post<OaRecurringSkipResponse>(`/recurring-bills/occurrences/${occId}/skip`),
}
