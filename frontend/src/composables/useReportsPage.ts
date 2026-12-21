import { ref, computed, onMounted, onBeforeUnmount, watch } from 'vue'
import { useRoute } from 'vue-router'
import { ElMessage } from 'element-plus'
import {
  reportsApi,
  type AssetBreakdown,
  type AssetTrend,
  type ExpenseMonthlyReport,
  type ExpenseTagBreakdown,
  type ExpenseTrend,
  type PortfolioAnalyticsReport,
  type PortfolioRebalanceReport,
  type TargetAllocationInput,
  type TransactionPerformance,
} from '@/api/reports'
import { extractErrorMessage } from '@/utils/error-i18n'
import { localThisMonth } from '@/utils/format'
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'
import type { FxPnlReport } from '@/types'

const MONTH_QUERY_RE = /^(19|20)\d{2}-(0[1-9]|1[0-2])$/

export function useReportsPage() {
  const route = useRoute()
  const copilotStore = useCopilotStore()

  const loading = ref(true)
  const activeTab = ref<'expense' | 'asset' | 'performance' | 'rebalance' | 'fx'>('expense')
  let performanceLoaded = false
  let rebalanceLoaded = false
  const reportMonth = ref(
    typeof route?.query?.month === 'string' && MONTH_QUERY_RE.test(route.query.month)
      ? route.query.month
      : localThisMonth(),
  )
  const trendPeriod = ref('30d')
  const analyticsPeriod = ref('90d')
  const analyticsBenchmark = ref('sh000300')
  const analyticsLoading = ref(false)
  const portfolioAnalytics = ref<PortfolioAnalyticsReport | null>(null)
  const rebalanceDimension = ref('asset_class')
  const rebalanceThreshold = ref(5)
  const rebalanceAdditionalCash = ref(0)
  const rebalanceLoading = ref(false)
  const rebalanceSaving = ref(false)
  const portfolioRebalance = ref<PortfolioRebalanceReport | null>(null)

  watch(
    () => route?.query?.month,
    (val) => {
      if (typeof val === 'string' && MONTH_QUERY_RE.test(val) && val !== reportMonth.value) {
        reportMonth.value = val
        void loadMonthlyReport()
      }
    },
  )

  usePageCopilotContext(() => ({
    context: {
      page_key: 'reports',
      month: reportMonth.value,
      filters: { period: trendPeriod.value },
    },
    label: `财务报表 · ${reportMonth.value}`,
    suggestions: [
      {
        id: 'rep-month',
        label: '解读本月收支与净资产变动',
        mode: 'send',
        prompt: `结合 ${reportMonth.value} 月度收支与类别占比解读本月财务变化原因`,
      },
      {
        id: 'rep-review',
        label: '月末财务深度复盘',
        mode: 'workflow',
        workflowId: 'wf_monthly_review',
        workflowParams: { month: reportMonth.value },
      },
      {
        id: 'rep-trend',
        label: '基于走势给出下月配置建议',
        mode: 'send',
        prompt: `基于近 ${trendPeriod.value} 净值曲线给出下月配置与储蓄建议`,
      },
    ],
  }))

  useDataRefresh(['expenses', 'transactions', 'assets', 'reports'], loadAll)

  const monthly = ref<ExpenseMonthlyReport | null>(null)
  const trend = ref<ExpenseTrend | null>(null)
  const assetTrend = ref<AssetTrend | null>(null)
  const assetBreakdown = ref<AssetBreakdown | null>(null)
  const tagBreakdown = ref<ExpenseTagBreakdown | null>(null)
  const perf = ref<TransactionPerformance | null>(null)
  const fxPnlData = ref<FxPnlReport | null>(null)

  const hasMonthlyExpenseCategories = computed(() => {
    const cats = monthly.value?.by_category
    if (!Array.isArray(cats) || cats.length === 0) return false
    return cats.some((c) => {
      const cat = c as { expense_type?: string; type?: string; amount?: number }
      const catType = cat.expense_type ?? cat.type
      return (!catType || catType === 'expense') && Number(cat.amount || 0) > 0
    })
  })

  const hasExpenseData = computed(() => {
    const m = monthly.value
    const hasMonthly = Boolean(
      m &&
      (Number(m.total_income || 0) !== 0 ||
        Number(m.total_expense || 0) !== 0 ||
        (m.by_category?.length ?? 0) > 0 ||
        (m.daily_breakdown?.length ?? 0) > 0),
    )
    const hasTrend = Boolean(trend.value?.labels?.length)
    const hasTags = Boolean(tagBreakdown.value?.items?.length)
    const hasPerf = Boolean(perf.value && Number(perf.value.total_trades || 0) > 0)
    return hasMonthly || hasTrend || hasTags || hasPerf
  })

  const hasAssetData = computed(() => {
    const ab = assetBreakdown.value
    return Boolean(
      ab &&
      (Number(ab.total_assets || 0) !== 0 ||
        Number(ab.total_liabilities || 0) !== 0 ||
        Number(ab.net_worth || 0) !== 0 ||
        (ab.assets?.length ?? 0) > 0 ||
        (ab.liabilities?.length ?? 0) > 0),
    )
  })

  const assetPieData = computed(() => {
    const rows = assetBreakdown.value?.assets ?? []
    return rows.map((a) => {
      const row = a as { category_name?: string; name?: string; value?: number; pct?: number }
      return {
        category_name: row.category_name ?? row.name ?? '未分类',
        value: Number(row.value) || 0,
        pct: Number(row.pct) || 0,
      }
    })
  })

  const hasFxData = computed(() => Boolean(fxPnlData.value?.assets?.length))

  let loadAllReqSeq = 0
  let trendReqSeq = 0
  let monthlyReqSeq = 0
  let analyticsReqSeq = 0
  let rebalanceReqSeq = 0
  let isUnmounted = false

  async function loadAll() {
    const seq = ++loadAllReqSeq
    loading.value = true
    performanceLoaded = false
    rebalanceLoaded = false
    if (!reportMonth.value) reportMonth.value = localThisMonth()
    const y = parseInt(reportMonth.value.slice(0, 4))
    const mVal = parseInt(reportMonth.value.slice(5, 7))
    try {
      const [m, tr, at, ab, tb, p, fx] = await Promise.allSettled([
        reportsApi.expenseMonthly(y, mVal),
        reportsApi.expenseTrend(6),
        reportsApi.assetTrend(trendPeriod.value),
        reportsApi.assetBreakdown(),
        reportsApi.expenseTag(y, mVal),
        reportsApi.transactionPerformance(),
        reportsApi.fxPnl('CNY'),
      ])
      if (isUnmounted || seq !== loadAllReqSeq) return
      if (m.status === 'fulfilled') monthly.value = m.value
      if (tr.status === 'fulfilled') trend.value = tr.value
      if (at.status === 'fulfilled') assetTrend.value = at.value
      if (ab.status === 'fulfilled') assetBreakdown.value = ab.value
      if (tb.status === 'fulfilled') tagBreakdown.value = tb.value
      if (p.status === 'fulfilled') perf.value = p.value
      if (fx.status === 'fulfilled') fxPnlData.value = fx.value

      const results = [m, tr, at, ab, tb, p, fx]
      const failures = results.filter((r) => r.status === 'rejected')
      if (failures.length > 0) {
        ElMessage.warning(`部分报表数据加载失败（${failures.length}/${results.length}）`)
      }
      if (activeTab.value === 'performance') {
        performanceLoaded = true
        void loadPortfolioAnalytics()
      } else if (activeTab.value === 'rebalance') {
        rebalanceLoaded = true
        void loadPortfolioRebalance()
      }
    } catch (e: unknown) {
      if (!isUnmounted && seq === loadAllReqSeq) {
        ElMessage.error(extractErrorMessage(e, '报表数据加载失败'))
      }
    } finally {
      if (!isUnmounted && seq === loadAllReqSeq) {
        loading.value = false
      }
    }
  }

  async function loadMonthlyReport() {
    if (!reportMonth.value) reportMonth.value = localThisMonth()
    const seq = ++monthlyReqSeq
    const y = parseInt(reportMonth.value.slice(0, 4))
    const mVal = parseInt(reportMonth.value.slice(5, 7))
    try {
      const [m, tb] = await Promise.allSettled([
        reportsApi.expenseMonthly(y, mVal),
        reportsApi.expenseTag(y, mVal),
      ])
      if (isUnmounted || seq !== monthlyReqSeq) return
      if (m.status === 'fulfilled') monthly.value = m.value
      if (tb.status === 'fulfilled') tagBreakdown.value = tb.value
    } catch {
      // http interceptor handles error toast
    }
  }

  watch(trendPeriod, async (period) => {
    const seq = ++trendReqSeq
    try {
      const res = await reportsApi.assetTrend(period)
      if (!isUnmounted && seq === trendReqSeq) {
        assetTrend.value = res
      }
    } catch {
      // http interceptor handles error toast
    }
  })

  async function loadPortfolioAnalytics() {
    const seq = ++analyticsReqSeq
    analyticsLoading.value = true
    try {
      const res = await reportsApi.portfolioAnalytics({
        period: analyticsPeriod.value,
        benchmark: analyticsBenchmark.value,
        currency: 'CNY',
      })
      if (!isUnmounted && seq === analyticsReqSeq) {
        portfolioAnalytics.value = res
      }
    } catch {
      // http interceptor handles error toast
    } finally {
      if (!isUnmounted && seq === analyticsReqSeq) {
        analyticsLoading.value = false
      }
    }
  }

  watch(activeTab, (tab) => {
    if (tab === 'performance' && !performanceLoaded) {
      performanceLoaded = true
      void loadPortfolioAnalytics()
    } else if (tab === 'rebalance' && !rebalanceLoaded) {
      rebalanceLoaded = true
      void loadPortfolioRebalance()
    }
  })

  watch([analyticsPeriod, analyticsBenchmark], () => {
    if (performanceLoaded || activeTab.value === 'performance') {
      performanceLoaded = true
      void loadPortfolioAnalytics()
    }
  })

  async function loadPortfolioRebalance() {
    const seq = ++rebalanceReqSeq
    rebalanceLoading.value = true
    try {
      const res = await reportsApi.portfolioRebalance({
        dimension: rebalanceDimension.value,
        currency: 'CNY',
        drift_threshold_pct: rebalanceThreshold.value,
        additional_cash: rebalanceAdditionalCash.value,
      })
      if (!isUnmounted && seq === rebalanceReqSeq) {
        portfolioRebalance.value = res
      }
    } catch {
      // http interceptor handles error toast
    } finally {
      if (!isUnmounted && seq === rebalanceReqSeq) {
        rebalanceLoading.value = false
      }
    }
  }

  async function saveTargetAllocations(items: TargetAllocationInput[]) {
    rebalanceSaving.value = true
    try {
      await reportsApi.saveTargetAllocations({
        dimension: rebalanceDimension.value,
        items,
      })
      ElMessage.success(items.length > 0 ? '目标资产配置已保存' : '已清空当前维度目标配置')
      await loadPortfolioRebalance()
    } catch {
      // http interceptor handles error toast
    } finally {
      if (!isUnmounted) {
        rebalanceSaving.value = false
      }
    }
  }

  watch([rebalanceDimension, rebalanceThreshold, rebalanceAdditionalCash], () => {
    if (rebalanceLoaded || activeTab.value === 'rebalance') {
      rebalanceLoaded = true
      void loadPortfolioRebalance()
    }
  })

  const printDate = computed(() => {
    const now = new Date()
    const y = now.getFullYear()
    const m = String(now.getMonth() + 1).padStart(2, '0')
    const d = String(now.getDate()).padStart(2, '0')
    const hh = String(now.getHours()).padStart(2, '0')
    const mm = String(now.getMinutes()).padStart(2, '0')
    return `${y}-${m}-${d} ${hh}:${mm}`
  })

  function handlePrint() {
    window.print()
  }

  onMounted(loadAll)

  onBeforeUnmount(() => {
    isUnmounted = true
    loadAllReqSeq++
    trendReqSeq++
    monthlyReqSeq++
    analyticsReqSeq++
    rebalanceReqSeq++
  })

  return {
    copilotStore,
    loading,
    activeTab,
    reportMonth,
    trendPeriod,
    analyticsPeriod,
    analyticsBenchmark,
    analyticsLoading,
    portfolioAnalytics,
    rebalanceDimension,
    rebalanceThreshold,
    rebalanceAdditionalCash,
    rebalanceLoading,
    rebalanceSaving,
    portfolioRebalance,
    monthly,
    trend,
    assetTrend,
    assetBreakdown,
    tagBreakdown,
    perf,
    fxPnlData,
    hasMonthlyExpenseCategories,
    hasExpenseData,
    hasAssetData,
    assetPieData,
    hasFxData,
    printDate,
    loadMonthlyReport,
    saveTargetAllocations,
    handlePrint,
  }
}
