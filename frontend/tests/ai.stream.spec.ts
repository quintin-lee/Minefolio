import { describe, it, expect, vi, beforeEach } from 'vitest'

vi.mock('@/utils/http', () => ({
  default: {
    get: vi.fn(),
    post: vi.fn(),
    put: vi.fn(),
    delete: vi.fn(),
  },
  getCookie: vi.fn(() => ''),
  buildApiUrl: vi.fn((p: string) => `/api${p}`),
  handleAuthError: vi.fn(),
}))

import { chatStream, runWorkflowStream } from '@/api/ai'
import { handleAuthError } from '@/utils/http'

describe('AI SSE auth envelope alignment', () => {
  beforeEach(() => {
    vi.clearAllMocks()
  })

  it('triggers handleAuthError when chatStream receives HTTP 200 JSON code=1001', async () => {
    global.fetch = vi.fn().mockResolvedValue({
      status: 200,
      ok: true,
      headers: new Headers({ 'content-type': 'application/json' }),
      json: async () => ({ code: 1001, message: 'token expired' }),
    }) as any

    const iter = chatStream({ content: 'hello' })[Symbol.asyncIterator]()
    await expect(iter.next()).rejects.toThrow(/token expired/)
    expect(handleAuthError).toHaveBeenCalledTimes(1)
  })

  it('triggers handleAuthError when runWorkflowStream receives HTTP 200 JSON code=1001', async () => {
    global.fetch = vi.fn().mockResolvedValue({
      status: 200,
      ok: true,
      headers: new Headers({ 'content-type': 'application/json' }),
      json: async () => ({ code: 1001, message: 'unauthorized' }),
    }) as any

    const iter = runWorkflowStream({ workflow_id: 'wf_monthly_review' })[Symbol.asyncIterator]()
    await expect(iter.next()).rejects.toThrow(/unauthorized/)
    expect(handleAuthError).toHaveBeenCalledTimes(1)
  })

  it('uses credentials=same-origin instead of include so mobile cross-origin CORS does not fail', async () => {
    const encoder = new TextEncoder()
    const stream = new ReadableStream<Uint8Array>({
      start(controller) {
        controller.enqueue(encoder.encode('event: done\ndata: {"finish_reason":"stop"}\n\n'))
        controller.close()
      },
    })
    const wfStream = new ReadableStream<Uint8Array>({
      start(controller) {
        controller.enqueue(encoder.encode('event: workflow_complete\ndata: {}\n\n'))
        controller.close()
      },
    })
    const fetchMock = vi.fn().mockImplementation(async (input: string) => {
      if (String(input).includes('/ai/workflows/run')) {
        return {
          status: 200,
          ok: true,
          headers: new Headers({ 'content-type': 'text/event-stream' }),
          body: wfStream,
        }
      }
      if (String(input).includes('/ai/chat')) {
        return {
          status: 200,
          ok: true,
          headers: new Headers({ 'content-type': 'text/event-stream' }),
          body: stream,
        }
      }
      return { ok: false, status: 404 }
    })
    global.fetch = fetchMock as any

    const chunks = []
    for await (const c of chatStream({ content: 'ping' })) chunks.push(c)
    expect(chunks.some((c) => c.type === 'done')).toBe(true)
    const chatCall = fetchMock.mock.calls.find(([u]) => String(u).includes('/ai/chat'))
    expect(chatCall?.[1]?.credentials).toBe('same-origin')

    for await (const c of runWorkflowStream({ workflow_id: 'wf_monthly_review' })) {
      void c
    }
    const wfCall = fetchMock.mock.calls.find(([u]) => String(u).includes('/ai/workflows/run'))
    expect(wfCall?.[1]?.credentials).toBe('same-origin')
  })

  it('distinguishes mid-stream TypeError disconnect from initial connection failure', async () => {
    const encoder = new TextEncoder()
    let pulls = 0
    const brokenBody = new ReadableStream<Uint8Array>({
      pull(controller) {
        pulls += 1
        if (pulls === 1) {
          controller.enqueue(encoder.encode('event: delta\ndata: {"content":"前半段"}\n\n'))
          return
        }
        controller.error(new TypeError('network error'))
      },
    })
    global.fetch = vi.fn().mockResolvedValue({
      status: 200,
      ok: true,
      headers: new Headers({ 'content-type': 'text/event-stream' }),
      body: brokenBody,
    }) as any

    const received: Array<{ type: string; content?: string }> = []
    await expect(async () => {
      for await (const chunk of chatStream({ content: 'long reply' })) {
        received.push(chunk)
      }
    }).rejects.toThrow(/流式输出中途连接中断/)
    expect(received).toEqual([expect.objectContaining({ type: 'delta', content: '前半段' })])
  })

  it('does not rewrite read error to disconnect message when request is already aborted', async () => {
    const ctrl = new AbortController()
    const abortedBody = new ReadableStream<Uint8Array>({
      pull(controller) {
        ctrl.abort()
        controller.error(new TypeError('network error'))
      },
    })
    global.fetch = vi.fn().mockResolvedValue({
      status: 200,
      ok: true,
      headers: new Headers({ 'content-type': 'text/event-stream' }),
      body: abortedBody,
    }) as any

    const iter = chatStream({ content: 'aborted' }, ctrl.signal)[Symbol.asyncIterator]()
    await expect(iter.next()).rejects.toThrow(TypeError)
  })

  it('throws clear error instead of returning disturbed body when HTTP 200 returns application/json code=0', async () => {
    global.fetch = vi.fn().mockResolvedValue({
      status: 200,
      ok: true,
      headers: new Headers({ 'content-type': 'application/json' }),
      json: async () => ({ code: 0, data: {} }),
    }) as any

    const iter = chatStream({ content: 'hello' })[Symbol.asyncIterator]()
    await expect(iter.next()).rejects.toThrow(/非流式 JSON/)
  })

  it('resets currentEvent after blank lines and flushes trailing buffer without trailing newline', async () => {
    const { chatStream } = await vi.importActual<typeof import('@/api/ai')>('@/api/ai')
    const encoder = new TextEncoder()
    const stream = new ReadableStream<Uint8Array>({
      start(controller) {
        controller.enqueue(
          encoder.encode(
            'event: thinking\ndata: {"content":"hmm"}\n\ndata: {"content":"answer"}\nevent: done\ndata: {"finish_reason":"stop"}',
          ),
        )
        controller.close()
      },
    })
    const prevFetch = global.fetch
    global.fetch = vi.fn().mockResolvedValue({
      status: 200,
      ok: true,
      headers: new Headers({ 'content-type': 'text/event-stream' }),
      body: stream,
    }) as any

    try {
      const chunks = []
      for await (const c of chatStream({ content: 'test' })) {
        chunks.push(c)
      }

      expect(chunks.map((c) => c.type)).toEqual(['thinking', 'delta', 'done'])
      expect(chunks[1]?.content).toBe('answer')
      expect(chunks[2]?.finish_reason).toBe('stop')
    } finally {
      global.fetch = prevFetch
    }
  })
})
