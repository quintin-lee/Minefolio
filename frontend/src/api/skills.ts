/**
 * @file Agent Skills 技能管理 API 客户端模块
 * @description 提供符合 Anthropic Agent Skills 规范的技能 CRUD、启闭切换、L2/L3 测试执行、SKILL.md 导入导出与默认技能重置。
 */

import http from '@/utils/http'
import { resolveMaybeAsync, type AsyncTaskSubmission } from './tasks'
import type {
  AiSkill,
  SkillCreatePayload,
  SkillUpdatePayload,
  SkillTestResult,
  PageResult,
} from '@/types'
import type { OaIdResult } from '@/types/openapi.generated'

/**
 * 分页获取技能列表 (支持按分类或启用状态过滤)
 * @route GET /api/ai/skills
 */
export async function listSkills(
  params?: {
    category?: string
    enabled_only?: number
    page?: number
    page_size?: number
  },
  options?: { signal?: AbortSignal },
): Promise<PageResult<AiSkill>> {
  const page = params?.page ?? 1
  const page_size = params?.page_size ?? 20
  const r = await http.get<PageResult<AiSkill> | AiSkill[]>(
    '/ai/skills',
    options?.signal ? { params, signal: options.signal } : { params },
  )
  if (Array.isArray(r)) {
    return { list: r, total: r.length, page, page_size }
  }
  return {
    list: Array.isArray(r?.list) ? r.list : [],
    total: typeof r?.total === 'number' ? r.total : Array.isArray(r?.list) ? r.list.length : 0,
    page: typeof r?.page === 'number' ? r.page : page,
    page_size: typeof r?.page_size === 'number' ? r.page_size : page_size,
  }
}

/**
 * 获取单个技能详情
 * @route GET /api/ai/skills/:id
 */
export async function getSkill(id: number): Promise<AiSkill | null> {
  const r = await http.get<AiSkill | null>(`/ai/skills/${id}`)
  return r || null
}

/**
 * 创建自定义技能
 * @route POST /api/ai/skills
 */
export async function createSkill(payload: SkillCreatePayload): Promise<OaIdResult> {
  const r = await http.post<Partial<OaIdResult>>('/ai/skills', payload)
  return { id: r?.id ?? 0 }
}

/**
 * 更新技能元数据或指令
 * @route PUT /api/ai/skills/:id
 */
export async function updateSkill(id: number, payload: SkillUpdatePayload): Promise<void> {
  await http.put<void>(`/ai/skills/${id}`, payload)
}

/**
 * 删除技能
 * @route DELETE /api/ai/skills/:id
 */
export async function deleteSkill(id: number): Promise<void> {
  await http.delete<void>(`/ai/skills/${id}`)
}

/**
 * 启用或禁用技能
 * @route POST /api/ai/skills/:id/toggle
 */
export async function toggleSkill(id: number, enabled: boolean): Promise<void> {
  await http.post<void>(`/ai/skills/${id}/toggle`, { enabled: enabled ? 1 : 0 })
}

/**
 * 技能测试执行 (L2 规则检查或 L3 脚本沙箱试跑)
 * @route POST /api/ai/skills/:id/test
 */
export async function testSkill(
  id: number,
  args?: string,
  options?: { signal?: AbortSignal },
): Promise<SkillTestResult> {
  const payload = await (options?.signal
    ? http.post<SkillTestResult | AsyncTaskSubmission>(
        `/ai/skills/${id}/test`,
        { arguments: args || '' },
        { signal: options.signal },
      )
    : http.post<SkillTestResult | AsyncTaskSubmission>(`/ai/skills/${id}/test`, {
        arguments: args || '',
      }))
  return resolveMaybeAsync<SkillTestResult>(payload, {
    timeoutMs: 90000,
    ...(options?.signal ? { signal: options.signal } : {}),
  })
}

/**
 * 从 Markdown (SKILL.md) 导入技能
 * @route POST /api/ai/skills/import
 */
export async function importSkillMarkdown(content: string): Promise<OaIdResult> {
  const r = await http.post<Partial<OaIdResult>>('/ai/skills/import', { content })
  return { id: r?.id ?? 0 }
}

/**
 * 导出技能为 Markdown 文本
 * @route GET /api/ai/skills/:id/export
 */
export async function exportSkillMarkdown(id: number): Promise<string> {
  const r = await http.get<{ content?: string }>(`/ai/skills/${id}/export`)
  return r?.content || ''
}

/**
 * 重置为默认内置预置技能
 * @route POST /api/ai/skills/reset-defaults
 */
export async function resetDefaultSkills(): Promise<void> {
  await http.post<void>('/ai/skills/reset-defaults')
}
