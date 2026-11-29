import http from '@/utils/http'
import type { AiPageContext } from '@/stores/copilot'

export type InsightSeverity = 'critical' | 'warning' | 'info'

export interface InsightCopilotAction {
  label: string
  mode: 'send' | 'workflow'
  prompt?: string
  workflow_id?: string
  workflow_params?: Record<string, unknown>
  page_context?: AiPageContext
}

export interface InsightItem {
  fingerprint: string
  rule_code: string
  severity: InsightSeverity
  category: string
  title: string
  summary: string
  metric_label: string
  metric_value: string
  is_amount_sensitive: boolean
  action_link: string
  copilot_action: InsightCopilotAction
}

export interface InsightsResponse {
  items: InsightItem[]
  total_evaluated: number
  dismissed_count: number
  evaluated_at: string
}

export interface InsightPushPref {
  enabled: boolean
  min_severity: 'warning' | 'critical'
  last_push_date?: string
}

export const insightsApi = {
  getInsights: () => http.get<InsightsResponse>('/ai/insights'),

  dismissInsight: (fingerprint: string, days: number) =>
    http.post<{ fingerprint: string; snooze_until: string }>('/ai/insights/dismiss', {
      fingerprint,
      days,
    }),

  restoreInsights: (fingerprint?: string) =>
    http.delete<{ restored: number }>('/ai/insights/dismiss', {
      params: fingerprint ? { fingerprint } : undefined,
    }),

  getPushPref: () => http.get<InsightPushPref>('/ai/insights/push-pref'),

  updatePushPref: (payload: { enabled: boolean; min_severity: 'warning' | 'critical' }) =>
    http.put<InsightPushPref>('/ai/insights/push-pref', payload),
}
