<template>
  <div class="daily-pnl-panel" :class="{ compact }">
    <div class="panel-header">
      <div class="panel-title-group">
        <span class="panel-title">每日盈亏明细</span>
        <div v-if="report" class="panel-kpis">
          <span class="kpi-chip">
            {{ mode === 'calendar' ? '本月盈亏' : `近${daysWindow}日` }}
            <strong class="mf-amount-mask tabular-nums" :class="pnlClass(report.period_pnl)">
              {{ formatSigned(report.period_pnl) }}
            </strong>
          </span>
          <span class="kpi-chip muted">
            盈 <strong class="gain-text">{{ report.win_days }}</strong> 天 · 亏
            <strong class="loss-text">{{ report.loss_days }}</strong> 天
          </span>
        </div>
      </div>
      <div class="panel-controls">
        <div class="mode-switch">
          <button
            type="button"
            class="switch-btn"
            :class="{ active: mode === 'calendar' }"
            @click="switchMode('calendar')"
          >
            收益日历
          </button>
          <button
            type="button"
            class="switch-btn"
            :class="{ active: mode === 'bar' }"
            @click="switchMode('bar')"
          >
            每日柱状图
          </button>
        </div>

        <div v-if="mode === 'calendar'" class="month-nav">
          <button type="button" class="nav-btn" aria-label="上个月" @click="shiftMonth(-1)">
            ‹
          </button>
          <span class="month-label">{{ monthLabel }}</span>
          <button
            type="button"
            class="nav-btn"
            aria-label="下个月"
            :disabled="isCurrentMonth"
            @click="shiftMonth(1)"
          >
            ›
          </button>
        </div>
        <div v-else class="window-switch">
          <button
            v-if="hasOpeningDays"
            type="button"
            class="win-btn opening-filter-btn"
            :class="{ active: excludeOpeningDays }"
            @click="excludeOpeningDays = !excludeOpeningDays"
          >
            排除建仓日
          </button>
          <button
            type="button"
            class="win-btn"
            :class="{ active: daysWindow === 30 }"
            @click="setDaysWindow(30)"
          >
            30天
          </button>
          <button
            type="button"
            class="win-btn"
            :class="{ active: daysWindow === 90 }"
            @click="setDaysWindow(90)"
          >
            90天
          </button>
        </div>
        <el-button size="small" plain :loading="backfilling" @click="triggerBackfill">
          {{ backfilling ? '回补中' : '回补历史' }}
        </el-button>
      </div>
    </div>

    <div v-loading="loading" class="panel-body">
      <template v-if="mode === 'calendar'">
        <div class="calendar-weekdays">
          <span v-for="wd in WEEKDAYS" :key="wd" class="weekday">{{ wd }}</span>
        </div>
        <div class="calendar-grid">
          <div
            v-for="cell in calendarCells"
            :key="cell.key"
            class="cal-cell"
            :class="[
              cell.inMonth ? 'in-month' : 'outside',
              cell.data ? pnlCellClass(cell.data.daily_pnl) : '',
              cell.data && selectedDate === cell.date ? 'selected' : '',
              cell.data ? 'clickable' : '',
            ]"
            @click="cell.data && (selectedDate = cell.date)"
          >
            <template v-if="cell.inMonth">
              <div class="cell-top">
                <span class="day-num">{{ cell.dayNum }}</span>
                <span v-if="cell.data?.is_opening_day" class="opening-badge">建仓</span>
                <span v-else-if="cell.data?.is_estimated" class="est-badge">估</span>
              </div>
              <span
                v-if="cell.data"
                class="day-pnl mf-amount-mask tabular-nums"
                :class="pnlClass(cell.data.daily_pnl)"
              >
                {{
                  cell.data.is_opening_day &&
                  cell.data.daily_pnl === 0 &&
                  cell.data.prev_market_value === 0
                    ? '期初'
                    : formatCompactSigned(cell.data.daily_pnl)
                }}
              </span>
            </template>
          </div>
        </div>
        <div v-if="!loading && (!report || report.days.length === 0)" class="empty-hint">
          <span>
            {{
              report?.latest_pnl_date
                ? `本月暂无每日净值盈亏记录（最近记录：${report.latest_pnl_date}）`
                : '暂无本月每日净值盈亏记录'
            }}
          </span>
          <el-button
            v-if="report?.latest_pnl_date"
            type="primary"
            link
            size="small"
            @click="jumpToLatestMonth"
          >
            查看最近月份
          </el-button>
          <el-button
            type="primary"
            link
            size="small"
            :loading="backfilling"
            @click="triggerBackfill"
          >
            回补历史净值并重算
          </el-button>
        </div>
      </template>

      <template v-else>
        <div v-if="hasBarData" ref="chartRef" class="bar-chart" />
        <el-empty v-else description="暂无每日盈亏走势记录" :image-size="60" />
      </template>

      <!-- 单日持仓分解 -->
      <div v-if="selectedDay" class="day-detail-box">
        <div class="day-detail-head">
          <span class="detail-date">
            {{ selectedDay.date }} 当日盈亏明细
            <el-tooltip
              v-if="selectedDay.is_opening_day"
              :content="
                openingDayTooltip({
                  dailyPnl: selectedDay.daily_pnl,
                  dailyPnlPct: selectedDay.daily_pnl_pct,
                  isOpeningDay: selectedDay.is_opening_day,
                  prevMarketValue: selectedDay.prev_market_value,
                })
              "
              placement="top"
            >
              <span class="opening-badge">建仓</span>
            </el-tooltip>
            <span v-if="selectedDay.is_estimated" class="est-badge">含估算</span>
          </span>
          <span
            class="detail-total mf-amount-mask tabular-nums"
            :class="pnlClass(selectedDay.daily_pnl)"
          >
            {{ formatSigned(selectedDay.daily_pnl) }}
            <small
              >({{
                formatDailyPnlPct({
                  dailyPnl: selectedDay.daily_pnl,
                  dailyPnlPct: selectedDay.daily_pnl_pct,
                  isOpeningDay: selectedDay.is_opening_day,
                  prevMarketValue: selectedDay.prev_market_value,
                })
              }})</small
            >
          </span>
        </div>
        <div class="day-items">
          <div v-for="item in selectedDay.items" :key="item.asset_id" class="day-item-row">
            <div class="item-left">
              <span class="item-name">
                {{ item.name }}
                <el-tooltip
                  v-if="item.is_opening_day"
                  :content="
                    openingDayTooltip({
                      dailyPnl: item.daily_pnl,
                      dailyPnlPct: item.daily_pnl_pct,
                      isOpeningDay: item.is_opening_day,
                      prevMarketValue: item.daily_pnl === 0 ? 0 : undefined,
                    })
                  "
                  placement="top"
                >
                  <span class="opening-badge">建仓</span>
                </el-tooltip>
              </span>
              <span class="item-nav">
                {{ item.prev_net_value.toFixed(4) }} → {{ item.net_value.toFixed(4) }}
                <span v-if="item.is_estimated" class="est-badge">估</span>
              </span>
            </div>
            <div class="item-right">
              <span class="item-pnl mf-amount-mask tabular-nums" :class="pnlClass(item.daily_pnl)">
                {{ formatSigned(item.daily_pnl, item.currency) }}
              </span>
              <span class="item-pct" :class="pnlClass(item.daily_pnl)">
                {{
                  formatDailyPnlPct({
                    dailyPnl: item.daily_pnl,
                    dailyPnlPct: item.daily_pnl_pct,
                    isOpeningDay: item.is_opening_day,
                    prevMarketValue: item.daily_pnl === 0 ? 0 : undefined,
                  })
                }}
              </span>
            </div>
          </div>
        </div>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { reportsApi, type HoldingDailyPnlDay, type HoldingDailyPnlReport } from '@/api/reports'
import { marketApi } from '@/api/market'
import echarts, { type ECharts } from '@/utils/echarts'
import { resolveChartPalette, useChartThemeSync } from '@/utils/echarts-theme'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import { formatDailyPnlPct, openingDayTooltip } from '@/utils/daily-pnl-display'
import { formatSigned, localThisMonth } from '@/utils/format'

const emit = defineEmits<{ (e: 'backfilled'): void }>()

const props = withDefaults(
  defineProps<{
    assetId?: number
    compact?: boolean
    refreshKey?: number
  }>(),
  {
    assetId: undefined,
    compact: false,
    refreshKey: 0,
  },
)

const WEEKDAYS = ['一', '二', '三', '四', '五', '六', '日']

const displaySettings = useDisplaySettingsStore()
const mode = ref<'calendar' | 'bar'>('calendar')
const selectedMonth = ref(localThisMonth())
const daysWindow = ref<30 | 90>(30)
const excludeOpeningDays = ref(false)
const loading = ref(false)
const backfilling = ref(false)
const hasManualMonthNav = ref(false)
const report = ref<HoldingDailyPnlReport | null>(null)
const selectedDate = ref<string>('')

const chartRef = ref<HTMLDivElement | null>(null)
let chart: ECharts | null = null
let resizeObserver: ResizeObserver | null = null
let isUnmounted = false
let loadReqSeq = 0

const isCurrentMonth = computed(() => selectedMonth.value >= localThisMonth())

const monthLabel = computed(() => {
  const [y, m] = selectedMonth.value.split('-')
  return `${y}年${Number(m)}月`
})

const dayMap = computed(() => {
  const map = new Map<string, HoldingDailyPnlDay>()
  for (const d of report.value?.days ?? []) {
    map.set(d.date, d)
  }
  return map
})

const selectedDay = computed(() => {
  if (!selectedDate.value) return null
  return dayMap.value.get(selectedDate.value) ?? null
})

const hasBarData = computed(() => (report.value?.days.length ?? 0) > 0)
const hasOpeningDays = computed(() =>
  (report.value?.days ?? []).some((d) => Boolean(d.is_opening_day)),
)
const chartDays = computed(() => {
  const days = report.value?.days ?? []
  return excludeOpeningDays.value ? days.filter((d) => !d.is_opening_day) : days
})

interface CalendarCell {
  key: string
  inMonth: boolean
  date: string
  dayNum: number
  data?: HoldingDailyPnlDay
}

const calendarCells = computed<CalendarCell[]>(() => {
  const [yStr, mStr] = selectedMonth.value.split('-')
  const year = Number(yStr)
  const month = Number(mStr)
  if (!year || !month) return []
  const firstDay = new Date(year, month - 1, 1)
  const daysInMonth = new Date(year, month, 0).getDate()
  const leadBlanks = (firstDay.getDay() + 6) % 7 // Monday = 0

  const cells: CalendarCell[] = []
  for (let i = 0; i < leadBlanks; i++) {
    cells.push({ key: `b-${i}`, inMonth: false, date: '', dayNum: 0 })
  }
  for (let d = 1; d <= daysInMonth; d++) {
    const date = `${yStr}-${mStr}-${String(d).padStart(2, '0')}`
    cells.push({
      key: date,
      inMonth: true,
      date,
      dayNum: d,
      data: dayMap.value.get(date),
    })
  }
  const tail = (7 - (cells.length % 7)) % 7
  for (let i = 0; i < tail; i++) {
    cells.push({ key: `t-${i}`, inMonth: false, date: '', dayNum: 0 })
  }
  return cells
})

function pnlClass(v: number): string {
  return v > 0 ? 'gain-text' : v < 0 ? 'loss-text' : ''
}

function pnlCellClass(v: number): string {
  if (v > 0) return 'cell-gain'
  if (v < 0) return 'cell-loss'
  return 'cell-flat'
}

function formatCompactSigned(v: number): string {
  const abs = Math.abs(v)
  const sign = v > 0 ? '+' : v < 0 ? '-' : ''
  if (abs >= 10000) {
    return `${sign}${(abs / 10000).toFixed(1)}w`
  }
  if (abs >= 1000) {
    return `${sign}${abs.toFixed(0)}`
  }
  return `${sign}${abs.toFixed(2)}`
}

function shiftMonth(delta: number) {
  const [yStr, mStr] = selectedMonth.value.split('-')
  const dt = new Date(Number(yStr), Number(mStr) - 1 + delta, 1)
  const next = `${dt.getFullYear()}-${String(dt.getMonth() + 1).padStart(2, '0')}`
  if (next > localThisMonth()) return
  hasManualMonthNav.value = true
  selectedMonth.value = next
  void load()
}

function jumpToLatestMonth() {
  const latest = report.value?.latest_pnl_date
  if (!latest || latest.length < 7) return
  hasManualMonthNav.value = true
  selectedMonth.value = latest.slice(0, 7)
  void load()
}

function switchMode(next: 'calendar' | 'bar') {
  if (mode.value === next) return
  mode.value = next
  if (next === 'calendar') {
    disposeChart()
  }
  void load()
}

function setDaysWindow(d: 30 | 90) {
  if (daysWindow.value === d) return
  daysWindow.value = d
  void load()
}

async function triggerBackfill() {
  if (backfilling.value) return
  backfilling.value = true
  try {
    if (props.assetId && props.assetId > 0) {
      const res = await marketApi.backfillHistorySingle(props.assetId, { days: 365 })
      if (isUnmounted) return
      ElMessage.success(`已回补 ${res.bars_fetched} 条历史净值，重算 ${res.days_rebuilt} 天盈亏`)
    } else {
      const res = await marketApi.backfillHistoryAll({ days: 365 })
      if (isUnmounted) return
      ElMessage.success(
        `已回补 ${res.total_bars_fetched} 条历史净值，重算 ${res.total_days_rebuilt} 天盈亏`,
      )
    }
    await load(true)
    if (isUnmounted) return
    emit('backfilled')
  } catch (err: any) {
    if (!isUnmounted) {
      ElMessage.error(err?.message || '历史净值回补失败')
    }
  } finally {
    if (!isUnmounted) {
      backfilling.value = false
    }
  }
}

async function load(allowAutoJump = false) {
  if (typeof reportsApi.holdingsDailyPnl !== 'function') return
  const reqId = ++loadReqSeq
  loading.value = true
  try {
    const params: { days?: number; month?: string; asset_id?: number } =
      mode.value === 'calendar' ? { month: selectedMonth.value } : { days: daysWindow.value }
    if (props.assetId && props.assetId > 0) {
      params.asset_id = props.assetId
    }
    let res = await reportsApi.holdingsDailyPnl(params)
    if (isUnmounted || reqId !== loadReqSeq) return
    if (
      mode.value === 'calendar' &&
      (res?.days?.length ?? 0) === 0 &&
      res?.latest_pnl_date &&
      res.latest_pnl_date.length >= 7 &&
      (allowAutoJump || !hasManualMonthNav.value)
    ) {
      const targetMonth = res.latest_pnl_date.slice(0, 7)
      if (targetMonth && targetMonth !== selectedMonth.value) {
        hasManualMonthNav.value = true
        selectedMonth.value = targetMonth
        res = await reportsApi.holdingsDailyPnl({
          month: targetMonth,
          ...(props.assetId && props.assetId > 0 ? { asset_id: props.assetId } : {}),
        })
        if (isUnmounted || reqId !== loadReqSeq) return
      }
    }
    report.value = res
    const days = res?.days ?? []
    if (days.length > 0) {
      if (!selectedDate.value || !days.some((d) => d.date === selectedDate.value)) {
        selectedDate.value = days[days.length - 1]!.date
      }
    } else {
      selectedDate.value = ''
    }
  } catch {
    if (isUnmounted || reqId !== loadReqSeq) return
    report.value = null
  } finally {
    if (!isUnmounted && reqId === loadReqSeq) {
      loading.value = false
      if (mode.value === 'bar') {
        await nextTick()
        if (!isUnmounted && reqId === loadReqSeq) {
          ensureChart()
          attachResizeObserver()
          updateChart()
        }
      }
    }
  }
}

function updateChart() {
  if (!chart || !report.value) return
  const P = resolveChartPalette()
  const masked = !displaySettings.showAmount
  const days = chartDays.value
  chart.setOption({
    tooltip: {
      trigger: 'axis',
      axisPointer: { type: 'shadow' },
      backgroundColor: P.surfaceCard,
      borderColor: P.border,
      textStyle: { color: P.textMain },
      formatter: (params: any) => {
        const p = Array.isArray(params) ? params[0] : params
        const d = days[p?.dataIndex ?? 0]
        if (!d) return ''
        const val = masked ? '****' : formatSigned(d.daily_pnl)
        const pct = formatDailyPnlPct({
          dailyPnl: d.daily_pnl,
          dailyPnlPct: d.daily_pnl_pct,
          isOpeningDay: d.is_opening_day,
          prevMarketValue: d.prev_market_value,
        })
        const tags = [d.is_opening_day ? '建仓' : '', d.is_estimated ? '估' : '']
          .filter(Boolean)
          .join('/')
        return `${d.date}${tags ? ` (${tags})` : ''}<br/>盈亏: ${val} (${pct})`
      },
    },
    grid: { left: 12, right: 12, top: 20, bottom: 28, containLabel: true },
    xAxis: {
      type: 'category',
      data: days.map((d) => d.date.slice(5)),
      axisLabel: { color: P.textMuted, fontSize: 11 },
    },
    yAxis: {
      type: 'value',
      axisLabel: {
        color: P.textMuted,
        fontSize: 11,
        formatter: (v: number) => (masked ? '****' : String(v)),
      },
      splitLine: { lineStyle: { color: P.borderSubtle } },
    },
    series: [
      {
        name: '当日盈亏',
        type: 'bar',
        barMaxWidth: 22,
        data: days.map((d) => ({
          value: d.daily_pnl,
          itemStyle: {
            color: d.daily_pnl >= 0 ? P.gain : P.loss,
            borderRadius: d.daily_pnl >= 0 ? [4, 4, 0, 0] : [0, 0, 4, 4],
          },
        })),
      },
    ],
  })
}

function handleResize() {
  chart?.resize()
}

function disposeChart() {
  resizeObserver?.disconnect()
  resizeObserver = null
  chart?.dispose()
  chart = null
}

function ensureChart() {
  if (mode.value !== 'bar' || !hasBarData.value || chart || !chartRef.value) return
  const el = chartRef.value
  if (!el.clientWidth || !el.clientHeight) return
  chart = echarts.init(el)
  chart.on('click', (params: any) => {
    const idx = params?.dataIndex
    const d = typeof idx === 'number' ? chartDays.value[idx] : undefined
    if (d) {
      selectedDate.value = d.date
    }
  })
  updateChart()
}

function attachResizeObserver() {
  resizeObserver?.disconnect()
  resizeObserver = null
  if (!chartRef.value || typeof ResizeObserver === 'undefined') return
  resizeObserver = new ResizeObserver(() => {
    ensureChart()
    handleResize()
  })
  resizeObserver.observe(chartRef.value)
}

watch(
  () => [props.assetId, props.refreshKey],
  ([newId], [oldId]) => {
    if (newId !== oldId) {
      hasManualMonthNav.value = false
      selectedMonth.value = localThisMonth()
    }
    void load(true)
  },
)
watch(() => displaySettings.showAmount, updateChart)
watch(excludeOpeningDays, updateChart)
useChartThemeSync(updateChart)

onMounted(() => {
  void load(true)
  window.addEventListener('resize', handleResize)
})

onUnmounted(() => {
  isUnmounted = true
  loadReqSeq++
  window.removeEventListener('resize', handleResize)
  disposeChart()
})
</script>

<style scoped>
.daily-pnl-panel {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-lg);
  padding: 16px;
  box-shadow: var(--mf-shadow-sm);
}
.daily-pnl-panel.compact {
  padding: 0;
  border: none;
  background: transparent;
  box-shadow: none;
}
.panel-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 10px;
  margin-bottom: 12px;
}
.panel-title-group {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
}
.panel-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
}
.panel-kpis {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}
.kpi-chip {
  font-size: 12px;
  color: var(--mf-text-secondary);
  background: var(--mf-surface-muted);
  padding: 3px 8px;
  border-radius: 999px;
}
.kpi-chip.muted {
  color: var(--mf-text-muted);
}
.panel-controls {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}
.mode-switch,
.window-switch {
  display: inline-flex;
  background: var(--mf-surface-muted);
  padding: 2px;
  border-radius: 8px;
  gap: 2px;
}
.switch-btn,
.win-btn {
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  font-size: 12px;
  padding: 4px 10px;
  border-radius: 6px;
  cursor: pointer;
}
.switch-btn.active,
.win-btn.active {
  background: var(--mf-surface);
  color: var(--mf-primary);
  font-weight: 600;
}
.month-nav {
  display: inline-flex;
  align-items: center;
  gap: 6px;
}
.nav-btn {
  width: 24px;
  height: 24px;
  border-radius: 6px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface);
  color: var(--mf-text-main);
  cursor: pointer;
  line-height: 1;
}
.nav-btn:disabled {
  opacity: 0.4;
  cursor: not-allowed;
}
.month-label {
  font-size: 12px;
  font-weight: 600;
  color: var(--mf-text-main);
  min-width: 72px;
  text-align: center;
}
.calendar-weekdays {
  display: grid;
  grid-template-columns: repeat(7, minmax(0, 1fr));
  gap: 6px;
  margin-bottom: 6px;
}
.weekday {
  text-align: center;
  font-size: 11px;
  color: var(--mf-text-muted);
}
.calendar-grid {
  display: grid;
  grid-template-columns: repeat(7, minmax(0, 1fr));
  gap: 6px;
}
.cal-cell {
  min-height: 50px;
  border-radius: 8px;
  padding: 5px 4px;
  border: 1px solid transparent;
  background: var(--mf-surface-muted);
  display: flex;
  flex-direction: column;
  justify-content: space-between;
}
.compact .cal-cell {
  min-height: 42px;
  padding: 4px 2px;
}
.cal-cell.outside {
  background: transparent;
}
.cal-cell.cell-gain {
  background: var(--mf-gain-light);
  border-color: var(--mf-gain-border);
}
.cal-cell.cell-loss {
  background: var(--mf-loss-light);
  border-color: var(--mf-loss-border);
}
.cal-cell.clickable {
  cursor: pointer;
}
.cal-cell.selected {
  outline: 2px solid var(--mf-primary);
}
.cell-top {
  display: flex;
  align-items: center;
  justify-content: space-between;
}
.day-num {
  font-size: 11px;
  color: var(--mf-text-secondary);
}
.day-pnl {
  font-size: 11px;
  font-weight: 600;
  font-family: var(--mf-font-mono);
  text-align: center;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.est-badge {
  font-size: 10px;
  padding: 0 4px;
  border-radius: 4px;
  background: rgba(var(--mf-warning-rgb), 0.16);
  color: var(--mf-warning);
  font-weight: 600;
}
.opening-badge {
  font-size: 10px;
  padding: 0 4px;
  border-radius: 4px;
  background: rgba(var(--mf-primary-rgb), 0.14);
  color: var(--mf-primary);
  font-weight: 600;
}
.empty-hint {
  margin-top: 10px;
  font-size: 12px;
  color: var(--mf-text-muted);
  text-align: center;
}
.bar-chart {
  width: 100%;
  height: 220px;
}
.day-detail-box {
  margin-top: 12px;
  padding-top: 10px;
  border-top: 1px solid var(--mf-border);
}
.day-detail-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 8px;
}
.detail-date {
  font-size: 12px;
  font-weight: 600;
  color: var(--mf-text-main);
  display: inline-flex;
  align-items: center;
  gap: 6px;
}
.detail-total {
  font-size: 13px;
  font-weight: 700;
  font-family: var(--mf-font-mono);
}
.day-items {
  display: flex;
  flex-direction: column;
  gap: 6px;
}
.day-item-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  font-size: 12px;
  padding: 6px 8px;
  border-radius: 8px;
  background: var(--mf-surface-muted);
}
.item-left {
  display: flex;
  flex-direction: column;
  min-width: 0;
}
.item-name {
  font-weight: 500;
  color: var(--mf-text-main);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.item-nav {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-family: var(--mf-font-mono);
}
.item-right {
  display: flex;
  flex-direction: column;
  align-items: flex-end;
  flex-shrink: 0;
}
.item-pnl {
  font-weight: 600;
  font-family: var(--mf-font-mono);
}
.item-pct {
  font-size: 11px;
  font-family: var(--mf-font-mono);
}
</style>
