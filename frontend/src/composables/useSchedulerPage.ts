import { ref, reactive, computed, onMounted, onBeforeUnmount } from 'vue'
import { getActivePinia } from 'pinia'
import { ElMessage, ElMessageBox } from 'element-plus'
import { schedulerApi } from '@/api/scheduler'
import { useAuthStore } from '@/stores/auth'
import { useNotificationStore } from '@/stores/notification'
import { classifyIlinkChannelStatus, getIlinkStatusLabel } from '@/utils/ilink-channel'
import { extractErrorMessage } from '@/utils/error-i18n'
import type { ScheduledJob, SchedulerDashboard, ChannelType, DeliveryChannel } from '@/types'
import type ChannelConfigDialog from '@/components/scheduler/ChannelConfigDialog.vue'
import type JobDialog from '@/components/scheduler/JobDialog.vue'
import type JobLogDrawer from '@/components/scheduler/JobLogDrawer.vue'

export const formatChannelType = (type?: ChannelType) => {
  switch (type) {
    case 'serverchan':
      return 'Server酱 (Turbo版)'
    case 'pushdeer':
      return 'PushDeer 微信/APP'
    case 'wechat_work':
      return '企业微信群机器人'
    case 'webhook':
      return '通用 HTTP Webhook'
    case 'wechat_ilink':
      return '微信 iLink 机器人'
    default:
      return '尚未配置通知通道'
  }
}

export const formatTriggerConfig = (job: ScheduledJob) => {
  if (job.trigger_type === 'market_event') {
    try {
      const cfg = JSON.parse(job.trigger_config || '{}')
      if (cfg.event_name === 'daily_summary_event') return '每日收盘盘后事件'
      if (cfg.event_name === 'price_spike_alert') return '标的异动波动预警'
      if (cfg.event_name === 'dca_execution_event') return '定投划转事件'
      return `事件: ${cfg.event_name}`
    } catch {
      return '市场事件触发'
    }
  }

  try {
    const cfg = JSON.parse(job.trigger_config || '{}')
    const expr = cfg.cron || cfg.cron_expr || ''
    if (expr === '0 8 * * *') return '每天早晨 08:00'
    if (expr === '0 18 * * 1-5') return '工作日收盘 18:00'
    if (expr === '0 21 * * *') return '每天晚间 21:00'
    if (expr === '0 9 * * 1') return '每周一早晨 09:00'
    return 'Cron 定时调度'
  } catch {
    return '定时调度'
  }
}

export const parseCronExpr = (cfgStr?: string) => {
  try {
    const cfg = JSON.parse(cfgStr || '{}')
    return cfg.cron || cfg.cron_expr || ''
  } catch {
    return ''
  }
}

export const formatDeliveryChannel = (ch: DeliveryChannel) => {
  switch (ch) {
    case 'user_default':
      return '个人微信'
    case 'silent_db':
      return '仅静默记录'
    case 'custom_webhook':
      return '专属 Webhook'
    default:
      return ch
  }
}

export const getDeliveryTagType = (ch: DeliveryChannel) => {
  switch (ch) {
    case 'user_default':
      return 'success'
    case 'silent_db':
      return 'info'
    case 'custom_webhook':
      return 'warning'
    default:
      return 'info'
  }
}

const isTruthySchedulerFlag = (value: unknown): boolean =>
  value === true || value === 1 || value === '1' || value === 'true'

export const isBuiltinScheduledJob = (job: Pick<ScheduledJob, 'is_builtin' | 'job_type'>) =>
  isTruthySchedulerFlag(job.is_builtin) || job.job_type === 'system_builtin'

export const canOperateScheduledJob = (
  job: Pick<ScheduledJob, 'is_builtin' | 'job_type'>,
  isAdmin: boolean,
) => !isBuiltinScheduledJob(job) || isAdmin

export const canDeleteScheduledJob = (job: Pick<ScheduledJob, 'is_builtin' | 'job_type'>) =>
  !isBuiltinScheduledJob(job)

export function useSchedulerPage() {
  const isAdmin = computed(() => (getActivePinia() ? useAuthStore().isAdmin : false))
  const canOperateJob = (job: ScheduledJob) => canOperateScheduledJob(job, isAdmin.value)
  const canDeleteJob = (job: ScheduledJob) => canDeleteScheduledJob(job)
  const loading = ref(false)
  const refreshing = ref(false)
  const dashboard = ref<SchedulerDashboard | null>(null)
  const jobs = ref<ScheduledJob[]>([])

  const searchQuery = ref('')
  const selectedType = ref('all')
  const enabledOnly = ref(false)
  const currentPage = ref(1)
  const pageSize = ref(20)
  const jobsTotal = ref(0)

  const togglingIds = reactive(new Set<number>())
  const runningIds = reactive(new Set<number>())
  const deletingIds = reactive(new Set<number>())
  let jobsReqSeq = 0
  let runRefreshTimer: ReturnType<typeof setTimeout> | null = null
  let isUnmounted = false

  const channelDialogRef = ref<InstanceType<typeof ChannelConfigDialog>>()
  const jobDialogRef = ref<InstanceType<typeof JobDialog>>()
  const logDrawerRef = ref<InstanceType<typeof JobLogDrawer>>()

  const ilinkChannelReadiness = computed(() => {
    const ch = dashboard.value?.push_channel
    if (!ch || ch.channel_type !== 'wechat_ilink') return null
    return classifyIlinkChannelStatus(ch.ilink_status)
  })

  const pushChannelTagType = computed<'success' | 'warning' | 'danger'>(() => {
    const ch = dashboard.value?.push_channel
    if (!ch || !ch.is_active) return 'danger'
    if (ch.channel_type === 'wechat_ilink' && ilinkChannelReadiness.value) {
      return ilinkChannelReadiness.value.level
    }
    return 'success'
  })

  const pushChannelTagLabel = computed(() => {
    const ch = dashboard.value?.push_channel
    if (!ch || !ch.is_active) return '已停用'
    if (ch.channel_type === 'wechat_ilink' && ilinkChannelReadiness.value) {
      return ilinkChannelReadiness.value.reason === 'not_bound'
        ? '未绑定'
        : getIlinkStatusLabel(ilinkChannelReadiness.value.reason)
    }
    return '已激活'
  })

  const filteredJobs = computed(() => {
    return jobs.value.filter((job) => {
      if (enabledOnly.value && !job.enabled) return false
      if (selectedType.value === 'system_builtin') {
        if (!isBuiltinScheduledJob(job)) return false
      } else if (selectedType.value === 'custom') {
        if (isBuiltinScheduledJob(job)) return false
      } else if (selectedType.value === 'ai_prompt') {
        if (job.job_type !== 'ai_prompt' || isBuiltinScheduledJob(job)) return false
      } else if (selectedType.value === 'structured_report') {
        if (job.job_type !== 'structured_report' || isBuiltinScheduledJob(job)) return false
      }
      if (searchQuery.value.trim()) {
        const q = searchQuery.value.trim().toLowerCase()
        const matchName = job.name.toLowerCase().includes(q)
        const matchDesc = (job.description || '').toLowerCase().includes(q)
        const matchTrig = (job.trigger_config || '').toLowerCase().includes(q)
        if (!matchName && !matchDesc && !matchTrig) return false
      }
      return true
    })
  })

  const enabledJobsCount = computed(() => jobs.value.filter((j) => Boolean(j.enabled)).length)
  const builtinJobsCount = computed(() => jobs.value.filter((j) => isBuiltinScheduledJob(j)).length)
  const customJobsCount = computed(() => jobs.value.filter((j) => !isBuiltinScheduledJob(j)).length)

  const fetchDashboard = async () => {
    try {
      const res = await schedulerApi.getDashboard()
      dashboard.value = res
    } catch (err: unknown) {
      console.error('Failed to fetch scheduler dashboard:', err)
    }
  }

  const fetchJobs = async () => {
    const reqId = ++jobsReqSeq
    loading.value = true
    try {
      const res = await schedulerApi.listJobs(currentPage.value, pageSize.value)
      if (isUnmounted || reqId !== jobsReqSeq) return
      jobs.value = res.items || []
      jobsTotal.value = typeof res.total === 'number' ? res.total : jobs.value.length
    } catch (err: unknown) {
      if (isUnmounted || reqId !== jobsReqSeq) return
      ElMessage.error(extractErrorMessage(err, '获取定时任务列表失败'))
    } finally {
      if (!isUnmounted && reqId === jobsReqSeq) {
        loading.value = false
      }
    }
  }

  const handlePageSizeChange = () => {
    currentPage.value = 1
    fetchJobs()
  }

  const refreshAll = async () => {
    if (isUnmounted) return
    refreshing.value = true
    try {
      await Promise.all([fetchDashboard(), fetchJobs()])
    } finally {
      if (!isUnmounted) {
        refreshing.value = false
      }
    }
  }

  const openChannelDialog = () => {
    channelDialogRef.value?.open()
  }

  const openCreateJob = () => {
    jobDialogRef.value?.open()
  }

  const openEditJob = (job: ScheduledJob) => {
    if (!canOperateJob(job)) {
      ElMessage.warning('系统内置任务仅管理员可操作')
      return
    }
    jobDialogRef.value?.open(job)
  }

  const openLogs = (job: ScheduledJob) => {
    logDrawerRef.value?.open(job)
  }

  const handleToggle = async (job: ScheduledJob, newEnabled: boolean) => {
    if (!canOperateJob(job)) {
      ElMessage.warning('系统内置任务仅管理员可操作')
      return
    }
    if (togglingIds.has(job.id)) return
    togglingIds.add(job.id)
    try {
      await schedulerApi.toggleJob(job.id, newEnabled)
      job.enabled = newEnabled
      ElMessage.success(newEnabled ? `任务「${job.name}」已启用` : `任务「${job.name}」已停用`)
      await fetchDashboard()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '修改任务状态失败'))
    } finally {
      togglingIds.delete(job.id)
    }
  }

  const handleRunNow = async (job: ScheduledJob) => {
    if (!canOperateJob(job)) {
      ElMessage.warning('系统内置任务仅管理员可操作')
      return
    }
    if (runningIds.has(job.id)) return
    runningIds.add(job.id)
    try {
      const res = await schedulerApi.runJob(job.id)
      ElMessage.success(res?.message || `任务「${job.name}」已触发后台执行，稍后可在日志中查收结果`)
      if (runRefreshTimer) clearTimeout(runRefreshTimer)
      runRefreshTimer = setTimeout(() => {
        if (!isUnmounted) {
          refreshAll()
          try {
            void useNotificationStore().fetchUnreadCount()
          } catch {
            // ignore if Pinia is inactive in unit tests
          }
        }
      }, 1500)
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '触发任务失败'))
    } finally {
      runningIds.delete(job.id)
    }
  }

  const handleDelete = async (job: ScheduledJob) => {
    if (deletingIds.has(job.id)) return
    if (isBuiltinScheduledJob(job)) {
      ElMessage.warning('系统内置任务不可删除，如不需要可将其停用')
      return
    }
    try {
      await ElMessageBox.confirm(
        `确定删除定时任务「${job.name}」吗？历史运行日志将一并清理。`,
        '删除确认',
        {
          type: 'warning',
          confirmButtonText: '确定删除',
          cancelButtonText: '取消',
          confirmButtonClass: 'el-button--danger',
        },
      )
    } catch {
      return
    }
    deletingIds.add(job.id)
    try {
      await schedulerApi.deleteJob(job.id)
      ElMessage.success(`任务「${job.name}」已删除`)
      await refreshAll()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '删除失败'))
    } finally {
      deletingIds.delete(job.id)
    }
  }

  onMounted(() => {
    isUnmounted = false
    refreshAll()
  })

  onBeforeUnmount(() => {
    isUnmounted = true
    if (runRefreshTimer) {
      clearTimeout(runRefreshTimer)
      runRefreshTimer = null
    }
  })

  return {
    loading,
    refreshing,
    isAdmin,
    canOperateJob,
    canDeleteJob,
    dashboard,
    searchQuery,
    selectedType,
    enabledOnly,
    currentPage,
    pageSize,
    jobsTotal,
    togglingIds,
    runningIds,
    deletingIds,
    channelDialogRef,
    jobDialogRef,
    logDrawerRef,
    pushChannelTagType,
    pushChannelTagLabel,
    filteredJobs,
    enabledJobsCount,
    builtinJobsCount,
    customJobsCount,
    fetchDashboard,
    fetchJobs,
    handlePageSizeChange,
    refreshAll,
    openChannelDialog,
    openCreateJob,
    openEditJob,
    openLogs,
    handleToggle,
    handleRunNow,
    handleDelete,
  }
}
