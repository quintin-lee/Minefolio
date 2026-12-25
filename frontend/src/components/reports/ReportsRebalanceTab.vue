<template>
  <div class="rebalance-tab">
    <div class="toolbar-row">
      <div class="radio-group-subtle">
        <el-radio-group
          :model-value="dimension"
          size="small"
          @update:model-value="emit('update:dimension', String($event ?? 'asset_class'))"
        >
          <el-radio-button value="asset_class">按资产类别</el-radio-button>
          <el-radio-button value="currency">按币种</el-radio-button>
          <el-radio-button value="market">按市场区域</el-radio-button>
        </el-radio-group>
      </div>

      <div class="toolbar-right">
        <label class="ctrl-item">
          <span class="ctrl-label">偏离阈值</span>
          <el-input-number
            :model-value="threshold"
            :min="0"
            :max="50"
            :step="1"
            :precision="1"
            size="small"
            style="width: 110px"
            @update:model-value="emit('update:threshold', Number($event ?? 5))"
          />
          <span class="ctrl-unit">%</span>
        </label>

        <label class="ctrl-item">
          <span class="ctrl-label">追加资金</span>
          <el-input-number
            :model-value="additionalCash"
            :min="0"
            :max="100000000"
            :step="1000"
            :precision="0"
            size="small"
            style="width: 130px"
            @update:model-value="emit('update:additionalCash', Number($event ?? 0))"
          />
        </label>

        <el-button
          size="small"
          link
          type="primary"
          :disabled="!report?.has_data"
          @click="askCopilot"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> AI 调仓建议
        </el-button>
      </div>
    </div>

    <div v-if="loading && !report" v-loading="true" class="loading-box" />
    <EmptyState
      v-else-if="!report?.has_data && editableRows.length === 0"
      icon="ph:scales-duotone"
      title="暂无资产配置数据"
      description="先添加非负债资产，或从下方选择预设维度设定目标资产配置权重"
    >
      <div class="empty-actions">
        <el-button size="small" type="primary" plain @click="initDefaultPreset">
          初始化推荐配置模板
        </el-button>
      </div>
    </EmptyState>

    <div v-else v-loading="loading" class="tab-layout">
      <!-- 4 项核心配置与再平衡指标 -->
      <div class="kpi-grid">
        <div class="kpi-card highlight">
          <div class="kpi-label">当前总市值 ({{ report?.base_currency || 'CNY' }})</div>
          <div class="kpi-value mf-amount-mask">
            {{ formatCurrency(summary.total_value, report?.base_currency) }}
          </div>
          <div class="kpi-sub mf-amount-mask">
            {{
              summary.additional_cash > 0
                ? `含追加资金预计 ${formatCurrency(summary.projected_total_value, report?.base_currency)}`
                : `共 ${editableRows.length} 个配置项`
            }}
          </div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">最大权重偏离度</div>
          <div
            class="kpi-value"
            :class="
              summary.has_targets && summary.max_abs_drift_pct >= summary.drift_threshold_pct
                ? 'warn-text'
                : ''
            "
          >
            {{ summary.has_targets ? `${summary.max_abs_drift_pct.toFixed(2)}%` : '--' }}
          </div>
          <div class="kpi-sub">阈值 ±{{ summary.drift_threshold_pct.toFixed(1) }}%</div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">触发再平衡项</div>
          <div
            class="kpi-value"
            :class="summary.needs_rebalance_count > 0 ? 'warn-text' : 'gain-text'"
          >
            {{ summary.has_targets ? `${summary.needs_rebalance_count} 项` : '--' }}
          </div>
          <div class="kpi-sub">
            {{
              summary.has_targets
                ? summary.needs_rebalance_count > 0
                  ? '存在超阈偏离项'
                  : '当前均处于目标区间'
                : '尚未设定目标权重'
            }}
          </div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">建议换手调仓总额</div>
          <div class="kpi-value mf-amount-mask">
            {{
              summary.has_targets
                ? formatCurrency(
                    summary.total_buy_amount + summary.total_sell_amount,
                    report?.base_currency,
                  )
                : '--'
            }}
          </div>
          <div class="kpi-sub mf-amount-mask">
            买 {{ formatCurrency(summary.total_buy_amount, report?.base_currency) }} / 卖
            {{ formatCurrency(summary.total_sell_amount, report?.base_currency) }}
          </div>
        </div>
      </div>

      <!-- 当前占比 vs 目标占比分组柱状图 -->
      <div v-if="editableRows.length > 0" class="report-card">
        <div class="card-header">
          <h3>当前配置 vs 目标权重对比 (%)</h3>
          <span class="sub-hint">{{ dimensionTitle }}</span>
        </div>
        <div class="bar-chart-box">
          <div ref="barChartRef" class="chart-canvas" />
        </div>
      </div>

      <!-- 目标权重设置与调仓测算表 -->
      <div class="report-card">
        <div class="card-header">
          <div class="header-left">
            <h3>目标权重配置与调仓测算</h3>
            <el-tag size="small" :type="weightSumTagType">
              合计 {{ editedSumPct.toFixed(1) }}%
              {{ editedSumPct > 0 && !isValidWeightSum ? '（需等于 100%）' : '' }}
            </el-tag>
          </div>
          <div class="table-actions">
            <el-select
              v-if="availableAddOptions.length > 0"
              v-model="pendingAddKey"
              size="small"
              placeholder="添加维度项"
              style="width: 140px"
              @change="handleAddBucket"
            >
              <el-option
                v-for="opt in availableAddOptions"
                :key="opt.bucket_key"
                :label="opt.label"
                :value="opt.bucket_key"
              />
            </el-select>

            <el-button size="small" :disabled="!hasPositiveValue" @click="fillFromCurrent">
              按当前占比填充
            </el-button>
            <el-button size="small" :disabled="editedSumPct === 0" @click="clearAllTargets">
              清空目标
            </el-button>
            <el-button
              size="small"
              type="primary"
              :loading="saving"
              :disabled="!canSave"
              @click="handleSave"
            >
              保存目标配置
            </el-button>
          </div>
        </div>

        <el-table :data="editableRows" stripe size="small" class="premium-table">
          <el-table-column prop="label" label="配置项" min-width="130">
            <template #default="{ row }">
              <span class="bucket-name">{{ row.label }}</span>
              <span v-if="row.asset_count > 0" class="bucket-count">({{ row.asset_count }})</span>
            </template>
          </el-table-column>

          <el-table-column prop="current_value" label="当前市值" min-width="115" align="right">
            <template #default="{ row }">
              <span class="mf-amount-mask">{{
                formatCurrency(row.current_value, report?.base_currency)
              }}</span>
            </template>
          </el-table-column>

          <el-table-column prop="current_weight_pct" label="当前占比" width="95" align="right">
            <template #default="{ row }">{{ row.current_weight_pct.toFixed(2) }}%</template>
          </el-table-column>

          <el-table-column label="目标权重 (%)" width="145" align="center">
            <template #default="{ row }">
              <el-input-number
                v-model="row.draft_target_weight_pct"
                :min="0"
                :max="100"
                :step="5"
                :precision="1"
                size="small"
                controls-position="right"
                style="width: 112px"
              />
            </template>
          </el-table-column>

          <el-table-column prop="drift_pct" label="偏离度" width="95" align="right">
            <template #default="{ row }">
              <span
                v-if="summary.has_targets"
                :class="
                  Math.abs(row.drift_pct) >= summary.drift_threshold_pct
                    ? 'warn-text'
                    : 'muted-text'
                "
              >
                {{ row.drift_pct > 0 ? '+' : '' }}{{ row.drift_pct.toFixed(2) }}%
              </span>
              <span v-else class="muted-text">--</span>
            </template>
          </el-table-column>

          <el-table-column prop="delta_amount" label="建议调仓金额" min-width="130" align="right">
            <template #default="{ row }">
              <span
                v-if="summary.has_targets"
                class="mf-amount-mask"
                :class="
                  row.action === 'buy'
                    ? 'gain-text'
                    : row.action === 'sell'
                      ? 'loss-text'
                      : 'muted-text'
                "
              >
                {{ formatSigned(row.delta_amount, report?.base_currency) }}
              </span>
              <span v-else class="muted-text">--</span>
            </template>
          </el-table-column>

          <el-table-column prop="action" label="操作建议" width="100" align="center">
            <template #default="{ row }">
              <el-tag v-if="!summary.has_targets" size="small" type="info">未设目标</el-tag>
              <el-tag v-else-if="row.action === 'buy'" size="small" type="success">建议买入</el-tag>
              <el-tag v-else-if="row.action === 'sell'" size="small" type="danger">建议卖出</el-tag>
              <el-tag v-else size="small" type="info">维持</el-tag>
            </template>
          </el-table-column>
        </el-table>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, watch, onMounted, onUnmounted, nextTick } from 'vue'
import { Icon } from '@iconify/vue'
import EmptyState from '@/components/EmptyState.vue'
import echarts, { type ECharts } from '@/utils/echarts'
import { resolveChartPalette, useChartThemeSync, withAlpha } from '@/utils/echarts-theme'
import { formatCurrency, formatSigned } from '@/utils/format'
import { useCopilotStore } from '@/stores/copilot'
import type {
  PortfolioRebalanceBucket,
  PortfolioRebalanceReport,
  TargetAllocationInput,
} from '@/api/reports'

interface EditableBucketRow extends PortfolioRebalanceBucket {
  draft_target_weight_pct: number
}

const props = defineProps<{
  report: PortfolioRebalanceReport | null
  loading: boolean
  saving: boolean
  dimension: string
  threshold: number
  additionalCash: number
}>()

const emit = defineEmits<{
  'update:dimension': [val: string]
  'update:threshold': [val: number]
  'update:additionalCash': [val: number]
  save: [items: TargetAllocationInput[]]
}>()

const copilotStore = useCopilotStore()
const editableRows = ref<EditableBucketRow[]>([])
const pendingAddKey = ref('')

const summary = computed(
  () =>
    props.report?.summary ?? {
      total_value: 0,
      projected_total_value: 0,
      additional_cash: props.additionalCash,
      drift_threshold_pct: props.threshold,
      target_weight_sum_pct: 0,
      max_abs_drift_pct: 0,
      total_buy_amount: 0,
      total_sell_amount: 0,
      turnover_amount: 0,
      needs_rebalance_count: 0,
      has_targets: false,
    },
)

const dimensionTitle = computed(() => {
  if (props.dimension === 'currency') return '按持有币种分布'
  if (props.dimension === 'market') return '按市场区域分布'
  return '按资产类别分布'
})

watch(
  () => props.report,
  (rep) => {
    const rows = rep?.buckets ?? []
    editableRows.value = rows.map((b) => ({
      ...b,
      draft_target_weight_pct: Number(b.target_weight_pct || 0),
    }))
    pendingAddKey.value = ''
  },
  { immediate: true, deep: true },
)

const editedSumPct = computed(() =>
  editableRows.value.reduce((acc, r) => acc + (Number(r.draft_target_weight_pct) || 0), 0),
)

const isValidWeightSum = computed(
  () => editedSumPct.value === 0 || Math.abs(editedSumPct.value - 100) <= 0.05,
)

const weightSumTagType = computed(() => {
  if (editedSumPct.value === 0) return 'info'
  return isValidWeightSum.value ? 'success' : 'warning'
})

const hasPositiveValue = computed(() => editableRows.value.some((r) => Number(r.current_value) > 0))

const canSave = computed(() => !props.saving && isValidWeightSum.value)

const availableAddOptions = computed(() => {
  const existing = new Set(editableRows.value.map((r) => r.bucket_key))
  return (props.report?.preset_buckets ?? []).filter((p) => !existing.has(p.bucket_key))
})

function handleAddBucket(key: string) {
  if (!key) return
  const preset = (props.report?.preset_buckets ?? []).find((p) => p.bucket_key === key)
  if (!preset) return
  editableRows.value.push({
    bucket_key: preset.bucket_key,
    label: preset.label,
    current_value: 0,
    current_weight_pct: 0,
    target_weight_pct: 0,
    draft_target_weight_pct: 0,
    drift_pct: 0,
    target_value: 0,
    delta_amount: 0,
    action: 'hold',
    needs_rebalance: false,
    asset_count: 0,
  })
  pendingAddKey.value = ''
}

function initDefaultPreset() {
  const presets = props.report?.preset_buckets ?? []
  if (presets.length === 0) return
  const pick = presets.slice(0, Math.min(3, presets.length))
  const weights = pick.map((_, idx) =>
    idx === pick.length - 1
      ? Number((100 - Math.floor(100 / pick.length) * (pick.length - 1)).toFixed(1))
      : Math.floor(100 / pick.length),
  )
  editableRows.value = pick.map((p, idx) => ({
    bucket_key: p.bucket_key,
    label: p.label,
    current_value: 0,
    current_weight_pct: 0,
    target_weight_pct: weights[idx] ?? 0,
    draft_target_weight_pct: weights[idx] ?? 0,
    drift_pct: 0,
    target_value: 0,
    delta_amount: 0,
    action: 'hold',
    needs_rebalance: false,
    asset_count: 0,
  }))
}

function fillFromCurrent() {
  if (!hasPositiveValue.value) return
  const total = editableRows.value.reduce(
    (s, r) => s + Math.max(0, Number(r.current_value) || 0),
    0,
  )
  if (total <= 0) return
  let running = 0
  const positiveIndices = editableRows.value
    .map((r, i) => (r.current_value > 0 ? i : -1))
    .filter((i) => i >= 0)
  const lastIdx = positiveIndices[positiveIndices.length - 1] ?? -1
  editableRows.value.forEach((r, idx) => {
    if (r.current_value <= 0) {
      r.draft_target_weight_pct = 0
      return
    }
    if (idx === lastIdx) {
      r.draft_target_weight_pct = Number(Math.max(0, 100 - running).toFixed(1))
    } else {
      const w = Number(((r.current_value / total) * 100).toFixed(1))
      r.draft_target_weight_pct = w
      running += w
    }
  })
}

function clearAllTargets() {
  editableRows.value.forEach((r) => {
    r.draft_target_weight_pct = 0
  })
}

function handleSave() {
  if (!canSave.value) return
  const items: TargetAllocationInput[] = editableRows.value
    .filter((r) => Number(r.draft_target_weight_pct) > 0)
    .map((r) => ({
      bucket_key: r.bucket_key,
      target_weight_pct: Number(Number(r.draft_target_weight_pct).toFixed(2)),
    }))
  emit('save', items)
}

function askCopilot() {
  const details = editableRows.value
    .map(
      (r) =>
        `${r.label}: 当前 ${r.current_weight_pct.toFixed(1)}% / 目标 ${r.target_weight_pct.toFixed(1)}% / 建议 ${r.delta_amount > 0 ? '+' : ''}${r.delta_amount.toFixed(0)}`,
    )
    .join('；')
  copilotStore.askWithContext(
    `基于我当前 ${dimensionTitle.value} 资产配置与再平衡测算（偏离阈值 ${props.threshold}%，追加资金 ${props.additionalCash}）：${details}，给出具体执行顺序与税费控制建议。`,
  )
}

const barChartRef = ref<HTMLElement>()
let barChart: ECharts | null = null
let resizeObserver: ResizeObserver | null = null
let isUnmounted = false

function syncResizeObserver() {
  if (!resizeObserver) return
  resizeObserver.disconnect()
  if (barChartRef.value) resizeObserver.observe(barChartRef.value)
}

function ensureChart() {
  if (isUnmounted) return
  if (barChart && barChart.getDom() !== barChartRef.value) {
    barChart.dispose()
    barChart = null
  }
  if (!barChart && barChartRef.value) {
    const el = barChartRef.value
    if (el.clientWidth && el.clientHeight) {
      barChart = echarts.init(el)
    }
  }
  syncResizeObserver()
  if (barChart) {
    renderChart()
  }
}

function renderChart() {
  if (!barChart || editableRows.value.length === 0) return
  const P = resolveChartPalette()
  const labels = editableRows.value.map((r) => r.label)
  const currentWeights = editableRows.value.map((r) => Number(r.current_weight_pct.toFixed(2)))
  const targetWeights = editableRows.value.map((r) => Number(r.draft_target_weight_pct.toFixed(2)))

  barChart.setOption(
    {
      animationDuration: 500,
      tooltip: {
        trigger: 'axis',
        axisPointer: { type: 'shadow' },
        backgroundColor: P.surfaceCard,
        borderColor: P.border,
        borderWidth: 1,
        textStyle: { color: P.textMain },
        valueFormatter: (v: unknown) => `${Number(v).toFixed(2)}%`,
      },
      legend: {
        top: 4,
        right: 12,
        textStyle: { color: P.textMuted },
      },
      grid: { left: 48, right: 20, top: 36, bottom: 24, containLabel: true },
      xAxis: {
        type: 'category',
        data: labels,
        axisLine: { lineStyle: { color: P.primaryBorder } },
        axisLabel: { color: P.textMuted },
      },
      yAxis: {
        type: 'value',
        splitLine: { lineStyle: { type: 'dashed', color: P.primaryLight } },
        axisLabel: {
          color: P.textMuted,
          formatter: (v: number) => `${v.toFixed(0)}%`,
        },
      },
      series: [
        {
          name: '当前占比',
          type: 'bar',
          barMaxWidth: 28,
          data: currentWeights,
          itemStyle: { color: P.primary, borderRadius: [4, 4, 0, 0] },
        },
        {
          name: '目标占比',
          type: 'bar',
          barMaxWidth: 28,
          data: targetWeights,
          itemStyle: {
            color: withAlpha(P.warning, 0.85),
            borderRadius: [4, 4, 0, 0],
          },
        },
      ],
    },
    true,
  )
}

function handleResize() {
  barChart?.resize()
}

onMounted(() => {
  isUnmounted = false
  window.addEventListener('resize', handleResize)
  if (typeof ResizeObserver !== 'undefined') {
    resizeObserver = new ResizeObserver(() => {
      ensureChart()
      handleResize()
    })
  }
  ensureChart()
})

onUnmounted(() => {
  isUnmounted = true
  window.removeEventListener('resize', handleResize)
  resizeObserver?.disconnect()
  resizeObserver = null
  barChart?.dispose()
  barChart = null
})

watch(
  editableRows,
  async () => {
    await nextTick()
    if (isUnmounted) return
    ensureChart()
    renderChart()
  },
  { deep: true },
)

useChartThemeSync(renderChart)
</script>

<style scoped>
.rebalance-tab {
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
  flex-wrap: wrap;
  gap: 12px;
}

.ctrl-item {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 13px;
}

.ctrl-label,
.ctrl-unit {
  color: var(--mf-text-muted);
}

.loading-box {
  min-height: 220px;
}

.empty-actions {
  margin-top: 12px;
}

.tab-layout {
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.kpi-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(190px, 1fr));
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
  font-size: 21px;
  font-weight: 700;
  line-height: 1.2;
}

.kpi-sub {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-top: 6px;
}

.report-card {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 16px;
}

.card-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 10px;
  margin-bottom: 12px;
}

.header-left {
  display: flex;
  align-items: center;
  gap: 10px;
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

.table-actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}

.bar-chart-box {
  height: 260px;
  width: 100%;
}

.chart-canvas {
  width: 100%;
  height: 100%;
}

.bucket-name {
  font-weight: 500;
}

.bucket-count {
  margin-left: 4px;
  font-size: 12px;
  color: var(--mf-text-muted);
}

.gain-text {
  color: var(--mf-income-color, #16a34a);
}

.loss-text {
  color: var(--mf-expense-color, #dc2626);
}

.warn-text {
  color: var(--mf-warning-color, #d97706);
}

.muted-text {
  color: var(--mf-text-muted);
}
</style>
