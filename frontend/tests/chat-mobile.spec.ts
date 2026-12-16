import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { flushPromises, mount } from '@vue/test-utils'
import { reactive, ref } from 'vue'
import type { AiMessage } from '@/api/ai'

const chatMocks = vi.hoisted(() => ({
  drafts: new Map<string, string>(),
  clearDraftCalls: [] as string[],
  isOnline: true,
}))

vi.mock('@/utils/chat-draft', () => ({
  loadDraft: (scope: string) => chatMocks.drafts.get(scope) ?? '',
  saveDraft: (scope: string, val: string) => {
    chatMocks.drafts.set(scope, val)
  },
  clearDraft: (scope: string) => {
    chatMocks.clearDraftCalls.push(scope)
    chatMocks.drafts.delete(scope)
  },
}))

vi.mock('@/composables/useOnlineStatus', () => ({
  useOnlineStatus: () => ({ isOnline: ref(chatMocks.isOnline) }),
}))

vi.mock('@/api/receipts', () => ({
  receiptsApi: { scan: vi.fn() },
}))

const storeState = reactive({
  sessions: [
    { id: 1, title: 'S1' },
    { id: 2, title: 'S2' },
  ],
  currentSessionId: 1 as number | null,
  messages: [] as AiMessage[],
  messageTotal: 2,
  isStreaming: false,
  loadingMoreMessages: false,
  enableTypewriterBuffer: false,
  enableThinking: false,
  workflows: null,
  fetchSessions: vi.fn().mockResolvedValue(undefined),
  fetchModels: vi.fn().mockResolvedValue(undefined),
  fetchSettings: vi.fn().mockResolvedValue(undefined),
  fetchWorkflowsList: vi.fn().mockResolvedValue(undefined),
  selectSession: vi.fn(async (id: number) => {
    storeState.currentSessionId = id
    storeState.messages = []
  }),
  createNewSession: vi.fn(async () => {
    storeState.currentSessionId = 3
    storeState.messages = []
  }),
  sendMessage: vi.fn(async () => {
    storeState.isStreaming = true
    storeState.messages.push({
      id: 99,
      session_id: storeState.currentSessionId ?? 1,
      role: 'assistant',
      content: 'ok',
      created_at: '2026-01-01',
    })
  }),
  loadMoreMessages: vi.fn(),
  abortCurrentStream: vi.fn(),
  regenerateLastMessage: vi.fn(),
  renameSession: vi.fn(),
  deleteSessionById: vi.fn(),
  toggleThinking: vi.fn(),
})

vi.mock('@/stores/chat', () => ({
  useChatStore: () => storeState,
}))

import ChatMobileMessageList from '@/components/mobile/ChatMobileMessageList.vue'
import ChatMobile from '@/views-mobile/ChatMobile.vue'

function makeMsg(id: number, role: 'user' | 'assistant' = 'user'): AiMessage {
  return {
    id,
    session_id: 1,
    role,
    content: `msg-${id}`,
    created_at: '2026-01-01',
  }
}

describe('ChatMobileMessageList.vue & ChatMobile.vue regressions', () => {
  const OriginalIO = globalThis.IntersectionObserver

  beforeEach(() => {
    vi.clearAllMocks()
    chatMocks.drafts.clear()
    chatMocks.clearDraftCalls = []
    chatMocks.isOnline = true
    storeState.currentSessionId = 1
    storeState.messages = []
    storeState.messageTotal = 2
    storeState.isStreaming = false
  })

  afterEach(() => {
    globalThis.IntersectionObserver = OriginalIO
  })

  it('mounts IntersectionObserver once and skips load-more when hasMoreMessages is false', async () => {
    let ctorCalls = 0
    let observerCb: IntersectionObserverCallback | null = null
    class MockIO {
      constructor(cb: IntersectionObserverCallback) {
        ctorCalls += 1
        observerCb = cb
      }
      observe = vi.fn()
      disconnect = vi.fn()
      unobserve = vi.fn()
      takeRecords = vi.fn(() => [])
      root = null
      rootMargin = ''
      thresholds = []
    }
    globalThis.IntersectionObserver = MockIO as unknown as typeof IntersectionObserver

    const wrapper = mount(ChatMobileMessageList, {
      props: {
        messages: [makeMsg(1), makeMsg(2)],
        isStreaming: false,
        loadingMoreMessages: false,
        hasMoreMessages: false,
        enableTypewriterBuffer: false,
        canRegenerate: true,
      },
      global: {
        stubs: { ChatMessageContent: true, PromptStarters: true, Icon: true },
      },
    })

    expect(ctorCalls).toBe(1)
    await wrapper.setProps({ messages: [makeMsg(1), makeMsg(2), makeMsg(3)] })
    expect(ctorCalls).toBe(1)

    observerCb?.(
      [{ isIntersecting: true } as IntersectionObserverEntry],
      {} as IntersectionObserver,
    )
    expect(wrapper.emitted('load-more')).toBeUndefined()

    await wrapper.setProps({ hasMoreMessages: true })
    observerCb?.(
      [{ isIntersecting: true } as IntersectionObserverEntry],
      {} as IntersectionObserver,
    )
    expect(wrapper.emitted('load-more')).toHaveLength(1)
  })

  it('does not wipe new session input draft when switching sessions mid-stream', async () => {
    chatMocks.drafts.set('session:1', '会话1提问')
    chatMocks.drafts.set('session:2', '会话2未发草稿')

    const wrapper = mount(ChatMobile, {
      global: {
        stubs: {
          'el-button': { template: '<button @click="$emit(\'click\')"><slot /></button>' },
          ChatMobileMessageList: true,
          ChatMobileSessionDrawer: {
            name: 'ChatMobileSessionDrawer',
            template: '<div />',
          },
          MobileMemoryDrawer: true,
          WorkflowBar: true,
          Icon: true,
        },
      },
    })
    await flushPromises()

    const textarea = wrapper.find('textarea.input-field')
    expect((textarea.element as HTMLTextAreaElement).value).toBe('会话1提问')

    // 触发发送：sendMessage 进入 isStreaming=true
    await textarea.trigger('keydown.enter.exact')
    await flushPromises()

    // 流式期间切换到会话 2（epoch 递增并载入会话 2 草稿）
    wrapper.findComponent({ name: 'ChatMobileSessionDrawer' }).vm.$emit('select', 2)
    await flushPromises()
    expect((textarea.element as HTMLTextAreaElement).value).toBe('会话2未发草稿')

    // 会话 1 的流结束：旧 send() 返回后不得清空会话 2 输入框或草稿
    storeState.isStreaming = false
    await new Promise((resolve) => setTimeout(resolve, 80))
    await flushPromises()

    expect((textarea.element as HTMLTextAreaElement).value).toBe('会话2未发草稿')
    expect(chatMocks.clearDraftCalls).not.toContain('session:2')
  })
})
