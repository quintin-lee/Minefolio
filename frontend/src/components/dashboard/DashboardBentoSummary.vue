<template>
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
            <span aria-hidden="true" class="dir-tri">{{
              netWorthChange.isPositive ? '▲' : '▼'
            }}</span>
            <span>{{ netWorthChange.isPositive ? '+' : '' }}{{ netWorthChange.pct }}%</span>
          </div>
        </div>

        <div class="hero-amount-group">
          <div class="hero-amount-row">
            <div class="hero-val-wrap">
              <span
                v-if="showAmount"
                class="currency-symbol"
                :class="{ 'zero-text': displayNetWorth === 0 }"
                >{{ splitCurrency(displayNetWorth, selectedCurrency).symbol }}</span
              >
              <span
                class="hero-main-val mf-amount-mask tabular-nums"
                :class="
                  displayNetWorth < 0 ? 'expense-text' : displayNetWorth === 0 ? 'zero-text' : ''
                "
                :data-amount-redacted="!showAmount ? 'vue' : undefined"
                :aria-label="!showAmount ? t('settings.amountHiddenAria') : undefined"
                >{{
                  showAmount ? splitCurrency(displayNetWorth, selectedCurrency).value : '****'
                }}</span
              >
            </div>
            <div class="hero-quick-actions">
              <el-button
                type="primary"
                size="small"
                class="hero-action-btn"
                @click="emit('quickRecord')"
              >
                <Icon icon="ph:plus-bold" /> 记一笔
              </el-button>
              <el-button plain size="small" class="hero-action-btn" @click="emit('goHoldings')">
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
          v-if="multiCurrency && multiCurrency.currencies && multiCurrency.currencies.length > 0"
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
              @click="emit('selectCurrency', c.currency)"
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
            {{ formatCurrencyValue(displayTotalAssets, selectedCurrency) }}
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
            {{ formatCurrencyValue(Math.abs(displayTotalLiabilities), selectedCurrency) }}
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
            :class="amountClass(currentMonthBalance ?? 0)"
          >
            {{ formatCurrencyValue(currentMonthBalance ?? 0, 'CNY') }}
          </div>
        </div>

        <!-- 当日收益 -->
        <div class="bento-sub-card daily-card">
          <div class="sub-header">
            <div class="sub-title-row">
              <span class="sub-title">当日收益</span>
              <span v-if="selectedCurrency !== 'CNY'" class="cny-badge">CNY</span>
              <span
                v-if="dailyPnlPct !== undefined && dailyPnlPct !== 0"
                class="daily-pct-badge"
                :class="amountClass(dailyPnl, 'gain-text', 'loss-text')"
              >
                <span aria-hidden="true" class="dir-tri">{{ dailyPnlPct > 0 ? '▲' : '▼' }}</span>
                {{ dailyPnlPct > 0 ? '+' : '' }}{{ dailyPnlPct.toFixed(2) }}%
              </span>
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
          <div v-if="dailyDateLabel" class="daily-date-sub">净值日期 {{ dailyDateLabel }}</div>
        </div>
      </div>
    </el-col>
  </el-row>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { getActivePinia } from 'pinia'
import { Icon } from '@iconify/vue'
import { useI18n } from '@/composables/useI18n'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import type { MultiCurrencySummary } from '@/types'
import { amountClass, localToday, positiveAmountClass } from '@/utils/format'
import { formatCurrencyValue, splitCurrency } from '@/composables/useDashboardData'

const { t } = useI18n()
const showAmount = computed(() => (getActivePinia() ? useDisplaySettingsStore().showAmount : true))

const fxColors = [
  'var(--mf-chart-1)',
  'var(--mf-chart-4)',
  'var(--mf-chart-6)',
  'var(--mf-chart-3)',
  'var(--mf-chart-5)',
  'var(--mf-chart-8)',
]

const props = defineProps<{
  selectedCurrency: string
  multiCurrency: MultiCurrencySummary | null
  displayNetWorth: number
  displayTotalAssets: number
  displayTotalLiabilities: number
  debtRatio: string
  currentMonthBalance: number
  dailyPnl: number
  dailyPnlPct?: number
  dailyPnlDate?: string
  netWorthChange: { diff: number; pct: string; isPositive: boolean } | null
}>()

const dailyDateLabel = computed(() => {
  if (!props.dailyPnlDate) return ''
  if (props.dailyPnlDate === localToday()) return ''
  return props.dailyPnlDate.slice(5)
})

const emit = defineEmits<{
  quickRecord: []
  goHoldings: []
  selectCurrency: [currency: string]
}>()
</script>

<style scoped>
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
  padding: 24px 26px;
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
  letter-spacing: 0.1em;
  padding: 2px 8px;
  border-radius: var(--mf-radius-pill);
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.hero-label {
  font-size: 12.5px;
  font-weight: 600;
  letter-spacing: 0.04em;
  color: var(--mf-text-muted);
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

.dir-tri {
  font-size: 9px;
  line-height: 1;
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
  font-size: clamp(28px, 2.5vw, 36px);
  font-weight: 800;
  letter-spacing: -0.03em;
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
  height: 6px;
  gap: 2px;
  border-radius: var(--mf-radius-pill);
  overflow: hidden;
  background: var(--mf-surface-muted);
}

.mini-fx-segment {
  height: 100%;
  border-radius: var(--mf-radius-pill);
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
  padding: 18px 20px;
  border-radius: var(--mf-radius-lg);
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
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
  letter-spacing: 0.02em;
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
  width: 28px;
  height: 28px;
  border-radius: 8px;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 15px;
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
  font-size: clamp(18px, 1.5vw, 22px);
  font-weight: 700;
  letter-spacing: -0.02em;
  line-height: 1.25;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.daily-pct-badge {
  font-size: 11px;
  font-weight: 600;
  font-family: var(--mf-font-mono);
}

.daily-date-sub {
  font-size: 10px;
  color: var(--mf-text-muted);
  margin-top: 2px;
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
