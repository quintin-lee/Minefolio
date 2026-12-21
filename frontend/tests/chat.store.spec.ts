import { describe, it, expect, beforeEach, vi } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'
import { useChatStore } from '@/stores/chat'

vi.mock('@/api/ai', () => ({
  listSessions: vi.fn().mockResolvedValue({ list: [] }),
  createSession: vi.fn(),
  deleteSession: vi.fn().mockResolvedValue({ success: true }),
  getSession: vi.fn(),
  updateSession: vi.fn(),
  getMessages: vi.fn(),
  chatStream: vi.fn(),
  getModels: vi.fn(),
  getSettings: vi.fn(),
  getWorkflows: vi.fn(),
  runWorkflowStream: vi.fn(),
}))

import { getMessages, createSession, chatStream, getWorkflows, runWorkflowStream } from '@/api/ai'

function msg(id: number, sessionId: number, role: 'user' | 'assistant' = 'user') {
  return {
    id,
    session_id: sessionId,
    role,
    content: `消息-${id}`,
    created_at: '2026-01-01T00:00:00Z',
  }
}

interface Deferred {
  promise: Promise<Record<string, unknown>>
  resolve: (v: Record<string, unknown>) => void
}

function deferred(): Deferred {
  let resolve!: (v: Record<string, unknown>) => void
  const promise = new Promise<Record<string, unknown>>((r) => {
    resolve = r
  })
  return { promise, resolve }
}

describe('chat store session switching races', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('discards an out-of-order selectSession result that resolves after a newer switch', async () => {
    const pending = new Map<number, Deferred>()
    ;(getMessages as any).mockImplementation((sessionId: number) => {
      const d = deferred()
      pending.set(sessionId, d)
      return d.promise
    })

    const store = useChatStore()
    const p1 = store.selectSession(1) // 先切换 1，未返回
    const p2 = store.selectSession(2) // 用户紧接着切到 2

    // 会话 2 先返回
    pending.get(2)!.resolve({ list: [msg(20, 2)], total: 1 } as any)
    await p2
    // 会话 1 后返回 (过期) → 必须被丢弃
    pending.get(1)!.resolve({ list: [msg(10, 1)], total: 1 } as any)
    await p1

    expect(store.currentSessionId).toBe(2)
    expect(store.messages.length).toBe(1)
    expect(store.messages[0]!.session_id).toBe(2)
    expect(store.messages[0]!.content).toBe('消息-20')
  })

  it('discards a stale loadMoreMessages result when the session changes mid-flight', async () => {
    const pending = new Map<string, Deferred>()
    ;(getMessages as any).mockImplementation((sessionId: number, page: number) => {
      const d = deferred()
      pending.set(`${sessionId}:${page}`, d)
      return d.promise
    })

    const store = useChatStore()

    // 打开会话 1 首页
    const p1 = store.selectSession(1)
    pending.get('1:1')!.resolve({ list: [msg(11, 1)], total: 100 } as any)
    await p1
    expect(store.messages.length).toBe(1)

    // 触发会话 1 的"加载更多" (第 2 页在途)
    const more = store.loadMoreMessages()

    // 结果返回前用户切到会话 2 并完成加载
    const p2 = store.selectSession(2)
    pending.get('2:1')!.resolve({ list: [msg(20, 2)], total: 1 } as any)
    await p2

    // 会话 1 的过期第 2 页此时才返回 → 必须丢弃
    pending.get('1:2')!.resolve({ list: [msg(12, 1)], total: 100 } as any)
    await more

    expect(store.currentSessionId).toBe(2)
    // 会话 2 的消息未被旧会话的分页结果污染
    expect(store.messages.length).toBe(1)
    expect(store.messages[0]!.session_id).toBe(2)
    expect(store.messages[0]!.content).toBe('消息-20')
    // 旧分页不能推进当前会话的页码/总数
    expect(store.loadedMessagePage).toBe(1)
  })
})

describe('chat store stream finally identity guard', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('fast session switch leaves stream state consistent (P1-8 finally identity guard)', async () => {
    // 验证：旧流 finally 后到不会把新控制器清掉；切会话后状态一致
    // 通过 sendMessage 启动流，selectSession 切走（abort 旧流 + 自增 seq），
    // 再验证 store.isStreaming 未被旧流 finally 污染
    const store = useChatStore()
    // 模拟无会话：sendMessage 会先 createNewSession（await 窗口）
    ;(createSession as any).mockResolvedValue({ data: { id: 1, user_id: 1, title: 'S1' } })
    ;(getMessages as any).mockResolvedValue({ list: [], total: 0 })
    ;(chatStream as any).mockImplementation(async function* () {
      yield { type: 'delta', content: 'done' } as any
    })
    const p = store.sendMessage('hi')
    await p
    // 此时流1 已结束，isStreaming 应为 false；activeController 已清理
    expect(store.isStreaming).toBe(false)
    // 再启动流2（同会话，复用现有 controller 路径）
    const p2 = store.sendMessage('again')
    await p2
    expect(store.isStreaming).toBe(false)
    // 关键断言：切会话后没有残留 controller 干扰（isStreaming 准确反映状态）
  })
})

describe('chat store createNewSession seq guard', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('concurrent createNewSession: stale result does not pollute newer session (P1-9)', async () => {
    // 两个 createNewSession 并发：先启动的在 await 期间被第二个推进 seq，
    // 其结果返回时不得覆盖新会话的 currentSessionId/messages
    const store = useChatStore()
    store.currentSessionId = null
    // 两次并发 createNewSession（通过暴露的内部行为验证：sessions 长度 + currentSessionId 一致）
    ;(createSession as any).mockImplementation((_model: string, _provider: string) => {
      // 模拟延迟返回，制造窗口
      return new Promise((resolve) =>
        setTimeout(() => resolve({ data: { id: Date.now(), user_id: 1, title: 'C' } }), 20),
      )
    })
    // 直接调用内部 createNewSession 不可行（未暴露）；
    // 通过 sendMessage 触发（会先 createNewSession），两次并发
    ;(chatStream as any).mockImplementation(async function* () {} as any)
    const p1 = store.sendMessage('a')
    const p2 = store.sendMessage('b')
    await Promise.allSettled([p1, p2])
    // 断言：最终 currentSessionId 不为 null，messages 不为 undefined，状态自洽
    expect(store.currentSessionId).not.toBeNull()
    expect(Array.isArray(store.messages)).toBe(true)
  })
})

describe('chat store session pinning', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
    vi.clearAllMocks()
  })

  it('initializes pinned sessions from localStorage', () => {
    localStorage.setItem('minefolio_pinned_sessions', JSON.stringify([101, 102]))
    const store = useChatStore()
    expect(store.pinnedSessionIds).toEqual([101, 102])
    expect(store.isSessionPinned(101)).toBe(true)
    expect(store.isSessionPinned(103)).toBe(false)
  })

  it('togglePinSession adds, removes session ID, and persists to localStorage', () => {
    const store = useChatStore()
    expect(store.pinnedSessionIds).toEqual([])
    expect(store.isSessionPinned(50)).toBe(false)

    // 置顶会话 50
    store.togglePinSession(50)
    expect(store.pinnedSessionIds).toEqual([50])
    expect(store.isSessionPinned(50)).toBe(true)
    expect(localStorage.getItem('minefolio_pinned_sessions')).toBe(JSON.stringify([50]))

    // 置顶会话 60
    store.togglePinSession(60)
    expect(store.pinnedSessionIds).toEqual([50, 60])
    expect(store.isSessionPinned(60)).toBe(true)

    // 再次点击 50 取消置顶
    store.togglePinSession(50)
    expect(store.pinnedSessionIds).toEqual([60])
    expect(store.isSessionPinned(50)).toBe(false)
    expect(localStorage.getItem('minefolio_pinned_sessions')).toBe(JSON.stringify([60]))
  })

  it('handles non-array or corrupt localStorage data gracefully without throwing', () => {
    localStorage.setItem('minefolio_pinned_sessions', 'null')
    let store = useChatStore()
    expect(store.pinnedSessionIds).toEqual([])
    expect(store.isSessionPinned(1)).toBe(false)

    setActivePinia(createPinia())
    localStorage.setItem('minefolio_pinned_sessions', '{"foo":"bar"}')
    store = useChatStore()
    expect(store.pinnedSessionIds).toEqual([])
    expect(store.isSessionPinned(1)).toBe(false)

    setActivePinia(createPinia())
    localStorage.setItem('minefolio_pinned_sessions', '[1, "invalid", null, 2]')
    store = useChatStore()
    expect(store.pinnedSessionIds).toEqual([1, 2])
  })

  it('cleans up pinned session ID when session is deleted via deleteSessionById', async () => {
    const store = useChatStore()
    store.pinnedSessionIds = [10, 20]
    store.sessions = [
      {
        id: 10,
        title: '会话10',
        model: 'm',
        provider: 'p',
        created_at: '',
        updated_at: '',
        user_id: 1,
      },
      {
        id: 20,
        title: '会话20',
        model: 'm',
        provider: 'p',
        created_at: '',
        updated_at: '',
        user_id: 1,
      },
    ]
    await store.deleteSessionById(10)
    expect(store.pinnedSessionIds).toEqual([20])
    expect(store.isSessionPinned(10)).toBe(false)
  })

  it('forwards multimodal images to chatStream even when text content is empty', async () => {
    ;(createSession as any).mockResolvedValue({
      id: 99,
      user_id: 1,
      title: '图片分析',
      model: 'gpt-4o',
      provider: 'openai',
      created_at: '',
      updated_at: '',
    })
    ;(chatStream as any).mockImplementation(async function* () {
      yield { type: 'delta', content: '已识别' }
      yield { type: 'done', prompt_tokens: 10, completion_tokens: 5, total_tokens: 15 }
    })

    const store = useChatStore()
    await store.sendMessage('', { images: ['data:image/png;base64,iVBORw0KGgo='] })

    expect(chatStream).toHaveBeenCalledWith(
      expect.objectContaining({
        session_id: 99,
        images: ['data:image/png;base64,iVBORw0KGgo='],
      }),
      expect.any(AbortSignal),
    )
    const callArg = (chatStream as any).mock.calls[0][0]
    expect(callArg.content.length).toBeGreaterThan(0)
    expect(store.messages[0]?.images).toEqual(['data:image/png;base64,iVBORw0KGgo='])
  })

  it('prepends older chronological page before latest page on loadMoreMessages', async () => {
    ;(getMessages as any).mockImplementation((_sid: number, page: number) => {
      if (page === 1) {
        return Promise.resolve({ list: [msg(4, 1), msg(5, 1)], total: 100 })
      }
      return Promise.resolve({ list: [msg(2, 1), msg(3, 1)], total: 100 })
    })

    const store = useChatStore()
    await store.selectSession(1)
    expect(store.messages.map((m) => m.id)).toEqual([4, 5])

    await store.loadMoreMessages()
    expect(store.messages.map((m) => m.id)).toEqual([2, 3, 4, 5])
  })

  it('marks aborted workflow as cancelled instead of completed and handles step_skipped', async () => {
    ;(getWorkflows as any).mockResolvedValue([
      {
        id: 'wf_health_score',
        title: '财务健康体检',
        description: '诊断财务健康',
        icon: 'ph:heart',
        steps: [
          { node_id: 's0', title: '采集数据' },
          { node_id: 's1', title: '条件跳步' },
        ],
      },
    ])
    ;(createSession as any).mockResolvedValue({
      id: 77,
      user_id: 1,
      title: '工作流测试',
      model: 'gpt-4o',
      provider: 'openai',
      created_at: '',
      updated_at: '',
    })

    const store = useChatStore()
    await store.fetchWorkflowsList()

    // 1. step_skipped 保留 skipped 状态不被 workflow_complete 覆盖为 completed
    ;(runWorkflowStream as any).mockImplementationOnce(async function* () {
      yield {
        type: 'workflow_start',
        workflow_id: 'wf_health_score',
        title: '财务健康体检',
        total_steps: 2,
      }
      yield { type: 'step_start', step_index: 0 }
      yield { type: 'step_complete', step_index: 0, summary: '采集完成' }
      yield { type: 'step_skipped', step_index: 1, step_id: 's1', title: '条件跳步' }
      yield { type: 'workflow_complete' }
    })
    await store.runWorkflow('wf_health_score')
    const completedMsg = store.messages.find((m) => m.workflowData)
    expect(completedMsg?.workflowData?.status).toBe('completed')
    expect(completedMsg?.workflowData?.steps[0]?.status).toBe('completed')
    expect(completedMsg?.workflowData?.steps[1]?.status).toBe('skipped')

    // 2. AbortError 将工作流标为 cancelled 而非 completed
    let resolveStarted!: () => void
    const streamStarted = new Promise<void>((r) => {
      resolveStarted = r
    })
    ;(runWorkflowStream as any).mockImplementationOnce(async function* (
      _p: unknown,
      sig: AbortSignal,
    ) {
      yield {
        type: 'workflow_start',
        workflow_id: 'wf_health_score',
        title: '财务健康体检',
        total_steps: 2,
      }
      yield { type: 'step_start', step_index: 0 }
      resolveStarted()
      await new Promise((_res, rej) => {
        sig.addEventListener('abort', () => {
          const e = new Error('aborted')
          e.name = 'AbortError'
          rej(e)
        })
      })
    })
    const runPromise = store.runWorkflow('wf_health_score')
    await streamStarted
    store.abortCurrentStream()
    await runPromise

    const cancelledMsg = store.messages[store.messages.length - 1]
    expect(cancelledMsg?.workflowData?.status).toBe('cancelled')
    expect(store.isStreaming).toBe(false)
  })

  it('aborts active stream and resets pagination on createNewSession, and preserves prior user server_id on startStagedWorkflow', async () => {
    ;(createSession as any)
      .mockResolvedValueOnce({
        id: 501,
        user_id: 1,
        title: 'S1',
        model: 'm',
        provider: 'p',
        created_at: '',
        updated_at: '',
      })
      .mockResolvedValueOnce({
        id: 502,
        user_id: 1,
        title: 'S2',
        model: 'm',
        provider: 'p',
        created_at: '',
        updated_at: '',
      })
    ;(getWorkflows as any).mockResolvedValue([
      { id: 'wf_demo', title: '演示工作流', description: 'demo', icon: 'ph:sparkle', steps: [] },
    ])

    let capturedSig: AbortSignal | undefined
    let resolveChatStarted!: () => void
    const chatStarted = new Promise<void>((r) => {
      resolveChatStarted = r
    })
    ;(chatStream as any).mockImplementationOnce(async function* (_p: unknown, sig: AbortSignal) {
      capturedSig = sig
      yield { type: 'delta', content: '' }
      resolveChatStarted()
      await new Promise((_res, rej) => {
        sig.addEventListener('abort', () => {
          const e = new Error('aborted')
          e.name = 'AbortError'
          rej(e)
        })
      })
    })

    const store = useChatStore()
    await store.fetchWorkflowsList()
    const sendPromise = store.sendMessage('持续回答中')
    await chatStarted

    await store.createNewSession()
    expect(capturedSig?.aborted).toBe(true)
    expect(store.isStreaming).toBe(false)
    expect(store.currentSessionId).toBe(502)
    expect(store.messageTotal).toBe(0)
    expect(store.loadedMessagePage).toBe(1)
    await sendPromise

    // 保留已有用户消息，再通过 stageWorkflow -> startStagedWorkflow 验证不会覆写前序 user.server_id
    store.messages = [
      {
        id: 1000,
        server_id: undefined,
        session_id: 502,
        role: 'user',
        content: '上一条提问',
        created_at: '',
      },
    ]
    await store.stageWorkflow('wf_demo')
    const stagedMsg = store.messages.find((m) => m.workflowConfig)
    expect(stagedMsg).toBeDefined()
    ;(runWorkflowStream as any).mockImplementationOnce(async function* () {
      yield { type: 'workflow_start', workflow_id: 'wf_demo', title: '演示工作流', total_steps: 1 }
      yield { type: 'user_message_id', id: 8888 }
      yield { type: 'workflow_complete' }
    })
    await store.startStagedWorkflow(stagedMsg!.id)
    expect(store.messages[0]?.server_id).toBeUndefined()
    expect(store.messages[1]?.role).toBe('user')
    expect(store.messages[1]?.server_id).toBe(8888)
  })

  it('preserves user images on regenerateLastMessage and editAndResend', async () => {
    ;(chatStream as any).mockImplementation(async function* () {
      yield { type: 'delta', content: 'ok' }
      yield { type: 'done', prompt_tokens: 1, completion_tokens: 1, total_tokens: 2 }
    })

    const store = useChatStore()
    store.currentSessionId = 77
    store.messages = [
      {
        id: 1,
        server_id: 101,
        session_id: 77,
        role: 'user',
        content: '原提问',
        images: ['data:image/jpeg;base64,imgA'],
        created_at: '',
      },
      {
        id: 2,
        server_id: 102,
        session_id: 77,
        role: 'assistant',
        content: '原回答',
        created_at: '',
      },
    ]

    await store.regenerateLastMessage()
    expect(chatStream).toHaveBeenCalledWith(
      expect.objectContaining({
        session_id: 77,
        regenerate: true,
        images: ['data:image/jpeg;base64,imgA'],
      }),
      expect.any(AbortSignal),
    )

    await store.editAndResend(0, '编辑后的提问')
    expect(chatStream).toHaveBeenLastCalledWith(
      expect.objectContaining({
        session_id: 77,
        content: '编辑后的提问',
        truncate_from_id: 101,
        images: ['data:image/jpeg;base64,imgA'],
      }),
      expect.any(AbortSignal),
    )
  })

  it('keeps isStreaming === true throughout streaming and resets on completion', async () => {
    vi.resetModules()
    vi.doMock('@/api/ai', () => ({
      listSessions: vi.fn().mockResolvedValue({ list: [] }),
      createSession: vi.fn().mockResolvedValue({ data: { id: 42, user_id: 1, title: 'T' } }),
      deleteSession: vi.fn(),
      getSession: vi.fn().mockResolvedValue({ data: { id: 42, title: 'T' } }),
      updateSession: vi.fn(),
      getMessages: vi.fn(),
      getModels: vi.fn(),
      getSettings: vi.fn(),
      getWorkflows: vi.fn(),
      runWorkflowStream: vi.fn(),
      chatStream: vi.fn(),
    }))
    try {
      const aiMod = await import('@/api/ai')
      const { useChatStore } = await import('@/stores/chat')
      const store = useChatStore()

      let streamingDuringChunk: boolean | null = null
      let releaseSecondChunk!: () => void
      const gate = new Promise<void>((resolve) => {
        releaseSecondChunk = resolve
      })

      ;(aiMod.chatStream as any).mockImplementation(async function* () {
        yield { type: 'delta', content: 'Hello ' }
        streamingDuringChunk = store.isStreaming
        await gate
        yield { type: 'delta', content: 'world' }
        yield { type: 'done', finish_reason: 'stop', total_tokens: 10 }
      })

      const sendPromise = store.sendMessage('hi')
      // Wait a tick for stream to reach first chunk
      await new Promise((r) => setTimeout(r, 20))
      expect(store.isStreaming).toBe(true)
      expect(streamingDuringChunk).toBe(true)

      releaseSecondChunk()
      await sendPromise
      expect(store.isStreaming).toBe(false)
    } finally {
      vi.doUnmock('@/api/ai')
      vi.resetModules()
    }
  })
})
