<template>
  <div class="holdings-page">
    <PageHeader>
      <template #actions>
        <el-button size="small" type="primary" plain :loading="syncing" @click="syncQuotes">
          <Icon v-if="!syncing" icon="ph:arrows-clockwise" style="margin-right: 4px" />
          {{ t('viewsPortfolio.holdings.syncNavBtn') }}
        </el-button>
        <el-button size="small" plain @click="screenshotSyncOpen = true">
          <Icon icon="ph:camera-duotone" style="margin-right: 4px" />
          {{ t('viewsPortfolio.holdings.screenshotSyncBtn') }}
        </el-button>
        <el-button
          size="small"
          plain
          @click="copilotStore.askWithContext(t('viewsPortfolio.holdings.aiDiagnosePrompt'))"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" />
          {{ t('viewsPortfolio.holdings.aiDiagnoseBtn') }}
        </el-button>
        <el-button :icon="Refresh" circle @click="load" />
      </template>
    </PageHeader>

    <!-- 汇总卡片 -->
    <div class="summary-grid-4">
      <SummaryCard
        :label="t('viewsPortfolio.holdings.totalMarketValue')"
        :value="formatCurrency(report?.summary.total_market_value ?? 0)"
        :type="(report?.summary.total_market_value ?? 0) > 0 ? 'asset' : 'neutral'"
        :loading="loading && !report"
      />
      <SummaryCard
        :label="t('viewsPortfolio.holdings.dailyPnl')"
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
        :loading="loading && !report"
      />
      <div>
        <SummaryCard
          :label="t('viewsPortfolio.holdings.totalFloatingPnl')"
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
          :loading="loading && !report"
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
        :label="t('viewsPortfolio.holdings.totalRealizedPnl')"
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
        :loading="loading && !report"
      />
    </div>

    <!-- 图表 -->
    <el-row :gutter="16" class="chart-row">
      <el-col :xs="24" :lg="10">
        <div class="chart-card">
          <div class="chart-title">{{ t('viewsPortfolio.holdings.assetAllocationTitle') }}</div>
          <HoldingsTypePie :data="typeShare" />
        </div>
      </el-col>
      <el-col :xs="24" :lg="14">
        <div class="chart-card">
          <div class="chart-title">{{ t('viewsPortfolio.holdings.costVsValueTitle') }}</div>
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
          <el-table-column :label="t('viewsPortfolio.holdings.colAssetName')" min-width="160">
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
          <el-table-column :label="t('viewsPortfolio.holdings.colType')" width="90">
            <template #default="{ row }">
              <span :class="['type-pill', typePillClass(row.asset_type)]">{{
                typeLabel(row.asset_type)
              }}</span>
            </template>
          </el-table-column>
          <el-table-column
            v-if="!isCompactTable"
            :label="t('viewsPortfolio.holdings.colWeight')"
            width="95"
          >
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

          <el-table-column
            :label="t('viewsPortfolio.holdings.colShares')"
            width="110"
            align="right"
          >
            <template #default="{ row }"
              ><span class="mf-mono mf-amount-mask">{{ row.quantity.toFixed(2) }}</span></template
            >
          </el-table-column>
          <el-table-column
            v-if="!isCompactTable"
            :label="t('viewsPortfolio.holdings.colNav')"
            width="120"
            align="right"
          >
            <template #default="{ row }">
              <div class="stacked-cell">
                <span class="mf-mono mf-amount-mask">{{ row.net_value.toFixed(4) }}</span>
                <span v-if="row.nav_date" class="cny-converted-hint">
                  {{ row.nav_date.slice(5) }}
                  <span v-if="row.is_estimated" class="est-mini-tag">{{
                    t('viewsPortfolio.holdings.estimatedMiniTag')
                  }}</span>
                </span>
              </div>
            </template>
          </el-table-column>
          <el-table-column
            :label="t('viewsPortfolio.holdings.colTotalCost')"
            width="130"
            align="right"
          >
            <template #default="{ row }">
              <div
                style="
                  display: flex;
                  flex-direction: column;
                  align-items: flex-end;
                  justify-content: center;
                "
              >
                <span class="mf-mono mf-amount-mask">{{
                  formatCurrency(row.cost_basis, row.currency)
                }}</span>
                <span v-if="row.quantity > 0" class="cny-converted-hint mf-amount-mask">
                  {{
                    t('viewsPortfolio.holdings.unitPricePrefix', {
                      price: (row.cost_basis / row.quantity).toFixed(4),
                    })
                  }}
                </span>
              </div>
            </template>
          </el-table-column>
          <el-table-column
            :label="t('viewsPortfolio.holdings.colMarketValue')"
            width="130"
            align="right"
          >
            <template #default="{ row }">
              <div
                style="
                  display: flex;
                  flex-direction: column;
                  align-items: flex-end;
                  justify-content: center;
                "
              >
                <span class="mf-mono mf-amount-mask">{{
                  formatCurrency(row.current_value, row.currency)
                }}</span>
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
          <el-table-column
            :label="t('viewsPortfolio.holdings.colDailyPnl')"
            width="135"
            align="right"
          >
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
                    <span class="opening-mini-tag">{{
                      t('viewsPortfolio.holdings.openingMiniTag')
                    }}</span>
                  </el-tooltip>
                  <span v-if="row.is_estimated" class="est-mini-tag">{{
                    t('viewsPortfolio.holdings.estimatedMiniTag')
                  }}</span>
                  <span v-else-if="!row.nav_updated_today && row.nav_date" class="date-mini-tag">
                    {{ row.nav_date.slice(5) }}
                  </span>
                </span>
              </div>
              <span v-else class="cny-converted-hint">—</span>
            </template>
          </el-table-column>
          <el-table-column
            :label="t('viewsPortfolio.holdings.colFloatingPnl')"
            width="120"
            align="right"
          >
            <template #default="{ row }">
              <span :class="['mf-amount-mask', pnlClass(row.floating_pnl)]">{{
                formatSigned(row.floating_pnl, row.currency)
              }}</span>
            </template>
          </el-table-column>
          <el-table-column
            :label="t('viewsPortfolio.holdings.colReturnRate')"
            width="100"
            align="right"
          >
            <template #default="{ row }">
              <span :class="pnlClass(row.floating_pnl)">
                {{ row.floating_pnl > 0 ? '↑' : row.floating_pnl < 0 ? '↓' : '—' }}
                {{ row.floating_pct.toFixed(2) }}%
              </span>
            </template>
          </el-table-column>
          <el-table-column
            v-if="!isCompactTable"
            :label="t('viewsPortfolio.holdings.colRealizedPnl')"
            width="120"
            align="right"
          >
            <template #default="{ row }">
              <span :class="['mf-amount-mask', pnlClass(row.realized_pnl)]">{{
                formatSigned(row.realized_pnl, row.currency)
              }}</span>
            </template>
          </el-table-column>
          <el-table-column label="AI" width="76" align="center" fixed="right">
            <template #default="{ row }">
              <el-tooltip
                :content="t('viewsPortfolio.holdings.aiTooltip', { name: row.name })"
                placement="top"
              >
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
              :title="t('viewsPortfolio.holdings.emptyTitle')"
              :description="t('viewsPortfolio.holdings.emptyDesc')"
            >
              <el-button type="primary" @click="$router.push('/transactions')">{{
                t('viewsPortfolio.holdings.goRecordBtn')
              }}</el-button>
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
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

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
const loading = ref(true)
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
const TYPE_LABEL_KEYS: Record<string, string> = {
  stock: 'viewsPortfolio.holdings.assetTypeStock',
  fund: 'viewsPortfolio.holdings.assetTypeFund',
  bond: 'viewsPortfolio.holdings.assetTypeBond',
  crypto: 'viewsPortfolio.holdings.assetTypeCrypto',
}

function typeLabel(assetType: string): string {
  const key = TYPE_LABEL_KEYS[assetType]
  return key ? t(key) : assetType
}
function typePillClass(assetType: string): string {
  return assetType === 'crypto' ? 'pill-crypto' : 'pill-default'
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
    return (
      t('viewsPortfolio.holdings.dailyUpdated', { updated: upd + est, active }) +
      (est > 0 ? t('viewsPortfolio.holdings.dailyEstimatedSuffix', { estimated: est }) : '')
    )
  }
  if (s.latest_nav_date) {
    return t('viewsPortfolio.holdings.dailyPendingWithDate', { date: s.latest_nav_date.slice(5) })
  }
  return t('viewsPortfolio.holdings.dailyPendingSync')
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
    console.error('Failed to load holdings', e)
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
    ElMessage.success(t('viewsPortfolio.holdings.syncSuccess'))
  } catch (e) {
    console.error('Failed to sync quotes', e)
    ElMessage.error(t('viewsPortfolio.holdings.syncError'))
  } finally {
    syncing.value = false
  }
}

const copilotStore = useCopilotStore()

function diagnoseHolding(row: { asset_id?: number; id?: number; name?: string }) {
  const id = Number(row.asset_id ?? row.id)
  const displayName = row.name || t('viewsPortfolio.holdings.fallbackHoldingName')
  void copilotStore.askWithContext(
    t('viewsPortfolio.holdings.diagnosePrompt', { name: displayName }),
    {
      overrideContext:
        Number.isFinite(id) && id > 0
          ? { page_key: 'holdings', entity_type: 'asset', entity_id: id }
          : { page_key: 'holdings' },
    },
  )
}

usePageCopilotContext(() => ({
  context: { page_key: 'holdings' },
  label: t('viewsPortfolio.holdings.copilotLabel'),
  suggestions: [
    {
      id: 'hold-conc',
      label: t('viewsPortfolio.holdings.copilotConcLabel'),
      mode: 'send',
      prompt: t('viewsPortfolio.holdings.copilotConcPrompt'),
    },
    {
      id: 'hold-pnl',
      label: t('viewsPortfolio.holdings.copilotPnlLabel'),
      mode: 'send',
      prompt: t('viewsPortfolio.holdings.copilotPnlPrompt'),
    },
    {
      id: 'hold-rebalance',
      label: t('viewsPortfolio.holdings.copilotRebalanceLabel'),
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

<style scoped src="@/styles/holdings-page.css"></style>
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
.table-scroll-x {
  overflow-x: auto;
  width: 100%;
}
</style>
