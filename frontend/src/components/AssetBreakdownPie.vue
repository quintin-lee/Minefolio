<template>
  <div class="donut-chart-container" :style="{ height: props.height }">
    <div v-show="hasData" ref="chartRef" class="chart-canvas"></div>
    <div v-show="hasData" class="donut-center-metric" :class="{ 'is-compact': isCompactLayout }">
      <div class="center-title">{{ activeItem ? activeItem.name : '配置总计' }}</div>
      <div class="center-val mf-amount-mask tabular-nums">
        {{ formatCurrency(activeItem ? activeItem.value : totalValue) }}
      </div>
      <div v-if="activeItem" class="center-pct tabular-nums">{{ activeItem.pct.toFixed(1) }}%</div>
      <div v-else class="center-sub muted-text">100%</div>
    </div>
    <el-empty v-if="!hasData" description="暂无资产配置数据" :image-size="64" />
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted, onUnmounted, watch, computed, nextTick } from 'vue'
import echarts, { type ECharts } from '@/utils/echarts'
import { resolveChartPalette, useChartThemeSync, modernTooltipConfig } from '@/utils/echarts-theme'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import { formatCurrency } from '@/utils/format'

const props = withDefaults(
  defineProps<{
    data: { category_name: string; value: number; pct: number }[]
    height?: string
  }>(),
  {
    height: '290px',
  },
)
const emit = defineEmits<{ (e: 'select', categoryName: string): void }>()
const displaySettings = useDisplaySettingsStore()
const chartRef = ref<HTMLElement>()
const activeItem = ref<{ name: string; value: number; pct: number } | null>(null)
const isCompactLayout = ref(false)
let chart: ECharts | null = null
let resizeObserver: ResizeObserver | null = null
let lastW = 0
let lastH = 0

const colors = [
  '#3b82f6',
  '#6366f1',
  '#14b8a6',
  '#f59e0b',
  '#ec4899',
  '#0ea5e9',
  '#8b5cf6',
  '#10b981',
]

const totalValue = computed(() => {
  return (props.data || []).reduce((acc, cur) => acc + (cur.value || 0), 0)
})

const hasData = computed(() => (props.data?.length ?? 0) > 0 && totalValue.value > 0)

function syncCompactLayout(): boolean {
  if (!chartRef.value) return false
  const next = chartRef.value.clientWidth > 0 && chartRef.value.clientWidth < 380
  const changed = next !== isCompactLayout.value
  isCompactLayout.value = next
  return changed
}

function ensureChart() {
  if (chart || !chartRef.value || !hasData.value) return
  const el = chartRef.value
  if (!el.clientWidth || !el.clientHeight) return
  lastW = el.clientWidth
  lastH = el.clientHeight
  syncCompactLayout()
  chart = echarts.init(el)
  chart.on('mouseover', 'series.pie', (params: any) => {
    if (params.data) {
      activeItem.value = {
        name: params.data.name,
        value: params.data.value,
        pct: params.data.pct,
      }
    }
  })
  chart.on('mouseout', 'series.pie', () => {
    activeItem.value = null
  })
  chart.on('click', 'series.pie', (params: any) => {
    if (params?.data?.name) emit('select', params.data.name)
  })
  updateChart()
}
onMounted(() => {
  ensureChart()
  window.addEventListener('resize', handleResize)
  if (chartRef.value) {
    resizeObserver = new ResizeObserver(() => {
      ensureChart()
      handleResize()
    })
    resizeObserver.observe(chartRef.value)
  }
})

onUnmounted(() => {
  window.removeEventListener('resize', handleResize)
  if (resizeObserver) resizeObserver.disconnect()
  if (chart) {
    chart.dispose()
    chart = null
  }
  lastW = 0
  lastH = 0
})

function handleResize() {
  const el = chartRef.value
  if (!el) return
  const w = el.clientWidth
  const h = el.clientHeight
  if (!w || !h || (w === lastW && h === lastH)) return
  lastW = w
  lastH = h
  const changed = syncCompactLayout()
  if (chart) {
    chart.resize()
    if (changed) updateChart()
  }
}

watch(
  () => props.data,
  async () => {
    if (!hasData.value) {
      activeItem.value = null
      if (chart) {
        chart.dispose()
        chart = null
      }
      lastW = 0
      lastH = 0
      return
    }
    await nextTick()
    ensureChart()
    chart?.resize()
    updateChart()
  },
  { deep: true },
)
watch(() => displaySettings.showAmount, updateChart)
useChartThemeSync(updateChart)

function updateChart() {
  if (!chart || !hasData.value) return
  const P = resolveChartPalette()
  const masked = !displaySettings.showAmount
  const compact = isCompactLayout.value
  chart.setOption({
    animationDuration: 800,
    tooltip: {
      ...modernTooltipConfig(P),
      trigger: 'item',
      formatter: (p: any) => {
        const val = masked ? '****' : formatCurrency(p.data.value)
        return `<div style="font-weight:700;color:${p.color};margin-bottom:4px;font-family:var(--mf-font-mono)">${p.data.name}</div>
                <div style="color:${P.textRegular};font-family:var(--mf-font-mono)">金额: ${val}</div>
                <div style="color:${P.textMuted};font-family:var(--mf-font-mono)">占比: ${p.data.pct.toFixed(1)}%</div>`
      },
    },
    legend: compact
      ? {
          type: 'scroll',
          orient: 'horizontal',
          bottom: 0,
          left: 'center',
          textStyle: { color: P.textMuted, fontSize: 11, fontFamily: 'var(--mf-font-mono)' },
          pageTextStyle: { color: P.textMuted, fontSize: 11 },
          icon: 'circle',
          itemWidth: 8,
          itemHeight: 8,
          itemGap: 10,
        }
      : {
          type: 'scroll',
          orient: 'vertical',
          right: '2%',
          top: 'middle',
          textStyle: { color: P.textMuted, fontSize: 11, fontFamily: 'var(--mf-font-mono)' },
          pageTextStyle: { color: P.textMuted, fontSize: 11 },
          icon: 'circle',
          itemWidth: 8,
          itemHeight: 8,
          itemGap: 12,
        },
    series: [
      {
        type: 'pie',
        radius: compact ? ['50%', '68%'] : ['58%', '76%'],
        center: compact ? ['50%', '42%'] : ['35%', '50%'],
        avoidLabelOverlap: true,
        itemStyle: {
          borderRadius: 6,
          borderColor: P.surfaceCard,
          borderWidth: 3,
        },
        label: { show: false },
        labelLine: { show: false },
        emphasis: {
          scale: true,
          scaleSize: 4,
          itemStyle: {
            shadowBlur: 10,
            shadowColor: 'rgba(2, 6, 23, 0.22)',
          },
        },
        data: props.data.map((d, i) => ({
          name: d.category_name,
          value: d.value,
          pct: d.pct,
          itemStyle: { color: colors[i % colors.length] },
        })),
      },
    ],
  })
}
</script>

<style scoped>
.donut-chart-container {
  position: relative;
  width: 100%;
  overflow: hidden;
  display: flex;
  align-items: center;
  justify-content: center;
}
.chart-canvas {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
}
.donut-center-metric {
  position: absolute;
  left: 35%;
  top: 50%;
  transform: translate(-50%, -50%);
  text-align: center;
  pointer-events: none;
  width: 110px;
}
.donut-center-metric.is-compact {
  left: 50%;
  top: 42%;
}
.center-title {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-weight: 500;
  margin-bottom: 2px;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.center-val {
  font-size: 15px;
  font-weight: 700;
  color: var(--mf-text-main);
  line-height: 1.2;
}
.center-pct {
  font-size: 12px;
  font-weight: 600;
  color: var(--mf-primary);
  margin-top: 2px;
}
.center-sub {
  font-size: 11px;
  color: var(--mf-text-placeholder);
  margin-top: 2px;
}
</style>
