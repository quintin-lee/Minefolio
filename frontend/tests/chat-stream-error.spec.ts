import { describe, it, expect, beforeEach, vi } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'
import { useChatStore } from '@/stores/chat'

vi.mock('@/api/ai', () => ({
  listSessions: vi.fn().mockResolvedValue({ list: [] }),
  createSession: vi.fn().mockResolvedValue({ data: { id: 1, title: '新会话' } }),
  deleteSession: vi.fn().mockResolvedValue(undefined),
  getSession: vi.fn().mockResolvedValue({ data: { id: 1, title: '测试会话' } }),
  updateSession: vi.fn(),
  getMessages: vi.fn(),
  chatStream: vi.fn(),
  getModels: vi.fn(),
  getSettings: vi.fn(),
  getWorkflows: vi.fn(),
  runWorkflowStream: vi.fn(),
}))

import { chatStream, getSession, runWorkflowStream } from '@/api/ai'

describe('chat store stream failure handling', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('preserves already streamed content and records the error separately', async () => {
    async function* failingStream() {
      yield { type: 'delta' as const, content: '已生成的部分正文' }
      yield { type: 'error' as const, message: '请求过于频繁或额度不足 (HTTP 429)' }
    }
    ;(chatStream as any).mockReturnValue(failingStream())

    const store = useChatStore()
    store.currentSessionId = 1
    await store.sendMessage('测试失败路径')

    const assistantMsg = store.messages.find((m) => m.role === 'assistant')
    // 失败不得覆盖已流式输出的正文，错误单独落在 error 字段供错误条渲染
    expect(assistantMsg?.content).toBe('已生成的部分正文')
    expect(assistantMsg?.error).toBe('请求过于频繁或额度不足 (HTTP 429)')
    expect(store.isStreaming).toBe(false)
  })

  it('aborts the in-flight stream when deleting the active session', async () => {
    let aborted = false
    async function* slowStream() {
      yield { type: 'delta' as const, content: '开头' }
      await new Promise<void>((resolve) => setTimeout(resolve, 50))
      yield { type: 'delta' as const, content: '结尾' }
    }
    ;(chatStream as any).mockImplementation((_body: unknown, signal?: AbortSignal) => {
      signal?.addEventListener('abort', () => {
        aborted = true
      })
      return slowStream()
    })

    const store = useChatStore()
    store.currentSessionId = 1
    const sending = store.sendMessage('会被删除中断的消息')
    await new Promise<void>((resolve) => setTimeout(resolve, 0))
    await store.deleteSessionById(1)
    await sending

    expect(aborted).toBe(true)
    expect(store.currentSessionId).toBeNull()
    expect(store.messages.length).toBe(0)
  })

  it('surfaces actionable error message when stream throws TypeError / Failed to fetch', async () => {
    async function* throwingStream() {
      const empty: Array<{ type: 'delta'; content: string }> = []
      for (const chunk of empty) yield chunk
      throw new TypeError('Failed to fetch')
    }
    ;(chatStream as any).mockReturnValue(throwingStream())

    const store = useChatStore()
    store.currentSessionId = 1
    await store.sendMessage('触发网络/CORS异常')

    const assistantMsg = store.messages.find((m) => m.role === 'assistant')
    expect(assistantMsg?.error).toContain('无法连接服务端')
    expect(store.isStreaming).toBe(false)
  })

  it('reports mid-stream interruption instead of connection failure when TypeError occurs after chunks', async () => {
    async function* droppedMidStream() {
      yield { type: 'delta' as const, content: '已生成的部分正文' }
      throw new TypeError('network error')
    }
    ;(chatStream as any).mockReturnValue(droppedMidStream())

    const store = useChatStore()
    store.currentSessionId = 1
    await store.sendMessage('长文本断流场景')

    const assistantMsg = store.messages.find((m) => m.role === 'assistant')
    expect(assistantMsg?.content).toBe('已生成的部分正文')
    expect(assistantMsg?.error).toContain('流式输出中途连接中断')
    expect(assistantMsg?.error).not.toContain('无法连接服务端')
    expect(store.isStreaming).toBe(false)
  })
})

describe('chat store streaming pacing', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('buffers deltas through the typewriter instead of appending bursts', async () => {
    async function* burstStream() {
      yield { type: 'delta' as const, content: '这一段'.repeat(20) } // 60 字符突发
      yield { type: 'done' as const, finish_reason: 'stop' }
    }
    ;(chatStream as any).mockReturnValue(burstStream())

    // fake RAF：手动推进帧，观察每帧吐字量
    let frameCb: (() => void) | null = null
    const raf = (cb: () => void) => {
      frameCb = cb
      return 1
    }
    const caf = () => {
      frameCb = null
    }
    vi.stubGlobal('requestAnimationFrame', raf)
    vi.stubGlobal('cancelAnimationFrame', caf)

    const store = useChatStore()
    store.currentSessionId = 1
    const sending = store.sendMessage('测试平滑输出')

    // delta 已到达：writer 持有积压，正文尚未整块蹦出
    await Promise.resolve()
    await Promise.resolve()
    const assistantMsg = store.messages.find((m) => m.role === 'assistant')!
    const afterFirstFrames = assistantMsg.content.length
    expect(afterFirstFrames).toBeLessThan(60) // 不是整块直写

    // 推进若干帧：逐步吐字
    const observed: number[] = []
    for (let i = 0; i < 10; i++) {
      frameCb?.()
      await Promise.resolve()
      observed.push(assistantMsg.content.length)
    }
    // 每帧增量有上限（自适应步长，非整块）
    const maxStep = Math.max(...observed.map((v, i) => v - (observed[i - 1] ?? afterFirstFrames)))
    expect(maxStep).toBeLessThanOrEqual(20)

    // 推进到清空缓冲
    for (let i = 0; i < 200 && frameCb; i++) {
      frameCb?.()
      await Promise.resolve()
    }
    expect(assistantMsg.content.length).toBe(60)

    await sending
    vi.unstubAllGlobals()
  })

  it('handles thinking, tool_call, tool_result, delta and done in workflow stream', async () => {
    async function* workflowStream() {
      yield { type: 'workflow_start' as const, title: '月度复盘', total_steps: 1 }
      yield { type: 'thinking' as const, content: '先核对现金流' }
      yield { type: 'tool_call' as const, id: 'tc1', name: 'query_cashflow', args: '{"days":30}' }
      yield {
        type: 'tool_result' as const,
        id: 'tc1',
        name: 'query_cashflow',
        result: '{"net":100}',
      }
      yield { type: 'delta' as const, content: '工作流总结完成' }
      yield {
        type: 'done' as const,
        prompt_tokens: 12,
        completion_tokens: 8,
        total_tokens: 20,
        finish_reason: 'stop',
      }
    }
    ;(runWorkflowStream as any).mockReturnValue(workflowStream())

    const store = useChatStore()
    store.currentSessionId = 1
    await store.runWorkflow('wf_monthly_review')

    const assistantMsg = store.messages.find((m) => m.role === 'assistant')
    expect(assistantMsg?.thinking_content).toBe('先核对现金流')
    expect(assistantMsg?.tool_calls).toEqual([
      { id: 'tc1', name: 'query_cashflow', args: '{"days":30}', result: '{"net":100}' },
    ])
    expect(assistantMsg?.content).toBe('工作流总结完成')
    expect(assistantMsg?.usage?.total_tokens).toBe(20)
  })

  it('guards editAndResend truncate_from_id on server_id presence', async () => {
    async function* emptyDoneStream() {
      yield { type: 'done' as const, finish_reason: 'stop' }
    }
    ;(chatStream as any).mockImplementation(() => emptyDoneStream())

    const store = useChatStore()
    store.currentSessionId = 1
    store.messages = [
      {
        id: 1700000000000,
        session_id: 1,
        role: 'user',
        content: '原问题',
        created_at: new Date().toISOString(),
      },
    ]

    await store.editAndResend(0, '无 server_id 修改')
    expect((chatStream as any).mock.calls[0][0].truncate_from_id).toBeUndefined()

    store.messages[0]!.server_id = 42
    await store.editAndResend(0, '带 server_id 修改')
    expect((chatStream as any).mock.calls[1][0].truncate_from_id).toBe(42)
  })

  it('updates session title from both object and legacy array getSession responses', async () => {
    async function* okStream() {
      yield { type: 'delta' as const, content: '完成' }
      yield { type: 'done' as const, finish_reason: 'stop' }
    }

    const store = useChatStore()
    store.currentSessionId = 1
    store.sessions = [
      {
        id: 1,
        user_id: 1,
        title: '初始标题',
        model: 'gpt-4o',
        provider: 'openai',
        created_at: '2026-01-01',
        updated_at: '2026-01-01',
      },
    ]

    ;(chatStream as any).mockReturnValueOnce(okStream())
    ;(getSession as any).mockResolvedValueOnce({ data: { id: 1, title: '对象标题' } })
    await store.sendMessage('触发对象刷新')
    expect(store.sessions[0]?.title).toBe('对象标题')

    ;(chatStream as any).mockReturnValueOnce(okStream())
    ;(getSession as any).mockResolvedValueOnce({ data: [{ id: 1, title: '数组兼容标题' }] })
    await store.sendMessage('触发数组刷新')
    expect(store.sessions[0]?.title).toBe('数组兼容标题')
  })

  it('stops consuming late chunks once abortCurrentStream is called mid-stream', async () => {
    let releaseSecond!: () => void
    const gate = new Promise<void>((resolve) => {
      releaseSecond = resolve
    })
    async function* slowMockStream() {
      yield { type: 'delta' as const, content: '前段' }
      await gate
      yield { type: 'delta' as const, content: '违例后缀' }
    }
    ;(chatStream as any).mockReturnValueOnce(slowMockStream())

    const store = useChatStore()
    store.currentSessionId = 1
    const sending = store.sendMessage('中断测试')
    await new Promise((resolve) => setTimeout(resolve, 10))
    store.abortCurrentStream(false)
    releaseSecond()
    await sending

    const assistantMsg = store.messages.find((m) => m.role === 'assistant')
    expect(assistantMsg?.content).not.toContain('违例后缀')
  })
})
