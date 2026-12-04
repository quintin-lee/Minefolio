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
  linked_entity_type?: string
  linked_entity_id?: number
  stale_reason?: string
  archive_reason?: string
  merged_into_id?: number
  created_at: string
  updated_at: string
}

export interface AiMemoryConsolidateResult {
  checked_count: number
  decayed_count: number
  candidate_expired_count: number
  merged_clusters: number
  merged_archived_count: number
  archived_ids: number[]
  merges: {
    primary_id: number
    primary_title: string
    archived_ids: number[]
    mode: string
  }[]
}

export interface AiMemoryStatusCounts {
  active: number
  candidate: number
  archived: number
}

export interface AiMemoryListResp {
  total: number
  counts?: AiMemoryStatusCounts
  memories: AiUserMemory[]
}

export interface AiMemoryBatchResult {
  action: string
  succeeded: number
  failed: number
  failed_ids: number[]
}

export interface AiMemoryStaleResult {
  checked_count: number
  stale_count: number
  stale_memories: {
    id: number
    title: string
    linked_entity_type: string
    linked_entity_id: number
    stale_reason: string
  }[]
  cold_count: number
  cold_memory_ids: number[]
  cold_memories: { id: number; title: string; age_days: number }[]
}

export interface AiMemoryImportResult {
  created: number
  updated: number
  skipped: number
  failed: number
  errors: string[]
}

export interface AiMemoryCreatePayload {
  ledger_id?: number
  kind: AiMemoryKind
  memory_key?: string
  title?: string
  content: string
  pinned?: boolean
  enabled?: boolean
  locked?: boolean
  expires_at?: string | null
  linked_entity_type?: string | null
  linked_entity_id?: number | null
}

export type AiMemoryUpdatePayload = Partial<{
  ledger_id: number
  kind: AiMemoryKind
  title: string
  content: string
  pinned: boolean
  enabled: boolean
  locked: boolean
  status: string
  expires_at: string | null
  linked_entity_type: string | null
  linked_entity_id: number | null
}>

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
  failed_outbox?: number
  privacy_blocked?: boolean
  dimension_mismatch?: boolean
  collection_dim?: number
  expected_dim?: number
  stale_model_count?: number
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
    http.get<AiMemoryListResp>('/ai/memories', {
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

  createMemory: (payload: AiMemoryCreatePayload) =>
    http.post<AiUserMemory>('/ai/memories', payload),

  updateMemory: (id: number, payload: AiMemoryUpdatePayload) =>
    http.put<AiUserMemory>(`/ai/memories/${id}`, payload),

  deleteMemory: (id: number) => http.delete<{ deleted: number }>(`/ai/memories/${id}`),

  approveMemory: (id: number) => http.post<AiUserMemory>(`/ai/memories/${id}/approve`, {}),

  restoreMemory: (id: number) => http.post<AiUserMemory>(`/ai/memories/${id}/restore`, {}),

  batchMemories: (
    ids: number[],
    action: 'approve' | 'restore' | 'archive' | 'delete' | 'enable' | 'disable' | 'lock' | 'unlock',
  ) => http.post<AiMemoryBatchResult>('/ai/memories/batch', { ids, action }),

  exportMemoriesJson: () =>
    http.get<{ version: number; exported_at: string; count: number; memories: AiUserMemory[] }>(
      '/ai/memories/export',
      { params: { format: 'json' } },
    ),

  exportMemoriesMarkdown: () =>
    http.get<Blob>('/ai/memories/export', {
      params: { format: 'markdown' },
      responseType: 'blob',
    }),

  importMemories: (
    memories: Partial<AiUserMemory>[],
    conflict_mode: 'skip' | 'overwrite' = 'overwrite',
  ) => http.post<AiMemoryImportResult>('/ai/memories/import', { memories, conflict_mode }),

  distillSession: (sessionId: number) =>
    http.post<{ queued: boolean; session_id: number }>('/ai/memories/distill', {
      session_id: sessionId,
    }),

  checkStaleMemories: () => http.post<AiMemoryStaleResult>('/ai/memories/check-stale', {}),

  consolidateMemories: (dryRun = false) =>
    http.post<AiMemoryConsolidateResult>(
      '/ai/memories/consolidate',
      { dry_run: dryRun },
      { timeout: 60000 },
    ),

  getVectorStatus: () => http.get<AiMemoryVectorStatus>('/ai/memories/vector/status'),

  triggerVectorReindex: () => http.post<{ queued: number }>('/ai/memories/vector/reindex', {}),

  retryFailedVectorOutbox: () =>
    http.post<{ retried: number }>('/ai/memories/vector/retry-failed', {}),

  resetVectorCollection: () =>
    http.post<{ reset: boolean; queued: number }>('/ai/memories/vector/reset-collection', {}),

  testVectorConnection: (vector?: Record<string, unknown>) =>
    http.post<AiMemoryVectorTestResult>('/ai/memories/vector/test', vector ? { vector } : {}, {
      timeout: 25000,
    }),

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
