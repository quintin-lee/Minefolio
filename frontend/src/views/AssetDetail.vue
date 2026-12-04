<template>
  <div v-loading="loading && Boolean(assetDetail)" class="asset-detail-page">
    <PageHeader :title="assetDetail?.name || '资产详情'">
      <template #actions>
        <el-button
          v-if="assetDetail"
          type="primary"
          plain
          @click="
            copilotStore.askWithContext(
              `深度诊断「${assetDetail.name}」的仓位占比、持仓成本与风险收益`,
            )
          "
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> 问 AI 分析此资产
        </el-button>
        <el-button @click="$router.back()">返回</el-button>
      </template>
    </PageHeader>

    <CardGridSkeleton v-if="loading && !assetDetail" variant="metrics" :count="8" />

    <div v-if="assetDetail" class="detail-content">
      <!-- 核心指标卡片 -->
      <div class="metric-grid">
        <div class="metric-card">
          <div class="metric-label">市值</div>
          <div class="metric-value tabular-nums mf-amount-mask">
            {{ formatCurrency(animCurrentValue, assetDetail.currency) }}
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">持有份额</div>
          <div class="metric-value tabular-nums mf-amount-mask">
            {{ assetDetail.quantity?.toFixed(4) }}
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">摊薄成本</div>
          <div class="metric-value tabular-nums mf-amount-mask">
            {{
              assetDetail.quantity > 0
                ? (assetDetail.cost_basis / assetDetail.quantity).toFixed(4)
                : '—'
            }}
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">最新净值</div>
          <div class="metric-value tabular-nums mf-amount-mask">
            {{ assetDetail.net_value?.toFixed(4) }}
          </div>
        </div>
      </div>

      <!-- 盈亏指标行 -->
      <div class="metric-grid">
        <div class="metric-card">
          <div class="metric-label">浮动盈亏</div>
          <div :class="['metric-value tabular-nums mf-amount-mask', pnlClass(unrealized)]">
            {{ formatCurrency(animUnrealized, assetDetail.currency) }}
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">浮动收益率</div>
          <div :class="['metric-value', pnlClass(unrealized)]">{{ unrealizedPct }}%</div>
        </div>
        <div class="metric-card">
          <div class="metric-label">组合占比</div>
          <div class="metric-value">
            {{ ((assetDetail.portfolio_weight ?? 0) * 100).toFixed(1) }}%
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">
            当日盈亏 / 涨跌
            <span v-if="assetDetail.nav_date" class="nav-date-hint">
              ({{ assetDetail.nav_date.slice(5) }})
            </span>
            <el-tooltip
              v-if="assetDetail.is_opening_day"
              :content="
                openingDayTooltip({
                  dailyPnl: assetDetail.daily_pnl,
                  dailyPnlPct: assetDetail.daily_pnl_pct,
                  isOpeningDay: assetDetail.is_opening_day,
                })
              "
              placement="top"
            >
              <span class="opening-badge">建仓</span>
            </el-tooltip>
            <span v-if="assetDetail.is_estimated" class="est-badge">估</span>
          </div>
          <div :class="['metric-value', pnlClass(assetDetail.daily_pnl ?? dailyChange?.pct ?? 0)]">
            <template v-if="assetDetail.daily_pnl !== undefined">
              <span class="mf-amount-mask">{{
                formatSigned(assetDetail.daily_pnl, assetDetail.currency)
              }}</span>
              <span
                v-if="assetDetail.daily_pnl_pct !== undefined || dailyChange"
                class="daily-pct-sub"
              >
                ({{
                  assetDetail.daily_pnl_pct !== undefined
                    ? formatDailyPnlPct({
                        dailyPnl: assetDetail.daily_pnl,
                        dailyPnlPct: assetDetail.daily_pnl_pct,
                        isOpeningDay: assetDetail.is_opening_day,
                      })
                    : `${(dailyChange?.pct ?? 0) >= 0 ? '+' : ''}${(dailyChange?.pct ?? 0).toFixed(2)}%`
                }})
              </span>
            </template>
            <template v-else-if="dailyChange">
              {{ dailyChange.pct >= 0 ? '+' : '' }}{{ dailyChange.pct?.toFixed(2) }}%
            </template>
            <template v-else>—</template>
          </div>
        </div>
      </div>

      <!-- 每日盈亏记录 -->
      <HoldingsDailyPnlPanel :asset-id="assetId" @backfilled="reloadAll" />

      <!-- 区间收益 tab -->
      <div v-if="assetDetail.interval_returns" class="interval-card">
        <h3>区间收益率</h3>
        <IntervalReturnTabs :data="assetDetail.interval_returns" />
      </div>

      <!-- 净值走势曲线 -->
      <div class="chart-card">
        <div class="card-header">
          <h3>净值走势（近一年）</h3>
        </div>
        <div class="chart-container">
          <AssetPriceLine :data="priceHistory" />
        </div>
      </div>

      <!-- 交易流水 -->
      <div class="txn-card">
        <h3>交易流水</h3>
        <div class="txn-table-wrap">
          <el-table
            :data="assetDetail.transactions"
            size="small"
            max-height="400"
            style="width: 100%; min-width: 540px"
          >
            <el-table-column prop="transaction_date" label="日期" width="160" />
            <el-table-column prop="transaction_type" label="类型" width="108">
              <template #default="{ row }">
                <span>{{ row.transaction_type }}</span>
                <el-tag
                  v-if="row.is_opening"
                  size="small"
                  type="info"
                  effect="plain"
                  round
                  style="margin-left: 4px"
                >
                  期初
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="quantity" label="数量" width="84" align="right">
              <template #default="{ row }">
                <span class="mf-amount-mask">{{ row.quantity ?? '—' }}</span>
              </template>
            </el-table-column>
            <el-table-column prop="price_per_unit" label="单价" width="88" align="right">
              <template #default="{ row }">
                <span class="mf-amount-mask">{{ row.price_per_unit ?? '—' }}</span>
              </template>
            </el-table-column>
            <el-table-column prop="amount" label="金额" min-width="100" align="right">
              <template #default="{ row }">
                <span class="mf-amount-mask">{{
                  formatCurrency(row.amount, row.currency || assetDetail?.currency)
                }}</span>
              </template>
            </el-table-column>
            <el-table-column prop="note" label="备注" min-width="120" show-overflow-tooltip />
            <template #empty>
              <EmptyState
                compact
                icon="ph:arrows-left-right-duotone"
                title="暂无交易流水"
                description="该资产尚无关联的买入、卖出或调账记录"
              />
            </template>
          </el-table>
        </div>
      </div>
    </div>

    <el-alert
      v-else-if="loadError"
      title="无法获取资产详情（当前离线或服务端不可达）"
      type="warning"
      :closable="false"
      show-icon
    />

    <EmptyState
      v-else-if="!loading"
      icon="ph:magnifying-glass-duotone"
      title="资产不存在"
      description="该资产可能已被删除，或不属于当前账本"
    >
      <el-button @click="$router.push('/assets')">返回资产列表</el-button>
    </EmptyState>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, onMounted, onBeforeUnmount, watch } from 'vue'
import { useRoute } from 'vue-router'
import { Icon } from '@iconify/vue'
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'
import { assetsApi } from '@/api/assets'
import { marketApi } from '@/api/market'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import AssetPriceLine from '@/components/AssetPriceLine.vue'
import IntervalReturnTabs from '@/components/IntervalReturnTabs.vue'
import HoldingsDailyPnlPanel from '@/components/HoldingsDailyPnlPanel.vue'
import { formatCurrency, formatSigned } from '@/utils/format'
import { formatDailyPnlPct, openingDayTooltip } from '@/utils/daily-pnl-display'
import { useCountUp } from '@/composables/useCountUp'
import { isNetworkError } from '@/utils/http'
import type { AssetDetailResponse, PriceHistoryItem } from '@/types'

const route = useRoute()
const copilotStore = useCopilotStore()
const loading = ref(true)
const loadError = ref(false)
const assetDetail = ref<AssetDetailResponse | null>(null)
const priceHistory = ref<PriceHistoryItem[]>([])

const assetId = computed(() => Number(route.params.id))

const unrealized = computed(() => {
  if (!assetDetail.value) return 0
  return assetDetail.value.current_value - assetDetail.value.cost_basis
})

const animCurrentValue = useCountUp(() => assetDetail.value?.current_value ?? 0)
const animUnrealized = useCountUp(() => unrealized.value)

const unrealizedPct = computed(() => {
  if (!assetDetail.value || assetDetail.value.cost_basis <= 0) return 0
  return ((unrealized.value / assetDetail.value.cost_basis) * 100).toFixed(2)
})

const dailyChange = computed(() => assetDetail.value?.daily_change ?? null)

function pnlClass(val: number): string {
  if (val > 0) return 'gain-text'
  if (val < 0) return 'loss-text'
  return 'zero-text'
}

let isUnmounted = false
let loadReqSeq = 0

async function loadAsset(targetId: number, reqId: number) {
  try {
    const res = (await assetsApi.detail(targetId)) as unknown as AssetDetailResponse
    if (isUnmounted || reqId !== loadReqSeq) return
    assetDetail.value = res
    loadError.value = false
  } catch (err) {
    if (isUnmounted || reqId !== loadReqSeq) return
    const errStatus = (err as any)?.response?.status
    const errCode = (err as any)?.response?.data?.code
    if (isNetworkError(err)) {
      loadError.value = true
    } else if (!assetDetail.value && errStatus !== 404 && errCode !== 1003) {
      loadError.value = true
    }
  }
}

async function loadPriceHistory(targetId: number, reqId: number) {
  try {
    const hist = await marketApi.priceHistory(targetId, 365)
    if (isUnmounted || reqId !== loadReqSeq) return
    priceHistory.value = hist
  } catch {
    /* ignore */
  }
}

usePageCopilotContext(() => {
  if (!Number.isFinite(assetId.value) || assetId.value <= 0) return null
  const name = assetDetail.value?.name || `#${assetId.value}`
  return {
    context: {
      page_key: 'asset_detail',
      entity_type: 'asset',
      entity_id: assetId.value,
    },
    label: `资产详情 · ${name}`,
    suggestions: [
      {
        id: 'ad-diag',
        label: '诊断仓位、成本与收益',
        mode: 'send',
        prompt: `深度诊断「${name}」的仓位占比、持仓成本与风险收益`,
      },
      {
        id: 'ad-tx',
        label: '复盘近期交易买卖记录',
        mode: 'send',
        prompt: `复盘「${name}」近期的交易买卖与分红记录`,
      },
      {
        id: 'ad-news',
        label: '结合最新资讯评估动态',
        mode: 'send',
        prompt: `结合近期市场资讯评估「${name}」的近期动态`,
      },
    ],
  }
})

async function reloadAll(targetId = assetId.value) {
  if (!Number.isFinite(targetId) || targetId <= 0) {
    loadReqSeq++
    assetDetail.value = null
    priceHistory.value = []
    loadError.value = false
    loading.value = false
    return
  }
  const reqId = ++loadReqSeq
  loading.value = true
  try {
    await Promise.allSettled([loadAsset(targetId, reqId), loadPriceHistory(targetId, reqId)])
  } finally {
    if (!isUnmounted && reqId === loadReqSeq) {
      loading.value = false
    }
  }
}

useDataRefresh(['transactions', 'assets'], () => {
  void reloadAll()
})

watch(assetId, (newId, oldId) => {
  if (newId === oldId) return
  assetDetail.value = null
  priceHistory.value = []
  loadError.value = false
  void reloadAll(newId)
})

onMounted(() => {
  void reloadAll()
})

onBeforeUnmount(() => {
  isUnmounted = true
  loadReqSeq++
})
</script>

<style scoped>
.asset-detail-page {
  display: flex;
  flex-direction: column;
  gap: 16px;
  max-width: 100%;
  overflow-x: hidden;
  box-sizing: border-box;
}

.detail-content {
  display: flex;
  flex-direction: column;
  gap: 16px;
  min-width: 0;
  max-width: 100%;
}

.metric-grid {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 12px;
  flex-shrink: 0;
}

@media (max-width: 900px) {
  .metric-grid {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
}

.metric-card {
  min-width: 0;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-lg);
  padding: 14px 18px;
  box-shadow: var(--mf-shadow-sm);
  box-sizing: border-box;
  transition: var(--mf-transition);
}

.metric-card:hover {
  border-color: var(--mf-border-hover);
  box-shadow: var(--mf-shadow-md);
}

.metric-label {
  font-size: 11px;
  color: var(--mf-text-muted);
  margin-bottom: 4px;
}

.metric-value {
  font-size: 18px;
  font-weight: 700;
  font-family: var(--mf-font-mono);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.gain-text {
  color: var(--mf-gain);
}
.loss-text {
  color: var(--mf-loss);
}
.nav-date-hint {
  color: var(--mf-text-muted);
  margin-left: 2px;
}
.est-badge {
  font-size: 10px;
  padding: 0 4px;
  border-radius: 4px;
  background: rgba(var(--mf-warning-rgb), 0.16);
  color: var(--mf-warning);
  font-weight: 600;
  margin-left: 4px;
}
.opening-badge {
  font-size: 10px;
  padding: 0 4px;
  border-radius: 4px;
  background: rgba(var(--mf-primary-rgb), 0.14);
  color: var(--mf-primary);
  font-weight: 600;
  margin-left: 4px;
}
.daily-pct-sub {
  font-size: 12px;
  font-weight: 500;
  margin-left: 4px;
}

.interval-card,
.chart-card,
.txn-card {
  min-width: 0;
  max-width: 100%;
  overflow: hidden;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-lg);
  padding: 16px 20px;
  box-shadow: var(--mf-shadow-sm);
  box-sizing: border-box;
}

.interval-card h3,
.chart-card h3,
.txn-card h3 {
  margin: 0 0 12px;
  font-family: var(--mf-font-serif);
  font-size: 16px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.card-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 12px;
}

.chart-container {
  height: 220px;
}

.txn-table-wrap {
  width: 100%;
  overflow-x: auto;
  -webkit-overflow-scrolling: touch;
}

@media (max-width: 640px) {
  .metric-value {
    font-size: 15px;
  }
  .interval-card,
  .chart-card,
  .txn-card {
    padding: 12px 14px;
  }
}
</style>
