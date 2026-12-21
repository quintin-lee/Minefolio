import { describe, it, expect, beforeEach, vi } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { setActivePinia, createPinia } from 'pinia'
import { mount } from '@vue/test-utils'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import AppearanceSettings from '@/components/settings/AppearanceSettings.vue'

vi.mock('vue-i18n', () => ({
  createI18n: () => ({
    global: {
      locale: { value: 'zh-CN' },
      t: (k: string) => k,
    },
  }),
  useI18n: () => ({
    t: (k: string) => k,
    locale: { value: 'zh-CN' },
  }),
}))

describe('AppearanceSettings', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    localStorage.clear()
  })

  it('AppearanceSettings and SettingsMobile amount-mask switches toggle cleanly without snapping back', async () => {
    const store = useDisplaySettingsStore()
    store.set(true)

    const wrapper = mount(AppearanceSettings, {
      global: {
        mocks: { $t: (k: string) => k },
        stubs: {
          Icon: true,
          'el-radio-group': { template: '<div><slot /></div>' },
          'el-radio': { template: '<div><slot /></div>' },
          'el-form': { template: '<form><slot /></form>' },
          'el-form-item': { template: '<div><slot /></div>' },
          'el-text': { template: '<span><slot /></span>' },
          'el-switch': {
            props: ['modelValue'],
            emits: ['change'],
            template: `<input type="checkbox" :checked="modelValue" @change="$emit('change', !modelValue)" />`,
          },
        },
      },
    })

    const checkbox = wrapper.find('input[type="checkbox"]')
    await checkbox.trigger('change')
    expect(store.showAmount).toBe(false)
    await checkbox.trigger('change')
    expect(store.showAmount).toBe(true)

    const mobileSrc = readFileSync(
      resolve(process.cwd(), 'src/views-mobile/SettingsMobile.vue'),
      'utf8',
    )
    expect(mobileSrc).toMatch(/:model-value="displaySettings\.showAmount"/)
    expect(mobileSrc).not.toMatch(/handleShowAmountToggle/)
  })
})
