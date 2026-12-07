/**
 * @file 离线增量同步 API 接口模块
 * @description 提供移动端增量拉取所需的删除墓碑查询接口
 */
import http from '@/utils/http'
import type { AxiosRequestConfig } from 'axios'
import type { OaSyncTombstone, OaSyncTombstonesResponse } from '@/types/openapi.generated'

export type SyncTombstone = OaSyncTombstone
export type SyncTombstonesResponse = OaSyncTombstonesResponse

export const syncApi = {
  /**
   * 获取指定时间戳之后的删除墓碑列表
   * @route GET /api/sync/tombstones
   */
  listTombstones: (params?: { since?: string }, config?: AxiosRequestConfig) =>
    http.get<SyncTombstonesResponse>('/sync/tombstones', { ...config, params }),
}
