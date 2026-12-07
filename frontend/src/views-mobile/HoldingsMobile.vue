<template>
  <div v-loading="loading && holdings.length > 0" class="holdings-mobile">
    <div class="page-header">
      <div class="mobile-segmented">
        <button class="segmented-item" @click="$router.push('/m/assets')">
          {{ t('nav.assets') }}
        </button>
        <button class="segmented-item active">{{ t('nav.holdings') }}</button>
        <button class="segmented-item" @click="$router.push('/m/market')">
          {{ t('nav.market') }}
        </button>
      </div>
      <div class="header-actions">
        <el-button
          size="small"
          type="primary"
          plain
          :loading="syncing"
          :disabled="!isOnline"
          @click="syncQuotes"
        >
          {{ t('viewsMobileFinance.holdings.syncBtn') }}
        </el-button>
        <el-button size="small" plain :disabled="!isOnline" @click="screenshotSyncOpen = true">
          {{ t('viewsMobileFinance.holdings.ocrBtn') }}
        </el-button>
        <el-button
          :icon="Refresh"
          circle
          :aria-label="t('viewsMobileFinance.holdings.refreshAriaLabel')"
          @click="load"
        />
      </div>
    </div>
    <div v-if="approximate || ratesCachedAt" class="cache-row">
      <span v-if="approximate" class="cache-pill">{{
        t('viewsMobileFinance.holdings.offlineApproxPill')
      }}</span>
      <span v-if="ratesCachedAt" class="cache-pill">{{
        t('viewsMobileFinance.holdings.ratesCachedPill', { time: ratesCachedAt })
      }}</span>
    </div>

    <!-- 汇总卡片 -->
    <div class="summary-row">
      <div class="kpi-card">
        <span class="label">{{ t('viewsMobileFinance.holdings.totalMarketValue') }}</span>
        <b class="value mf-amount-mask">{{ formatCurrency(summary.total_market_value) }}</b>
      </div>
      <div class="kpi-card" :class="pnlCardClass(summary.total_daily_pnl ?? 0)">
        <span class="label">{{ t('viewsMobileFinance.holdings.dailyPnl') }}</span>
        <b class="value mf-amount-mask">{{ formatSigned(summary.total_daily_pnl ?? 0) }}</b>
        <span class="sub-meta">
          {{ (summary.daily_pnl_pct ?? 0) > 0 ? '+' : ''
          }}{{ (summary.daily_pnl_pct ?? 0).toFixed(2) }}%
          <template v-if="mobileDailyHint"> · {{ mobileDailyHint }}</template>
        </span>
      </div>
      <div class="kpi-card" :class="pnlCardClass(summary.total_floating_pnl)">
        <span class="label">{{ t('viewsMobileFinance.holdings.floatingPnl') }}</span>
        <b class="value mf-amount-mask">{{ formatSigned(summary.total_floating_pnl) }}</b>
      </div>
      <div class="kpi-card">
        <span class="label">{{ t('viewsMobileFinance.holdings.realizedPnl') }}</span>
        <b class="value mf-amount-mask">{{ formatSigned(summary.total_realized_pnl) }}</b>
      </div>
    </div>

    <!-- 集中度与图表分析 -->
    <div v-if="holdings.length > 0" class="analytics-card">
      <div class="analytics-head">
        <ConcentrationBadge
          :hhi="concentration.hhi"
          :max-holding-weight="concentration.maxWeight"
        />
        <div class="chart-toggle">
          <button
            type="button"
            class="toggle-pill"
            :class="{ active: chartTab === 'pie' }"
            @click="chartTab = 'pie'"
          >
            {{ t('viewsMobileFinance.holdings.tabAllocation') }}
          </button>
          <button
            type="button"
            class="toggle-pill"
            :class="{ active: chartTab === 'bar' }"
            @click="chartTab = 'bar'"
          >
            {{ t('viewsMobileFinance.holdings.tabCostCompare') }}
          </button>
          <button
            type="button"
            class="toggle-pill"
            :class="{ active: chartTab === 'calendar' }"
            @click="chartTab = 'calendar'"
          >
            {{ t('viewsMobileFinance.holdings.tabCalendar') }}
          </button>
        </div>
      </div>
      <div v-if="chartTab !== 'calendar'" class="chart-wrap">
        <HoldingsTypePie v-if="chartTab === 'pie'" :data="typeShare" />
        <HoldingsCostBar v-else :data="barData" />
      </div>
      <HoldingsDailyPnlPanel v-else compact :refresh-key="pnlRefreshKey" @backfilled="load" />
    </div>

    <!-- 持仓列表 -->
    <el-alert
      v-if="loadError"
      type="warning"
      show-icon
      :title="t('viewsMobileFinance.holdings.loadErrorAlert')"
      :closable="false"
      style="margin-bottom: 12px"
    />
    <CardGridSkeleton v-if="loading && holdings.length === 0" variant="list" :count="4" />
    <EmptyState
      v-else-if="holdings.length === 0 && !loadError"
      compact
      icon="ph:chart-line-up-duotone"
      :title="t('viewsMobileFinance.holdings.emptyTitle')"
      :description="t('viewsMobileFinance.holdings.emptyDesc')"
    />
    <div
      v-for="h in holdings"
      :key="h.asset_id"
      class="holding-card"
      @click="$router.push(`/m/assets/${h.asset_id}`)"
    >
      <div class="card-top">
        <div class="asset-title-group">
          <span class="asset-name">{{ h.name }}</span>
          <span v-if="h.currency && h.currency !== 'CNY'" class="currency-tag">{{
            h.currency
          }}</span>
        </div>
        <span :class="['type-pill', h.asset_type === 'crypto' ? 'pill-crypto' : 'pill-default']">
          {{ typeLabel(h.asset_type) }}
        </span>
      </div>
      <div class="card-row">
        <span class="meta"
          >{{ t('viewsMobileFinance.holdings.sharesLabel') }}
          <span class="mf-amount-mask">{{ h.quantity.toFixed(2) }}</span></span
        >
        <span class="meta"
          >{{ t('viewsMobileFinance.holdings.costLabel') }}
          <span class="mf-amount-mask">{{ formatCurrency(h.cost_basis, h.currency) }}</span></span
        >
      </div>

      <div class="card-row">
        <div class="value-group">
          <span class="value mf-amount-mask">{{
            formatCurrency(h.current_value, h.currency)
          }}</span>
          <span
            v-if="h.currency && h.currency !== 'CNY' && exchangeRates[h.currency]"
            class="cny-hint mf-amount-mask"
          >
            ≈ ¥{{
              (Number(h.current_value) * (exchangeRates[h.currency] || 1)).toLocaleString('zh-CN', {
                minimumFractionDigits: 2,
                maximumFractionDigits: 2,
              })
            }}
          </span>
        </div>
        <span :class="['pnl', pnlClass(h.floating_pnl)]"
          ><span class="mf-amount-mask">{{ formatSigned(h.floating_pnl, h.currency) }}</span>
          {{ h.floating_pct >= 0 ? '↑' : '↓' }}{{ Math.abs(h.floating_pct).toFixed(2) }}%</span
        >
      </div>
      <div v-if="h.has_daily_pnl" class="card-row daily-row">
        <span class="meta">
          {{
            h.nav_updated_today
              ? t('viewsMobileFinance.holdings.dailyPnl')
              : t('viewsMobileFinance.holdings.latestDatePrefix', {
                  date: h.nav_date?.slice(5) ?? '',
                })
          }}
          <span v-if="h.is_opening_day" class="opening-mini-tag">{{
            t('viewsMobileFinance.holdings.openingMiniTag')
          }}</span>
          <span v-if="h.is_estimated" class="est-mini-tag">{{
            t('viewsMobileFinance.holdings.estimatedMiniTag')
          }}</span>
        </span>
        <span :class="['pnl', pnlClass(h.daily_pnl ?? 0)]">
          <span class="mf-amount-mask">{{ formatSigned(h.daily_pnl ?? 0, h.currency) }}</span>
          {{
            formatDailyPnlPct({
              dailyPnl: h.daily_pnl,
              dailyPnlPct: h.daily_pnl_pct,
              isOpeningDay: h.is_opening_day,
            })
          }}
        </span>
      </div>
    </div>
    <HoldingScreenshotSyncDialog
      v-model:visible="screenshotSyncOpen"
      :is-mobile="true"
      @committed="load"
    />
  </div>
</template>

<script setup lang="ts">
import { ref, computed, onMounted, onBeforeUnmount } from 'vue'
import { ElMessage } from 'element-plus'
import { Refresh } from '@element-plus/icons-vue'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import {
  reportsApi,
  type HoldingsItem,
  type HoldingsReport,
  type HoldingsSummary,
} from '@/api/reports'
import { marketApi } from '@/api/market'
import { formatDailyPnlPct } from '@/utils/daily-pnl-display'
import { formatCurrency, formatSigned } from '@/utils/format'
import { notifyMobileReadError } from '@/utils/http'
import { useOnlineStatus } from '@/composables/useOnlineStatus'
import { deriveLocalHoldings } from '@/composables/mobile/useLocalHoldings'
import { loadViewCache, saveViewCache } from '@/composables/mobile/useViewCache'
import { useI18n } from '@/composables/useI18n'
import ConcentrationBadge from '@/components/ConcentrationBadge.vue'
import HoldingsTypePie from '@/components/HoldingsTypePie.vue'
import HoldingsCostBar from '@/components/HoldingsCostBar.vue'
import HoldingsDailyPnlPanel from '@/components/HoldingsDailyPnlPanel.vue'
import HoldingScreenshotSyncDialog from '@/components/holdings/HoldingScreenshotSyncDialog.vue'

const { t } = useI18n()

const report = ref<HoldingsReport | null>(null)
const loading = ref(false)
const syncing = ref(false)
const screenshotSyncOpen = ref(false)
const pnlRefreshKey = ref(0)
const { isOnline } = useOnlineStatus()
const loadError = ref(false)
const approximate = ref(false)
const ratesCachedAt = ref<string | null>(null)
const exchangeRates = ref<Record<string, number>>({})
const chartTab = ref<'pie' | 'bar' | 'calendar'>('pie')
const summary = ref<HoldingsSummary>({
  total_market_value: 0,
  total_cost_basis: 0,
  total_floating_pnl: 0,
  total_realized_pnl: 0,
  floating_pct: 0,
  total_daily_pnl: 0,
  daily_pnl_pct: 0,
})
const holdings = ref<HoldingsItem[]>([])

const mobileDailyHint = computed(() => {
  const s = summary.value
  const active = s.active_holding_count ?? 0
  if (active <= 0) return ''
  const upd = (s.updated_today_count ?? 0) + (s.estimated_today_count ?? 0)
  if (upd > 0) return t('viewsMobileFinance.holdings.dailyUpdatedHint', { updated: upd, active })
  if (s.latest_nav_date) return s.latest_nav_date.slice(5)
  return ''
})

function toCnyValue(val: number, cur?: string): number {
  if (!cur || cur === 'CNY') return Number(val) || 0
  return (Number(val) || 0) * (exchangeRates.value[cur] || 1)
}

const typeShare = computed(() => {
  const map = new Map<string, number>()
  for (const h of holdings.value) {
    const cnyVal = toCnyValue(h.current_value, h.currency)
    map.set(h.asset_type, (map.get(h.asset_type) ?? 0) + cnyVal)
  }
  return [...map.entries()].map(([name, value]) => ({ name, value }))
})

const barData = computed(() =>
  holdings.value.map((h) => ({
    name: h.name,
    cost_basis: toCnyValue(h.cost_basis, h.currency),
    current_value: toCnyValue(h.current_value, h.currency),
  })),
)

const concentration = computed(() => {
  const vals = holdings.value.map((h) => Math.max(0, toCnyValue(h.current_value, h.currency)))
  const total = vals.reduce((s, v) => s + v, 0)
  if (total <= 0) return { hhi: 0, maxWeight: 0 }
  let hhi = 0
  let maxWeight = 0
  for (const v of vals) {
    const w = v / total
    hhi += w * w
    if (w > maxWeight) maxWeight = w
  }
  return { hhi, maxWeight }
})

function pnlClass(v: number) {
  return v > 0 ? 'gain' : v < 0 ? 'loss' : ''
}
function pnlCardClass(v: number) {
  if (v > 0) return 'profit'
  if (v < 0) return 'loss'
  return ''
}
function typeLabel(tp: string) {
  const keyMap: Record<string, string> = {
    stock: 'viewsMobileFinance.holdings.typeStock',
    fund: 'viewsMobileFinance.holdings.typeFund',
    bond: 'viewsMobileFinance.holdings.typeBond',
    crypto: 'viewsMobileFinance.holdings.typeCrypto',
  }
  const key = keyMap[tp]
  return key ? t(key) : tp
}

let isUnmounted = false
let loadReqSeq = 0

async function load() {
  const reqId = ++loadReqSeq
  loading.value = true
  loadError.value = false

  // 本地优先：先用投资类资产派生持仓，避免首屏空白
  let hadLocalHoldings = false
  try {
    const local = deriveLocalHoldings()
    hadLocalHoldings = local.report.holdings.length > 0
    report.value = local.report
    summary.value = local.report.summary
    holdings.value = local.report.holdings
    approximate.value = true
  } catch (e) {
    console.warn('[HoldingsMobile] deriveLocalHoldings failed, falling back to remote:', e)
  }

  const ratesCache = loadViewCache<Record<string, number>>('exchange_rates')
  if (ratesCache.data) {
    exchangeRates.value = ratesCache.data
    ratesCachedAt.value = ratesCache.updatedAt?.slice(0, 16).replace('T', ' ') ?? null
  }

  try {
    const [hRes, rRes] = await Promise.allSettled([
      reportsApi.holdings(),
      marketApi.getExchangeRates(),
    ])
    if (isUnmounted || reqId !== loadReqSeq) return
    if (hRes.status === 'fulfilled' && hRes.value) {
      report.value = hRes.value
      summary.value = hRes.value.summary
      holdings.value = hRes.value.holdings
      approximate.value = false
    } else if (hRes.status === 'rejected') {
      if (!hadLocalHoldings) {
        loadError.value = true
        notifyMobileReadError(hRes.reason, t('viewsMobileFinance.holdings.readErrResource'))
      }
      approximate.value = hadLocalHoldings
      console.error('[HoldingsMobile] remote holdings failed, using local derived:', hRes.reason)
    }
    if (rRes.status === 'fulfilled' && rRes.value) {
      exchangeRates.value = rRes.value
      saveViewCache('exchange_rates', rRes.value)
      ratesCachedAt.value = null
    }
  } catch (e) {
    if (isUnmounted || reqId !== loadReqSeq) return
    if (!hadLocalHoldings) {
      loadError.value = true
      notifyMobileReadError(e, t('viewsMobileFinance.holdings.readErrResource'))
    }
    console.error('[HoldingsMobile] onMounted failed:', e)
  } finally {
    if (!isUnmounted && reqId === loadReqSeq) {
      loading.value = false
    }
  }
}

async function syncQuotes() {
  if (!isOnline.value) return
  syncing.value = true
  try {
    await marketApi.syncAll()
    if (isUnmounted) return
    await load()
    if (isUnmounted) return
    pnlRefreshKey.value++
    ElMessage.success(t('viewsMobileFinance.holdings.syncSuccess'))
  } catch (e) {
    if (!isUnmounted) {
      console.error('[HoldingsMobile] syncQuotes failed:', e)
      ElMessage.error(t('viewsMobileFinance.holdings.syncFailed'))
    }
  } finally {
    if (!isUnmounted) {
      syncing.value = false
    }
  }
}

onMounted(load)

onBeforeUnmount(() => {
  isUnmounted = true
  loadReqSeq++
})
</script>

<style scoped>
.page-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  margin-bottom: 12px;
}
.cache-row {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  margin: 8px 0;
}
.cache-pill {
  font-size: 11px;
  color: var(--mf-warning);
  border: 1px solid var(--mf-warning);
  border-radius: 999px;
  padding: 2px 8px;
  white-space: nowrap;
}
.summary-row {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 8px;
  margin-bottom: 14px;
}
.header-actions {
  display: inline-flex;
  align-items: center;
  gap: 6px;
}
.kpi-card .sub-meta {
  font-size: 10px;
  color: var(--mf-text-muted);
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.daily-row {
  margin-top: 6px;
  padding-top: 6px;
  border-top: 1px dashed var(--mf-border);
}
.est-mini-tag {
  font-size: 10px;
  padding: 0 3px;
  border-radius: 3px;
  background: rgba(245, 158, 11, 0.16);
  color: #d97706;
  font-weight: 600;
  margin-left: 2px;
}
.kpi-card {
  min-width: 0;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 10px 8px;
  display: flex;
  flex-direction: column;
  gap: 4px;
}
.kpi-card.profit {
  border-color: var(--mf-gain-border);
  background: var(--mf-gain-light);
}
.kpi-card.loss {
  border-color: var(--mf-loss-border);
  background: var(--mf-loss-light);
}
.kpi-card .label {
  color: var(--mf-text-muted);
  font-size: 11px;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.kpi-card .value {
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
  font-size: clamp(12px, 3.4vw, 14px);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.kpi-card.profit .value {
  color: var(--mf-gain);
}
.kpi-card.loss .value {
  color: var(--mf-loss);
}
.analytics-card {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 12px;
  margin-bottom: 14px;
}
.analytics-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 8px;
  margin-bottom: 10px;
}
.chart-toggle {
  display: inline-flex;
  gap: 4px;
  background: var(--mf-surface-muted);
  padding: 2px;
  border-radius: 8px;
}
.toggle-pill {
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  font-size: 11px;
  padding: 4px 10px;
  border-radius: 6px;
  cursor: pointer;
}
.toggle-pill.active {
  background: var(--mf-surface);
  color: var(--mf-primary);
  font-weight: 600;
}
.chart-wrap {
  height: 240px;
}
.holding-card {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 14px;
  margin-bottom: 10px;
  cursor: pointer;
}
.card-top {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
  margin-bottom: 8px;
}
.asset-title-group {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
  flex: 1;
}
.asset-name {
  font-weight: 600;
  font-size: 15px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.currency-tag {
  flex-shrink: 0;
  font-size: 10px;
  padding: 1px 6px;
  border-radius: 4px;
  background: var(--mf-info-light);
  color: var(--mf-info);
  border: 1px solid var(--mf-info-border);
}
.type-pill {
  flex-shrink: 0;
  font-size: 11px;
  padding: 2px 8px;
  border-radius: 9999px;
  background: var(--mf-info-light);
  color: var(--mf-info);
  border: 1px solid var(--mf-info-border);
  font-weight: 500;
}
.type-pill.pill-crypto {
  background: rgba(124, 58, 237, 0.08);
  color: var(--mf-accent);
  border-color: rgba(124, 58, 237, 0.15);
}
.card-row {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  font-size: 13px;
}
.card-row .meta {
  color: var(--mf-text-muted);
}
.value-group {
  display: flex;
  flex-direction: column;
  align-items: flex-start;
  gap: 2px;
  min-width: 0;
}
.value-group .value {
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
  font-weight: 500;
}
.value-group .cny-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
}
.pnl {
  white-space: nowrap;
  font-size: 12px;
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
}
.pnl.gain {
  color: var(--mf-gain);
}
.pnl.loss {
  color: var(--mf-loss);
}
.opening-mini-tag {
  font-size: 10px;
  padding: 0 4px;
  border-radius: 3px;
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  font-weight: 600;
  margin-left: 4px;
}
</style>
