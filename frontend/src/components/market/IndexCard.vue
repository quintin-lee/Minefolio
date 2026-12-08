<template>
  <div
    class="index-card"
    :class="[
      direction === 'up' ? 'flash-up' : direction === 'down' ? 'flash-down' : '',
      isPositive ? 'trend-positive' : 'trend-negative',
    ]"
    @click="handleClick"
  >
    <div class="card-header">
      <div class="name-box">
        <span class="region-flag">{{ item.region_flag }}</span>
        <span class="index-name">{{ item.name }}</span>
      </div>
      <span class="index-symbol">{{ item.symbol }}</span>
    </div>

    <div class="card-price-row">
      <div class="price-val">
        {{ formatNumber(item.current_price) }}
      </div>
      <div class="price-change-pill" :class="isPositive ? 'pill-up' : 'pill-down'">
        <span>{{ isPositive ? '+' : '' }}{{ formatChange(item.change_amount) }}</span>
        <span>({{ isPositive ? '+' : '' }}{{ formatChange(item.change_percent) }}%)</span>
      </div>
    </div>

    <!-- Mini SVG Sparkline -->
    <div class="card-sparkline">
      <svg viewBox="0 0 200 40" preserveAspectRatio="none" class="sparkline-svg">
        <defs>
          <linearGradient :id="`grad-${item.symbol}`" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" :stop-color="changeColor" stop-opacity="0.3" />
            <stop offset="100%" :stop-color="changeColor" stop-opacity="0.0" />
          </linearGradient>
        </defs>
        <polygon :points="areaPoints" :fill="`url(#grad-${item.symbol})`" />
        <polyline
          :points="linePoints"
          fill="none"
          :stroke="changeColor"
          stroke-width="2"
          stroke-linecap="round"
          stroke-linejoin="round"
        />
      </svg>
    </div>

    <div class="card-footer-stats">
      <span>{{ t('market.indicesData.low') }}: {{ formatNumber(item.low_price) }}</span>
      <span>{{ t('market.indicesData.high') }}: {{ formatNumber(item.high_price) }}</span>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { useI18n } from '@/composables/useI18n'
import { useThemeStore } from '@/stores/theme'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import { resolveChartPalette } from '@/utils/echarts-theme'
import type { GlobalIndexItem } from '@/types'

const props = defineProps<{
  item: GlobalIndexItem
  direction?: 'up' | 'down' | 'same'
}>()

const emit = defineEmits<{
  (e: 'select', item: GlobalIndexItem): void
}>()

const { t } = useI18n()
const theme = useThemeStore()
const displaySettings = useDisplaySettingsStore()

const isPositive = computed(() => Number(props.item.change_percent) >= 0)

/**
 * SVG 无法解析 CSS 变量，因此从 DOM token 解析具体色值。
 * 显式依赖主题与涨跌配色偏好，确保切换时描边/渐变即时更新。
 */
const changeColor = computed(() => {
  void theme.resolvedTheme
  void displaySettings.priceDirection
  const palette = resolveChartPalette()
  return isPositive.value ? palette.gain : palette.loss
})

function formatNumber(val: number | string | undefined | null) {
  if (val === undefined || val === null || val === '') return '0.00'
  const n = Number(val)
  if (isNaN(n)) return '0.00'
  return n.toLocaleString(undefined, { minimumFractionDigits: 2, maximumFractionDigits: 2 })
}

function formatChange(val: number | string | undefined | null) {
  if (val === undefined || val === null || val === '') return '0.00'
  const n = Number(val)
  if (isNaN(n)) return '0.00'
  return n.toFixed(2)
}

function handleClick() {
  emit('select', props.item)
}

const linePoints = computed(() => {
  const rawPts = props.item.sparkline
  let pts: number[] = []
  if (Array.isArray(rawPts)) {
    pts = rawPts.map((v) => Number(v) || 0)
  } else if (typeof rawPts === 'string') {
    try {
      const parsed = JSON.parse(rawPts)
      pts = Array.isArray(parsed) ? parsed.map((v) => Number(v) || 0) : []
    } catch {
      pts = []
    }
  }
  if (!pts || pts.length < 2) return '0,20 200,20'
  const min = Math.min(...pts)
  const max = Math.max(...pts)
  const range = max - min || 1

  return pts
    .map((val, idx) => {
      const x = (idx / (pts.length - 1)) * 200
      const y = 35 - ((val - min) / range) * 30
      return `${x.toFixed(1)},${y.toFixed(1)}`
    })
    .join(' ')
})

const areaPoints = computed(() => {
  const pts = linePoints.value
  return `0,40 ${pts} 200,40`
})
</script>

<style scoped>
.index-card {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border-subtle);
  border-radius: var(--mf-radius-md);
  padding: 14px;
  cursor: pointer;
  transition: var(--mf-transition);
  position: relative;
  overflow: hidden;
}
.index-card:hover {
  transform: translateY(-2px);
  box-shadow: var(--mf-shadow-md);
  border-color: var(--mf-border-hover);
}
.card-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 8px;
}
.name-box {
  display: flex;
  align-items: center;
  gap: 6px;
}
.region-flag {
  font-size: 16px;
}
.index-name {
  font-size: 14px;
  font-weight: 600;
  color: var(--el-text-color-primary);
}
.index-symbol {
  font-size: 11px;
  color: var(--el-text-color-secondary);
  font-family: monospace;
}
.card-price-row {
  display: flex;
  justify-content: space-between;
  align-items: baseline;
  margin-bottom: 6px;
}
.price-val {
  font-size: 22px;
  font-weight: 700;
  font-family: var(--el-font-family);
  color: var(--el-text-color-primary);
}
.price-change-pill {
  display: flex;
  gap: 4px;
  font-size: 12px;
  font-weight: 600;
  padding: 2px 6px;
  border-radius: 4px;
}
.pill-up {
  color: var(--mf-gain);
  background: var(--mf-gain-light);
}
.pill-down {
  color: var(--mf-loss);
  background: var(--mf-loss-light);
}
.card-sparkline {
  height: 40px;
  width: 100%;
  margin: 6px 0;
}
.sparkline-svg {
  width: 100%;
  height: 100%;
}
.card-footer-stats {
  display: flex;
  justify-content: space-between;
  font-size: 11px;
  color: var(--el-text-color-secondary);
}
.flash-up {
  animation: flash-gain 1.2s ease;
}
.flash-down {
  animation: flash-loss 1.2s ease;
}
@keyframes flash-gain {
  0% {
    background: var(--mf-gain-light);
  }
  100% {
    background: var(--mf-surface-card);
  }
}
@keyframes flash-loss {
  0% {
    background: var(--mf-loss-light);
  }
  100% {
    background: var(--mf-surface-card);
  }
}
</style>
