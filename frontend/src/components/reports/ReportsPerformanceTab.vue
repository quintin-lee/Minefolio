<template>
  <div class="perf-analytics-tab">
    <div class="toolbar-row">
      <div class="radio-group-subtle">
        <el-radio-group
          :model-value="period"
          size="small"
          @update:model-value="emit('update:period', String($event ?? '90d'))"
        >
          <el-radio-button value="30d">近30天</el-radio-button>
          <el-radio-button value="90d">近90天</el-radio-button>
          <el-radio-button value="365d">近1年</el-radio-button>
          <el-radio-button value="ytd">今年以来</el-radio-button>
          <el-radio-button value="all">全部</el-radio-button>
        </el-radio-group>
      </div>

      <div class="toolbar-right">
        <el-select
          :model-value="benchmark"
          size="small"
          style="width: 150px"
          placeholder="选择对比基准"
          @update:model-value="emit('update:benchmark', String($event ?? 'sh000300'))"
        >
          <el-option
            v-for="b in benchmarkOptions"
            :key="b.symbol"
            :label="b.name"
            :value="b.symbol"
          />
          <el-option label="不叠加基准" value="none" />
        </el-select>

        <el-button
          size="small"
          link
          type="primary"
          :disabled="!analytics?.has_data"
          @click="askCopilot"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> AI 绩效诊断
        </el-button>
      </div>
    </div>

    <div v-if="loading && !analytics" v-loading="true" class="loading-box" />
    <EmptyState
      v-else-if="!analytics?.has_data"
      icon="ph:chart-line-up-duotone"
      title="暂无投资绩效历史数据"
      description="记录买入、卖出或分红再投等投资交易流水后，将自动生成 TWRR 净值走势与风险分析"
    />

    <div v-else v-loading="loading" class="tab-layout">
      <!-- 6 项核心绩效与风险指标卡 -->
      <div class="kpi-grid">
        <div class="kpi-card highlight">
          <div class="kpi-label">TWRR 累计收益率</div>
          <div class="kpi-value" :class="amountClass(metrics.twrr_pct, 'gain-text', 'loss-text')">
            {{ formatSignedPct(metrics.twrr_pct) }}
          </div>
          <div class="kpi-sub">
            {{
              metrics.annualized_valid
                ? `年化 ${formatSignedPct(metrics.twrr_annualized_pct)}`
                : `观察 ${metrics.trading_days} 个活跃日`
            }}
          </div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">XIRR 年化收益率</div>
          <div
            class="kpi-value"
            :class="
              metrics.xirr_valid
                ? amountClass(metrics.xirr_pct, 'gain-text', 'loss-text')
                : 'muted-text'
            "
          >
            {{ metrics.xirr_valid ? formatSignedPct(metrics.xirr_pct) : '--' }}
          </div>
          <div class="kpi-sub">
            {{ metrics.xirr_valid ? '资金加权内部收益率' : '需跨日双向现金流' }}
          </div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">超额收益 (vs {{ bench.has_data ? bench.name : '基准' }})</div>
          <div
            class="kpi-value"
            :class="
              bench.has_data
                ? amountClass(bench.excess_pct, 'gain-text', 'loss-text')
                : 'muted-text'
            "
          >
            {{ bench.has_data ? formatSignedPct(bench.excess_pct) : '--' }}
          </div>
          <div class="kpi-sub">
            {{
              bench.has_data
                ? `${bench.name}: ${formatSignedPct(bench.cumulative_pct)}`
                : benchmark === 'none'
                  ? '已关闭基准对比'
                  : '暂无同期指数历史'
            }}
          </div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">最大回撤 (Max DD)</div>
          <div class="kpi-value" :class="metrics.max_drawdown_pct > 0 ? 'loss-text' : 'muted-text'">
            -{{ metrics.max_drawdown_pct.toFixed(2) }}%
          </div>
          <div class="kpi-sub">
            {{
              metrics.max_drawdown_trough_date
                ? `谷底 ${metrics.max_drawdown_trough_date}`
                : '区间无明显回撤'
            }}
          </div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">年化波动率</div>
          <div class="kpi-value">{{ metrics.annualized_volatility_pct.toFixed(2) }}%</div>
          <div class="kpi-sub">日收益标准差 × √252</div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">夏普比率 (Sharpe)</div>
          <div
            class="kpi-value"
            :class="amountClass(metrics.sharpe_ratio, 'gain-text', 'loss-text')"
          >
            {{ metrics.sharpe_ratio.toFixed(2) }}
          </div>
          <div class="kpi-sub">按 2.0% 无风险基准计算</div>
        </div>
      </div>

      <!-- 区间资金概览条 -->
      <div class="capital-strip">
        <div class="cap-item">
          <span class="cap-label">期初市值</span>
          <span class="cap-val mf-amount-mask">{{
            formatCurrency(metrics.start_market_value, analytics.base_currency)
          }}</span>
        </div>
        <div class="cap-item">
          <span class="cap-label">区间净流入</span>
          <span class="cap-val mf-amount-mask">{{
            formatSigned(metrics.net_inflow, analytics.base_currency)
          }}</span>
        </div>
        <div class="cap-item">
          <span class="cap-label">期末市值</span>
          <span class="cap-val mf-amount-mask">{{
            formatCurrency(metrics.end_market_value, analytics.base_currency)
          }}</span>
        </div>
        <div class="cap-item">
          <span class="cap-label">统计区间</span>
          <span class="cap-val">{{ analytics.start_date }} ~ {{ analytics.end_date }}</span>
        </div>
      </div>

      <!-- 净值与基准对比曲线 -->
      <div class="report-card">
        <div class="card-header">
          <h3>累计收益率走势与基准对比</h3>
          <span class="sub-hint"
            >TWRR 剥离资金进出干扰{{ bench.has_data ? ` · 叠加 ${bench.name} 同期表现` : '' }}</span
          >
        </div>
        <div class="perf-chart-box">
          <div ref="curveChartRef" class="chart-canvas" />
        </div>
      </div>

      <!-- 回撤曲线 -->
      <div class="report-card">
        <div class="card-header">
          <h3>区间回撤曲线 (Underwater)</h3>
          <span class="sub-hint">相对区间历史高点的净值回落幅度</span>
        </div>
        <div class="dd-chart-box">
          <div ref="ddChartRef" class="chart-canvas" />
        </div>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, onMounted, onUnmounted, watch, nextTick } from 'vue'
import { Icon } from '@iconify/vue'
import EmptyState from '@/components/EmptyState.vue'
import echarts, { type ECharts } from '@/utils/echarts'
import type { LineSeriesOption } from 'echarts/charts'
import { resolveChartPalette, useChartThemeSync, withAlpha } from '@/utils/echarts-theme'
import { formatCurrency, formatSigned, amountClass } from '@/utils/format'
import { useCopilotStore } from '@/stores/copilot'
import type { PortfolioAnalyticsReport } from '@/api/reports'

const props = defineProps<{
  analytics: PortfolioAnalyticsReport | null
  loading: boolean
  period: string
  benchmark: string
}>()

const emit = defineEmits<{
  'update:period': [val: string]
  'update:benchmark': [val: string]
}>()

const copilotStore = useCopilotStore()

const defaultBenchmarks = [
  { symbol: 'sh000300', name: '沪深300' },
  { symbol: '^GSPC', name: '标普 500' },
  { symbol: '^IXIC', name: '纳斯达克' },
  { symbol: 'hkHSI', name: '恒生指数' },
]

const benchmarkOptions = computed(() =>
  props.analytics?.available_benchmarks?.length
    ? props.analytics.available_benchmarks
    : defaultBenchmarks,
)

const metrics = computed(
  () =>
    props.analytics?.metrics ?? {
      twrr_pct: 0,
      twrr_annualized_pct: 0,
      annualized_valid: false,
      xirr_pct: 0,
      xirr_valid: false,
      max_drawdown_pct: 0,
      max_drawdown_peak_date: '',
      max_drawdown_trough_date: '',
      annualized_volatility_pct: 0,
      sharpe_ratio: 0,
      trading_days: 0,
      start_market_value: 0,
      end_market_value: 0,
      net_inflow: 0,
    },
)

const bench = computed(
  () =>
    props.analytics?.benchmark ?? {
      symbol: props.benchmark,
      name: '',
      has_data: false,
      cumulative_pct: 0,
      excess_pct: 0,
    },
)

function formatSignedPct(val: number): string {
  const n = Number(val) || 0
  return `${n > 0 ? '+' : ''}${n.toFixed(2)}%`
}

function askCopilot() {
  const m = metrics.value
  const b = bench.value
  const benchDesc = b.has_data
    ? `，同期 ${b.name} ${formatSignedPct(b.cumulative_pct)}（超额 ${formatSignedPct(b.excess_pct)}）`
    : ''
  copilotStore.askWithContext(
    `分析我近 ${props.period} 投资绩效：TWRR ${formatSignedPct(m.twrr_pct)}，XIRR ${
      m.xirr_valid ? formatSignedPct(m.xirr_pct) : 'N/A'
    }，最大回撤 -${m.max_drawdown_pct.toFixed(2)}%，年化波动率 ${m.annualized_volatility_pct.toFixed(
      2,
    )}%，夏普比率 ${m.sharpe_ratio.toFixed(2)}${benchDesc}，给出风险收益评估与改进建议。`,
  )
}

const curveChartRef = ref<HTMLElement>()
const ddChartRef = ref<HTMLElement>()
let curveChart: ECharts | null = null
let ddChart: ECharts | null = null
let resizeObserver: ResizeObserver | null = null
let isUnmounted = false

function syncResizeObserver() {
  if (!resizeObserver) return
  resizeObserver.disconnect()
  if (curveChartRef.value) resizeObserver.observe(curveChartRef.value)
  if (ddChartRef.value) resizeObserver.observe(ddChartRef.value)
}

function disposeStaleCharts() {
  if (curveChart && curveChart.getDom() !== curveChartRef.value) {
    curveChart.dispose()
    curveChart = null
  }
  if (ddChart && ddChart.getDom() !== ddChartRef.value) {
    ddChart.dispose()
    ddChart = null
  }
}

function ensureCharts() {
  if (isUnmounted) return
  disposeStaleCharts()
  if (curveChartRef.value && !curveChart) {
    const el = curveChartRef.value
    if (el.clientWidth && el.clientHeight) {
      curveChart = echarts.init(el)
    }
  }
  if (ddChartRef.value && !ddChart) {
    const el = ddChartRef.value
    if (el.clientWidth && el.clientHeight) {
      ddChart = echarts.init(el)
    }
  }
  syncResizeObserver()
  if (curveChart || ddChart) {
    renderCharts()
  }
}

function renderCharts() {
  const seriesData = props.analytics?.series
  if (!seriesData?.length) return
  const P = resolveChartPalette()
  const dates = seriesData.map((p) => p.date)
  const portPct = seriesData.map((p) => p.cumulative_pct)
  const benchPct = seriesData.map((p) => p.benchmark_pct)
  const ddPct = seriesData.map((p) => p.drawdown_pct)
  const hasBench = Boolean(bench.value.has_data)

  if (curveChart) {
    const series: LineSeriesOption[] = [
      {
        name: '我的组合',
        type: 'line',
        data: portPct,
        smooth: 0.3,
        showSymbol: false,
        lineStyle: { width: 2.5, color: P.primary },
        itemStyle: { color: P.primary },
        areaStyle: {
          color: {
            type: 'linear',
            x: 0,
            y: 0,
            x2: 0,
            y2: 1,
            colorStops: [
              { offset: 0, color: withAlpha(P.primary, 0.22) },
              { offset: 1, color: withAlpha(P.primary, 0.02) },
            ],
          },
        },
      },
    ]

    if (hasBench) {
      series.push({
        name: bench.value.name || bench.value.symbol,
        type: 'line',
        data: benchPct,
        smooth: 0.3,
        showSymbol: false,
        lineStyle: { width: 2, type: 'dashed', color: P.warning },
        itemStyle: { color: P.warning },
      })
    }

    curveChart.setOption(
      {
        animationDuration: 600,
        tooltip: {
          trigger: 'axis',
          backgroundColor: P.surfaceCard,
          borderColor: P.border,
          borderWidth: 1,
          textStyle: { color: P.textMain },
          valueFormatter: (v: unknown) => `${Number(v) > 0 ? '+' : ''}${Number(v).toFixed(2)}%`,
        },
        legend: {
          top: 4,
          right: 12,
          textStyle: { color: P.textMuted },
        },
        grid: { left: 48, right: 20, top: 36, bottom: 24, containLabel: true },
        xAxis: {
          type: 'category',
          data: dates,
          axisLine: { lineStyle: { color: P.primaryBorder } },
          axisLabel: { color: P.textMuted },
        },
        yAxis: {
          type: 'value',
          splitLine: { lineStyle: { type: 'dashed', color: P.primaryLight } },
          axisLabel: {
            color: P.textMuted,
            formatter: (v: number) => `${v > 0 ? '+' : ''}${v.toFixed(1)}%`,
          },
        },
        series,
      },
      true,
    )
  }

  if (ddChart) {
    ddChart.setOption(
      {
        animationDuration: 500,
        tooltip: {
          trigger: 'axis',
          backgroundColor: P.surfaceCard,
          borderColor: P.border,
          borderWidth: 1,
          textStyle: { color: P.textMain },
          valueFormatter: (v: unknown) => `${Number(v).toFixed(2)}%`,
        },
        grid: { left: 48, right: 20, top: 18, bottom: 24, containLabel: true },
        xAxis: {
          type: 'category',
          data: dates,
          axisLine: { lineStyle: { color: P.primaryBorder } },
          axisLabel: { color: P.textMuted },
        },
        yAxis: {
          type: 'value',
          max: 0,
          splitLine: { lineStyle: { type: 'dashed', color: P.primaryLight } },
          axisLabel: {
            color: P.textMuted,
            formatter: (v: number) => `${v.toFixed(1)}%`,
          },
        },
        series: [
          {
            name: '组合回撤',
            type: 'line',
            data: ddPct,
            smooth: 0.2,
            showSymbol: false,
            lineStyle: { width: 1.5, color: P.danger },
            itemStyle: { color: P.danger },
            areaStyle: { color: withAlpha(P.danger, 0.2) },
          },
        ],
      },
      true,
    )
  }
}

function handleResize() {
  curveChart?.resize()
  ddChart?.resize()
}

onMounted(() => {
  isUnmounted = false
  window.addEventListener('resize', handleResize)
  if (typeof ResizeObserver !== 'undefined') {
    resizeObserver = new ResizeObserver(() => {
      ensureCharts()
      handleResize()
    })
  }
  ensureCharts()
})

onUnmounted(() => {
  isUnmounted = true
  window.removeEventListener('resize', handleResize)
  resizeObserver?.disconnect()
  resizeObserver = null
  curveChart?.dispose()
  ddChart?.dispose()
  curveChart = null
  ddChart = null
})

watch(
  () => props.analytics,
  async () => {
    await nextTick()
    if (isUnmounted) return
    ensureCharts()
    renderCharts()
  },
  { deep: true },
)

useChartThemeSync(renderCharts)
</script>

<style scoped>
.perf-analytics-tab {
  display: flex;
  flex-direction: column;
  gap: 14px;
}

.toolbar-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 12px;
}

.toolbar-right {
  display: flex;
  align-items: center;
  gap: 12px;
}

.loading-box {
  min-height: 240px;
}

.tab-layout {
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.kpi-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(175px, 1fr));
  gap: 12px;
}

.kpi-card {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 14px 16px;
}

.kpi-card.highlight {
  border-color: var(--mf-primary-border);
  background: linear-gradient(135deg, var(--mf-primary-light) 0%, var(--mf-surface-card) 70%);
}

.kpi-label {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-bottom: 6px;
}

.kpi-value {
  font-size: 22px;
  font-weight: 700;
  line-height: 1.2;
}

.kpi-sub {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-top: 6px;
}

.capital-strip {
  display: flex;
  flex-wrap: wrap;
  gap: 20px;
  padding: 10px 16px;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
}

.cap-item {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 13px;
}

.cap-label {
  color: var(--mf-text-muted);
}

.cap-val {
  font-weight: 600;
  color: var(--mf-text-main);
}

.report-card {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 16px;
}

.card-header {
  display: flex;
  align-items: baseline;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 8px;
  margin-bottom: 12px;
}

.card-header h3 {
  margin: 0;
  font-size: 15px;
  font-weight: 600;
}

.sub-hint {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.perf-chart-box {
  height: 300px;
  width: 100%;
}

.dd-chart-box {
  height: 190px;
  width: 100%;
}

.chart-canvas {
  width: 100%;
  height: 100%;
}

.gain-text {
  color: var(--mf-income-color, #16a34a);
}

.loss-text {
  color: var(--mf-expense-color, #dc2626);
}

.muted-text {
  color: var(--mf-text-muted);
}
</style>
