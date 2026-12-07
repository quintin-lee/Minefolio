import { computed, onBeforeUnmount, onMounted, ref, type Ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { dcaApi } from '@/api/dca'
import { cashflowApi } from '@/api/cashflow'
import { assetsApi } from '@/api/assets'
import { extractErrorMessage } from '@/utils/error-i18n'
import type {
  Asset,
  CashflowSchedule,
  DcaExecution,
  DcaPlan,
  DcaPlanSummary,
  PageResult,
} from '@/types'

const NARROW_TABLE_QUERY = '(max-width: 960px)'

export function formatPlanNumber(num: number) {
  return Number(num || 0).toLocaleString('zh-CN', {
    minimumFractionDigits: 2,
    maximumFractionDigits: 2,
  })
}

export function formatDcaFrequency(freq: string, dop: number) {
  const day = Number(dop) || 0
  if (freq === 'weekly') {
    const weekday = ['一', '二', '三', '四', '五', '六', '日'][day - 1] || '一'
    return `每周周${weekday}`
  }
  if (freq === 'biweekly') {
    const weekday = ['一', '二', '三', '四', '五', '六', '日'][day - 1] || '一'
    return `每双周周${weekday}`
  }
  return day > 0 ? `每月 ${day} 号` : '每月 1 号'
}

export function formatCashflowFreq(freq: string) {
  const map: Record<string, string> = {
    once: '单次',
    monthly: '每月',
    quarterly: '每季',
    semi_annual: '每半年',
    annual: '每年',
  }
  return map[freq] || freq
}

export function usePlansPage(options: {
  dcaDialogRef: Ref<{ open: (plan?: DcaPlan) => void } | null>
  scheduleDialogRef: Ref<{ open: (sch?: CashflowSchedule) => void } | null>
  calendarRef: Ref<{ reload: () => void } | null>
}) {
  const { dcaDialogRef, scheduleDialogRef, calendarRef } = options

  const isNarrowTable = ref(
    typeof window !== 'undefined' && typeof window.matchMedia === 'function'
      ? window.matchMedia(NARROW_TABLE_QUERY).matches
      : false,
  )
  let narrowMediaQuery: MediaQueryList | null = null
  const handleNarrowTableChange = (e: MediaQueryListEvent) => {
    isNarrowTable.value = e.matches
  }

  const activeTab = ref<'dca' | 'recurring' | 'calendar'>('dca')
  const allAssets = ref<Asset[]>([])
  const dcaPlans = ref<DcaPlan[]>([])
  const dcaPage = ref(1)
  const dcaPageSize = ref(20)
  const dcaTotal = ref(0)
  const dcaStatus = ref('')
  const dcaSummary = ref<DcaPlanSummary | null>(null)

  const pendingExecutions = ref<DcaExecution[]>([])
  const schedules = ref<CashflowSchedule[]>([])
  const schedulePage = ref(1)
  const schedulePageSize = ref(20)
  const scheduleTotal = ref(0)
  const confirmingId = ref<number | null>(null)
  const scheduleDrawerVisible = ref(false)
  const historyDialogVisible = ref(false)
  const selectedPlan = ref<DcaPlan | null>(null)
  const planExecutions = ref<DcaExecution[]>([])

  const loading = ref(false)
  const skippingId = ref<number | null>(null)
  const togglingPlanId = ref<number | null>(null)
  let plansReqSeq = 0
  let schedulesReqSeq = 0
  let dataReqSeq = 0
  let execHistoryReqSeq = 0
  let isUnmounted = false

  const activePlanCount = computed(() =>
    dcaSummary.value
      ? dcaSummary.value.active_count
      : dcaPlans.value.filter((p) => p.status === 'active').length,
  )

  const totalDcaInvested = computed(() =>
    dcaSummary.value
      ? dcaSummary.value.total_invested
      : dcaPlans.value.reduce((sum, p) => sum + (p.total_invested_amount || 0), 0),
  )

  const totalDcaCurrentValue = computed(() =>
    dcaSummary.value
      ? dcaSummary.value.total_current_value
      : dcaPlans.value.reduce((sum, p) => sum + (p.target_current_value || 0), 0),
  )

  const totalDcaPnl = computed(() =>
    dcaSummary.value
      ? dcaSummary.value.total_pnl
      : totalDcaCurrentValue.value - totalDcaInvested.value,
  )

  const totalDcaPnlPct = computed(() =>
    dcaSummary.value
      ? dcaSummary.value.total_pnl_pct
      : totalDcaInvested.value > 0
        ? (totalDcaPnl.value / totalDcaInvested.value) * 100
        : 0,
  )

  async function loadPlans() {
    const reqId = ++plansReqSeq
    loading.value = true
    try {
      const res = await dcaApi.listPlans({
        page: dcaPage.value,
        page_size: dcaPageSize.value,
        status: dcaStatus.value || undefined,
      })
      if (isUnmounted || reqId !== plansReqSeq) return
      if (Array.isArray(res)) {
        dcaPlans.value = res
        dcaTotal.value = res.length
      } else {
        dcaPlans.value = res?.list || []
        dcaTotal.value = res?.total || 0
        if (res?.summary) dcaSummary.value = res.summary
      }
    } catch (err) {
      if (!isUnmounted && reqId === plansReqSeq) {
        console.error('[Plans] loadPlans failed:', err)
      }
    } finally {
      if (!isUnmounted && reqId === plansReqSeq) loading.value = false
    }
  }

  function handleDcaSizeChange() {
    dcaPage.value = 1
    loadPlans()
  }

  function handleDcaStatusChange() {
    dcaPage.value = 1
    loadPlans()
  }

  async function loadSchedules() {
    const reqId = ++schedulesReqSeq
    try {
      const res: PageResult<CashflowSchedule> | CashflowSchedule[] =
        await cashflowApi.listSchedules({
          page: schedulePage.value,
          page_size: schedulePageSize.value,
        })
      if (isUnmounted || reqId !== schedulesReqSeq) return
      const list: CashflowSchedule[] = Array.isArray(res)
        ? res
        : Array.isArray(res?.list)
          ? res.list
          : []
      const srvTotal = Array.isArray(res)
        ? res.length
        : typeof res?.total === 'number'
          ? res.total
          : list.length
      schedules.value = list
      scheduleTotal.value = srvTotal
    } catch (err) {
      if (!isUnmounted && reqId === schedulesReqSeq) {
        console.error('[Plans] loadSchedules failed:', err)
      }
    }
  }

  function handleScheduleSizeChange() {
    schedulePage.value = 1
    loadSchedules()
  }

  async function loadData() {
    const reqId = ++dataReqSeq
    loading.value = true
    try {
      const [assetsRes, plansRes, pendingRes, schedulesRes] = await Promise.allSettled([
        assetsApi.list({ page: 1, page_size: 500 }),
        dcaApi.listPlans({
          page: dcaPage.value,
          page_size: dcaPageSize.value,
          status: dcaStatus.value || undefined,
        }),
        dcaApi.listPendingExecutions(),
        cashflowApi.listSchedules({
          page: schedulePage.value,
          page_size: schedulePageSize.value,
        }),
      ])
      if (isUnmounted || reqId !== dataReqSeq) return

      if (assetsRes.status === 'fulfilled') allAssets.value = assetsRes.value.list || []
      if (plansRes.status === 'fulfilled') {
        const res = plansRes.value
        if (Array.isArray(res)) {
          dcaPlans.value = res
          dcaTotal.value = res.length
        } else {
          dcaPlans.value = res?.list || []
          dcaTotal.value = res?.total || 0
          if (res?.summary) dcaSummary.value = res.summary
        }
      }
      if (pendingRes.status === 'fulfilled') pendingExecutions.value = pendingRes.value || []
      if (schedulesRes.status === 'fulfilled') {
        const sVal: PageResult<CashflowSchedule> | CashflowSchedule[] = schedulesRes.value
        schedules.value = Array.isArray(sVal) ? sVal : sVal?.list || []
        scheduleTotal.value = Array.isArray(sVal)
          ? sVal.length
          : typeof sVal?.total === 'number'
            ? sVal.total
            : schedules.value.length
      }
    } catch (err) {
      if (!isUnmounted && reqId === dataReqSeq) {
        console.error('[Plans] loadData failed:', err)
      }
    } finally {
      if (!isUnmounted && reqId === dataReqSeq) {
        loading.value = false
      }
    }
  }

  function openDcaDialog(plan?: DcaPlan) {
    dcaDialogRef.value?.open(plan)
  }

  function openScheduleDialog(sch?: CashflowSchedule) {
    scheduleDialogRef.value?.open(sch)
  }

  function onScheduleSaved() {
    loadData()
    calendarRef.value?.reload()
  }

  async function handleConfirmDca(exec: DcaExecution) {
    confirmingId.value = exec.id
    try {
      await dcaApi.confirmExecution(exec.id)
      ElMessage.success(`定投计划「${exec.plan_name}」买入记账成功`)
      await loadData()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '确认执行失败'))
    } finally {
      confirmingId.value = null
    }
  }

  async function handleSkipDca(exec: DcaExecution) {
    if (skippingId.value === exec.id) return
    try {
      await ElMessageBox.confirm(`确定跳过本期定投「${exec.plan_name}」吗？`, '提示', {
        type: 'warning',
      })
    } catch {
      return
    }
    skippingId.value = exec.id
    try {
      await dcaApi.skipExecution(exec.id)
      ElMessage.info('已跳过本期定投')
      loadData()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '跳过定投失败'))
    } finally {
      skippingId.value = null
    }
  }

  async function togglePlanStatus(plan: DcaPlan) {
    if (togglingPlanId.value === plan.id) return
    const newStatus = plan.status === 'active' ? 'paused' : 'active'
    togglingPlanId.value = plan.id
    try {
      await dcaApi.setPlanStatus(plan.id, newStatus)
      ElMessage.success(newStatus === 'active' ? '定投计划已恢复' : '定投计划已暂停')
      loadData()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '状态更新失败'))
    } finally {
      togglingPlanId.value = null
    }
  }

  async function handleDeleteDca(plan: DcaPlan) {
    try {
      await ElMessageBox.confirm(`确定删除定投计划「${plan.name}」吗？`, '提示', {
        type: 'warning',
      })
    } catch {
      return
    }
    try {
      await dcaApi.deletePlan(plan.id)
      ElMessage.success('计划已删除')
      loadData()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '删除定投计划失败'))
    }
  }

  async function openExecutionsHistory(plan: DcaPlan) {
    const reqId = ++execHistoryReqSeq
    selectedPlan.value = plan
    try {
      const list = await dcaApi.listExecutions(plan.id)
      if (isUnmounted || reqId !== execHistoryReqSeq) return
      planExecutions.value = list || []
      historyDialogVisible.value = true
    } catch (err) {
      if (!isUnmounted && reqId === execHistoryReqSeq) {
        console.error('load executions error:', err)
      }
    }
  }

  async function handleDeleteSchedule(sch: CashflowSchedule) {
    try {
      await ElMessageBox.confirm(`确定删除现金流计划「${sch.name}」吗？`, '提示', {
        type: 'warning',
      })
    } catch {
      return
    }
    try {
      await cashflowApi.deleteSchedule(sch.id)
      ElMessage.success('现金流计划已删除')
      loadData()
      calendarRef.value?.reload()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '删除现金流计划失败'))
    }
  }

  onMounted(() => {
    if (typeof window !== 'undefined' && typeof window.matchMedia === 'function') {
      narrowMediaQuery = window.matchMedia(NARROW_TABLE_QUERY)
      isNarrowTable.value = narrowMediaQuery.matches
      narrowMediaQuery.addEventListener?.('change', handleNarrowTableChange)
    }
    loadData()
  })

  onBeforeUnmount(() => {
    isUnmounted = true
    plansReqSeq++
    schedulesReqSeq++
    dataReqSeq++
    execHistoryReqSeq++
    narrowMediaQuery?.removeEventListener?.('change', handleNarrowTableChange)
    narrowMediaQuery = null
  })

  return {
    isNarrowTable,
    activeTab,
    allAssets,
    dcaPlans,
    dcaPage,
    dcaPageSize,
    dcaTotal,
    dcaStatus,
    pendingExecutions,
    schedules,
    schedulePage,
    schedulePageSize,
    scheduleTotal,
    confirmingId,
    scheduleDrawerVisible,
    historyDialogVisible,
    selectedPlan,
    planExecutions,
    loading,
    skippingId,
    togglingPlanId,
    activePlanCount,
    totalDcaInvested,
    totalDcaCurrentValue,
    totalDcaPnl,
    totalDcaPnlPct,
    formatNumber: formatPlanNumber,
    formatFrequency: formatDcaFrequency,
    formatFlowFreq: formatCashflowFreq,
    loadPlans,
    handleDcaSizeChange,
    handleDcaStatusChange,
    loadSchedules,
    handleScheduleSizeChange,
    loadData,
    openDcaDialog,
    openScheduleDialog,
    onScheduleSaved,
    handleConfirmDca,
    handleSkipDca,
    togglePlanStatus,
    handleDeleteDca,
    openExecutionsHistory,
    handleDeleteSchedule,
  }
}
