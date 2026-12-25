<template>
  <div
    v-loading="loading && (summary.total_assets !== 0 || recent.length > 0)"
    class="dashboard-mobile"
  >
    <div class="page-header">
      <div class="brand-title">
        <AppLogo :size="24" :with-text="false" />
        <h2>{{ t('viewsMobileCore.dashboard.title') }}</h2>
      </div>
    </div>

    <div v-if="pendingDcaCount > 0" class="dca-alert-pill" @click="$router.push('/m/plans')">
      <span class="dca-dot" />
      <span
        >{{ t('viewsMobileCore.dashboard.dcaPendingPrefix') }}<strong>{{ pendingDcaCount }}</strong
        >{{ t('viewsMobileCore.dashboard.dcaPendingSuffix') }}</span
      >
      <Icon icon="ph:arrow-right" class="dca-arrow" />
    </div>

    <button class="ai-entry-card" @click="$router.push('/m/chat')">
      <Icon icon="ph:sparkle-fill" class="ai-entry-icon" />
      <div class="ai-entry-text">
        <b>{{ t('viewsMobileCore.dashboard.aiAssistantTitle') }}</b>
        <span>{{ t('viewsMobileCore.dashboard.aiAssistantDesc') }}</span>
      </div>
      <Icon icon="ph:arrow-right" class="ai-entry-arrow" />
    </button>

    <div class="quick-actions-grid">
      <button type="button" class="quick-action-item" @click="openScanner">
        <Icon icon="ph:camera-duotone" class="qa-icon" />
        <span>{{ t('viewsMobileCore.dashboard.quickScan') }}</span>
      </button>
      <button type="button" class="quick-action-item" @click="$router.push('/m/market')">
        <Icon icon="ph:chart-line-up-duotone" class="qa-icon" />
        <span>{{ t('viewsMobileCore.dashboard.quickMarket') }}</span>
      </button>
      <button type="button" class="quick-action-item" @click="$router.push('/m/news')">
        <Icon icon="ph:newspaper-duotone" class="qa-icon" />
        <span>{{ t('viewsMobileCore.dashboard.quickNews') }}</span>
      </button>
      <button type="button" class="quick-action-item" @click="$router.push('/m/plans')">
        <Icon icon="ph:calendar-check-duotone" class="qa-icon" />
        <span>{{ t('viewsMobileCore.dashboard.quickPlans') }}</span>
      </button>
    </div>

    <CardGridSkeleton
      v-if="
        loading &&
        recent.length === 0 &&
        summary.total_assets === 0 &&
        summary.total_liabilities === 0
      "
      variant="metrics"
      :count="4"
    />
    <template v-else>
      <div class="kpi-row">
        <div class="kpi-card green hero-kpi">
          <span>{{ t('viewsMobileCore.dashboard.netWorth') }}</span><b
            class="mf-amount-mask tabular-nums"
            >{{ formatCurrency(summary.net_worth) }}</b
          >
        </div>
        <div class="kpi-card cyan">
          <span>{{ t('viewsMobileCore.dashboard.totalAssets') }}</span><b
            class="mf-amount-mask tabular-nums"
            >{{ formatCurrency(summary.total_assets) }}</b
          >
        </div>
        <div class="kpi-card red">
          <span>{{ t('viewsMobileCore.dashboard.totalLiabilities') }}</span><b
            class="mf-amount-mask tabular-nums"
            >{{ formatCurrency(Math.abs(summary.total_liabilities)) }}</b
          >
        </div>
      </div>

      <h3 class="section-title">{{ t('viewsMobileCore.dashboard.monthCashflowTitle') }}</h3>
      <div class="mini-row">
        <div>
          <span>{{ t('viewsMobileCore.dashboard.income') }}</span><b
            class="income mf-amount-mask tabular-nums"
            >{{ formatCurrency(month?.total_income ?? 0) }}</b
          >
        </div>
        <div>
          <span>{{ t('viewsMobileCore.dashboard.expense') }}</span><b
            class="expense mf-amount-mask tabular-nums"
            >{{ formatCurrency(month?.total_expense ?? 0) }}</b
          >
        </div>
        <div>
          <span>{{ t('viewsMobileCore.dashboard.balance') }}</span><b
            class="mf-amount-mask tabular-nums"
            >{{ formatCurrency(month?.balance ?? 0) }}</b
          >
        </div>
      </div>
    </template>

    <div v-if="assetTrend?.labels?.length" class="chart-card">
      <div class="chart-card-head">
        <span>{{ t('viewsMobileCore.dashboard.trendChartTitle') }}</span>
      </div>
      <div class="trend-chart-wrap">
        <AssetTrendLine :data="assetTrend" />
      </div>
    </div>

    <div v-if="assetBreakdownData.length > 0" class="chart-card">
      <div class="chart-card-head">
        <span>{{ t('viewsMobileCore.dashboard.allocationChartTitle') }}</span>
      </div>
      <div class="pie-chart-wrap">
        <AssetBreakdownPie :data="assetBreakdownData" />
      </div>
    </div>

    <h3 class="section-title">{{ t('viewsMobileCore.dashboard.recentRecordsTitle') }}</h3>
    <EmptyState
      v-if="recent.length === 0 && !loading"
      compact
      icon="ph:receipt-duotone"
      :title="t('viewsMobileCore.dashboard.emptyTitle')"
      :description="t('viewsMobileCore.dashboard.emptyDesc')"
    />
    <div v-for="e in recent" :key="e.id" class="record-card" @click="$router.push('/m/expenses')">
      <span class="cat">{{ e.category_name || t('viewsMobileCore.dashboard.uncategorized') }}</span>
      <span :class="[e.expense_type === 'income' ? 'income' : 'expense', 'mf-amount-mask']">
        {{ e.expense_type === 'income' ? '+' : '-' }}{{ formatCurrency(e.amount, e.currency) }}
      </span>
    </div>

    <ReceiptScannerModal v-model="scannerOpen" @created="loadDashboard" />
  </div>
</template>

<script setup lang="ts">
import { ref, computed, watch, onMounted } from 'vue'
import { Icon } from '@iconify/vue'
import { ElMessage } from 'element-plus'
import { summaryApi } from '@/api/summary'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { dcaApi } from '@/api/dca'
import { reportsApi, type AssetTrend } from '@/api/reports'
import { useLedgerStore } from '@/stores/ledger'
import { useSyncStore } from '@/stores/sync'
import { query, rowsFrom } from '@/db/local'
import { loadViewCache, saveViewCache } from '@/composables/mobile/useViewCache'
import { convertOfflineToCny, loadOfflineRates } from '@/composables/mobile/fx-cache'
import { formatCurrency } from '@/utils/format'
import AppLogo from '@/components/AppLogo.vue'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import AssetTrendLine from '@/components/AssetTrendLine.vue'
import AssetBreakdownPie from '@/components/AssetBreakdownPie.vue'
import ReceiptScannerModal from '@/components/ReceiptScannerModal.vue'
import { useI18n } from '@/composables/useI18n'
import { computeOfflineSummaryFromRows } from '@/utils/mobile-offline-summary'
import type { Summary, DailyExpense, ExpenseMonthly } from '@/types'

const { t } = useI18n()
const ledgerStore = useLedgerStore()
const syncStore = useSyncStore()
const summary = ref<Summary>({
  total_assets: 0,
  total_liabilities: 0,
  net_worth: 0,
  category_breakdown: [],
  trend: [],
})
const month = ref<ExpenseMonthly | null>(null)
const recent = ref<DailyExpense[]>([])
const pendingDcaCount = ref(0)
const assetTrend = ref<AssetTrend | null>(null)
const loading = ref(false)
const scannerOpen = ref(false)

const assetBreakdownData = computed(() => {
  const rows = (summary.value.category_breakdown ?? []).filter((r) => Number(r.value) > 0)
  const total = rows.reduce((sum, r) => sum + (Number(r.value) || 0), 0)
  return rows.map((r) => ({
    category_name: r.category || t('viewsMobileCore.dashboard.uncategorized'),
    value: Number(r.value) || 0,
    pct: total > 0 ? ((Number(r.value) || 0) / total) * 100 : 0,
  }))
})

function openScanner() {
  if (typeof navigator !== 'undefined' && navigator.onLine === false) {
    ElMessage.warning(t('viewsMobileCore.dashboard.scannerRequiresNetwork'))
    return
  }
  scannerOpen.value = true
}

let dashboardLoadSeq = 0

function refreshDashboardFromLocal(
  currentLedgerId: number,
  now: Date,
  cachedTrend?: Summary['trend'],
  options?: { summary?: boolean; month?: boolean; recent?: boolean },
): void {
  const doSummary = options?.summary ?? true
  const doMonth = options?.month ?? true
  const doRecent = options?.recent ?? true
  if (doSummary) {
    try {
      const rates = loadOfflineRates()
      const rows = rowsFrom(
        query(
          `SELECT a.current_value, a.currency, c.asset_type, c.name AS category_name
           FROM assets a
           LEFT JOIN categories c ON c.id = a.category_id
           WHERE a.__deleted = 0 AND (a.ledger_id = ? OR a.ledger_id = 0)`,
          [currentLedgerId],
        ),
      )
      summary.value = computeOfflineSummaryFromRows(rows, cachedTrend ?? summary.value.trend, rates)
    } catch {
      /* localDb unavailable; preserve cachedSummary if loaded */
    }
  }
  if (doMonth) {
    try {
      const prefix = `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, '0')}`
      const rates = loadOfflineRates()
      const rows = rowsFrom(
        query(
          `SELECT expense_type, currency, amount
           FROM daily_expenses
          WHERE __deleted = 0 AND (ledger_id = ? OR ledger_id = 0) AND substr(expense_date, 1, 7) = ?`,
          [currentLedgerId, prefix],
        ),
      )
      let totalIncome = 0
      let totalExpense = 0
      for (const r of rows) {
        const amt = convertOfflineToCny(
          Number(r.amount) || 0,
          typeof r.currency === 'string' ? r.currency : 'CNY',
          rates,
        )
        if (r.expense_type === 'income') totalIncome += amt
        else if (r.expense_type === 'expense') totalExpense += amt
      }
      month.value = {
        total_income: totalIncome,
        total_expense: totalExpense,
        balance: totalIncome - totalExpense,
      } as unknown as ExpenseMonthly
    } catch {
      /* localDb unavailable */
    }
  }
  if (doRecent) {
    try {
      const rows = rowsFrom(
        query(
          `SELECT e.*, c.name AS category_name
           FROM daily_expenses e
           LEFT JOIN categories c ON c.id = e.category_id
          WHERE e.__deleted = 0 AND (e.ledger_id = ? OR e.ledger_id = 0)
          ORDER BY e.expense_date DESC, e.id DESC
          LIMIT 5`,
          [currentLedgerId],
        ),
      )
      recent.value = rows as unknown as DailyExpense[]
    } catch {
      /* localDb unavailable */
    }
  }
}

async function loadDashboard() {
  const seq = ++dashboardLoadSeq
  loading.value = true
  try {
    const now = new Date()
    const currentLedgerId = ledgerStore.currentLedgerId || 0
    const summaryCacheKey = `dashboard_summary:${currentLedgerId}`
    const trendCacheKey = `dashboard_asset_trend:${currentLedgerId}`
    const cachedSummary = loadViewCache<Summary>(summaryCacheKey)
    if (cachedSummary.data) {
      summary.value = cachedSummary.data
    }
    const cachedTrend = loadViewCache<AssetTrend>(trendCacheKey)
    if (cachedTrend.data) {
      assetTrend.value = cachedTrend.data
    }

    const [sRes, mRes, rRes, dcaRes, tRes] = await Promise.allSettled([
      summaryApi.get(),
      dailyExpensesApi.monthly(now.getFullYear(), now.getMonth() + 1),
      dailyExpensesApi.list({ page_size: 5 }),
      typeof dcaApi.listPendingExecutions === 'function'
        ? dcaApi.listPendingExecutions()
        : Promise.resolve([]),
      typeof reportsApi.assetTrend === 'function'
        ? reportsApi.assetTrend('30d')
        : Promise.resolve(null),
    ])
    if (seq !== dashboardLoadSeq) return

    if (sRes.status === 'fulfilled' && sRes.value) {
      summary.value = sRes.value
      saveViewCache(summaryCacheKey, sRes.value)
    } else {
      refreshDashboardFromLocal(currentLedgerId, now, cachedSummary.data?.trend, {
        summary: true,
        month: false,
        recent: false,
      })
    }
    if (mRes.status === 'fulfilled' && mRes.value) {
      month.value = mRes.value
    } else {
      refreshDashboardFromLocal(currentLedgerId, now, undefined, {
        summary: false,
        month: true,
        recent: false,
      })
    }
    if (rRes.status === 'fulfilled' && rRes.value) {
      recent.value = rRes.value.list
    } else {
      refreshDashboardFromLocal(currentLedgerId, now, undefined, {
        summary: false,
        month: false,
        recent: true,
      })
    }
    if (dcaRes.status === 'fulfilled' && Array.isArray(dcaRes.value)) {
      pendingDcaCount.value = dcaRes.value.length
    }
    if (tRes.status === 'fulfilled' && tRes.value) {
      assetTrend.value = tRes.value
      saveViewCache(trendCacheKey, tRes.value)
    }
  } catch (e) {
    console.error('[DashboardMobile] onMounted error:', e)
  } finally {
    if (seq === dashboardLoadSeq) {
      loading.value = false
    }
  }
}

watch(
  () => syncStore.lastSyncAt,
  (next, prev) => {
    if (next && next !== prev) {
      refreshDashboardFromLocal(ledgerStore.currentLedgerId || 0, new Date())
    }
  },
)

onMounted(loadDashboard)
</script>

<style scoped>
.page-header {
  margin-bottom: 14px;
}
.brand-title {
  display: flex;
  align-items: center;
  gap: 10px;
}
.brand-title h2 {
  margin: 0;
  font-family: var(--mf-font-serif);
  font-size: 22px;
  font-weight: 600;
  color: var(--mf-text-main);
}
.dca-alert-pill {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 10px 12px;
  margin-bottom: 12px;
  border-radius: 10px;
  background: var(--mf-warning-light, rgba(245, 158, 11, 0.12));
  border: 1px solid var(--mf-warning-border, rgba(245, 158, 11, 0.35));
  color: var(--mf-text-main);
  font-size: 13px;
  cursor: pointer;
}
.dca-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background: var(--mf-warning);
  flex-shrink: 0;
}
.dca-arrow {
  margin-left: auto;
  color: var(--mf-text-muted);
}
.ai-entry-card {
  display: flex;
  align-items: center;
  gap: 12px;
  width: 100%;
  padding: 14px 16px;
  margin-bottom: 12px;
  background: linear-gradient(135deg, var(--mf-primary) 0%, var(--mf-accent) 100%);
  border: none;
  border-radius: 12px;
  color: var(--mf-on-primary);
  cursor: pointer;
  box-shadow: var(--mf-shadow-sm);
  transition: transform 0.15s ease;
}
.ai-entry-card:active {
  transform: scale(0.98);
}
.ai-entry-icon {
  font-size: 28px;
  opacity: 0.9;
}
.ai-entry-text {
  flex: 1;
  display: flex;
  flex-direction: column;
  gap: 2px;
  text-align: left;
}
.ai-entry-text b {
  font-size: 15px;
  font-weight: 700;
}
.ai-entry-text span {
  font-size: 11px;
  opacity: 0.8;
}
.ai-entry-arrow {
  font-size: 18px;
  opacity: 0.7;
}
.quick-actions-grid {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 8px;
  margin-bottom: 14px;
}
.quick-action-item {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  gap: 5px;
  padding: 10px 4px;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  color: var(--mf-text-main);
  font-size: 11px;
  cursor: pointer;
}
.qa-icon {
  font-size: 20px;
  color: var(--mf-primary);
}
.kpi-row {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 10px;
}
.kpi-card {
  min-width: 0;
  overflow: hidden;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 12px 14px;
  display: flex;
  flex-direction: column;
  gap: 6px;
  box-shadow: var(--mf-shadow-sm);
}
.kpi-card.hero-kpi {
  grid-column: 1 / -1;
  padding: 14px 16px;
  border-color: var(--mf-primary-border);
  background: linear-gradient(
    155deg,
    rgba(var(--mf-primary-rgb), 0.08) 0%,
    var(--mf-surface-card) 100%
  );
}
.kpi-card.cyan b {
  color: var(--mf-info);
}
.kpi-card.red b {
  color: var(--mf-danger);
}
.kpi-card.green b {
  color: var(--mf-success);
}
.kpi-card span {
  color: var(--mf-text-muted);
  font-size: 12px;
}
.kpi-card b {
  font-size: clamp(15px, 4.2vw, 18px);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
}
.kpi-card.hero-kpi b {
  font-size: clamp(20px, 5.5vw, 24px);
}
.mini-row {
  display: flex;
  justify-content: space-between;
  gap: 8px;
  margin: 12px 0;
}
.mini-row > div {
  display: flex;
  flex-direction: column;
  gap: 4px;
  min-width: 0;
  flex: 1;
}
.mini-row span {
  color: var(--mf-text-muted);
  font-size: 12px;
}
.mini-row b {
  font-size: clamp(13px, 3.6vw, 15px);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
}
.chart-card {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 12px 14px;
  margin-top: 12px;
}
.chart-card-head {
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-muted);
  margin-bottom: 8px;
}
.trend-chart-wrap {
  height: 190px;
}
.pie-chart-wrap {
  height: 220px;
}
.section-title {
  margin: 16px 0 8px;
  font-family: var(--mf-font-serif);
  font-size: 15px;
  font-weight: 600;
  color: var(--mf-text-regular);
}
.record-card {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
  padding: 12px;
  border-bottom: 1px solid var(--mf-border);
  cursor: pointer;
}
.record-card .cat {
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.record-card span:last-child {
  flex-shrink: 0;
  white-space: nowrap;
}
.income {
  color: var(--mf-income);
}
.expense {
  color: var(--mf-expense);
}
</style>
