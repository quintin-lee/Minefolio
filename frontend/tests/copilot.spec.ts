import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { useCopilotStore } from '@/stores/copilot'
import { useChatStore } from '@/stores/chat'
import { useAuthStore } from '@/stores/auth'

describe('useCopilotStore', () => {
  beforeEach(() => {
    localStorage.clear()
    setActivePinia(createPinia())
  })

  it('persists clamped panel width and toggles open state', () => {
    const copilot = useCopilotStore()
    expect(copilot.isOpen).toBe(false)
    expect(copilot.panelWidth).toBe(400)

    copilot.setPanelWidth(700)
    expect(copilot.panelWidth).toBe(560)
    expect(localStorage.getItem('minefolio_copilot_width')).toBe('560')

    copilot.setPanelWidth(200)
    expect(copilot.panelWidth).toBe(340)

    copilot.toggle()
    expect(copilot.isOpen).toBe(true)
    copilot.close()
    expect(copilot.isOpen).toBe(false)
  })

  it('passes active pageContext to chatStore.sendMessage when attachPageContext is true', async () => {
    const copilot = useCopilotStore()
    const chat = useChatStore()
    const sendSpy = vi.spyOn(chat, 'sendMessage').mockResolvedValue(undefined)

    copilot.setPageRegistration(1, {
      context: { page_key: 'asset_detail', entity_type: 'asset', entity_id: 42 },
      label: '资产详情 · 腾讯控股',
      suggestions: [],
    })

    await copilot.askWithContext('分析持仓')
    expect(copilot.isOpen).toBe(true)
    expect(sendSpy).toHaveBeenCalledWith('分析持仓', {
      pageContext: { page_key: 'asset_detail', entity_type: 'asset', entity_id: 42 },
    })

    copilot.attachPageContext = false
    await copilot.sendFromSidebar('泛泛聊一下')
    expect(sendSpy).toHaveBeenLastCalledWith('泛泛聊一下', { pageContext: null })
  })

  it('falls back to prefilling draftText instead of interrupting active stream', async () => {
    const copilot = useCopilotStore()
    const chat = useChatStore()
    chat.isStreaming = true
    const sendSpy = vi.spyOn(chat, 'sendMessage').mockResolvedValue(undefined)

    await copilot.askWithContext('新问题')
    expect(copilot.isOpen).toBe(true)
    expect(copilot.draftText).toBe('新问题')
    expect(sendSpy).not.toHaveBeenCalled()
  })

  it('reset() clears session-scoped state and auth.logout() invokes it', async () => {
    const copilot = useCopilotStore()
    const auth = useAuthStore()

    copilot.setPanelWidth(480)
    copilot.open({ focus: false })
    copilot.attachPageContext = false
    copilot.draftText = '私密持仓草稿'
    copilot.setPageRegistration(1, {
      context: { page_key: 'asset_detail', entity_type: 'asset', entity_id: 99 },
      label: '私密资产',
      suggestions: [],
    })
    copilot.setFallbackRegistration({
      context: { page_key: 'dashboard' },
      label: '概览',
      suggestions: [],
    })

    await auth.logout({ skipServer: true })

    expect(copilot.isOpen).toBe(false)
    expect(copilot.attachPageContext).toBe(true)
    expect(copilot.draftText).toBe('')
    expect(copilot.pageContext).toBeNull()
    expect(copilot.contextLabel).toBe('')
    expect(copilot.panelWidth).toBe(480)
  })
})
