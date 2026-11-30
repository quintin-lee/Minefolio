import { describe, it, expect, beforeEach, vi } from 'vitest'
import { mount } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import Chat from '@/views/Chat.vue'
import AnalysisPanel from '@/components/AnalysisPanel.vue'
import { useChatStore } from '@/stores/chat'

vi.mock('vue-router', () => ({
  useRouter: () => ({
    push: vi.fn(),
  }),
}))

describe('Chat.vue with AnalysisPanel integration', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
  })

  it('mounts without crashing and contains analysis panel element', () => {
    const wrapper = mount(Chat, {
      global: {
        stubs: {
          ChatMessageContent: true,
          PromptStarters: true,
          WorkflowBar: true,
          WorkflowSlashMenu: true,
          Icon: true,
          ElSelect: true,
          ElOption: true,
          ElButton: true,
        },
      },
    })
    const panel = wrapper.findComponent(AnalysisPanel)
    expect(panel.exists()).toBe(true)
    expect(panel.props('visible')).toBe(false)
  })

  it('resets panel when session is switched', async () => {
    const chatStore = useChatStore()
    const wrapper = mount(Chat, {
      global: {
        stubs: {
          ChatMessageContent: true,
          PromptStarters: true,
          WorkflowBar: true,
          WorkflowSlashMenu: true,
          Icon: true,
          ElSelect: true,
          ElOption: true,
          ElButton: true,
        },
      },
    })

    // 模拟会话切换
    chatStore.currentSessionId = 999
    await wrapper.vm.$nextTick()

    const panel = wrapper.findComponent(AnalysisPanel)
    expect(panel.props('visible')).toBe(false)
    expect(panel.props('items')).toEqual([])
  })

  it('does not render AnalysisPanel in mobile mode (<768px)', async () => {
    // 模拟移动端视口
    window.innerWidth = 500
    window.dispatchEvent(new Event('resize'))

    const wrapper = mount(Chat, {
      global: {
        stubs: {
          ChatMessageContent: true,
          PromptStarters: true,
          WorkflowBar: true,
          WorkflowSlashMenu: true,
          Icon: true,
          ElSelect: true,
          ElOption: true,
          ElButton: true,
        },
      },
    })

    expect(wrapper.findComponent(AnalysisPanel).exists()).toBe(false)
    // 恢复窗口尺寸
    window.innerWidth = 1440
    window.dispatchEvent(new Event('resize'))
  })
})
