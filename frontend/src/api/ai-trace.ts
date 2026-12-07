/**
 * @file AI 追踪与可观测性 API 接口模块
 * @description 提供 AI 对话请求追踪、Token 消耗统计、延迟分析及 Trace 详情查询相关接口
 */

import http from '@/utils/http'
import type { OaAiTrace, OaAiTraceDetail, OaAiTraceStats } from '@/types/openapi.generated'

/**
 * AI 追踪记录摘要信息
 */
export type AiTrace = OaAiTrace

/**
 * AI 追踪记录详情 (包含完整消息上下文与元数据)
 */
export type AiTraceDetail = OaAiTraceDetail

/**
 * AI 追踪全局与聚合统计数据
 */
export type AiTraceStats = OaAiTraceStats

/**
 * 分页查询 AI 追踪调用记录列表
 * @route GET /api/ai/traces
 * @param params 分页与筛选参数
 * @param params.page 当前页码 (从 1 开始)
 * @param params.page_size 每页数量 (默认 20)
 * @param params.provider 按提供商筛选 (可选)
 * @param params.model 按模型名称筛选 (可选)
 * @returns 分页追踪记录列表响应
 */
export async function listTraces(params?: {
  page?: number
  page_size?: number
  provider?: string
  model?: string
}): Promise<{ list: AiTrace[]; total: number }> {
  return http.get<{ list: AiTrace[]; total: number }>('/ai/traces', { params })
}

/**
 * 获取指定 ID 的 AI 追踪记录详情 (包含完整 Prompt、上下文与输出)
 * @route GET /api/ai/traces/:id
 * @param id 追踪记录 ID
 * @returns 追踪详情对象
 */
export async function getTrace(id: number): Promise<AiTraceDetail> {
  return http.get<AiTraceDetail>(`/ai/traces/${id}`)
}

/**
 * 获取 AI 调用的全局统计指标 (总调用次数、Token 消耗、平均耗时与成本)
 * @route GET /api/ai/traces/stats
 * @returns AI 追踪聚合统计指标对象
 */
export async function getTraceStats(): Promise<AiTraceStats> {
  return http.get<AiTraceStats>('/ai/traces/stats')
}
