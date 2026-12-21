/**
 * @file 账户管理 API 接口模块
 * @description 提供资金账户 (accounts) 的增删改查接口
 */
import http from '@/utils/http'
import type { AxiosRequestConfig } from 'axios'
import type { AccountPermission, AccountPermissionBatchItem, PageResult } from '@/types'
import type {
  OaAccount,
  OaAccountInput,
  OaAccountReconcileCommitRequest,
  OaAccountReconcileCommitResult,
  OaAccountReconcilePreviewRequest,
  OaAccountReconcilePreviewResult,
  OaAccountUpdate,
  OaIdResult,
  OaReconcileAssetItem,
} from '@/types/openapi.generated'

export type ReconcileAssetItem = OaReconcileAssetItem
export type AccountReconcilePreviewResult = OaAccountReconcilePreviewResult
export type AccountReconcileCommitResult = OaAccountReconcileCommitResult

/**
 * 账户 API 服务对象
 */
export const accountsApi = {
  /**
   * 分页查询当前账本下的账户（含 asset_count / total_value 聚合）
   * @route GET /api/accounts
   * @param params.include_archived 是否包含已归档账户 (默认不含)
   * @param params.page 页码 (默认 1)
   * @param params.page_size 每页条数 (默认 20，最大 500)
   */
  list: (
    params?: {
      include_archived?: number
      page?: number
      page_size?: number
      updated_since?: string
    },
    config?: AxiosRequestConfig,
  ) => http.get<PageResult<OaAccount>>('/accounts', { ...config, params }),

  /**
   * 获取指定账户详情
   * @route GET /api/accounts/:id
   * @param id 账户 ID
   */
  get: (id: number, config?: AxiosRequestConfig) =>
    config
      ? http.get<OaAccount>(`/accounts/${id}`, config)
      : http.get<OaAccount>(`/accounts/${id}`),

  /**
   * 创建新账户
   * @route POST /api/accounts
   * @param data 账户创建载荷
   * @returns 新建账户 ID
   */
  create: (data: OaAccountInput, config?: AxiosRequestConfig) =>
    http.post<OaIdResult>('/accounts', data, config),

  /**
   * 更新账户字段（省略的字段保持不变）；archived 归档/恢复
   * @route PUT /api/accounts/:id
   * @param id 账户 ID
   * @param data 更新载荷
   */
  update: (id: number, data: OaAccountUpdate, config?: AxiosRequestConfig) =>
    http.put<void>(`/accounts/${id}`, data, config),

  /**
   * 删除账户（仍挂有资产时返回 1004 冲突）
   * @route DELETE /api/accounts/:id
   * @param id 账户 ID
   */
  delete: (id: number, config?: AxiosRequestConfig) => http.delete<void>(`/accounts/${id}`, config),

  /**
   * 查询指定账户的所有成员细粒度权限配置 (仅账本所有者)
   * @route GET /api/ledgers/:ledgerId/accounts/:accountId/permissions
   */
  listPermissions: (ledgerId: number, accountId: number) =>
    http.get<AccountPermission[]>(`/ledgers/${ledgerId}/accounts/${accountId}/permissions`),

  /**
   * 批量配置指定账户的成员细粒度权限 (仅账本所有者)
   * @route PUT /api/ledgers/:ledgerId/accounts/:accountId/permissions
   */
  batchSetPermissions: (
    ledgerId: number,
    accountId: number,
    permissions: AccountPermissionBatchItem[],
    config?: AxiosRequestConfig,
  ) =>
    http.put<void>(
      `/ledgers/${ledgerId}/accounts/${accountId}/permissions`,
      { permissions },
      config,
    ),

  /**
   * 查询指定成员在账本中所有账户的细粒度权限配置 (仅账本所有者)
   * @route GET /api/ledgers/:ledgerId/members/:userId/account-permissions
   */
  listMemberPermissions: (ledgerId: number, userId: number) =>
    http.get<AccountPermission[]>(`/ledgers/${ledgerId}/members/${userId}/account-permissions`),

  /**
   * 批量配置指定成员在各账户上的细粒度权限 (仅账本所有者)
   * @route PUT /api/ledgers/:ledgerId/members/:userId/account-permissions
   */
  batchSetMemberPermissions: (
    ledgerId: number,
    userId: number,
    permissions: AccountPermissionBatchItem[],
    config?: AxiosRequestConfig,
  ) =>
    http.put<void>(
      `/ledgers/${ledgerId}/members/${userId}/account-permissions`,
      { permissions },
      config,
    ),

  /**
   * 删除账户成员细粒度权限覆盖，重置为继承账本角色权限 (仅账本所有者)
   * @route DELETE /api/ledgers/:ledgerId/accounts/:accountId/permissions/:userId
   */
  deletePermission: (
    ledgerId: number,
    accountId: number,
    userId: number,
    config?: AxiosRequestConfig,
  ) =>
    http.delete<void>(`/ledgers/${ledgerId}/accounts/${accountId}/permissions/${userId}`, config),

  /**
   * 预览指定账户的对账差异（空 items 时返回账户下所有资产的账面余额快照）
   * @route POST /api/accounts/:id/reconcile/preview
   */
  previewReconcile: (accountId: number, payload?: OaAccountReconcilePreviewRequest) =>
    http.post<OaAccountReconcilePreviewResult>(
      `/accounts/${accountId}/reconcile/preview`,
      payload ?? {},
    ),

  /**
   * 原子提交账户对账并生成 128 位定点校准交易
   * @route POST /api/accounts/:id/reconcile/commit
   */
  commitReconcile: (accountId: number, payload: OaAccountReconcileCommitRequest) =>
    http.post<OaAccountReconcileCommitResult>(`/accounts/${accountId}/reconcile/commit`, payload),
}
