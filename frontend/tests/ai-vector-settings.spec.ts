import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus from 'element-plus'

const { getSettingsMock, updateSettingsMock, encryptTextMock } = vi.hoisted(() => ({
  getSettingsMock: vi.fn(),
  updateSettingsMock: vi.fn(),
  encryptTextMock: vi.fn(async (val: string) => `enc:${val}`),
}))

vi.mock('@/api/ai', async (importOriginal) => {
  const actual = await importOriginal<typeof import('@/api/ai')>()
  return {
    ...actual,
    getSettings: getSettingsMock,
    updateSettings: updateSettingsMock,
  }
})

vi.mock('@/api/ai-memory', () => ({
  aiMemoryApi: {
    testVectorConnection: vi.fn().mockResolvedValue({
      qdrant_ok: true,
      embedding_ok: true,
      embedding_dim: 1024,
      embedding_is_local: true,
    }),
  },
}))

vi.mock('@/utils/crypto', () => ({
  encryptText: encryptTextMock,
}))

import AiProviderManager from '@/components/settings/AiProviderManager.vue'
import AiVectorSettingsSection from '@/components/settings/AiVectorSettingsSection.vue'

describe('AI Vector Settings (AiProviderManager & AiVectorSettingsSection)', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()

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
      privacy_mode: 'full',
      effective_privacy_mode: 'full',
      vector: {
        driver: 'none',
        endpoint: '',
        has_api_key: false,
        collection: 'minefolio_memories',
        embedding_provider: '',
        embedding_base_url: '',
        has_embedding_api_key: false,
        embedding_model: '',
        embedding_dim: 0,
      },
    })
    updateSettingsMock.mockResolvedValue(undefined)
  })

  function mountManager() {
    return mount(AiProviderManager, {
      global: {
        plugins: [ElementPlus],
        stubs: { Icon: true },
      },
    })
  }

  it('switches driver from none to qdrant reactively and reveals vector fields', async () => {
    const wrapper = mountManager()
    await flushPromises()

    expect(wrapper.text()).not.toContain('Qdrant 地址')

    const section = wrapper.findComponent(AiVectorSettingsSection)
    const driverSelect = section.findAllComponents({ name: 'ElSelect' })[0]!
    driverSelect.vm.$emit('update:modelValue', 'qdrant')
    await flushPromises()

    expect(section.props('modelValue').driver).toBe('qdrant')
    expect(wrapper.text()).toContain('Qdrant 地址')
    expect(wrapper.text()).toContain('Embedding 服务商')
    expect(wrapper.text()).toContain('Embedding Base URL')
    expect(wrapper.text()).toContain('Embedding API Key')
    expect(wrapper.text()).toContain('Embedding 模型')
    expect(wrapper.text()).toContain('向量维度')
  })

  it('updates inputs, filters empty providers, and submits vector config via updateSettings', async () => {
    const wrapper = mountManager()
    await flushPromises()

    const section = wrapper.findComponent(AiVectorSettingsSection)
    const driverSelect = section.findAllComponents({ name: 'ElSelect' })[0]!
    driverSelect.vm.$emit('update:modelValue', 'qdrant')
    await flushPromises()

    const elInputs = section.findAllComponents({ name: 'ElInput' })
    const findInputByPlaceholder = (keyword: string) =>
      elInputs.find((comp) => String(comp.props('placeholder') ?? '').includes(keyword))

    const endpointInput = findInputByPlaceholder('http://qdrant:6333')
    const collectionInput = findInputByPlaceholder('minefolio_memories')
    const baseUrlInput = findInputByPlaceholder('127.0.0.1:11434')
    const apiKeyInput = findInputByPlaceholder('复用服务商密钥')
    const modelInput = findInputByPlaceholder('bge-m3')

    expect(endpointInput).toBeTruthy()
    expect(collectionInput).toBeTruthy()
    expect(baseUrlInput).toBeTruthy()
    expect(apiKeyInput).toBeTruthy()
    expect(modelInput).toBeTruthy()

    await endpointInput!.find('input').setValue('http://127.0.0.1:6333')
    await collectionInput!.find('input').setValue('custom_memories')
    await baseUrlInput!.find('input').setValue('http://127.0.0.1:11434/v1')
    await apiKeyInput!.find('input').setValue('sk-embed-secret')
    await modelInput!.find('input').setValue('bge-m3')
    await flushPromises()

    // Add an unsaved empty provider and verify Embedding 服务商 filters out empty ids
    const addBtn = wrapper.find('.add-provider-btn')
    await addBtn.trigger('click')
    await flushPromises()

    const providerSelect = section.findAllComponents({ name: 'ElSelect' })[1]!
    const providerOptions = providerSelect.findAllComponents({ name: 'ElOption' })
    expect(providerOptions.map((opt) => opt.props('value'))).toEqual(['openai'])

    // Cancel adding empty provider so saving succeeds
    const cancelBtn = wrapper
      .findAll('.provider-form button')
      .find((btn) => btn.text().includes('取消') || btn.text().includes('Cancel'))
    expect(cancelBtn).toBeTruthy()
    await cancelBtn!.trigger('click')
    await flushPromises()

    providerSelect.vm.$emit('update:modelValue', 'openai')
    await flushPromises()

    const inputNumber = section.findComponent({ name: 'ElInputNumber' })
    inputNumber.vm.$emit('update:modelValue', 1024)
    await flushPromises()

    expect(section.props('modelValue')).toMatchObject({
      driver: 'qdrant',
      endpoint: 'http://127.0.0.1:6333',
      collection: 'custom_memories',
      embedding_provider: 'openai',
      embedding_base_url: 'http://127.0.0.1:11434/v1',
      embedding_api_key: 'sk-embed-secret',
      embedding_model: 'bge-m3',
      embedding_dim: 1024,
    })

    const saveBtn = wrapper
      .findAll('button')
      .find((btn) => btn.text().includes('保存配置') || btn.text().includes('Save'))
    expect(saveBtn).toBeTruthy()
    await saveBtn!.trigger('click')
    await flushPromises()

    expect(encryptTextMock).toHaveBeenCalledWith('sk-embed-secret')
    expect(updateSettingsMock).toHaveBeenCalledWith(
      expect.objectContaining({
        vector: expect.objectContaining({
          driver: 'qdrant',
          endpoint: 'http://127.0.0.1:6333',
          collection: 'custom_memories',
          embedding_provider: 'openai',
          embedding_base_url: 'http://127.0.0.1:11434/v1',
          embedding_api_key_enc: 'enc:sk-embed-secret',
          embedding_model: 'bge-m3',
          embedding_dim: 1024,
        }),
      }),
    )
  })
})
