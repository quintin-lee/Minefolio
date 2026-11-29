import { describe, it, expect, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { defineComponent, ref, nextTick } from 'vue'
import { mount } from '@vue/test-utils'
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'

describe('usePageCopilotContext', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
  })

  it('reactively updates context and guards against stale unmount cleanup', async () => {
    const copilot = useCopilotStore()
    const month = ref('2026-10')

    const CompA = defineComponent({
      setup() {
        usePageCopilotContext(() => ({
          context: { page_key: 'daily_expenses', month: month.value },
          label: `日常收支 · ${month.value}`,
          suggestions: [],
        }))
        return () => null
      },
    })

    const CompB = defineComponent({
      setup() {
        usePageCopilotContext(() => ({
          context: { page_key: 'holdings' },
          label: '持仓分析',
          suggestions: [],
        }))
        return () => null
      },
    })

    const wA = mount(CompA)
    expect(copilot.contextLabel).toBe('日常收支 · 2026-10')

    month.value = '2026-11'
    await nextTick()
    expect(copilot.pageContext?.month).toBe('2026-11')

    // Mount B before A unmounts (route transition overlap)
    const wB = mount(CompB)
    expect(copilot.contextLabel).toBe('持仓分析')

    wA.unmount()
    // Unmounting A must NOT clear B's registration
    expect(copilot.contextLabel).toBe('持仓分析')

    wB.unmount()
    expect(copilot.pageContext).toBeNull()
  })
})
