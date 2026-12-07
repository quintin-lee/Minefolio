/**
 * @file MCP 服务器管理 API 接口模块
 * @description 提供用户配置的外部 MCP 服务器 CRUD、工具缓存读取、探活与强制刷新接口。
 *
 * 后端统一响应信封为 { code, message, data }，axios 拦截器自动解包为 data。
 * 本模块所有函数均直接返回解包后的 data。
 */

import http from '@/utils/http'
import { resolveMaybeAsync, type AsyncTaskSubmission } from './tasks'
import type {
  McpServer,
  McpServerTool,
  McpTestResult,
  McpServerInput,
  McpScriptItem,
  PageResult,
} from '@/types'
import type { OaIdResult } from '@/types/openapi.generated'

/**
 * 分页获取当前用户配置的 MCP 服务器列表 (含工具缓存计数)
 * @route GET /api/ai/mcp/servers
 */
export async function listMcpServers(
  params?: {
    page?: number
    page_size?: number
  },
  options?: { signal?: AbortSignal },
): Promise<PageResult<McpServer>> {
  const page = params?.page ?? 1
  const page_size = params?.page_size ?? 20
  const r = await http.get<PageResult<McpServer> | McpServer[]>(
    '/ai/mcp/servers',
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
 * 获取指定 MCP 服务器详情
 * @route GET /api/ai/mcp/servers/:id
 * @param id 服务器 ID
 * @returns MCP 服务器详情
 */
export async function getMcpServer(id: number): Promise<McpServer | null> {
  const r = await http.get<McpServer | null>(`/ai/mcp/servers/${id}`)
  return r || null
}

/**
 * 创建 MCP 服务器
 * @route POST /api/ai/mcp/servers
 * @param input 服务器配置 (name/transport/url|command/args/env/headers/secret_ref/enabled/timeout_ms)
 * @returns 新创建的服务器 ID
 */
export async function createMcpServer(input: McpServerInput): Promise<OaIdResult> {
  const r = await http.post<Partial<OaIdResult>>('/ai/mcp/servers', input)
  return { id: r?.id ?? 0 }
}

/**
 * 更新 MCP 服务器配置
 * @route PUT /api/ai/mcp/servers/:id
 * @param id 服务器 ID
 * @param input 更新内容 (部分字段可选)
 * @returns 更新操作结果
 */
export async function updateMcpServer(id: number, input: McpServerInput): Promise<void> {
  await http.put<void>(`/ai/mcp/servers/${id}`, input)
}

/**
 * 删除 MCP 服务器 (级联删除其工具缓存)
 * @route DELETE /api/ai/mcp/servers/:id
 * @param id 服务器 ID
 * @returns 删除操作结果
 */
export async function deleteMcpServer(id: number): Promise<void> {
  await http.delete<void>(`/ai/mcp/servers/${id}`)
}

/**
 * 读取指定 MCP 服务器的工具缓存 (不触发远端拉取)
 * @route GET /api/ai/mcp/servers/:id/tools
 * @param id 服务器 ID
 * @returns 工具缓存数组
 */
export async function getMcpServerTools(
  id: number,
  options?: { signal?: AbortSignal },
): Promise<McpServerTool[]> {
  const r = await (options?.signal
    ? http.get<McpServerTool[]>(`/ai/mcp/servers/${id}/tools`, { signal: options.signal })
    : http.get<McpServerTool[]>(`/ai/mcp/servers/${id}/tools`))
  return Array.isArray(r) ? r : []
}

/**
 * 探活指定 MCP 服务器 (initialize + tools/list, 并回写 discovered_at)
 * @route POST /api/ai/mcp/servers/:id/test
 * @param id 服务器 ID
 * @returns 探活结果 (status/tools 或错误信息)
 * @note M1 阶段后端返回 1002 占位，M2 实装
 */
export async function testMcpServer(
  id: number,
  options?: { signal?: AbortSignal },
): Promise<McpTestResult> {
  const payload = await (options?.signal
    ? http.post<McpTestResult | AsyncTaskSubmission>(`/ai/mcp/servers/${id}/test`, undefined, {
        signal: options.signal,
      })
    : http.post<McpTestResult | AsyncTaskSubmission>(`/ai/mcp/servers/${id}/test`))
  const res = await resolveMaybeAsync<McpTestResult>(payload, {
    timeoutMs: 90000,
    ...(options?.signal ? { signal: options.signal } : {}),
  })
  const toolCount = res?.tool_count ?? res?.tools?.length ?? 0
  const ok = res?.success ?? (res?.status === 'ok' || typeof res?.tool_count === 'number')
  return {
    ...res,
    success: Boolean(ok),
    status: res?.status ?? (ok ? 'ok' : 'error'),
    tool_count: toolCount,
  }
}

/**
 * 强制重拉指定 MCP 服务器的工具列表
 * @route POST /api/ai/mcp/servers/:id/refresh
 * @param id 服务器 ID
 * @returns 刷新后的工具数量
 * @note M1 阶段后端返回 1002 占位，M2 实装
 */
export async function refreshMcpServer(
  id: number,
  options?: { signal?: AbortSignal },
): Promise<{ tool_count: number }> {
  const payload = await (options?.signal
    ? http.post<{ tool_count?: number } | AsyncTaskSubmission>(
        `/ai/mcp/servers/${id}/refresh`,
        undefined,
        { signal: options.signal },
      )
    : http.post<{ tool_count?: number } | AsyncTaskSubmission>(`/ai/mcp/servers/${id}/refresh`))
  const res = await resolveMaybeAsync<{ tool_count?: number }>(payload, {
    timeoutMs: 90000,
    ...(options?.signal ? { signal: options.signal } : {}),
  })
  return { tool_count: res?.tool_count ?? 0 }
}

/**
 * 上传自定义 MCP 脚本 (stdio transport 辅助)
 * @route POST /api/ai/mcp/scripts
 * @param file 脚本文件 (.py, .js, .mjs, .sh)
 * @returns 脚本路径与建议执行命令
 */
export async function uploadMcpScript(file: File): Promise<McpScriptItem> {
  const formData = new FormData()
  formData.append('file', file)
  const r = await http.post<McpScriptItem>('/ai/mcp/scripts', formData, {
    headers: {
      'Content-Type': 'multipart/form-data',
    },
  })
  return r || { filename: file.name, path: '', command: '', size: file.size }
}

/**
 * 获取当前用户已上传的 MCP 脚本列表
 * @route GET /api/ai/mcp/scripts
 * @returns 脚本项列表
 */
export async function listMcpScripts(): Promise<McpScriptItem[]> {
  const r = await http.get<McpScriptItem[]>('/ai/mcp/scripts')
  return Array.isArray(r) ? r : []
}

/**
 * 删除已上传的 MCP 脚本
 * @route DELETE /api/ai/mcp/scripts/:filename
 * @param filename 脚本文件名
 */
export async function deleteMcpScript(filename: string): Promise<void> {
  await http.delete<void>(`/ai/mcp/scripts/${encodeURIComponent(filename)}`)
}
