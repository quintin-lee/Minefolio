import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus, { ElMessage, ElMessageBox } from 'element-plus'
import type { NotificationItem } from '@/types'

const {
  listNotificationsMock,
  getUnreadCountMock,
  markNotificationReadMock,
  markAllNotificationsReadMock,
  deleteNotificationMock,
  clearReadNotificationsMock,
  routerPushMock,
  mockRoutePath,
} = vi.hoisted(() => ({
  listNotificationsMock: vi.fn(),
  getUnreadCountMock: vi.fn(),
  markNotificationReadMock: vi.fn(),
  markAllNotificationsReadMock: vi.fn(),
  deleteNotificationMock: vi.fn(),
  clearReadNotificationsMock: vi.fn(),
  routerPushMock: vi.fn(),
  mockRoutePath: { value: '/notifications' },
}))

vi.mock('@/api/notifications', () => ({
  listNotifications: listNotificationsMock,
  getUnreadCount: getUnreadCountMock,
  markNotificationRead: markNotificationReadMock,
  markAllNotificationsRead: markAllNotificationsReadMock,
  deleteNotification: deleteNotificationMock,
  clearReadNotifications: clearReadNotificationsMock,
}))

vi.mock('vue-router', () => ({
  useRouter: () => ({ push: routerPushMock }),
  useRoute: () => ({
    get path() {
      return mockRoutePath.value
    },
  }),
}))

import { useNotificationStore, resolveNotificationActionPath } from '@/stores/notification'
import { useAuthStore } from '@/stores/auth'
import { useLedgerStore } from '@/stores/ledger'
import NotificationBell from '@/components/NotificationBell.vue'
import Notifications from '@/views/Notifications.vue'

function makeItem(overrides: Partial<NotificationItem> = {}): NotificationItem {
  return {
    id: 1,
    user_id: 1,
    ledger_id: 1,
    ledger_name: '默认账本',
    category: 'market_pulse',
    severity: 'info',
    title: '每日市场脉搏 — 2026-12-03',
    content: '## 市场概览\n核心资产稳步上行',
    action_url: '/news',
    is_read: 0,
    read_at: null,
    created_at: '2026-12-03 08:00:00',
    ...overrides,
  }
}

describe('Notification Center', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
    mockRoutePath.value = '/notifications'
    const auth = useAuthStore()
    auth.setToken('test-jwt-token')
  })

  afterEach(() => {
    vi.useRealTimers()
  })

  it('useNotificationStore polls unread count, handles optimistic updates, cross-ledger navigation, and reset', async () => {
    vi.useFakeTimers()
    getUnreadCountMock.mockResolvedValue({ unread_count: 3 })
    markNotificationReadMock.mockResolvedValue({ id: 10, is_read: 1 })
    markAllNotificationsReadMock.mockResolvedValue({ updated: 2 })
    deleteNotificationMock.mockResolvedValue({ deleted: true, id: 11 })
    clearReadNotificationsMock.mockResolvedValue({ deleted: 1 })

    const store = useNotificationStore()
    const ledgerStore = useLedgerStore()
    ledgerStore.currentLedgerId = 1

    store.recentItems = [
      makeItem({ id: 10, ledger_id: 9, action_url: '/plans', is_read: 0 }),
      makeItem({ id: 11, ledger_id: 1, action_url: '/news', is_read: 0 }),
      makeItem({ id: 12, ledger_id: 0, action_url: '/settings', is_read: 1 }),
    ]
    store.unreadCount = 2

    store.startPolling()
    await flushPromises()
    expect(getUnreadCountMock).toHaveBeenCalledTimes(1)
    expect(store.unreadCount).toBe(3)

    await vi.advanceTimersByTimeAsync(60_000)
    expect(getUnreadCountMock).toHaveBeenCalledTimes(2)

    await store.openAndNavigate(store.recentItems[0]!, { push: routerPushMock } as any, true)
    expect(markNotificationReadMock).toHaveBeenCalledWith(10)
    expect(ledgerStore.currentLedgerId).toBe(9)
    expect(routerPushMock).toHaveBeenCalledWith('/m/plans')
    expect(store.unreadCount).toBe(2)

    await store.remove(11)
    expect(deleteNotificationMock).toHaveBeenCalledWith(11)
    expect(store.recentItems.some((it) => it.id === 11)).toBe(false)
    expect(store.unreadCount).toBe(1)

    await store.markAllRead()
    expect(markAllNotificationsReadMock).toHaveBeenCalled()

    await store.clearRead()
    expect(clearReadNotificationsMock).toHaveBeenCalled()
    expect(store.recentItems.every((it) => !it.is_read)).toBe(true)

    expect(resolveNotificationActionPath('/assets/42', true)).toBe('/m/assets/42')
    expect(resolveNotificationActionPath('//evil.example', false)).toBe('')

    /* syncUnreadCount 递增 unreadSeq，阻断在途旧轮询结果回写覆盖 */
    let resolveStalePoll: ((v: { unread_count: number }) => void) | null = null
    getUnreadCountMock.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          resolveStalePoll = resolve
        }),
    )
    const inflightPoll = store.fetchUnreadCount()
    store.syncUnreadCount(7)
    expect(store.unreadCount).toBe(7)
    resolveStalePoll!({ unread_count: 99 })
    await inflightPoll
    expect(store.unreadCount).toBe(7)

    store.syncUnreadCount(-5)
    expect(store.unreadCount).toBe(0)

    store.reset()
    expect(store.unreadCount).toBe(0)
    expect(store.recentItems).toHaveLength(0)
  })

  it('NotificationBell displays badge and supports desktop drawer and mobile navigation', async () => {
    getUnreadCountMock.mockResolvedValue({ unread_count: 120 })
    listNotificationsMock.mockResolvedValue({
      list: [makeItem({ id: 5, title: '定投计划今日到期', category: 'dca', is_read: 0 })],
      total: 1,
      page: 1,
      page_size: 12,
      unread_count: 120,
    })
    markAllNotificationsReadMock.mockResolvedValue({ updated: 120 })
    vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)

    const wrapper = mount(NotificationBell, {
      props: { mode: 'desktop' },
      global: {
        plugins: [ElementPlus],
        stubs: {
          Icon: true,
          ElDrawer: {
            template: '<div><slot /><slot name="footer" /></div>',
            props: ['modelValue'],
          },
        },
      },
    })
    await flushPromises()
    expect(wrapper.text()).toContain('99+')

    await wrapper.find('.bell-trigger').trigger('click')
    await flushPromises()
    expect(listNotificationsMock).toHaveBeenCalledWith({ page: 1, pageSize: 12, unreadOnly: false })
    expect(wrapper.text()).toContain('定投计划今日到期')
    wrapper.unmount()

    const mobileWrapper = mount(NotificationBell, {
      props: { mode: 'mobile' },
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()
    await mobileWrapper.find('.bell-trigger').trigger('click')
    expect(routerPushMock).toHaveBeenCalledWith('/m/notifications')
    mobileWrapper.unmount()
  })

  it('Notifications.vue filters, expands safe markdown, clears read, and handles page-2 last delete', async () => {
    const p1 = makeItem({ id: 1, title: 'P1 消息', content: '**粗体正文**', is_read: 0 })
    const p2 = makeItem({ id: 11, title: 'P2 消息', content: '第二页内容', is_read: 1 })
    listNotificationsMock
      .mockResolvedValueOnce({ list: [p1], total: 11, page: 1, page_size: 20, unread_count: 1 })
      .mockResolvedValueOnce({ list: [p1], total: 11, page: 1, page_size: 20, unread_count: 1 })
      .mockResolvedValueOnce({ list: [p2], total: 11, page: 2, page_size: 20, unread_count: 0 })
      .mockResolvedValueOnce({ list: [p1], total: 10, page: 1, page_size: 20, unread_count: 0 })
      .mockResolvedValueOnce({ list: [p1], total: 1, page: 1, page_size: 20, unread_count: 0 })

    markNotificationReadMock.mockResolvedValue({ id: 1, is_read: 1 })
    deleteNotificationMock.mockResolvedValue({ deleted: true, id: 11 })
    clearReadNotificationsMock.mockResolvedValue({ deleted: 1 })
    vi.spyOn(ElMessageBox, 'confirm').mockResolvedValue('confirm' as any)
    vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)

    const wrapper = mount(Notifications, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()
    expect(wrapper.text()).toContain('P1 消息')

    /* 点击展开第一条消息：渲染 Markdown 并自动标已读 */
    await wrapper.find('.notif-card').trigger('click')
    await flushPromises()
    expect(markNotificationReadMock).toHaveBeenCalledWith(1)
    expect(wrapper.find('.notif-body strong').text()).toBe('粗体正文')

    /* 按分类筛选 */
    const marketChip = wrapper.findAll('.cat-chip').find((b) => b.text().includes('市场脉搏'))
    expect(marketChip).toBeTruthy()
    await marketChip!.trigger('click')
    await flushPromises()
    expect(listNotificationsMock).toHaveBeenLastCalledWith({
      page: 1,
      pageSize: 20,
      unreadOnly: false,
      category: 'market_pulse',
      ledgerId: undefined,
    })

    /* 翻到第 2 页并删除最后一条，自动回退第 1 页 */
    const pager = wrapper.findComponent({ name: 'ElPagination' })
    pager.vm.$emit('update:current-page', 2)
    pager.vm.$emit('current-change', 2)
    await flushPromises()
    expect(wrapper.text()).toContain('P2 消息')

    await wrapper.find('.delete-notif-btn').trigger('click')
    await flushPromises()
    expect(deleteNotificationMock).toHaveBeenCalledWith(11)
    expect(listNotificationsMock).toHaveBeenLastCalledWith({
      page: 1,
      pageSize: 20,
      unreadOnly: false,
      category: 'market_pulse',
      ledgerId: undefined,
    })

    /* 清空已读 */
    const clearBtn = wrapper.findAll('button').find((b) => b.text().includes('清空已读'))
    expect(clearBtn).toBeTruthy()
    await clearBtn!.trigger('click')
    await flushPromises()
    expect(clearReadNotificationsMock).toHaveBeenCalled()
    wrapper.unmount()
  })
})
