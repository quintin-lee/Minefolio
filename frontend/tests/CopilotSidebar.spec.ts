import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount } from '@vue/test-utils'
import { nextTick } from 'vue'
import { createMemoryHistory, createRouter } from 'vue-router'
import ElementPlus from 'element-plus'
import CopilotSidebar from '@/components/copilot/CopilotSidebar.vue'
import { useCopilotStore } from '@/stores/copilot'
import { useChatStore } from '@/stores/chat'

describe('CopilotSidebar', () => {
  const createTestRouter = () =>
    createRouter({
      history: createMemoryHistory(),
      routes: [
        { path: '/dashboard', component: { template: '<div />' } },
        { path: '/chat', component: { template: '<div />' } },
        { path: '/settings', component: { template: '<div />' } },
      ],
    })

  beforeEach(() => {
    setActivePinia(createPinia())
  })

  it('lazy-loads models and sessions only on first open and auto-hides on /chat', async () => {
    const router = createTestRouter()
    await router.push('/dashboard')
    await router.isReady()

    const copilot = useCopilotStore()
    const chat = useChatStore()
    const modelsSpy = vi.spyOn(chat, 'fetchModels').mockResolvedValue(undefined)
    const sessionsSpy = vi.spyOn(chat, 'fetchSessions').mockResolvedValue(undefined)

    const wrapper = mount(CopilotSidebar, {
      global: { plugins: [ElementPlus, router] },
    })

    expect(wrapper.find('.copilot-sidebar').exists()).toBe(false)
    expect(modelsSpy).not.toHaveBeenCalled()
    expect(sessionsSpy).not.toHaveBeenCalled()

    copilot.open()
    await nextTick()
    expect(wrapper.find('.copilot-sidebar').exists()).toBe(true)
    expect(modelsSpy).toHaveBeenCalledTimes(1)
    expect(sessionsSpy).toHaveBeenCalledTimes(1)

    await router.push('/chat')
    await nextTick()
    expect(wrapper.find('.copilot-sidebar').exists()).toBe(false)

    await router.push('/dashboard')
    await nextTick()
    expect(wrapper.find('.copilot-sidebar').exists()).toBe(true)
    expect(modelsSpy).toHaveBeenCalledTimes(1)
  })
})
