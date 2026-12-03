import { defineStore } from 'pinia'
import { ref } from 'vue'
import type { Router } from 'vue-router'
import type { NotificationCategory, NotificationItem } from '@/types'
import {
  clearReadNotifications,
  deleteNotification,
  getUnreadCount,
  listNotifications,
  markAllNotificationsRead,
  markNotificationRead,
} from '@/api/notifications'
import { useAuthStore } from './auth'
import { useLedgerStore } from './ledger'

const POLL_INTERVAL_MS = 60_000

const MOBILE_ROUTE_MAP: Record<string, string> = {
  '/': '/m/dashboard',
  '/dashboard': '/m/dashboard',
  '/assets': '/m/assets',
  '/holdings': '/m/holdings',
  '/transactions': '/m/transactions',
  '/daily-expenses': '/m/expenses',
  '/plans': '/m/plans',
  '/categories': '/m/categories',
  '/reports': '/m/reports',
  '/market': '/m/market',
  '/news': '/m/news',
  '/chat': '/m/chat',
  '/settings': '/m/settings',
  '/notifications': '/m/notifications',
  '/scheduler': '/m/settings',
  '/mcp': '/m/settings',
}

export function resolveNotificationActionPath(actionUrl: string, isMobile: boolean): string {
  if (!actionUrl || !actionUrl.startsWith('/') || actionUrl.startsWith('//')) {
    return ''
  }
  if (!isMobile) {
    return actionUrl
  }
  if (actionUrl.startsWith('/m/')) {
    return actionUrl
  }
  if (actionUrl.startsWith('/assets/')) {
    return `/m${actionUrl}`
  }
  const [pathOnly, query] = actionUrl.split('?')
  const mapped = MOBILE_ROUTE_MAP[pathOnly || ''] || '/m/dashboard'
  return query ? `${mapped}?${query}` : mapped
}

export const useNotificationStore = defineStore('notification', () => {
  const unreadCount = ref(0)
  const recentItems = ref<NotificationItem[]>([])
  const loadingRecent = ref(false)
  const drawerOpen = ref(false)

  let unreadSeq = 0
  let recentSeq = 0
  let pollTimer: ReturnType<typeof setInterval> | null = null
  let listenersBound = false

  function isAuthenticatedOnline(): boolean {
    try {
      const auth = useAuthStore()
      if (!auth.token) return false
    } catch {
      return false
    }
    if (typeof navigator !== 'undefined' && navigator.onLine === false) {
      return false
    }
    return true
  }

  function syncUnreadCount(count: number) {
    unreadSeq++
    unreadCount.value = Math.max(0, Number(count) || 0)
  }

  async function fetchUnreadCount() {
    if (!isAuthenticatedOnline()) return
    const seq = ++unreadSeq
    try {
      const res = await getUnreadCount()
      if (seq === unreadSeq) {
        unreadCount.value = Math.max(0, Number(res?.unread_count) || 0)
      }
    } catch {
      // keep previous unreadCount silently on transient network failures
    }
  }

  async function fetchRecent(unreadOnly = false) {
    if (!isAuthenticatedOnline()) return
    const seq = ++recentSeq
    loadingRecent.value = true
    try {
      const res = await listNotifications({ page: 1, pageSize: 12, unreadOnly })
      if (seq === recentSeq) {
        recentItems.value = res.list
        syncUnreadCount(res.unread_count)
      }
    } finally {
      if (seq === recentSeq) {
        loadingRecent.value = false
      }
    }
  }

  function handleVisibilityChange() {
    if (typeof document !== 'undefined' && document.visibilityState === 'visible') {
      void fetchUnreadCount()
    }
  }

  function handleOnline() {
    void fetchUnreadCount()
  }

  function startPolling() {
    void fetchUnreadCount()
    if (!pollTimer) {
      pollTimer = setInterval(() => {
        void fetchUnreadCount()
      }, POLL_INTERVAL_MS)
    }
    if (!listenersBound && typeof window !== 'undefined') {
      listenersBound = true
      if (typeof document !== 'undefined') {
        document.addEventListener('visibilitychange', handleVisibilityChange)
      }
      window.addEventListener('online', handleOnline)
    }
  }

  function stopPolling() {
    if (pollTimer) {
      clearInterval(pollTimer)
      pollTimer = null
    }
    if (listenersBound && typeof window !== 'undefined') {
      listenersBound = false
      if (typeof document !== 'undefined') {
        document.removeEventListener('visibilitychange', handleVisibilityChange)
      }
      window.removeEventListener('online', handleOnline)
    }
  }

  async function markRead(id: number, knownUnread = true) {
    const target = recentItems.value.find((item) => Number(item.id) === Number(id))
    const wasUnread = target ? !target.is_read : knownUnread
    const prevUnread = unreadCount.value

    if (target) {
      target.is_read = 1
    }
    if (wasUnread && unreadCount.value > 0) {
      unreadSeq++
      unreadCount.value -= 1
    }

    try {
      await markNotificationRead(id)
    } catch (err) {
      if (target && wasUnread) {
        target.is_read = 0
      }
      unreadSeq++
      unreadCount.value = prevUnread
      throw err
    }
  }

  async function markAllRead(params?: { category?: NotificationCategory | ''; ledgerId?: number }) {
    const prevItems = recentItems.value.map((it) => ({ ...it }))
    const prevUnread = unreadCount.value

    if (!params?.category && !(params?.ledgerId && params.ledgerId > 0)) {
      recentItems.value.forEach((it) => {
        it.is_read = 1
      })
      unreadSeq++
      unreadCount.value = 0
    }

    try {
      const res = await markAllNotificationsRead(params)
      await fetchUnreadCount()
      return res
    } catch (err) {
      recentItems.value = prevItems
      unreadSeq++
      unreadCount.value = prevUnread
      throw err
    }
  }

  async function remove(id: number, knownUnread = false) {
    const idx = recentItems.value.findIndex((item) => Number(item.id) === Number(id))
    const removed = idx >= 0 ? recentItems.value[idx] : undefined
    const wasUnread = removed ? !removed.is_read : knownUnread
    const prevUnread = unreadCount.value

    if (idx >= 0) {
      recentItems.value.splice(idx, 1)
    }
    if (wasUnread && unreadCount.value > 0) {
      unreadSeq++
      unreadCount.value -= 1
    }

    try {
      await deleteNotification(id)
    } catch (err) {
      if (removed && idx >= 0) {
        recentItems.value.splice(idx, 0, removed)
      }
      unreadSeq++
      unreadCount.value = prevUnread
      throw err
    }
  }

  async function clearRead(params?: { category?: NotificationCategory | ''; ledgerId?: number }) {
    const res = await clearReadNotifications(params)
    recentItems.value = recentItems.value.filter((it) => !it.is_read)
    await fetchUnreadCount()
    return res
  }

  async function openAndNavigate(item: NotificationItem, router: Router, isMobile = false) {
    if (!item.is_read) {
      try {
        await markRead(item.id, true)
        item.is_read = 1
      } catch {
        // non-blocking
      }
    }

    if (item.ledger_id && item.ledger_id > 0) {
      try {
        const ledgerStore = useLedgerStore()
        if (ledgerStore.currentLedgerId !== item.ledger_id) {
          ledgerStore.setCurrentLedger(item.ledger_id)
        }
      } catch {
        // ignore if store unavailable
      }
    }

    drawerOpen.value = false
    const targetPath = resolveNotificationActionPath(item.action_url, isMobile)
    if (targetPath) {
      await router.push(targetPath)
    }
  }

  function reset() {
    stopPolling()
    unreadSeq++
    recentSeq++
    unreadCount.value = 0
    recentItems.value = []
    loadingRecent.value = false
    drawerOpen.value = false
  }

  return {
    unreadCount,
    recentItems,
    loadingRecent,
    drawerOpen,
    syncUnreadCount,
    fetchUnreadCount,
    fetchRecent,
    startPolling,
    stopPolling,
    markRead,
    markAllRead,
    remove,
    clearRead,
    openAndNavigate,
    reset,
  }
})
