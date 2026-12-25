import { ref, onMounted, onBeforeUnmount, computed } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { summaryApi } from '@/api/summary'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { reportsApi, type ExpenseYearlyReport } from '@/api/reports'
import { dcaApi } from '@/api/dca'
import { marketApi } from '@/api/market'
import { extractErrorMessage } from '@/utils/error-i18n'
import type {
  Summary,
  DailyExpense,
  DcaExecution,
  MultiCurrencySummary,
  PositionOverview,
} from '@/types'
import { localThisMonth } from '@/utils/format'
import { getSwrCache, setSwrCache } from '@/utils/swr-cache'
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'

const CURRENCY_META: Record<string, { symbol: string; digits: number }> = {
  CNY: { symbol: '¥', digits: 2 },
  USD: { symbol: '$', digits: 2 },
  EUR: { symbol: '€', digits: 2 },
  HKD: { symbol: 'HK$', digits: 2 },
  JPY: { symbol: '¥', digits: 0 },
  GBP: { symbol: '£', digits: 2 },
  USDT: { symbol: '₮', digits: 2 },
}

export function splitCurrency(val: number, cur = 'CNY') {
  const curUpper = (cur || 'CNY').toUpperCase()
  const meta = CURRENCY_META[curUpper] || { symbol: `${curUpper} `, digits: 2 }
  const n = Number(val || 0)
  const numStr = Math.abs(n).toLocaleString('zh-CN', {
    minimumFractionDigits: meta.digits,
    maximumFractionDigits: meta.digits,
  })
  return { symbol: n < 0 ? `-${meta.symbol}` : meta.symbol, value: numStr }
}

export function formatCurrencyValue(val: number, cur = 'CNY') {
  const { symbol, value } = splitCurrency(val, cur)
  return `${symbol}${value}`
}

export function useDashboardData() {
  const router = useRouter()
  const copilotStore = useCopilotStore()
  const currentMonthStr = localThisMonth()
  let isUnmounted = false
  let yearlyReqSeq = 0
  onBeforeUnmount(() => {
    isUnmounted = true
  })

  usePageCopilotContext(() => ({
    context: { page_key: 'dashboard', month: currentMonthStr },
    label: `财务总览 · ${currentMonthStr}`,
    suggestions: [
      {
        id: 'dash-networth',
        label: '解读本月净资产与收支变化',
        mode: 'send',
        prompt: '解读本月净资产变化与收支盈余情况',
      },
      {
        id: 'dash-budget',
        label: '检查本月预算与异常消费',
        mode: 'send',
        prompt: '检查本月预算执行与异常消费风险',
      },
      {
        id: 'dash-health',
        label: '财务健康分体检',
        mode: 'workflow',
        workflowId: 'wf_health_score',
      },
    ],
  }))

  useDataRefresh(
    ['expenses', 'transactions', 'assets', 'accounts', 'plans', 'reports'],
    loadDashboard,
  )

  function getDashboardCacheKey(): string {
    const ledgerKey =
      typeof localStorage !== 'undefined'
        ? localStorage.getItem('minefolio_active_ledger_id') || 'default'
        : 'default'
    return `minefolio_cache_dashboard_summary_${ledgerKey}`
  }

  const defaultSummary: Summary = {
    total_assets: 0,
    total_liabilities: 0,
    net_worth: 0,
    category_breakdown: [],
    trend: [],
  }

  const loading = ref(true)
  const isFirstLoad = ref(true)
  const refreshing = ref(false)
  const quickRecordVisible = ref(false)
  const selectedCurrency = ref('CNY')
  const multiCurrency = ref<MultiCurrencySummary | null>(null)
  const convertedSummary = ref<{
    net_worth: number
    total_assets: number
    total_liabilities: number
  } | null>(null)
  const positionOverview = ref<PositionOverview | null>(null)
  const dailyPnl = computed(() => Number(positionOverview.value?.daily_pnl ?? 0))
  const dailyPnlPct = computed(() => Number(positionOverview.value?.daily_pnl_pct ?? 0))
  const dailyPnlDate = computed(() => positionOverview.value?.daily_pnl_date ?? '')

  const summary = ref<Summary>(defaultSummary)

  const displayNetWorth = computed(() =>
    selectedCurrency.value !== 'CNY' && convertedSummary.value
      ? convertedSummary.value.net_worth
      : summary.value.net_worth,
  )
  const displayTotalAssets = computed(() =>
    selectedCurrency.value !== 'CNY' && convertedSummary.value
      ? convertedSummary.value.total_assets
      : summary.value.total_assets,
  )
  const displayTotalLiabilities = computed(() =>
    selectedCurrency.value !== 'CNY' && convertedSummary.value
      ? convertedSummary.value.total_liabilities
      : summary.value.total_liabilities,
  )

  const assetBreakdownData = computed(() => {
    const rows = (summary.value.category_breakdown ?? []).filter((r) => Number(r.value) > 0)
    const total = rows.reduce((sum, r) => sum + (Number(r.value) || 0), 0)
    return rows.map((r) => ({
      category_name: r.category || '未分类',
      value: Number(r.value) || 0,
      pct: total > 0 ? ((Number(r.value) || 0) / total) * 100 : 0,
    }))
  })
  const yearlyExpenses = ref<ExpenseYearlyReport | null>(null)
  const currentMonthBalance = ref<Awaited<ReturnType<typeof dailyExpensesApi.monthly>> | null>(null)
  const recentExpenses = ref<DailyExpense[]>([])
  const pendingDcaTasks = ref<DcaExecution[]>([])
  const currentYear = ref(new Date())

  const debtRatio = computed(() => {
    const assets = Number(summary.value.total_assets) || 0
    const liabilities = Math.abs(Number(summary.value.total_liabilities) || 0)
    if (assets <= 0) return '0.0%'
    return `${((liabilities / assets) * 100).toFixed(1)}%`
  })

  const netWorthChange = computed(() => {
    const trend = summary.value.trend || []
    if (trend.length < 2) return null
    const current = Number(summary.value.net_worth) || 0
    const prevItem = trend[trend.length - 2] ?? trend[0]
    if (!prevItem) return null
    const prev = Number(prevItem.net_worth) || 0
    const diff = current - prev
    const pct = prev !== 0 ? (diff / Math.abs(prev)) * 100 : 0
    return {
      diff,
      pct: pct.toFixed(2),
      isPositive: diff >= 0,
    }
  })

  function handleCategorySelect() {
    router.push('/assets')
  }

  function selectCurrency(curr: string) {
    if (selectedCurrency.value !== curr) {
      selectedCurrency.value = curr
      onCurrencyChange()
    }
  }

  async function onCurrencyChange() {
    await loadMultiCurrency()
  }

  let mcReqSeq = 0

  async function loadMultiCurrency() {
    const seq = ++mcReqSeq
    const targetCurrency = selectedCurrency.value
    try {
      const res = await marketApi.getMultiCurrencySummary(targetCurrency)
      if (seq !== mcReqSeq) return
      multiCurrency.value = res
      if (targetCurrency !== 'CNY' && res && res.total_net_worth !== undefined) {
        convertedSummary.value = {
          net_worth: res.total_net_worth,
          total_assets: res.total_assets,
          total_liabilities: res.total_liabilities,
        }
      } else {
        convertedSummary.value = null
      }
    } catch {
      if (seq === mcReqSeq) {
        convertedSummary.value = null
        if (targetCurrency !== 'CNY') {
          selectedCurrency.value = 'CNY'
          ElMessage.warning('多币种折算数据加载失败，已回退为 CNY')
        }
      }
    }
  }

  let dashboardReqSeq = 0

  async function loadDashboard() {
    const reqSeq = ++dashboardReqSeq
    const cacheKey = getDashboardCacheKey()
    if (isFirstLoad.value) {
      loading.value = true
    } else {
      refreshing.value = true
    }

    const summaryTask = summaryApi
      .get()
      .then((res) => {
        if (reqSeq !== dashboardReqSeq) return
        summary.value = res
        setSwrCache(cacheKey, res)
        loading.value = false
        isFirstLoad.value = false
      })
      .catch((e: unknown) => {
        if (reqSeq !== dashboardReqSeq) return
        if (isFirstLoad.value) {
          const cached = getSwrCache<Summary | null>(cacheKey, null)
          if (cached && (cached.net_worth !== undefined || cached.total_assets !== undefined)) {
            summary.value = cached
          }
          ElMessage.error(extractErrorMessage(e, '仪表盘数据加载失败'))
        }
      })

    try {
      await Promise.allSettled([
        summaryTask,
        loadYearly(),
        loadCurrentMonth(),
        loadRecent(),
        loadPendingDca(),
        loadMultiCurrency(),
        loadPositionOverview(),
      ])
    } finally {
      if (reqSeq === dashboardReqSeq) {
        loading.value = false
        isFirstLoad.value = false
        refreshing.value = false
      }
    }
  }

  async function loadPendingDca() {
    try {
      const tasks = await dcaApi.listPendingExecutions()
      pendingDcaTasks.value = tasks || []
    } catch (err) {
      console.error('load pending dca error:', err)
    }
  }

  async function loadYearly() {
    const reqId = ++yearlyReqSeq
    const year =
      currentYear.value instanceof Date && !isNaN(currentYear.value.getTime())
        ? currentYear.value.getFullYear()
        : new Date().getFullYear()
    const report = await reportsApi.expenseYearly(year)
    if (isUnmounted || reqId !== yearlyReqSeq) return
    yearlyExpenses.value = report
  }

  async function loadCurrentMonth() {
    const now = new Date()
    currentMonthBalance.value = await dailyExpensesApi.monthly(
      now.getFullYear(),
      now.getMonth() + 1,
    )
  }

  async function loadRecent() {
    const res = await dailyExpensesApi.list({ page_size: 10 })
    recentExpenses.value = res.list
  }

  async function loadPositionOverview() {
    try {
      positionOverview.value = await reportsApi.positionOverview()
    } catch {
      /* silent: non-critical enrichment */
    }
  }

  onMounted(loadDashboard)

  return {
    router,
    copilotStore,
    loading,
    isFirstLoad,
    refreshing,
    quickRecordVisible,
    selectedCurrency,
    multiCurrency,
    positionOverview,
    dailyPnl,
    dailyPnlPct,
    dailyPnlDate,
    summary,
    displayNetWorth,
    displayTotalAssets,
    displayTotalLiabilities,
    assetBreakdownData,
    yearlyExpenses,
    currentMonthBalance,
    recentExpenses,
    pendingDcaTasks,
    currentYear,
    debtRatio,
    netWorthChange,
    handleCategorySelect,
    selectCurrency,
    onCurrencyChange,
    loadDashboard,
    loadYearly,
  }
}
