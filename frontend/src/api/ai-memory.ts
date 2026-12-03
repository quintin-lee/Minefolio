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
  status?: string
  locked?: number | boolean
  expires_at?: string | null
  source_session_id?: number
  hit_count?: number
  last_hit_at?: string | null
  embedding_model?: string
  embedding_dim?: number
  created_at: string
  updated_at: string
}

export interface AiMemoryVectorStatus {
  enabled: boolean
  driver: string
  collection: string
  healthy: boolean
  health_error: string
  embedding_configured: boolean
  embedding_is_local: boolean
  embedding_model: string
  active_memories: number
  indexed_memories: number
  pending_outbox: number
}

export interface AiMemoryVectorTestResult {
  qdrant_ok: boolean
  qdrant_error: string
  embedding_ok: boolean
  embedding_error: string
  embedding_dim: number
  embedding_is_local: boolean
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
    source?: 'user' | 'ai'
    status?: string
    include_disabled?: boolean
    include_expired?: boolean
  }) =>
    http.get<{ total: number; memories: AiUserMemory[] }>('/ai/memories', {
      params: params
        ? {
            ...(params.ledger_id !== undefined ? { ledger_id: params.ledger_id } : {}),
            ...(params.kind ? { kind: params.kind } : {}),
            ...(params.source ? { source: params.source } : {}),
            ...(params.status ? { status: params.status } : {}),
            ...(params.include_disabled !== undefined
              ? { include_disabled: params.include_disabled ? 1 : 0 }
              : {}),
            ...(params.include_expired !== undefined
              ? { include_expired: params.include_expired ? 1 : 0 }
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
    locked?: boolean
    expires_at?: string | null
  }) => http.post<AiUserMemory>('/ai/memories', payload),

  updateMemory: (
    id: number,
    payload: Partial<{
      ledger_id: number
      kind: AiMemoryKind
      title: string
      content: string
      pinned: boolean
      enabled: boolean
      locked: boolean
      status: string
      expires_at: string | null
    }>,
  ) => http.put<AiUserMemory>(`/ai/memories/${id}`, payload),

  deleteMemory: (id: number) => http.delete<{ deleted: number }>(`/ai/memories/${id}`),

  getVectorStatus: () => http.get<AiMemoryVectorStatus>('/ai/memories/vector/status'),

  triggerVectorReindex: () => http.post<{ queued: number }>('/ai/memories/vector/reindex', {}),

  testVectorConnection: (vector?: Record<string, unknown>) =>
    http.post<AiMemoryVectorTestResult>('/ai/memories/vector/test', vector ? { vector } : {}),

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
