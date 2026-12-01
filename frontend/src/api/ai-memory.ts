import http from '@/utils/http'

export type AiMemoryKind = 'profile' | 'preference' | 'rule' | 'fact'

export interface AiUserMemory {
  id: number
  user_id: number
  ledger_id: number
  kind: AiMemoryKind
  memory_key: string
  title: string
  content: string
  source: 'user' | 'ai'
  pinned: number | boolean
  enabled: number | boolean
  created_at: string
  updated_at: string
}

export interface MonthlyBudget {
  id: number
  user_id: number
  ledger_id: number
  category_id: number
  category_name: string
  monthly_limit: number
  alert_threshold_pct: number
  note: string
  created_at: string
  updated_at: string
}

export const aiMemoryApi = {
  listMemories: (params?: {
    ledger_id?: number
    kind?: AiMemoryKind
    include_disabled?: boolean
  }) =>
    http.get<{ total: number; memories: AiUserMemory[] }>('/ai/memories', {
      params: params
        ? {
            ...(params.ledger_id !== undefined ? { ledger_id: params.ledger_id } : {}),
            ...(params.kind ? { kind: params.kind } : {}),
            ...(params.include_disabled !== undefined
              ? { include_disabled: params.include_disabled ? 1 : 0 }
              : {}),
          }
        : undefined,
    }),

  createMemory: (payload: {
    ledger_id?: number
    kind: AiMemoryKind
    memory_key?: string
    title?: string
    content: string
    pinned?: boolean
    enabled?: boolean
  }) => http.post<AiUserMemory>('/ai/memories', payload),

  updateMemory: (
    id: number,
    payload: Partial<{
      kind: AiMemoryKind
      title: string
      content: string
      pinned: boolean
      enabled: boolean
    }>,
  ) => http.put<AiUserMemory>(`/ai/memories/${id}`, payload),

  deleteMemory: (id: number) => http.delete<{ deleted: number }>(`/ai/memories/${id}`),

  listBudgets: (ledgerId?: number) =>
    http.get<{ ledger_id: number; budgets: MonthlyBudget[] }>('/budgets', {
      params: ledgerId !== undefined ? { ledger_id: ledgerId } : undefined,
      ...(ledgerId !== undefined && ledgerId > 0
        ? { headers: { 'X-Ledger-Id': String(ledgerId) } }
        : {}),
    }),

  upsertBudget: (payload: {
    ledger_id?: number
    category_id: number
    monthly_limit: number
    alert_threshold_pct?: number
    note?: string
  }) => http.put<MonthlyBudget>('/budgets', payload),

  deleteBudget: (id: number) => http.delete<{ deleted: number }>(`/budgets/${id}`),
}
