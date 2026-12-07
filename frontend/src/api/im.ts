/**
 * @file IM 聊天机器人 (QQ / 微信) 绑定管理与 iLink 实例 API 模块
 * @description 提供 IM 绑定列表查询、一次性绑定码签发、平台账号解绑，以及用户级 iLink 实例生命周期接口
 */

import QRCode from 'qrcode'
import http from '@/utils/http'
import type { ImBotInstance, PageResult } from '@/types'
import type { OaImBindTokenResult } from '@/types/openapi.generated'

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
