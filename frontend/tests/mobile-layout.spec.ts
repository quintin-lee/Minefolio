import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import { createRouter, createMemoryHistory } from 'vue-router'
import MobileLayout from '@/views-mobile/MobileLayout.vue'
import SyncStatusBanner from '@/components/mobile/SyncStatusBanner.vue'

const mockSyncNow = vi.fn()
const mockInvalidate = vi.fn()
const mountCounts: Record<string, number> = {}

vi.mock('@/stores/sync', () => ({
  useSyncStore: () => ({
    activePendingCount: 0,
    conflicts: [],
    syncing: false,
    syncNow: (...args: unknown[]) => mockSyncNow(...args),
  }),
}))

vi.mock('@/stores/category', () => ({
  useCategoryStore: () => ({ invalidate: (...args: unknown[]) => mockInvalidate(...args) }),
}))

function makeDashboardComponent(label: string) {
  mountCounts[label] = 0
  return {
    name: `Track-${label}`,
    template: '<div class="track"><span>mounts</span></div>',
    setup() {
      mountCounts[label] += 1
      return () => mountCounts[label]
    },
  }
}

function makeRouter(): ReturnType<typeof createRouter> {
  const trackDashboard = makeDashboardComponent('dashboard')
  const simple = (label: string) => ({ template: `<div class="track-${label}">stub</div>` })
  return createRouter({
    history: createMemoryHistory(),
    routes: [
      { path: '/m/dashboard', component: trackDashboard },
      { path: '/m/transactions', component: simple('transactions') },
      { path: '/m/holdings', component: simple('holdings') },
      { path: '/m/plans', component: simple('plans') },
      { path: '/m/chat', component: simple('chat') },
      { path: '/m/expenses', component: simple('expenses') },
      { path: '/m/assets', component: simple('assets') },
      { path: '/m/reports', component: simple('reports') },
      { path: '/m/settings', component: simple('settings') },
      { path: '/:pathMatch(.*)*', component: simple('fallback') },
    ],
  })
}

describe('MobileLayout', () => {
  let router: ReturnType<typeof createRouter>
  let wrapper: ReturnType<typeof mount>

  beforeEach(async () => {
    vi.clearAllMocks()
    setActivePinia(createPinia())
    router = makeRouter()
    await router.push('/m/dashboard')
    await router.isReady()
    wrapper = mount(MobileLayout, {
      global: {
        plugins: [router],
        stubs: {
          LedgerSelector: true,
          NotificationBell: true,
          AmountMaskToggle: true,
          Icon: { template: '<i class="icon-stub" />' },
        },
      },
    })
    await flushPromises()
  })

  afterEach(() => {
    wrapper?.unmount()
    wrapper = undefined
  })

  it('renders six tabs with the dashboard tab active by default', () => {
    const tabs = wrapper.findAll('.tab-item')
    expect(tabs).toHaveLength(6)
    expect(wrapper.findAll('.tab-item.active')).toHaveLength(1)
    expect(wrapper.find('.tab-item.active').text()).toContain('仪表盘')
  })

  it('marks tab groups active per sub-route rules (transactions/holdings/plans)', async () => {
    await router.push('/m/transactions')
    await flushPromises()
    expect(wrapper.findAll('.tab-item.active')).toHaveLength(1)
    expect(wrapper.find('.tab-item.active').text()).toContain('收支')

    await router.push('/m/holdings')
    await flushPromises()
    expect(wrapper.find('.tab-item.active').text()).toContain('资产')

    await router.push('/m/plans')
    await flushPromises()
    expect(wrapper.find('.tab-item.active').text()).toContain('设置')
  })

  it('navigates via tab clicks', async () => {
    const tabs = wrapper.findAll('.tab-item')
    const aiTab = tabs.find((t) => t.text().includes('AI'))!
    expect(aiTab).toBeDefined()
    await aiTab.trigger('click')
    await flushPromises()
    expect(router.currentRoute.value.path).toBe('/m/chat')
  })

  it('reflects online/offline window events on the sync banner', async () => {
    const banner = wrapper.findComponent(SyncStatusBanner)
    expect(banner.props('isOnline')).toBe(true)
    window.dispatchEvent(new Event('offline'))
    await flushPromises()
    expect(banner.props('isOnline')).toBe(false)
    window.dispatchEvent(new Event('online'))
    await flushPromises()
    expect(banner.props('isOnline')).toBe(true)
  })

  it('ledger-changed event invalidates categories, syncs, and remounts the routed view', async () => {
    const syncCallsBefore = mockSyncNow.mock.calls.length
    const before = mountCounts['dashboard']
    window.dispatchEvent(new Event('minefolio:ledger-changed'))
    await flushPromises()
    expect(mockInvalidate).toHaveBeenCalled()
    expect(mockSyncNow.mock.calls.length).toBe(syncCallsBefore + 1)
    expect(mountCounts['dashboard']).toBeGreaterThan(before)
  })

  it('stops reacting to ledger changes after unmount', async () => {
    window.dispatchEvent(new Event('minefolio:ledger-changed'))
    await flushPromises()
    const afterFirst = mockSyncNow.mock.calls.length
    expect(afterFirst).toBeGreaterThan(0)
    wrapper.unmount()
    window.dispatchEvent(new Event('minefolio:ledger-changed'))
    await flushPromises()
    expect(mockSyncNow.mock.calls.length).toBe(afterFirst)
  })
})
