import http from '@/utils/http'
import type {
  NotificationCategory,
  NotificationItem,
  NotificationListResponse,
  NotificationSeverity,
} from '@/types'
import type { OaNotificationItem } from '@/types/openapi.generated'

export function parseNotificationIsRead(val: unknown): 0 | 1 {
  if (typeof val === 'boolean') return val ? 1 : 0
  if (typeof val === 'number') return val !== 0 && !Number.isNaN(val) ? 1 : 0
  if (typeof val === 'string') {
    const s = val.trim().toLowerCase()
    if (!s || s === '0' || s === 'false' || s === 'f') return 0
    if (s === '1' || s === 'true' || s === 't') return 1
    const n = Number(s)
    return Number.isFinite(n) && n !== 0 ? 1 : 0
  }
  return 0
}

export function normalizeNotificationItem(
  raw: (Partial<NotificationItem> | Partial<OaNotificationItem>) & Record<string, unknown>,
): NotificationItem {
  return {
    id: Number(raw.id) || 0,
    user_id: Number(raw.user_id) || 0,
    ledger_id: Number(raw.ledger_id) || 0,
    ledger_name: typeof raw.ledger_name === 'string' ? raw.ledger_name : '',
    category: (typeof raw.category === 'string' && raw.category
      ? raw.category
      : 'system') as NotificationCategory,
    severity: (typeof raw.severity === 'string' && raw.severity
      ? raw.severity
      : 'info') as NotificationSeverity,
    title: typeof raw.title === 'string' ? raw.title : '',
    content: typeof raw.content === 'string' ? raw.content : '',
    action_url: typeof raw.action_url === 'string' ? raw.action_url : '',
    is_read: parseNotificationIsRead(raw.is_read),
    read_at: typeof raw.read_at === 'string' && raw.read_at ? raw.read_at : null,
    created_at: typeof raw.created_at === 'string' ? raw.created_at : '',
  }
}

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
  const rawList = Array.isArray(res?.list) ? res.list : []
  const list = rawList.map((item) =>
    normalizeNotificationItem(item as Partial<NotificationItem> & Record<string, unknown>),
  )
  const totalNum = Number(res?.total)
  const pageNum = Number(res?.page)
  const pageSizeNum = Number(res?.page_size)
  return {
    list,
    total: Number.isFinite(totalNum) ? totalNum : list.length,
    page: Number.isFinite(pageNum) && pageNum > 0 ? pageNum : (params.page ?? 1),
    page_size:
      Number.isFinite(pageSizeNum) && pageSizeNum > 0 ? pageSizeNum : (params.pageSize ?? 20),
    unread_count: Math.max(0, Number(res?.unread_count) || 0),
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
  const res = await http.get<{ unread_count: number }>('/notifications/unread-count', {
    params: query,
    signal: options?.signal,
  })
  return { unread_count: Math.max(0, Number(res?.unread_count) || 0) }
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
