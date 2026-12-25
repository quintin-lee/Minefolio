import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { reactive, ref } from 'vue'
import { createPinia, setActivePinia } from 'pinia'
import ElementPlus, { ElMessage, ElMessageBox } from 'element-plus'
import i18n, { useI18n, setLocale, LOCALE_STORAGE_KEY } from '@/composables/useI18n'
import { getCurrentLocale } from '@/utils/locale'
import ConflictList from '@/components/mobile/ConflictList.vue'
import SyncStatusBanner from '@/components/mobile/SyncStatusBanner.vue'
import ServerConfigDialog from '@/components/mobile/ServerConfigDialog.vue'
import AppearanceSettings from '@/components/settings/AppearanceSettings.vue'
import SettingsMobile from '@/views-mobile/SettingsMobile.vue'
import type { SyncQueueItem } from '@/types/mobile'

const {
  pushMock,
  replaceMock,
  syncNowMock,
  resolveRetryMock,
  resolveDiscardMock,
  clearPushErrorsMock,
  logoutMock,
  exportCsvMock,
  getLocalDbStatusMock,
  testConnectionMock,
  setUrlMock,
  resetUrlMock,
  syncMockState,
  serverUrlState,
} = vi.hoisted(() => ({
  pushMock: vi.fn(),
  replaceMock: vi.fn(),
  syncNowMock: vi.fn(),
  resolveRetryMock: vi.fn(),
  resolveDiscardMock: vi.fn(),
  clearPushErrorsMock: vi.fn(),
  logoutMock: vi.fn(),
  exportCsvMock: vi.fn(),
  getLocalDbStatusMock: vi.fn(),
  testConnectionMock: vi.fn(),
  setUrlMock: vi.fn(),
  resetUrlMock: vi.fn(),
  syncMockState: {
    activePendingCount: 1,
    pendingCount: 2,
    syncing: false,
    lastSyncAt: '2026-12-07 10:00:00',
    conflicts: [] as SyncQueueItem[],
    pushErrors: [] as { id: number; message: string }[],
  },
  serverUrlState: {
    url: 'http://192.168.1.50:8080',
    custom: true,
  },
}))

vi.mock('vue-router', () => ({
  useRouter: () => ({ push: pushMock, replace: replaceMock }),
}))

vi.mock('@/stores/sync', () => ({
  useSyncStore: () =>
    reactive({
      get activePendingCount() {
        return syncMockState.activePendingCount
      },
      get pendingCount() {
        return syncMockState.pendingCount
      },
      get syncing() {
        return syncMockState.syncing
      },
      get lastSyncAt() {
        return syncMockState.lastSyncAt
      },
      get conflicts() {
        return syncMockState.conflicts
      },
      get pushErrors() {
        return syncMockState.pushErrors
      },
      syncNow: syncNowMock,
      resolveConflictRetry: resolveRetryMock,
      resolveConflictDiscard: resolveDiscardMock,
      clearPushErrors: clearPushErrorsMock,
    }),
}))

vi.mock('@/stores/auth', () => ({
  useAuthStore: () => ({ logout: logoutMock }),
}))

vi.mock('@/db/local', () => ({
  getLocalDbStatus: () => getLocalDbStatusMock(),
}))

vi.mock('@/api/daily_expenses', () => ({
  dailyExpensesApi: { exportCsv: () => exportCsvMock() },
}))

vi.mock('@/composables/useServerUrl', () => ({
  useServerUrl: () => ({
    serverUrl: ref(serverUrlState.url),
    isCustom: ref(serverUrlState.custom),
    setUrl: setUrlMock,
    resetUrl: resetUrlMock,
    testConnection: testConnectionMock,
    isValidServerUrl: (u: string) => u.startsWith('http://') || u.startsWith('https://'),
    normalizeServerUrl: (u: string) => u.trim().replace(/\/+$/, ''),
  }),
}))

beforeEach(() => {
  setActivePinia(createPinia())
  vi.clearAllMocks()
  localStorage.clear()
  setLocale('zh-CN')
  serverUrlState.url = 'http://192.168.1.50:8080'
  serverUrlState.custom = true
  syncMockState.activePendingCount = 1
  syncMockState.pendingCount = 2
  syncMockState.syncing = false
  syncMockState.lastSyncAt = '2026-12-07 10:00:00'
  syncMockState.conflicts = []
  syncMockState.pushErrors = []
  getLocalDbStatusMock.mockReturnValue({ decryptFailed: false, quotaExceeded: false })
  testConnectionMock.mockResolvedValue({ ok: true, message: 'OK', latencyMs: 12 })
  syncNowMock.mockResolvedValue(undefined)
  resolveRetryMock.mockResolvedValue(undefined)
  logoutMock.mockResolvedValue(undefined)
  exportCsvMock.mockResolvedValue(new Blob(['a,b']))
})

afterEach(() => {
  setLocale('zh-CN')
})

describe('useI18n and locale persistence', () => {
  it('switches locale cleanly and persists selection to localStorage', () => {
    const { locale } = useI18n()
    expect(locale.value).toBe('zh-CN')
    expect(getCurrentLocale()).toBe('zh-CN')

    setLocale('en-US')
    expect(locale.value).toBe('en-US')
    expect(getCurrentLocale()).toBe('en-US')
    expect(localStorage.getItem(LOCALE_STORAGE_KEY)).toBe('en-US')

    setLocale('zh-CN')
    expect(localStorage.getItem(LOCALE_STORAGE_KEY)).toBe('zh-CN')
  })
})

describe('ConflictList.vue', () => {
  const sampleConflicts: SyncQueueItem[] = [
    {
      id: 11,
      table_name: 'transactions',
      record_id: 1_700_000_000_001,
      operation: 'create',
      payload: JSON.stringify({ amount: 50, note: 'lunch', nested: { a: 1 } }),
      remote_payload: null,
      created_at: '2026-12-07T00:00:00Z',
      synced: 0,
      conflict: 1,
      retry_count: 1,
    },
    {
      id: 12,
      table_name: 'accounts',
      record_id: 5,
      operation: 'update',
      payload: JSON.stringify({ id: 5, name: 'LocalBank', note: null }),
      remote_payload: { id: 5, name: 'RemoteBank', note: null },
      created_at: '2026-12-07T00:00:00Z',
      synced: 0,
      conflict: 1,
      retry_count: 2,
    },
    {
      id: 13,
      table_name: 'tags',
      record_id: 6,
      operation: 'update',
      payload: 'not-json',
      remote_payload: {},
      created_at: '2026-12-07T00:00:00Z',
      synced: 0,
      conflict: 1,
      retry_count: 1,
    },
  ]

  it('renders diffs in zh-CN and en-US and emits retry/discard', async () => {
    const wrapper = mount(ConflictList, {
      props: { conflicts: sampleConflicts },
      global: { plugins: [ElementPlus] },
    })

    expect(wrapper.text()).toContain('同步冲突项（3）')
    expect(wrapper.text()).toContain('（占位 ID）')
    expect(wrapper.text()).toContain('服务端无此记录')
    expect(wrapper.text()).toContain('（无差异字段）')
    expect(wrapper.text()).toContain('name: LocalBank')
    expect(wrapper.text()).toContain('name: RemoteBank')

    setLocale('en-US')
    await flushPromises()
    expect(wrapper.text()).toContain('Sync Conflicts (3)')
    expect(wrapper.text()).toContain('(Placeholder ID)')
    expect(wrapper.text()).toContain('Not found on server')

    await wrapper.findAll('button')[0].trigger('click')
    await wrapper.findAll('button')[1].trigger('click')
    expect(wrapper.emitted('retry')?.[0]).toEqual([11])
    expect(wrapper.emitted('discard')?.[0]).toEqual([11])
    wrapper.unmount()
  })
})

describe('SyncStatusBanner.vue', () => {
  it('renders offline, pending, and conflict pills across locales and emits click', async () => {
    const wrapper = mount(SyncStatusBanner, {
      props: { isOnline: false, pendingCount: 2, conflictCount: 1, syncing: false },
    })
    expect(wrapper.text()).toBe('离线模式')

    await wrapper.setProps({ isOnline: true, pendingCount: 3, conflictCount: 0 })
    expect(wrapper.text()).toBe('待同步 3')
    await wrapper.find('.net-status-pill').trigger('click')
    expect(wrapper.emitted('click')).toHaveLength(1)

    await wrapper.setProps({ isOnline: true, pendingCount: 0, conflictCount: 2 })
    setLocale('en-US')
    await flushPromises()
    expect(wrapper.text()).toBe('Conflicts 2')

    await wrapper.setProps({ isOnline: true, pendingCount: 0, conflictCount: 0 })
    expect(wrapper.text()).toBe('')
    wrapper.unmount()
  })
})

describe('ServerConfigDialog.vue', () => {
  it('tests, validates, saves, and resets server URL', async () => {
    const warnSpy = vi.spyOn(ElMessage, 'warning').mockImplementation(() => ({}) as any)
    const okSpy = vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)
    const infoSpy = vi.spyOn(ElMessage, 'info').mockImplementation(() => ({}) as any)
    const errSpy = vi.spyOn(ElMessage, 'error').mockImplementation(() => ({}) as any)
    const confirmSpy = vi
      .spyOn(ElMessageBox, 'confirm')
      .mockResolvedValue('confirm' as unknown as Awaited<ReturnType<typeof ElMessageBox.confirm>>)

    const wrapper = mount(ServerConfigDialog, {
      props: { modelValue: false },
      global: { plugins: [ElementPlus] },
    })
    await wrapper.setProps({ modelValue: true })
    await flushPromises()

    const vm = wrapper.vm as unknown as {
      inputUrl: string
      handleTest: () => Promise<void>
      handleSave: () => Promise<void>
      handleReset: () => Promise<void>
    }

    vm.inputUrl = 'invalid-url'
    await vm.handleTest()
    expect(warnSpy).toHaveBeenCalledTimes(1)
    await vm.handleSave()
    expect(warnSpy).toHaveBeenCalledTimes(2)

    vm.inputUrl = 'https://example.com/'
    testConnectionMock.mockResolvedValueOnce({ ok: false, message: 'Timeout' })
    await vm.handleTest()
    expect(errSpy).toHaveBeenCalledWith('Timeout')

    testConnectionMock.mockResolvedValueOnce({ ok: true, message: 'Healthy' })
    await vm.handleTest()
    expect(okSpy).toHaveBeenCalledWith('Healthy')

    await vm.handleSave()
    expect(confirmSpy).toHaveBeenCalledTimes(1)
    expect(setUrlMock).toHaveBeenCalledWith('https://example.com')
    expect(wrapper.emitted('saved')?.[0]).toEqual(['https://example.com'])

    await vm.handleReset()
    expect(confirmSpy).toHaveBeenCalledTimes(2)
    expect(resetUrlMock).toHaveBeenCalledTimes(1)
    expect(infoSpy).toHaveBeenCalledTimes(1)
    expect(wrapper.emitted('saved')?.[1]).toEqual([''])

    confirmSpy.mockRestore()
    warnSpy.mockRestore()
    okSpy.mockRestore()
    infoSpy.mockRestore()
    errSpy.mockRestore()
    wrapper.unmount()
  })
})

describe('AppearanceSettings.vue & SettingsMobile.vue', () => {
  it('switches language and toggles settings in AppearanceSettings.vue', async () => {
    const wrapper = mount(AppearanceSettings, {
      global: { plugins: [ElementPlus, i18n], stubs: { Icon: true } },
    })
    expect(getCurrentLocale()).toBe('zh-CN')
    const radios = wrapper.findAll('input[type="radio"]')
    const enRadio = radios.find((r) => (r.element as HTMLInputElement).value === 'en-US')!
    await enRadio.setValue()
    await flushPromises()
    expect(getCurrentLocale()).toBe('en-US')
    wrapper.unmount()
  })

  it('handles language switch, theme, sync, conflicts, navigation, csv export, and logout in SettingsMobile.vue', async () => {
    const warnSpy = vi.spyOn(ElMessage, 'warning').mockImplementation(() => ({}) as any)
    const errSpy = vi.spyOn(ElMessage, 'error').mockImplementation(() => ({}) as any)
    const okSpy = vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)
    const infoSpy = vi.spyOn(ElMessage, 'info').mockImplementation(() => ({}) as any)
    const anchorClickSpy = vi
      .spyOn(HTMLAnchorElement.prototype, 'click')
      .mockImplementation(() => {})
    const confirmSpy = vi
      .spyOn(ElMessageBox, 'confirm')
      .mockResolvedValue('confirm' as unknown as Awaited<ReturnType<typeof ElMessageBox.confirm>>)

    const originalCreateObjectURL = URL.createObjectURL
    const originalRevokeObjectURL = URL.revokeObjectURL
    URL.createObjectURL = vi.fn(() => 'blob:test')
    URL.revokeObjectURL = vi.fn()

    syncMockState.pushErrors = [{ id: 1, message: 'bad row' }]
    syncMockState.conflicts = [
      {
        id: 21,
        table_name: 'assets',
        record_id: 9,
        operation: 'update',
        payload: '{"name":"A"}',
        remote_payload: { name: 'B' },
        created_at: '2026-12-07T00:00:00Z',
        synced: 0,
        conflict: 1,
        retry_count: 1,
      },
    ]

    const wrapper = mount(SettingsMobile, {
      global: { plugins: [ElementPlus] },
    })
    await flushPromises()

    // Click English language option in SettingsMobile
    const enBtn = wrapper.findAll('button.theme-option').find((b) => b.text().includes('English'))!
    await enBtn.trigger('click')
    expect(getCurrentLocale()).toBe('en-US')

    // Theme option click
    const darkBtn = wrapper.findAll('button.theme-option').find((b) => b.text().includes('Dark'))!
    await darkBtn.trigger('click')

    // Sync now + error notification
    const syncBtn = wrapper.find('.sync-status button')
    await syncBtn.trigger('click')
    await flushPromises()
    expect(syncNowMock).toHaveBeenCalledTimes(1)
    expect(errSpy).toHaveBeenCalledWith('bad row')
    expect(clearPushErrorsMock).toHaveBeenCalledTimes(1)

    // Conflict actions
    const conflictRetry = wrapper.find('.conflict-actions button')
    await conflictRetry.trigger('click')
    expect(resolveRetryMock).toHaveBeenCalledWith(21)

    // Navigation & CSV & Logout
    const actionBtns = wrapper.findAll('.action-buttons-group button')
    for (const btn of actionBtns) {
      await btn.trigger('click')
      await flushPromises()
    }
    expect(pushMock).toHaveBeenCalledWith('/m/market')
    expect(pushMock).toHaveBeenCalledWith('/m/news')
    expect(pushMock).toHaveBeenCalledWith('/m/plans')
    expect(pushMock).toHaveBeenCalledWith('/m/categories')
    expect(exportCsvMock).toHaveBeenCalledTimes(1)
    expect(logoutMock).toHaveBeenCalledTimes(1)
    expect(replaceMock).toHaveBeenCalledWith('/m/login')

    URL.createObjectURL = originalCreateObjectURL
    URL.revokeObjectURL = originalRevokeObjectURL
    anchorClickSpy.mockRestore()
    confirmSpy.mockRestore()
    warnSpy.mockRestore()
    errSpy.mockRestore()
    okSpy.mockRestore()
    infoSpy.mockRestore()
    wrapper.unmount()
  })
})
