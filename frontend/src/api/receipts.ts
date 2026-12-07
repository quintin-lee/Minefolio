/**
 * @file 小票与发票 OCR 智能识别 API 接口模块
 * @description 提供消费小票、购物发票及账单截图的 AI 多模态视觉解析识别接口
 */

// frontend/src/api/receipts.ts
import http from '@/utils/http'
import { resolveMaybeAsync, type AsyncTaskSubmission } from './tasks'
import type { OaReceiptScanPayload, OaReceiptScanResult } from '@/types/openapi.generated'

/**
 * 小票/发票 OCR 解析识别结果
 */
export type ReceiptScanResult = OaReceiptScanResult

/**
 * 小票扫描识别请求载荷
 */
export type ReceiptScanPayload = OaReceiptScanPayload

/**
 * 小票识别 API 服务对象
 */
export const receiptsApi = {
  /**
   * 上传小票图片并调用 AI 视觉模型进行结构化字段识别
   * @route POST /api/receipts/scan
   * @param data 扫描请求载荷 (包含图片 Base64 与可选模型配置)
   * @returns 结构化解析识别结果
   */
  scan: async (data: ReceiptScanPayload, options?: { signal?: AbortSignal }) => {
    const res = options?.signal
      ? await http.post<ReceiptScanResult | AsyncTaskSubmission>('/receipts/scan', data, {
          signal: options.signal,
        })
      : await http.post<ReceiptScanResult | AsyncTaskSubmission>('/receipts/scan', data)
    return resolveMaybeAsync<ReceiptScanResult>(res, {
      timeoutMs: 90000,
      ...(options?.signal ? { signal: options.signal } : {}),
    })
  },
}
