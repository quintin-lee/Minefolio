import http from '@/utils/http'
import type { NotificationCategory, NotificationListResponse } from '@/types'

export interface ListNotificationsParams {
  page?: number
  pageSize?: number
  unreadOnly?: boolean
  category?: NotificationCategory | ''
  ledgerId?: number
}

export async function listNotifications(
  params: ListNotificationsParams = {},
  options?: { signal?: AbortSignal },
): Promise<NotificationListResponse> {
  const query: Record<string, string | number> = {
    page: params.page ?? 1,
    page_size: params.pageSize ?? 20,
  }
  if (params.unreadOnly) {
    query.unread_only = 1
  }
  if (params.category) {
    query.category = params.category
  }
  if (params.ledgerId && params.ledgerId > 0) {
    query.ledger_id = params.ledgerId
  }
  const res = await http.get<NotificationListResponse>('/notifications', {
    params: query,
    signal: options?.signal,
  })
  const list = Array.isArray(res?.list) ? res.list : []
  return {
    list,
    total: typeof res?.total === 'number' ? res.total : list.length,
    page: typeof res?.page === 'number' ? res.page : (params.page ?? 1),
    page_size: typeof res?.page_size === 'number' ? res.page_size : (params.pageSize ?? 20),
    unread_count: typeof res?.unread_count === 'number' ? res.unread_count : 0,
  }
}

export async function getUnreadCount(
  ledgerId?: number,
  options?: { signal?: AbortSignal },
): Promise<{ unread_count: number }> {
  const query: Record<string, number> = {}
  if (ledgerId && ledgerId > 0) {
    query.ledger_id = ledgerId
  }
  return http.get<{ unread_count: number }>('/notifications/unread-count', {
    params: query,
    signal: options?.signal,
  })
}

export async function markNotificationRead(id: number): Promise<{ id: number; is_read: number }> {
  return http.post<{ id: number; is_read: number }>(`/notifications/${id}/read`)
}

export async function markAllNotificationsRead(params?: {
  category?: NotificationCategory | ''
  ledgerId?: number
}): Promise<{ updated: number }> {
  const payload: Record<string, string | number> = {}
  if (params?.category) {
    payload.category = params.category
  }
  if (params?.ledgerId && params.ledgerId > 0) {
    payload.ledger_id = params.ledgerId
  }
  return http.post<{ updated: number }>('/notifications/read-all', payload)
}

export async function deleteNotification(id: number): Promise<{ deleted: boolean; id: number }> {
  return http.delete<{ deleted: boolean; id: number }>(`/notifications/${id}`)
}

export async function clearReadNotifications(params?: {
  category?: NotificationCategory | ''
  ledgerId?: number
}): Promise<{ deleted: number }> {
  const query: Record<string, string | number> = {}
  if (params?.category) {
    query.category = params.category
  }
  if (params?.ledgerId && params.ledgerId > 0) {
    query.ledger_id = params.ledgerId
  }
  return http.delete<{ deleted: number }>('/notifications/read', { params: query })
}
