<template>
  <div class="dashboard">
    <PageHeader :title="t('nav.dashboard')">
      <template #actions>
        <el-button
          size="small"
          plain
          @click="copilotStore.askWithContext('解读本月净资产变化与收支盈余情况')"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> AI 解读本月
        </el-button>
        <div class="header-currency-selector">
          <span class="curr-label">基准折算:</span>
          <el-radio-group v-model="selectedCurrency" size="small" @change="onCurrencyChange">
            <el-radio-button value="CNY">CNY ¥</el-radio-button>
            <el-radio-button value="USD">USD $</el-radio-button>
            <el-radio-button value="EUR">EUR €</el-radio-button>
            <el-radio-button value="HKD">HKD HK$</el-radio-button>
          </el-radio-group>
        </div>
      </template>
    </PageHeader>

    <!-- 首次加载展示 FinTech 骨架屏 -->
    <DashboardSkeleton v-if="loading && isFirstLoad" />

    <!-- 正常已加载内容 -->
    <div v-else class="dashboard-content" :class="{ 'dashboard-content-loading': loading }">
      <!-- 待办定投灵动胶囊 -->
      <div v-if="pendingDcaTasks.length > 0" class="floating-alert-capsule">
        <div class="capsule-left">
          <span class="pulse-dot-amber"></span>
          <span
            >您有 <strong>{{ pendingDcaTasks.length }}</strong> 项定投计划待执行</span
          >
        </div>
        <el-button
          type="primary"
          link
          size="small"
          class="capsule-btn"
          @click="router.push('/plans')"
        >
          立即处理 <el-icon><ArrowRight /></el-icon>
        </el-button>
      </div>

      <!-- AI 主动财务洞察卡片区 -->
      <ProactiveInsightsCard />

      <!-- 顶部 Bento Grid 资产概览 -->
      <el-row :gutter="16" class="bento-top-row">
        <!-- 左侧 Hero 主卡：净资产核心 -->
        <el-col :xs="24" :sm="24" :md="12" class="bento-col mf-stagger-1">
          <div class="bento-hero-card hero-networth-card">
            <div class="hero-top">
              <div class="hero-label-wrap">
                <span class="hero-badge">NET WORTH</span>
                <span class="hero-label">核心净资产</span>
              </div>
              <div
                v-if="netWorthChange"
                :class="['trend-capsule', netWorthChange.isPositive ? 'trend-up' : 'trend-down']"
              >
                <Icon
                  :icon="netWorthChange.isPositive ? 'ph:trend-up' : 'ph:trend-down'"
                  class="capsule-icon"
                />
                <span>{{ netWorthChange.isPositive ? '+' : '' }}{{ netWorthChange.pct }}%</span>
              </div>
            </div>

            <div class="hero-amount-group">
              <div class="hero-amount-row">
                <div class="hero-val-wrap">
                  <span class="currency-symbol" :class="{ 'zero-text': displayNetWorth === 0 }">{{
                    splitCurrency(displayNetWorth).symbol
                  }}</span>
                  <span
                    class="hero-main-val mf-amount-mask tabular-nums"
                    :class="
                      displayNetWorth < 0
                        ? 'expense-text'
                        : displayNetWorth === 0
                          ? 'zero-text'
                          : ''
                    "
                    >{{ splitCurrency(displayNetWorth).value }}</span
                  >
                </div>
                <div class="hero-quick-actions">
                  <el-button
                    type="primary"
                    size="small"
                    class="hero-action-btn"
                    @click="quickRecordVisible = true"
                  >
                    <Icon icon="ph:plus-bold" /> 记一笔
                  </el-button>
                  <el-button
                    plain
                    size="small"
                    class="hero-action-btn"
                    @click="router.push('/holdings')"
                  >
                    <Icon icon="ph:chart-line-up" /> 持仓
                  </el-button>
                </div>
              </div>
              <div v-if="netWorthChange" class="hero-delta-row">
                <span class="delta-label">较上期</span>
                <span
                  class="delta-val mf-amount-mask tabular-nums"
                  :class="amountClass(netWorthChange.diff, 'gain-text', 'loss-text')"
                >
                  {{ netWorthChange.diff > 0 ? '+' : ''
                  }}{{ formatCurrencyValue(netWorthChange.diff, 'CNY') }}
                </span>
              </div>
            </div>

            <!-- 一体化多币种微型分段条 -->
            <div
              v-if="
                multiCurrency && multiCurrency.currencies && multiCurrency.currencies.length > 0
              "
              class="mini-fx-section"
            >
              <div class="mini-fx-bar">
                <div
                  v-for="(c, idx) in multiCurrency.currencies"
                  :key="c.currency"
                  class="mini-fx-segment"
                  :style="{
                    width: `${c.percentage}%`,
                    backgroundColor: fxColors[idx % fxColors.length],
                  }"
                  :title="`${c.currency}: ${c.percentage.toFixed(1)}%`"
                ></div>
              </div>
              <div class="mini-fx-chips">
                <div
                  v-for="(c, idx) in multiCurrency.currencies"
                  :key="c.currency"
                  class="mini-fx-chip"
                  :class="{ active: selectedCurrency === c.currency }"
                  @click="selectCurrency(c.currency)"
                >
                  <span
                    class="fx-dot"
                    :style="{ backgroundColor: fxColors[idx % fxColors.length] }"
                  ></span>
                  <span class="fx-name">{{ c.currency }}</span>
                  <span class="fx-pct tabular-nums">{{ c.percentage.toFixed(0) }}%</span>
                </div>
              </div>
            </div>
          </div>
        </el-col>

        <!-- 右侧次级 Bento 2×2 指标组 -->
        <el-col :xs="24" :sm="24" :md="12" class="bento-col mf-stagger-2">
          <div class="bento-secondary-group">
            <!-- 总资产 -->
            <div class="bento-sub-card assets-card">
              <div class="sub-header">
                <span class="sub-title">总资产规模</span>
                <div class="sub-icon-wrap assets">
                  <Icon icon="ph:wallet" />
                </div>
              </div>
              <div
                class="sub-val mf-amount-mask tabular-nums"
                :class="positiveAmountClass(displayTotalAssets, 'asset-text')"
              >
                {{ formatCurrency(displayTotalAssets) }}
              </div>
            </div>

            <!-- 总负债 -->
            <div class="bento-sub-card liabilities-card">
              <div class="sub-header">
                <div class="sub-title-row">
                  <span class="sub-title">负债总额</span>
                  <span
                    class="debt-ratio-badge tabular-nums"
                    :class="{ 'is-zero': Math.abs(displayTotalLiabilities) === 0 }"
                    >负债率 {{ debtRatio }}</span
                  >
                </div>
                <div class="sub-icon-wrap liabilities">
                  <Icon icon="ph:credit-card" />
                </div>
              </div>
              <div
                class="sub-val mf-amount-mask tabular-nums"
                :class="positiveAmountClass(Math.abs(displayTotalLiabilities), 'liability-text')"
              >
                {{ formatCurrency(Math.abs(displayTotalLiabilities)) }}
              </div>
            </div>

            <!-- 本月结余 -->
            <div class="bento-sub-card monthly-card">
              <div class="sub-header">
                <div class="sub-title-row">
                  <span class="sub-title">本月净现金流</span>
                  <span v-if="selectedCurrency !== 'CNY'" class="cny-badge">CNY</span>
                </div>
                <div class="sub-icon-wrap monthly">
                  <Icon icon="ph:scales" />
                </div>
              </div>
              <div
                class="sub-val mf-amount-mask tabular-nums"
                :class="amountClass(currentMonthBalance?.balance ?? 0)"
              >
                {{ formatCurrencyValue(currentMonthBalance?.balance ?? 0, 'CNY') }}
              </div>
            </div>

            <!-- 当日收益 -->
            <div class="bento-sub-card daily-card">
              <div class="sub-header">
                <div class="sub-title-row">
                  <span class="sub-title">当日收益</span>
                  <span v-if="selectedCurrency !== 'CNY'" class="cny-badge">CNY</span>
                </div>
                <div class="sub-icon-wrap daily">
                  <Icon :icon="dailyPnl >= 0 ? 'ph:trend-up' : 'ph:trend-down'" />
                </div>
              </div>
              <div
                class="sub-val mf-amount-mask tabular-nums"
                :class="amountClass(dailyPnl, 'gain-text', 'loss-text')"
              >
                {{ dailyPnl > 0 ? '+' : '' }}{{ formatCurrencyValue(dailyPnl, 'CNY') }}
              </div>
            </div>
          </div>
        </el-col>
      </el-row>

      <!-- 中部图表：净资产走势 + 资产配置分布 -->
      <el-row :gutter="16" class="charts-row">
        <el-col :xs="24" :md="14" :lg="15">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">净资产走势</span>
                <span
                  v-if="positionOverview && positionOverview.total_pnl !== 0"
                  class="total-pnl-inline"
                >
                  累计收益
                  <span
                    :class="[
                      'mf-amount-mask tabular-nums',
                      amountClass(positionOverview.total_pnl, 'gain-text', 'loss-text'),
                    ]"
                  >
                    {{ positionOverview.total_pnl > 0 ? '+' : ''
                    }}{{ formatCurrencyValue(positionOverview.total_pnl, 'CNY') }}
                  </span>
                </span>
              </div>
            </template>
            <div class="nw-chart-wrap">
              <NetWorthChart :data="summary.trend" min-height="0" />
            </div>
          </el-card>
        </el-col>
        <el-col :xs="24" :md="10" :lg="9">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">资产配置分布</span>
                <ConcentrationBadge
                  v-if="positionOverview"
                  :hhi="positionOverview.hhi"
                  :max-holding-weight="positionOverview.max_holding_weight"
                />
              </div>
            </template>
            <div class="pie-chart-wrap">
              <AssetBreakdownPie
                :data="assetBreakdownData"
                height="320px"
                @select="handleCategorySelect"
              />
            </div>
          </el-card>
        </el-col>
      </el-row>

      <!-- 下部图表：年度收支 + 最近收支流水 -->
      <el-row :gutter="16" class="charts-row">
        <el-col :xs="24" :md="12">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">年度收支概况</span>
                <el-date-picker
                  v-model="currentYear"
                  type="year"
                  placeholder="选择年份"
                  size="small"
                  :clearable="false"
                  class="header-date-picker"
                  @change="loadYearly"
                />
              </div>
            </template>
            <div class="bottom-panel-body">
              <YearlyChart :data="yearlyExpenses" min-height="0" />
            </div>
          </el-card>
        </el-col>

        <el-col :xs="24" :md="12">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">最近收支流水</span>
                <div class="card-header-actions">
                  <el-button link type="primary" size="small" @click="quickRecordVisible = true">
                    + 记一笔
                  </el-button>
                  <el-button
                    link
                    type="primary"
                    size="small"
                    @click="router.push('/daily-expenses')"
                  >
                    查看全部
                  </el-button>
                </div>
              </div>
            </template>
            <div class="stream-table-wrap">
              <el-table :data="recentExpenses" size="small" height="100%" class="stream-table">
                <el-table-column prop="expense_date" label="日期" width="100" />
                <el-table-column prop="category_name" label="分类" width="110">
                  <template #default="{ row }">
                    <span class="stream-category-pill">{{ row.category_name || '未分类' }}</span>
                  </template>
                </el-table-column>
                <el-table-column prop="note" label="备注" min-width="120" show-overflow-tooltip>
                  <template #default="{ row }">
                    <span class="stream-note">{{ row.note || '—' }}</span>
                  </template>
                </el-table-column>
                <el-table-column prop="amount" label="金额" width="130" align="right">
                  <template #default="{ row }">
                    <span
                      :class="[
                        'mono-amount',
                        row.expense_type === 'income' ? 'income-text' : 'expense-text',
                      ]"
                    >
                      {{ row.expense_type === 'income' ? '+' : '-'
                      }}{{ formatCurrencyValue(row.amount, (row as any).currency || 'CNY') }}
                    </span>
                  </template>
                </el-table-column>
                <template #empty>
                  <el-empty description="暂无最近收支记录" :image-size="64">
                    <el-button type="primary" size="small" @click="quickRecordVisible = true"
                      >记一笔</el-button
                    >
                  </el-empty>
                </template>
              </el-table>
            </div>
          </el-card>
        </el-col>
      </el-row>
    </div>

    <QuickRecordDialog v-model="quickRecordVisible" @saved="loadDashboard" />
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted, computed } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { ArrowRight } from '@element-plus/icons-vue'
import { Icon } from '@iconify/vue'
import { summaryApi } from '@/api/summary'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { reportsApi } from '@/api/reports'
import { dcaApi } from '@/api/dca'
import { marketApi } from '@/api/market'
import type { Summary, DailyExpense, MultiCurrencySummary, PositionOverview } from '@/types'
import { amountClass, positiveAmountClass, localThisMonth } from '@/utils/format'
import { getSwrCache, setSwrCache } from '@/utils/swr-cache'
import { t } from '@/utils/locale'
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'
import PageHeader from '@/components/PageHeader.vue'
import DashboardSkeleton from '@/components/dashboard/DashboardSkeleton.vue'
import ProactiveInsightsCard from '@/components/dashboard/ProactiveInsightsCard.vue'
import NetWorthChart from '@/components/NetWorthChart.vue'
import AssetBreakdownPie from '@/components/AssetBreakdownPie.vue'
import YearlyChart from '@/components/YearlyChart.vue'
import ConcentrationBadge from '@/components/ConcentrationBadge.vue'
import QuickRecordDialog from '@/components/QuickRecordDialog.vue'

const router = useRouter()
const copilotStore = useCopilotStore()
const currentMonthStr = localThisMonth()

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
    { id: 'dash-health', label: '财务健康分体检', mode: 'workflow', workflowId: 'wf_health_score' },
  ],
}))

useDataRefresh(
  ['expenses', 'transactions', 'assets', 'accounts', 'plans', 'reports'],
  loadDashboard,
)

const activeLedgerId =
  typeof localStorage !== 'undefined'
    ? localStorage.getItem('minefolio_active_ledger_id') || 'default'
    : 'default'
const DASHBOARD_CACHE_KEY = `minefolio_cache_dashboard_summary_${activeLedgerId}`

const defaultSummary: Summary = {
  total_assets: 0,
  total_liabilities: 0,
  net_worth: 0,
  category_breakdown: [],
  trend: [],
}

const cachedSummary = getSwrCache<Summary | null>(DASHBOARD_CACHE_KEY, null)
const hasCachedData = Boolean(
  cachedSummary &&
  (cachedSummary.net_worth !== undefined || cachedSummary.total_assets !== undefined),
)

const loading = ref(!hasCachedData)
const isFirstLoad = ref(!hasCachedData)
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
const fxColors = ['#3b82f6', '#8b5cf6', '#10b981', '#f59e0b', '#ec4899', '#06b6d4']

const summary = ref<Summary>(cachedSummary || defaultSummary)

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
  const rows = summary.value.category_breakdown ?? []
  const total = rows.reduce((sum, r) => sum + (Number(r.value) || 0), 0)
  return rows.map((r) => ({
    category_name: r.category || '未分类',
    value: Number(r.value) || 0,
    pct: total > 0 ? ((Number(r.value) || 0) / total) * 100 : 0,
  }))
})
const yearlyExpenses = ref<any>(null)
const currentMonthBalance = ref<any>(null)
const recentExpenses = ref<DailyExpense[]>([])
const pendingDcaTasks = ref<any[]>([])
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

function formatCurrency(val: number) {
  return formatCurrencyValue(val, selectedCurrency.value)
}

function splitCurrency(val: number) {
  const curUpper = (selectedCurrency.value || 'CNY').toUpperCase()
  const map: Record<string, { symbol: string; digits: number }> = {
    CNY: { symbol: '¥', digits: 2 },
    USD: { symbol: '$', digits: 2 },
    EUR: { symbol: '€', digits: 2 },
    HKD: { symbol: 'HK$', digits: 2 },
    JPY: { symbol: '¥', digits: 0 },
    GBP: { symbol: '£', digits: 2 },
    USDT: { symbol: '₮', digits: 2 },
  }
  const meta = map[curUpper] || { symbol: `${curUpper} `, digits: 2 }
  const n = Number(val || 0)
  const numStr = Math.abs(n).toLocaleString('zh-CN', {
    minimumFractionDigits: meta.digits,
    maximumFractionDigits: meta.digits,
  })
  return { symbol: n < 0 ? `-${meta.symbol}` : meta.symbol, value: numStr }
}

function formatCurrencyValue(val: number, cur = 'CNY') {
  const curUpper = (cur || 'CNY').toUpperCase()
  const map: Record<string, { symbol: string; digits: number }> = {
    CNY: { symbol: '¥', digits: 2 },
    USD: { symbol: '$', digits: 2 },
    EUR: { symbol: '€', digits: 2 },
    HKD: { symbol: 'HK$', digits: 2 },
    JPY: { symbol: '¥', digits: 0 },
    GBP: { symbol: '£', digits: 2 },
    USDT: { symbol: '₮', digits: 2 },
  }
  const meta = map[curUpper] || { symbol: `${curUpper} `, digits: 2 }
  const n = Number(val || 0)
  const absStr = Math.abs(n).toLocaleString('zh-CN', {
    minimumFractionDigits: meta.digits,
    maximumFractionDigits: meta.digits,
  })
  return `${n < 0 ? '-' : ''}${meta.symbol}${absStr}`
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

async function loadDashboard() {
  if (!hasCachedData) {
    loading.value = true
  }
  try {
    const res = await summaryApi.get()
    summary.value = res
    setSwrCache(DASHBOARD_CACHE_KEY, res)
    await Promise.allSettled([
      loadYearly(),
      loadCurrentMonth(),
      loadRecent(),
      loadPendingDca(),
      loadMultiCurrency(),
      loadPositionOverview(),
    ])
  } catch (e: any) {
    if (!hasCachedData) {
      ElMessage.error(e?.response?.data?.message || '仪表盘数据加载失败')
    }
  } finally {
    loading.value = false
    isFirstLoad.value = false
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
  const year =
    currentYear.value instanceof Date && !isNaN(currentYear.value.getTime())
      ? currentYear.value.getFullYear()
      : new Date().getFullYear()
  yearlyExpenses.value = await reportsApi.expenseYearly(year)
}

async function loadCurrentMonth() {
  const now = new Date()
  currentMonthBalance.value = await dailyExpensesApi.monthly(now.getFullYear(), now.getMonth() + 1)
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
</script>

<style scoped>
.dashboard {
  display: flex;
  flex-direction: column;
  gap: var(--mf-spacing-md);
  padding-bottom: 12px;
}

.dashboard-content {
  display: flex;
  flex-direction: column;
  gap: var(--mf-spacing-md);
}

.dashboard-content-loading {
  opacity: 0.65;
  pointer-events: none;
  transition: opacity 0.2s ease;
}

/* 顶部货币切换 */
.header-currency-selector {
  display: flex;
  align-items: center;
  gap: 8px;
}

.curr-label {
  font-size: 13px;
  color: var(--mf-text-muted);
  font-weight: 500;
}

.header-currency-selector :deep(.el-radio-button__inner) {
  background: var(--mf-surface-muted);
  border-color: var(--mf-border);
  color: var(--mf-text-muted);
  font-size: 12px;
  transition: var(--mf-transition);
}

.header-currency-selector :deep(.el-radio-button:hover .el-radio-button__inner) {
  color: var(--mf-primary);
  background: var(--mf-surface-hover);
}

.header-currency-selector :deep(.el-radio-button.is-active .el-radio-button__inner),
.header-currency-selector
  :deep(.el-radio-button__original-radio:checked + .el-radio-button__inner) {
  background: var(--mf-primary) !important;
  border-color: var(--mf-primary) !important;
  color: #ffffff !important;
  box-shadow: 0 0 10px rgba(59, 130, 246, 0.3);
}

/* 顶部 Bento 布局 */
.bento-top-row {
  row-gap: 16px;
}

.bento-top-row > .el-col {
  display: flex;
}

/* Hero 净资产大卡 */
.hero-networth-card {
  box-sizing: border-box;
  width: 100%;
  height: 100%;
  min-height: 212px;
  padding: 22px 24px;
  display: flex;
  flex-direction: column;
  justify-content: space-between;
  gap: 12px;
}

.hero-top {
  display: flex;
  justify-content: space-between;
  align-items: center;
}

.hero-label-wrap {
  display: flex;
  align-items: center;
  gap: 8px;
}

.hero-badge {
  font-size: 10px;
  font-weight: 700;
  letter-spacing: 0.08em;
  padding: 2px 8px;
  border-radius: var(--mf-radius-pill);
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.hero-label {
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-regular);
}

.trend-capsule {
  display: flex;
  align-items: center;
  gap: 4px;
  font-size: 12px;
  font-weight: 700;
  font-family: var(--mf-font-mono);
  padding: 3px 10px;
  border-radius: var(--mf-radius-pill);
}

.trend-up {
  background: var(--mf-gain-light);
  color: var(--mf-gain);
  border: 1px solid var(--mf-gain-border);
}

.trend-down {
  background: var(--mf-loss-light);
  color: var(--mf-loss);
  border: 1px solid var(--mf-loss-border);
}

.hero-amount-group {
  display: flex;
  flex-direction: column;
  gap: 6px;
  margin: 4px 0;
}

.hero-amount-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
}

.hero-val-wrap {
  display: flex;
  align-items: baseline;
  gap: 4px;
  min-width: 0;
}

.currency-symbol {
  font-size: 22px;
  font-weight: 600;
  color: var(--mf-primary);
  opacity: 0.85;
}

.hero-main-val {
  font-size: clamp(26px, 2.4vw, 34px);
  font-weight: 800;
  letter-spacing: -0.8px;
  line-height: 1.1;
  color: var(--mf-text-main);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.hero-quick-actions {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-shrink: 0;
}

.hero-action-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  border-radius: var(--mf-radius-md);
  font-weight: 500;
}

.hero-delta-row {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12px;
}

.delta-label {
  color: var(--mf-text-muted);
}

.delta-val {
  font-family: var(--mf-font-mono);
  font-weight: 600;
}

/* 一体化微型多币种配比条 */
.mini-fx-section {
  display: flex;
  flex-direction: column;
  gap: 8px;
  margin-top: auto;
  padding-top: 14px;
  border-top: 1px solid var(--mf-border-subtle);
}

.mini-fx-bar {
  display: flex;
  height: 4px;
  border-radius: 2px;
  overflow: hidden;
  background: var(--mf-border);
}

.mini-fx-segment {
  height: 100%;
  transition: width 0.3s ease;
}

.mini-fx-chips {
  display: flex;
  flex-wrap: wrap;
  gap: 12px;
}

.mini-fx-chip {
  display: flex;
  align-items: center;
  gap: 6px;
  cursor: pointer;
  padding: 2px 6px;
  border-radius: 4px;
  transition: var(--mf-transition);
}

.mini-fx-chip:hover {
  background: var(--mf-surface-hover);
}

.mini-fx-chip.active {
  background: var(--mf-primary-light);
}

.fx-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
}

.fx-name {
  font-size: 11px;
  font-weight: 600;
  color: var(--mf-text-regular);
}

.fx-pct {
  font-size: 11px;
  color: var(--mf-text-muted);
}

/* 右侧次级 Bento 2×2 指标组 */
.bento-secondary-group {
  box-sizing: border-box;
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 12px;
  width: 100%;
  height: 100%;
}

.bento-sub-card {
  box-sizing: border-box;
  min-width: 0;
  padding: 16px 18px;
  border-radius: var(--mf-radius-lg);
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
  backdrop-filter: blur(16px);
  -webkit-backdrop-filter: blur(16px);
  box-shadow: var(--mf-shadow-sm);
  transition: var(--mf-transition);
  display: flex;
  flex-direction: column;
  justify-content: space-between;
}

.bento-sub-card:hover {
  transform: translateY(-2px);
  border-color: var(--mf-border-hover);
  box-shadow: var(--mf-shadow-md);
}

.sub-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 6px;
}

.sub-title-row {
  display: flex;
  align-items: center;
  gap: 8px;
}

.sub-title {
  font-size: 12px;
  color: var(--mf-text-muted);
  font-weight: 500;
}

.debt-ratio-badge {
  font-size: 10px;
  padding: 1px 6px;
  border-radius: 4px;
  background: var(--mf-liability-light);
  color: var(--mf-liability);
  border: 1px solid var(--mf-liability-border);
}

.debt-ratio-badge.is-zero {
  background: var(--mf-surface-muted);
  color: var(--mf-text-muted);
  border-color: var(--mf-border);
}

.sub-icon-wrap {
  width: 26px;
  height: 26px;
  border-radius: var(--mf-radius-sm);
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 14px;
}

.sub-icon-wrap.assets {
  background: var(--mf-asset-light);
  color: var(--mf-asset);
}

.sub-icon-wrap.liabilities {
  background: var(--mf-liability-light);
  color: var(--mf-liability);
}

.sub-icon-wrap.monthly {
  background: var(--mf-warning-light);
  color: var(--mf-warning);
}

.sub-icon-wrap.daily {
  background: var(--mf-primary-light);
  color: var(--mf-primary);
}

.cny-badge {
  font-size: 10px;
  font-weight: 600;
  padding: 1px 5px;
  border-radius: 4px;
  background: var(--mf-surface-muted);
  color: var(--mf-text-muted);
  border: 1px solid var(--mf-border);
}

.sub-val {
  font-size: clamp(17px, 1.4vw, 20px);
  font-weight: 700;
  letter-spacing: -0.3px;
  line-height: 1.25;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

/* 灵动微胶囊待办 */
.floating-alert-capsule {
  display: flex;
  justify-content: space-between;
  align-items: center;
  background: linear-gradient(135deg, rgba(245, 158, 11, 0.12), rgba(245, 158, 11, 0.05));
  border: 1px solid var(--mf-warning-border);
  border-radius: var(--mf-radius-pill);
  padding: 6px 16px;
  margin-bottom: 4px;
  box-shadow: var(--mf-shadow-sm);
}

.floating-alert-capsule strong {
  color: var(--mf-warning);
}

.capsule-left {
  display: flex;
  align-items: center;
  gap: 10px;
  font-size: 13px;
  color: var(--mf-text-regular);
}

.pulse-dot-amber {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background: var(--mf-warning);
  box-shadow: 0 0 8px var(--mf-warning);
  animation: pulse-glow 2s infinite ease-in-out;
}

.capsule-btn {
  font-weight: 600;
}

/* 图表与通用卡片 */
.charts-row {
  row-gap: 16px;
}

.charts-row > .el-col {
  display: flex;
}

.chart-card {
  box-sizing: border-box;
  width: 100%;
  height: 100%;
  display: flex;
  flex-direction: column;
  border-radius: var(--mf-radius-lg);
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
  backdrop-filter: blur(16px);
  -webkit-backdrop-filter: blur(16px);
  box-shadow: var(--mf-shadow-sm);
  transition: var(--mf-transition);
}

.chart-card:hover {
  border-color: var(--mf-border-hover);
  box-shadow: var(--mf-shadow-glow);
}

.chart-card :deep(.el-card__body) {
  flex: 1;
  display: flex;
  flex-direction: column;
  min-height: 0;
}

:deep(.el-card__header) {
  padding: 12px 18px;
  border-bottom: 1px solid var(--mf-border-subtle);
  background: var(--mf-surface);
  flex-shrink: 0;
}

.card-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  min-height: 24px;
}

.card-header-actions {
  display: flex;
  align-items: center;
  gap: 8px;
}

.header-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.total-pnl-inline {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  color: var(--mf-text-muted);
  font-weight: 500;
}

.header-date-picker {
  width: 120px;
}

.nw-chart-wrap {
  height: 320px;
  width: 100%;
  overflow: hidden;
}

.pie-chart-wrap {
  height: 320px;
  width: 100%;
  overflow: hidden;
}

.bottom-panel-body {
  height: 290px;
  width: 100%;
  overflow: hidden;
}

.stream-table-wrap {
  height: 290px;
  width: 100%;
  overflow: hidden;
}

.stream-category-pill {
  font-size: 11px;
  font-weight: 500;
  padding: 2px 8px;
  border-radius: 4px;
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.stream-note {
  font-size: 12px;
  color: var(--mf-text-muted);
}

@media (max-width: 992px) {
  .hero-networth-card {
    min-height: 196px;
    padding: 20px;
  }
  .bento-secondary-group {
    height: auto;
  }
}

@media (max-width: 768px) {
  .curr-label {
    display: none;
  }
  .header-currency-selector {
    width: 100%;
    overflow-x: auto;
    padding-bottom: 4px;
  }
}

@media (max-width: 480px) {
  .hero-amount-row {
    flex-direction: column;
    align-items: flex-start;
  }
  .bento-secondary-group {
    grid-template-columns: 1fr;
  }
}
</style>
