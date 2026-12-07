import http from '@/utils/http'
import type { ScheduledJob, JobRunLog, SchedulerDashboard, UserPushChannel } from '@/types'
import type { OaIdResult, OaSchedulerJobToggleResult } from '@/types/openapi.generated'

export interface JobPaginationResult {
  items: ScheduledJob[]
  total: number
  page: number
  page_size: number
}

export interface LogPaginationResult {
  items: JobRunLog[]
  total: number
  page: number
  page_size: number
}

export const toSchedulerFlag = (value: unknown): boolean =>
  value === true || value === 1 || value === '1' || value === 'true'

export const normalizeScheduledJob = (job: ScheduledJob): ScheduledJob => ({
  ...job,
  id: Number(job.id),
  user_id: Number(job.user_id),
  enabled: toSchedulerFlag(job.enabled),
  is_builtin: toSchedulerFlag(job.is_builtin),
  last_run_duration_ms:
    job.last_run_duration_ms !== undefined ? Number(job.last_run_duration_ms) : 0,
})

const normalizeJobRunLog = (log: JobRunLog): JobRunLog => ({
  ...log,
  id: Number(log.id),
  job_id: Number(log.job_id),
  user_id: Number(log.user_id),
  duration_ms: Number(log.duration_ms ?? 0),
})

export const schedulerApi = {
  getDashboard: () => http.get<SchedulerDashboard>('/scheduler/dashboard'),

  listJobs: async (page = 1, pageSize = 20, options?: { signal?: AbortSignal }) => {
    const res = await http.get<JobPaginationResult>(
      '/scheduler/jobs',
      options?.signal
        ? { params: { page, page_size: pageSize }, signal: options.signal }
        : { params: { page, page_size: pageSize } },
    )
    return {
      ...res,
      items: Array.isArray(res?.items) ? res.items.map(normalizeScheduledJob) : [],
      total: Number(res?.total ?? 0),
      page: Number(res?.page ?? page),
      page_size: Number(res?.page_size ?? pageSize),
    }
  },

  getJob: async (id: number) =>
    normalizeScheduledJob(await http.get<ScheduledJob>(`/scheduler/jobs/${id}`)),

  createJob: async (data: {
    name: string
    description?: string
    job_type: string
    trigger_type: string
    trigger_config?: string
    payload_config?: string
    delivery_channel?: string
    delivery_config?: string
  }) => normalizeScheduledJob(await http.post<ScheduledJob>('/scheduler/jobs', data)),

  updateJob: (
    id: number,
    data: {
      name?: string
      description?: string
      trigger_type?: string
      trigger_config?: string
      payload_config?: string
      delivery_channel?: string
      delivery_config?: string
    },
  ) => http.put<OaIdResult>(`/scheduler/jobs/${id}`, data),

  deleteJob: (id: number) => http.delete<OaIdResult>(`/scheduler/jobs/${id}`),

  toggleJob: (id: number, enabled: boolean) =>
    http.post<OaSchedulerJobToggleResult>(`/scheduler/jobs/${id}/toggle`, {
      enabled,
    }),

  runJob: (id: number) => http.post<{ message: string }>(`/scheduler/jobs/${id}/run`),

  listLogs: async (jobId = 0, page = 1, pageSize = 20, options?: { signal?: AbortSignal }) => {
    const res = await http.get<LogPaginationResult>(
      `/scheduler/jobs/${jobId}/logs`,
      options?.signal
        ? { params: { page, page_size: pageSize }, signal: options.signal }
        : { params: { page, page_size: pageSize } },
    )
    return {
      ...res,
      items: Array.isArray(res?.items) ? res.items.map(normalizeJobRunLog) : [],
      total: Number(res?.total ?? 0),
      page: Number(res?.page ?? page),
      page_size: Number(res?.page_size ?? pageSize),
    }
  },

  getChannel: () => http.get<UserPushChannel>('/scheduler/channel'),

  saveChannel: (data: {
    channel_type: string
    channel_name?: string
    webhook_url?: string
    secret_key?: string
  }) => http.put<{ message: string }>('/scheduler/channel', data),

  testChannel: (options?: { signal?: AbortSignal }) =>
    http.post<{ message: string }>('/scheduler/channel/test', undefined, {
      timeout: 20000,
      ...(options?.signal ? { signal: options.signal } : {}),
    }),
}
