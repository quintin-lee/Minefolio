import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus from 'element-plus'

const {
  chatStreamMock,
  runWorkflowStreamMock,
  createSessionMock,
  getSettingsMock,
  updateSettingsMock,
} = vi.hoisted(() => ({
  chatStreamMock: vi.fn(),
  runWorkflowStreamMock: vi.fn(),
  createSessionMock: vi.fn(),
  getSettingsMock: vi.fn(),
  updateSettingsMock: vi.fn(),
}))

vi.mock('@/api/ai', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/ai')>()
  return {
    ...actual,
    chatStream: chatStreamMock,
    runWorkflowStream: runWorkflowStreamMock,
    createSession: createSessionMock,
    getSettings: getSettingsMock,
    updateSettings: updateSettingsMock,
    listSessions: vi.fn().mockResolvedValue({ list: [], total: 0 }),
    getModels: vi.fn().mockResolvedValue([]),
    getWorkflows: vi.fn().mockResolvedValue([]),
    getMessages: vi.fn().mockResolvedValue({ list: [], total: 0 }),
  }
})

import { useChatStore } from '@/stores/chat'
import AiProviderManager from '@/components/settings/AiProviderManager.vue'

describe('AI Privacy Mode (chat store & AiProviderManager)', () => {
  beforeEach(() => {
    localStorage.clear()
    setActivePinia(createPinia())
    vi.clearAllMocks()

    createSessionMock.mockResolvedValue({
      id: 101,
      user_id: 1,
      title: '新对话',
      model: 'gpt-4o',
      provider: 'openai',
      created_at: '2026-11-30 08:00:00',
      updated_at: '2026-11-30 08:00:00',
    })
    getSettingsMock.mockResolvedValue({
      providers: [
        {
          id: 'openai',
          name: 'OpenAI',
          base_url: 'https://api.openai.com/v1',
          has_api_key: true,
          models: ['gpt-4o'],
        },
      ],
      default_provider: 'openai',
      default_model: 'gpt-4o',
      context_size: 20,
      system_prompt: '',
      privacy_mode: 'quantized',
      effective_privacy_mode: 'quantized',
    })
    updateSettingsMock.mockResolvedValue(undefined)
  })

  it('persists privacyMode, enforces monotonic server lock, and forwards privacy_mode to streams', async () => {
    const store = useChatStore()
    expect(store.effectivePrivacyMode).toBe('full')

    store.toggleRatioOnlyMode()
    expect(store.privacyMode).toBe('ratio_only')
    expect(store.effectivePrivacyMode).toBe('ratio_only')
    expect(localStorage.getItem('minefolio_ai_privacy_mode')).toBe('ratio_only')

    store.setPrivacyMode('full')
    expect(store.effectivePrivacyMode).toBe('full')

    // Server enforces ratio_only: client cannot downgrade
    await store.fetchSettings()
    expect(store.effectivePrivacyMode).toBe('quantized')
    store.setServerPrivacyMode('ratio_only')
    expect(store.isRatioOnlyLockedByServer).toBe(true)
    expect(store.effectivePrivacyMode).toBe('ratio_only')
    store.toggleRatioOnlyMode()
    expect(store.effectivePrivacyMode).toBe('ratio_only')

    // Stream chat forwards effective privacy_mode
    chatStreamMock.mockImplementation(async function* () {
      yield { type: 'delta', content: '按比例分析完成。' }
      yield { type: 'done', prompt_tokens: 10, completion_tokens: 5, total_tokens: 15 }
    })
    await store.sendMessage('帮我分析资产配置')
    expect(chatStreamMock).toHaveBeenCalledWith(
      expect.objectContaining({
        content: '帮我分析资产配置',
        privacy_mode: 'ratio_only',
      }),
      expect.anything(),
    )

    // Stream workflow forwards effective privacy_mode
    runWorkflowStreamMock.mockImplementation(async function* () {
      yield { type: 'workflow_start', title: '资产配置分析', total_steps: 2 }
      yield { type: 'delta', content: '权益类 80%。' }
    })
    await store.runWorkflow('wf_portfolio_rebalance')
    expect(runWorkflowStreamMock).toHaveBeenCalledWith(
      expect.objectContaining({
        workflow_id: 'wf_portfolio_rebalance',
        privacy_mode: 'ratio_only',
      }),
      expect.anything(),
    )
  })

  it('loads and saves privacy_mode in AiProviderManager.vue and updates chat store', async () => {
    const store = useChatStore()
    const wrapper = mount(AiProviderManager, {
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })
    await flushPromises()

    expect(getSettingsMock).toHaveBeenCalledTimes(1)
    expect(wrapper.text()).toContain('AI 数据隐私模式')
    expect(store.serverPrivacyMode).toBe('quantized')

    // Change privacy_mode via select component and save
    const vm = wrapper.vm as unknown as {
      aiForm: { privacy_mode: 'full' | 'quantized' | 'ratio_only' }
      saveAiSettings: () => Promise<void>
    }
    getSettingsMock.mockResolvedValueOnce({
      providers: [
        {
          id: 'openai',
          name: 'OpenAI',
          base_url: 'https://api.openai.com/v1',
          has_api_key: true,
          models: ['gpt-4o'],
        },
      ],
      default_provider: 'openai',
      default_model: 'gpt-4o',
      context_size: 20,
      system_prompt: '',
      privacy_mode: 'ratio_only',
      effective_privacy_mode: 'ratio_only',
    })
    vm.aiForm.privacy_mode = 'ratio_only'
    await vm.saveAiSettings()
    await flushPromises()

    expect(updateSettingsMock).toHaveBeenCalledWith(
      expect.objectContaining({
        privacy_mode: 'ratio_only',
      }),
    )
    expect(store.serverPrivacyMode).toBe('ratio_only')
    expect(store.effectivePrivacyMode).toBe('ratio_only')
  })
})
