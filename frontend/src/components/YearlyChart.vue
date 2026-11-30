<template>
  <div class="yearly-chart-host" :style="{ minHeight: props.minHeight }">
    <div ref="chartRef" class="chart-canvas"></div>
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted, onUnmounted, watch } from 'vue'
import echarts, { type ECharts } from '@/utils/echarts'
import type { ExpenseYearlyReport } from '@/api/reports'
import {
  resolveChartPalette,
  useChartThemeSync,
  modernTooltipConfig,
  shade,
  withAlpha,
} from '@/utils/echarts-theme'
import { useDisplaySettingsStore } from '@/stores/display-settings'

const props = withDefaults(
  defineProps<{
    data: ExpenseYearlyReport | null
    minHeight?: string
  }>(),
  {
    minHeight: '285px',
  },
)
const displaySettings = useDisplaySettingsStore()
const chartRef = ref<HTMLElement>()
let chart: ECharts | null = null
let resizeObserver: ResizeObserver | null = null
let lastW = 0
let lastH = 0

function ensureChart() {
  if (chart || !chartRef.value) return
  const el = chartRef.value
  if (!el.clientWidth || !el.clientHeight) return
  lastW = el.clientWidth
  lastH = el.clientHeight
  chart = echarts.init(el)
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
  if (chart) chart.resize()
}

watch(() => props.data, updateChart, { deep: true })
watch(() => displaySettings.showAmount, updateChart)
useChartThemeSync(updateChart)

function updateChart() {
  if (!chart) return
  const d = props.data
  const P = resolveChartPalette()
  const masked = !displaySettings.showAmount
  const labels = d?.labels ?? []
  const income = d?.income ?? []
  const expense = d?.expense ?? []
  chart.setOption({
    animationDuration: 800,
    tooltip: {
      ...modernTooltipConfig(P),
      trigger: 'axis',
      axisPointer: { type: 'shadow', shadowStyle: { color: P.primaryLight } },
      valueFormatter: (v: any) => (masked ? '****' : String(v)),
    },
    legend: {
      data: ['收入', '支出'],
      top: 0,
      icon: 'roundRect',
      itemWidth: 14,
      itemHeight: 6,
      textStyle: { color: P.textMuted, fontSize: 11, fontFamily: 'var(--mf-font-mono)' },
    },
    grid: { left: 55, right: 15, top: 35, bottom: 20, containLabel: true },
    xAxis: {
      type: 'category',
      data: labels,
      axisLine: { lineStyle: { color: P.borderSubtle } },
      axisLabel: { color: P.textMuted, fontSize: 11, fontFamily: 'var(--mf-font-mono)' },
      axisTick: { show: false },
    },
    yAxis: {
      type: 'value',
      splitLine: {
        lineStyle: {
          type: 'dashed',
          color: P.isLight ? 'rgba(0, 0, 0, 0.06)' : 'rgba(255, 255, 255, 0.04)',
        },
      },
      axisLabel: {
        color: P.textMuted,
        fontFamily: 'var(--mf-font-mono)',
        fontSize: 11,
        formatter: (v: number) =>
          masked ? '****' : v >= 10000 ? `${(v / 10000).toFixed(1)}w` : v.toString(),
      },
    },
    series: [
      {
        name: '收入',
        type: 'bar',
        barMaxWidth: 18,
        data: income,
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: new echarts.graphic.LinearGradient(0, 0, 0, 1, [
            { offset: 0, color: P.income },
            { offset: 1, color: shade(P.income, 0.78) },
          ]),
        },
        emphasis: {
          itemStyle: {
            shadowBlur: 10,
            shadowColor: withAlpha(P.income, 0.4),
          },
        },
      },
      {
        name: '支出',
        type: 'bar',
        barMaxWidth: 18,
        data: expense,
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: new echarts.graphic.LinearGradient(0, 0, 0, 1, [
            { offset: 0, color: P.expense },
            { offset: 1, color: shade(P.expense, 0.78) },
          ]),
        },
        emphasis: {
          itemStyle: {
            shadowBlur: 10,
            shadowColor: withAlpha(P.expense, 0.4),
          },
        },
      },
    ],
  })
}
</script>

<style scoped>
.yearly-chart-host {
  position: relative;
  width: 100%;
  height: 100%;
  overflow: hidden;
}
.chart-canvas {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
}
</style>
