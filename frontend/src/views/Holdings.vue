<template>
  <div class="holdings-page">
    <PageHeader :title="t('nav.holdings')">
      <template #actions>
        <el-button size="small" type="primary" plain :loading="syncing" @click="syncQuotes">
          <Icon v-if="!syncing" icon="ph:arrows-clockwise" style="margin-right: 4px" /> 同步净值
        </el-button>
        <el-button size="small" plain @click="screenshotSyncOpen = true">
          <Icon icon="ph:camera-duotone" style="margin-right: 4px" /> 截图同步
        </el-button>
        <el-button
          size="small"
          plain
          @click="copilotStore.askWithContext('诊断当前持仓集中度与风险')"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> AI 诊断组合
        </el-button>
        <el-button :icon="Refresh" circle @click="load" />
      </template>
    </PageHeader>

    <!-- 汇总卡片 -->
    <div class="summary-grid-4">
      <SummaryCard
        label="总市值"
        :value="formatCurrency(report?.summary.total_market_value ?? 0)"
        :type="(report?.summary.total_market_value ?? 0) > 0 ? 'asset' : 'neutral'"
      />
      <SummaryCard
        label="当日盈亏"
        :value="formatSigned(report?.summary.total_daily_pnl ?? 0)"
        :type="
          (report?.summary.total_daily_pnl ?? 0) > 0
            ? 'gain'
            : (report?.summary.total_daily_pnl ?? 0) < 0
              ? 'loss'
              : 'neutral'
        "
        :badge="`${(report?.summary.daily_pnl_pct ?? 0) > 0 ? '+' : ''}${(report?.summary.daily_pnl_pct ?? 0).toFixed(2)}%`"
        :badge-type="
          (report?.summary.total_daily_pnl ?? 0) > 0
            ? 'gain'
            : (report?.summary.total_daily_pnl ?? 0) < 0
              ? 'loss'
              : 'neutral'
        "
        :subtext="dailyStatusText"
        :extra-class="dailyCardClass"
      />
      <div>
        <SummaryCard
          label="总浮动盈亏"
          :value="formatSigned(report?.summary.total_floating_pnl ?? 0)"
          :type="
            (report?.summary.total_floating_pnl ?? 0) > 0
              ? 'gain'
              : (report?.summary.total_floating_pnl ?? 0) < 0
                ? 'loss'
                : 'neutral'
          "
          :badge="`${(report?.summary.floating_pct ?? 0) > 0 ? '+' : ''}${(report?.summary.floating_pct ?? 0).toFixed(2)}%`"
          :badge-type="
            (report?.summary.total_floating_pnl ?? 0) > 0
              ? 'gain'
              : (report?.summary.total_floating_pnl ?? 0) < 0
                ? 'loss'
                : 'neutral'
          "
          :extra-class="floatCardClass"
        />
        <el-progress
          v-if="Math.abs(report?.summary.floating_pct ?? 0) > 0"
          :percentage="Math.min(100, Math.abs(report?.summary.floating_pct ?? 0))"
          :color="floatPnlColor"
          :show-text="false"
          :stroke-width="3"
          class="pnl-progress"
        />
      </div>
      <SummaryCard
        label="总已实现盈亏"
        :value="formatSigned(report?.summary.total_realized_pnl ?? 0)"
        :type="
          (report?.summary.total_realized_pnl ?? 0) > 0
            ? 'gain'
            : (report?.summary.total_realized_pnl ?? 0) < 0
              ? 'loss'
              : 'neutral'
        "
        :badge-type="
          (report?.summary.total_realized_pnl ?? 0) > 0
            ? 'gain'
            : (report?.summary.total_realized_pnl ?? 0) < 0
              ? 'loss'
              : 'neutral'
        "
      />
    </div>

    <!-- 图表 -->
    <el-row :gutter="16" class="chart-row">
      <el-col :xs="24" :lg="10">
        <div class="chart-card">
          <div class="chart-title">资产配置</div>
          <HoldingsTypePie :data="typeShare" />
        </div>
      </el-col>
      <el-col :xs="24" :lg="14">
        <div class="chart-card">
          <div class="chart-title">成本 vs 市值</div>
          <HoldingsCostBar :data="barData" />
        </div>
      </el-col>
    </el-row>

    <!-- 每日盈亏日历与柱状图 -->
    <HoldingsDailyPnlPanel :refresh-key="pnlRefreshKey" @backfilled="load" />

    <!-- 持仓表格 -->
    <div class="table-card">
      <div class="table-scroll-x">
        <el-table
          v-loading="loading && pagedHoldings.length > 0"
          :data="pagedHoldings"
          class="premium-table"
          row-class-name="premium-row"
          header-cell-class-name="premium-header"
          empty-text=""
        >
          <el-table-column label="标的名称" min-width="160">
            <template #default="{ row }">
              <div class="symbol-cell clickable" @click="$router.push(`/assets/${row.asset_id}`)">
                <span class="asset-name">
                  <Icon
                    :icon="ASSET_ICONS[row.asset_type] ?? 'ph:briefcase'"
                    class="asset-type-icon"
                  />
                  <span class="asset-name-text">{{ row.name }}</span>
                </span>
                <span class="symbol-code">{{ row.symbol || '—' }}</span>
              </div>
            </template>
          </el-table-column>
          <el-table-column label="类型" width="90">
            <template #default="{ row }">
              <span :class="['type-pill', typePillClass(row.asset_type)]">{{
                typeLabel(row.asset_type)
              }}</span>
            </template>
          </el-table-column>
          <el-table-column v-if="!isCompactTable" label="占比" width="95">
            <template #default="{ row }">
              <div class="weight-cell">
                <span class="weight-pct">
                  {{
                    (
                      (toCnyValue(Number(row.current_value), row.currency) /
                        (report?.summary.total_market_value || 1)) *
                      100
                    ).toFixed(1)
                  }}%
                </span>
                <div class="weight-bar-track">
                  <div
                    class="weight-bar-fill"
                    :style="{
                      width: `${Math.min(100, Math.max(0, (toCnyValue(Number(row.current_value), row.currency) / (report?.summary.total_market_value || 1)) * 100))}%`,
                    }"
                  />
                </div>
              </div>
            </template>
          </el-table-column>

          <el-table-column label="份额" width="110" align="right">
            <template #default="{ row }"
              ><span class="mf-mono">{{ row.quantity.toFixed(2) }}</span></template
            >
          </el-table-column>
          <el-table-column v-if="!isCompactTable" label="净值" width="120" align="right">
            <template #default="{ row }">
              <div class="stacked-cell">
                <span class="mf-mono">{{ row.net_value.toFixed(4) }}</span>
                <span v-if="row.nav_date" class="cny-converted-hint">
                  {{ row.nav_date.slice(5) }}
                  <span v-if="row.is_estimated" class="est-mini-tag">估</span>
                </span>
              </div>
            </template>
          </el-table-column>
          <el-table-column label="总成本" width="130" align="right">
            <template #default="{ row }">
              <div
                style="
                  display: flex;
                  flex-direction: column;
                  align-items: flex-end;
                  justify-content: center;
                "
              >
                <span class="mf-mono">{{ formatCurrency(row.cost_basis, row.currency) }}</span>
                <span v-if="row.quantity > 0" class="cny-converted-hint mf-amount-mask">
                  单价 {{ (row.cost_basis / row.quantity).toFixed(4) }}
                </span>
              </div>
            </template>
          </el-table-column>
          <el-table-column label="市值" width="130" align="right">
            <template #default="{ row }">
              <div
                style="
                  display: flex;
                  flex-direction: column;
                  align-items: flex-end;
                  justify-content: center;
                "
              >
                <span class="mf-mono">{{ formatCurrency(row.current_value, row.currency) }}</span>
                <span
                  v-if="row.currency && row.currency !== 'CNY' && exchangeRates[row.currency]"
                  class="cny-converted-hint mf-amount-mask"
                >
                  ≈ ¥{{
                    (Number(row.current_value) * (exchangeRates[row.currency] || 1)).toLocaleString(
                      'zh-CN',
                      { minimumFractionDigits: 2, maximumFractionDigits: 2 },
                    )
                  }}
                </span>
              </div>
            </template>
          </el-table-column>
          <el-table-column label="当日盈亏" width="135" align="right">
            <template #default="{ row }">
              <div v-if="row.has_daily_pnl" class="stacked-cell">
                <span :class="['mf-mono', 'mf-amount-mask', pnlClass(row.daily_pnl ?? 0)]">
                  {{ formatSigned(row.daily_pnl ?? 0, row.currency) }}
                </span>
                <span :class="['cny-converted-hint', pnlClass(row.daily_pnl ?? 0)]">
                  {{
                    formatDailyPnlPct({
                      dailyPnl: row.daily_pnl,
                      dailyPnlPct: row.daily_pnl_pct,
                      isOpeningDay: row.is_opening_day,
                    })
                  }}
                  <el-tooltip
                    v-if="row.is_opening_day"
                    :content="
                      openingDayTooltip({
                        dailyPnl: row.daily_pnl,
                        dailyPnlPct: row.daily_pnl_pct,
                        isOpeningDay: row.is_opening_day,
                      })
                    "
                    placement="top"
                  >
                    <span class="opening-mini-tag">建仓</span>
                  </el-tooltip>
                  <span v-if="row.is_estimated" class="est-mini-tag">估</span>
                  <span v-else-if="!row.nav_updated_today && row.nav_date" class="date-mini-tag">
                    {{ row.nav_date.slice(5) }}
                  </span>
                </span>
              </div>
              <span v-else class="cny-converted-hint">—</span>
            </template>
          </el-table-column>
          <el-table-column label="浮动盈亏" width="120" align="right">
            <template #default="{ row }">
              <span :class="['mf-amount-mask', pnlClass(row.floating_pnl)]">{{
                formatSigned(row.floating_pnl, row.currency)
              }}</span>
            </template>
          </el-table-column>
          <el-table-column label="盈亏率" width="100" align="right">
            <template #default="{ row }">
              <span :class="pnlClass(row.floating_pnl)">
                {{ row.floating_pnl > 0 ? '↑' : row.floating_pnl < 0 ? '↓' : '—' }}
                {{ row.floating_pct.toFixed(2) }}%
              </span>
            </template>
          </el-table-column>
          <el-table-column v-if="!isCompactTable" label="已实现盈亏" width="120" align="right">
            <template #default="{ row }">
              <span :class="['mf-amount-mask', pnlClass(row.realized_pnl)]">{{
                formatSigned(row.realized_pnl, row.currency)
              }}</span>
            </template>
          </el-table-column>
          <el-table-column label="AI" width="76" align="center" fixed="right">
            <template #default="{ row }">
              <el-tooltip :content="`AI 诊断 ${row.name}`" placement="top">
                <el-button link type="primary" @click="diagnoseHolding(row)">
                  <Icon icon="ph:sparkle-duotone" />
                </el-button>
              </el-tooltip>
            </template>
          </el-table-column>
          <template #empty>
            <TableSkeleton v-if="loading" :columns="6" />
            <EmptyState
              v-else
              icon="ph:chart-line-up-duotone"
              title="暂无持仓数据"
              description="录入股票、基金或加密资产买入交易后，这里会自动汇总成本与浮盈"
            >
              <el-button type="primary" @click="$router.push('/transactions')"
                >去记一笔交易</el-button
              >
            </EmptyState>
          </template>
        </el-table>
      </div>
      <div v-if="(report?.holdings.length ?? 0) > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="page"
          v-model:page-size="pageSize"
          :total="report?.holdings.length ?? 0"
          :page-sizes="[10, 20, 50, 100]"
          layout="total, sizes, prev, pager, next, jumper"
          background
          @size-change="handleSizeChange"
        />
      </div>
    </div>
    <HoldingScreenshotSyncDialog v-model:visible="screenshotSyncOpen" @committed="load" />
  </div>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { Refresh } from '@element-plus/icons-vue'
import { Icon } from '@iconify/vue'
import { reportsApi, type HoldingsReport } from '@/api/reports'
import { marketApi } from '@/api/market'
import HoldingsTypePie from '@/components/HoldingsTypePie.vue'
import HoldingsCostBar from '@/components/HoldingsCostBar.vue'
import HoldingsDailyPnlPanel from '@/components/HoldingsDailyPnlPanel.vue'
import HoldingScreenshotSyncDialog from '@/components/holdings/HoldingScreenshotSyncDialog.vue'
import SummaryCard from '@/components/SummaryCard.vue'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import TableSkeleton from '@/components/TableSkeleton.vue'
import { formatCurrency, formatSigned } from '@/utils/format'
import { formatDailyPnlPct, openingDayTooltip } from '@/utils/daily-pnl-display'
import { t } from '@/utils/locale'
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'

const COMPACT_TABLE_QUERY = '(max-width: 1320px)'
const isCompactTable = ref(
  typeof window !== 'undefined' && typeof window.matchMedia === 'function'
    ? window.matchMedia(COMPACT_TABLE_QUERY).matches
    : false,
)
let compactMediaQuery: MediaQueryList | null = null
const handleCompactTableChange = (e: MediaQueryListEvent) => {
  isCompactTable.value = e.matches
}

const report = ref<HoldingsReport | null>(null)
const exchangeRates = ref<Record<string, number>>({})
const loading = ref(false)
const syncing = ref(false)
const screenshotSyncOpen = ref(false)
const pnlRefreshKey = ref(0)

const page = ref(1)
const pageSize = ref(20)

const pagedHoldings = computed(() => {
  const all = report.value?.holdings ?? []
  const start = (page.value - 1) * pageSize.value
  return all.slice(start, start + pageSize.value)
})

function handleSizeChange() {
  page.value = 1
}

const ASSET_ICONS: Record<string, string> = {
  stock: 'ph:trend-up',
  fund: 'ph:trend-up',
  bond: 'ph:trend-up',
  crypto: 'ph:currency-btc',
}
const TYPE_LABELS: Record<string, string> = {
  stock: '股票',
  fund: '基金',
  bond: '债券',
  crypto: '加密货币',
}

function typeLabel(t: string): string {
  return TYPE_LABELS[t] ?? t
}
function typePillClass(t: string): string {
  return t === 'crypto' ? 'pill-crypto' : 'pill-default'
}
function pnlClass(v: number): string {
  return v > 0 ? 'gain-text' : v < 0 ? 'loss-text' : ''
}

const floatCardClass = computed(() => {
  const pnl = report.value?.summary.total_floating_pnl ?? 0
  if (pnl > 0) return 'profit-card'
  if (pnl < 0) return 'loss-card'
  return ''
})

const dailyCardClass = computed(() => {
  const pnl = report.value?.summary.total_daily_pnl ?? 0
  if (pnl > 0) return 'profit-card'
  if (pnl < 0) return 'loss-card'
  return ''
})

const dailyStatusText = computed(() => {
  const s = report.value?.summary
  if (!s) return ''
  const active = s.active_holding_count ?? 0
  if (active === 0) return ''
  const upd = s.updated_today_count ?? 0
  const est = s.estimated_today_count ?? 0
  if (upd + est > 0) {
    return `今日已更新 ${upd + est}/${active}` + (est > 0 ? `（含 ${est} 估）` : '')
  }
  if (s.latest_nav_date) {
    return `最新净值 ${s.latest_nav_date.slice(5)} · 今日待更新`
  }
  return '待同步净值'
})

const floatPnlColor = computed(() => {
  const pnl = report.value?.summary.total_floating_pnl ?? 0
  return pnl >= 0 ? 'var(--mf-gain)' : 'var(--mf-loss)'
})

function toCnyValue(val: number, cur?: string): number {
  if (!cur || cur === 'CNY') return val
  return val * (exchangeRates.value[cur] || 1)
}

const typeShare = computed(() => {
  const map = new Map<string, number>()
  for (const h of report.value?.holdings ?? []) {
    const cnyVal = toCnyValue(h.current_value, h.currency)
    map.set(h.asset_type, (map.get(h.asset_type) ?? 0) + cnyVal)
  }
  return [...map.entries()].map(([name, value]) => ({ name, value }))
})

const barData = computed(() =>
  (report.value?.holdings ?? []).map((h) => ({
    name: h.name,
    cost_basis: toCnyValue(h.cost_basis, h.currency),
    current_value: toCnyValue(h.current_value, h.currency),
  })),
)

async function load() {
  loading.value = true
  try {
    const [hRes, rRes] = await Promise.allSettled([
      reportsApi.holdings(),
      marketApi.getExchangeRates(),
    ])
    if (hRes.status === 'fulfilled' && hRes.value) {
      report.value = hRes.value
    }
    if (rRes.status === 'fulfilled' && rRes.value) {
      exchangeRates.value = rRes.value
    }
  } catch (e) {
    console.error('加载持仓数据失败', e)
  } finally {
    loading.value = false
  }
}

async function syncQuotes() {
  syncing.value = true
  try {
    await marketApi.syncAll()
    await load()
    pnlRefreshKey.value++
    ElMessage.success('净值已同步，当日盈亏已更新')
  } catch (e) {
    console.error('同步净值失败', e)
    ElMessage.error('同步净值失败')
  } finally {
    syncing.value = false
  }
}

const copilotStore = useCopilotStore()

function diagnoseHolding(row: { asset_id?: number; id?: number; name?: string }) {
  const id = Number(row.asset_id ?? row.id)
  const displayName = row.name || '该持仓'
  void copilotStore.askWithContext(`深度诊断持仓「${displayName}」的仓位占比、成本收益与潜在风险`, {
    overrideContext:
      Number.isFinite(id) && id > 0
        ? { page_key: 'holdings', entity_type: 'asset', entity_id: id }
        : { page_key: 'holdings' },
  })
}

usePageCopilotContext(() => ({
  context: { page_key: 'holdings' },
  label: '持仓分析',
  suggestions: [
    {
      id: 'hold-conc',
      label: '诊断持仓集中度与风险',
      mode: 'send',
      prompt: '诊断当前持仓集中度与行业/资产类别风险',
    },
    {
      id: 'hold-pnl',
      label: '分析浮盈浮亏主要来源',
      mode: 'send',
      prompt: '分析当前浮盈与已实现盈亏的主要来源',
    },
    {
      id: 'hold-rebalance',
      label: '组合再平衡建议',
      mode: 'workflow',
      workflowId: 'wf_portfolio_rebalance',
    },
  ],
}))

useDataRefresh(['transactions', 'assets', 'reports'], load)

onMounted(() => {
  if (typeof window !== 'undefined' && typeof window.matchMedia === 'function') {
    compactMediaQuery = window.matchMedia(COMPACT_TABLE_QUERY)
    isCompactTable.value = compactMediaQuery.matches
    compactMediaQuery.addEventListener?.('change', handleCompactTableChange)
  }
  load()
})

onBeforeUnmount(() => {
  compactMediaQuery?.removeEventListener?.('change', handleCompactTableChange)
  compactMediaQuery = null
})
</script>

<style scoped>
.holdings-page {
  min-height: 100%;
  display: flex;
  flex-direction: column;
  gap: 16px;
}
.summary-grid-4 {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 16px;
  flex-shrink: 0;
}
@media (max-width: 1024px) {
  .summary-grid-4 {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
}
@media (max-width: 640px) {
  .summary-grid-4 {
    grid-template-columns: 1fr;
    gap: 10px;
  }
}
.stacked-cell {
  display: flex;
  flex-direction: column;
  align-items: flex-end;
  justify-content: center;
}
.est-mini-tag {
  font-size: 10px;
  padding: 0 3px;
  border-radius: 3px;
  background: rgba(var(--mf-warning-rgb), 0.16);
  color: var(--mf-warning);
  font-weight: 600;
  margin-left: 2px;
}
.opening-mini-tag {
  font-size: 10px;
  padding: 0 3px;
  border-radius: 3px;
  background: rgba(var(--mf-primary-rgb), 0.14);
  color: var(--mf-primary);
  font-weight: 600;
  margin-left: 2px;
}
.date-mini-tag {
  font-size: 10px;
  color: var(--mf-text-muted);
  margin-left: 3px;
}
.symbol-cell.clickable {
  cursor: pointer;
}
.symbol-cell.clickable:hover .asset-name-text {
  color: var(--mf-primary);
}
.cny-converted-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-variant-numeric: tabular-nums;
  margin-top: 2px;
}
.summary-sub {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-left: 4px;
}
.chart-row {
  flex: 0 0 auto;
}
.chart-card,
.table-card {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-lg);
  padding: 16px;
  backdrop-filter: blur(16px);
  -webkit-backdrop-filter: blur(16px);
  box-shadow: var(--mf-shadow-sm);
  transition: var(--mf-transition);
}

.chart-card:hover {
  border-color: var(--mf-border-hover);
  box-shadow: var(--mf-shadow-glow);
}

.chart-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
  margin-bottom: 8px;
}
.table-card {
  display: flex;
  flex-direction: column;
  overflow: visible;
}
.table-scroll-x {
  overflow-x: auto;
  width: 100%;
}
.table-card :deep(.el-table__empty-block),
.table-card :deep(.el-table__body-wrapper) {
  min-height: 180px;
}
.premium-table {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-surface-muted);
}
.pagination-bar {
  position: sticky;
  bottom: 0;
  z-index: 10;
  background: var(--mf-table-sticky-bg);
  display: flex;
  justify-content: flex-end;
  padding: 12px 0;
  margin-top: 12px;
  border-top: 1px solid var(--mf-border);
  flex-shrink: 0;
}
.profit-card {
  background: var(--mf-gain-light);
  border-color: var(--mf-gain-border);
}
.loss-card {
  background: var(--mf-loss-light);
  border-color: var(--mf-loss-border);
}
.symbol-cell {
  display: flex;
  flex-direction: column;
  gap: 2px;
}
.asset-name {
  font-weight: 600;
  display: flex;
  align-items: center;
  gap: 6px;
  color: var(--mf-text-main);
}
.asset-type-icon {
  font-size: 16px;
  color: var(--mf-primary);
  flex-shrink: 0;
}
.symbol-code {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-family: var(--mf-font-mono);
  padding-left: 22px;
}
.weight-cell {
  display: flex;
  flex-direction: column;
  gap: 4px;
}
.weight-pct {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-family: var(--mf-font-mono);
}
.weight-bar-track {
  width: 100%;
  height: 4px;
  background: var(--mf-surface-muted);
  border-radius: var(--mf-radius-pill);
  overflow: hidden;
}
.weight-bar-fill {
  height: 100%;
  background: linear-gradient(90deg, var(--mf-primary), var(--mf-accent));
  border-radius: var(--mf-radius-pill);
  transition: width 0.3s ease;
}

.type-pill {
  font-size: 11px;
  padding: 2px 8px;
  border-radius: var(--mf-radius-pill);
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
  font-weight: 500;
}
.type-pill.pill-crypto {
  background: var(--mf-accent-light);
  color: var(--mf-accent);
  border-color: var(--mf-accent);
}

.pnl-progress {
  margin-top: 6px;
  width: 100%;
}

.mf-mono {
  font-variant-numeric: tabular-nums;
  font-family: var(--mf-font-mono);
}

@media (max-width: 768px) {
  .holdings-page {
    height: auto;
    overflow: visible;
  }

  .table-card {
    flex: none;
    overflow: visible;
  }

  .pagination-bar {
    position: static;
  }
}
</style>
