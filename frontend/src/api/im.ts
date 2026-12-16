/**
 * @file IM 聊天机器人 (QQ / 微信) 绑定管理与 iLink 实例 API 模块
 * @description 提供 IM 绑定列表查询、一次性绑定码签发、平台账号解绑，以及用户级 iLink 实例生命周期接口
 */

import QRCode from 'qrcode'
import http from '@/utils/http'
import type { ImBotInstance, PageResult } from '@/types'
import type { OaImBindTokenResult } from '@/types/openapi.generated'

export type ImCapability = 'readonly' | 'query+confirm'
export type ImPendingActionType = 'daily_expense' | 'transfer' | 'transaction' | string
export type ImPendingActionSource = 'chat' | 'receipt_ocr' | string
export type ImPendingActionStatus = 'pending' | 'confirmed' | 'cancelled' | 'expired' | string

export interface ImPendingActionSummary {
  action_type?: string
  amount?: string
  currency?: string
  date?: string
  note?: string
  type?: string
  category_name?: string
  asset_name?: string
  from_asset_name?: string
  to_asset_name?: string
  transaction_type?: string
  linked_asset_name?: string
  quantity?: string
  price?: string
  fee?: string
}

export type ImPendingActionArgs = Record<string, string | number | boolean | null | undefined>

export interface ImPendingActionItem {
  code: string
  action_type: ImPendingActionType
  source: ImPendingActionSource
  status: ImPendingActionStatus
  platform: string
  im_user_id: string
  ledger_id: number
  session_id: number
  expires_at: number
  created_at: number
  args: ImPendingActionArgs
  summary: ImPendingActionSummary
}

export type ImPendingActionOverrides = Record<string, string | number>

export interface ImPendingActionListResult {
  list: ImPendingActionItem[]
}

export interface ImPendingConfirmResult {
  reply: string
  record_id: number
}

export interface ImPendingCancelResult {
  code: string
  status: string
}

export interface ImBindingCapabilityResult {
  platform: string
  im_user_id: string
  scope: ImCapability
}

export interface ImBindingItem {
  platform: 'qq' | 'wechat' | string
  im_user_id: string
  scope: string
  enabled: number | boolean
  created_at: string
}

export type ImBindTokenResult = OaImBindTokenResult

export async function renderQrContentToImage(content: string): Promise<string> {
  const trimmed = content.trim()
  if (!trimmed) {
    return ''
  }
  if (/^data:image\//i.test(trimmed)) {
    return trimmed
  }
  // WeChat iLink's qrcode_img_content is an HTML LiteApp URL payload (e.g. https://liteapp.weixin.qq.com/q/...),
  // not a direct image URL, so all non-data-URI values must be QR-encoded into a PNG data URL.
  return QRCode.toDataURL(trimmed, { width: 260, margin: 1 })
}

export const imApi = {
  /**
   * 分页获取当前用户的 IM 账号绑定列表
   */
  getBindings: (params?: { page?: number; page_size?: number }) =>
    http.get<PageResult<ImBindingItem>>('/im/bindings', { params }),

  /**
   * 生成 300 秒有效期的受限 IM 绑定码
   */
  generateBindToken: () => http.post<ImBindTokenResult>('/im/bindings/token'),

  /**
   * 解绑指定的 IM 账号
   */
  unbind: (platform: string, im_user_id: string): Promise<void> =>
    http.delete<void>('/im/bindings', {
      data: { platform, im_user_id },
    }),

  /**
   * 切换 IM 账号绑定能力档：readonly（仅查账）/ query+confirm（对话记账 + 短码确认）
   */
  setBindingCapability: (platform: string, im_user_id: string, scope: ImCapability) =>
    http.put<ImBindingCapabilityResult>('/im/bindings/capability', {
      platform,
      im_user_id,
      scope,
    }),

  /**
   * 查询待确认的 IM 记账草案列表
   */
  listPendingActions: (params?: { status?: string; platform?: string }) =>
    http.get<ImPendingActionListResult>('/im/pending-actions', { params }),

  /**
   * 在 App / Web 端确认（支持可选字段微调）IM 待确认记账草案
   */
  confirmPendingAction: (code: string, overrides?: ImPendingActionOverrides) =>
    http.post<ImPendingConfirmResult>(
      `/im/pending-actions/${encodeURIComponent(code)}/confirm`,
      overrides && Object.keys(overrides).length > 0 ? { overrides } : {},
    ),

  /**
   * 取消 IM 待确认记账草案
   */
  cancelPendingAction: (code: string) =>
    http.post<ImPendingCancelResult>(`/im/pending-actions/${encodeURIComponent(code)}/cancel`, {}),

  /**
   * 分页列出当前用户的 iLink 微信机器人实例
   */
  listInstances: (params?: { page?: number; page_size?: number }) =>
    http.get<PageResult<ImBotInstance>>('/im/instances', { params }),

  /**
   * 获取单个 iLink 微信机器人实例详情
   */
  getInstance: (id: number) => http.get<ImBotInstance>(`/im/instances/${id}`),

  /**
   * 创建当前用户的 iLink 微信机器人实例
   */
  createInstance: (
    payload: { platform?: string; adapter?: string } = { platform: 'wechat', adapter: 'ilink' },
  ) => http.post<ImBotInstance>('/im/instances', payload),

  /**
   * 请求重新扫码登录
   */
  reloginInstance: (id: number) => http.post<null>(`/im/instances/${id}/relogin`),

  /**
   * 提交手机登录验证码（4-8 位数字）
   */
  verifyInstanceCode: (id: number, code: string) =>
    http.post<null>(`/im/instances/${id}/verify-code`, { code }),

  /**
   * 启用实例
   */
  enableInstance: (id: number) => http.post<null>(`/im/instances/${id}/enable`),

  /**
   * 停用实例
   */
  disableInstance: (id: number) => http.post<null>(`/im/instances/${id}/disable`),

  /**
   * 设置实例能力档：readonly（仅查账）/ query+confirm（微信对话记账 + 短码确认）
   */
  setInstanceCapability: (id: number, capability: 'readonly' | 'query+confirm') =>
    http.post<null>(`/im/instances/${id}/capability`, { capability }),

  /**
   * 删除实例并解绑
   */
  deleteInstance: (id: number) => http.delete<null>(`/im/instances/${id}`),
}

export default imApi
