<template>
  <div v-loading="loading" class="reports-page">
    <!-- 打印专属抬头横幅（仅在打印/导出 PDF 时呈现） -->
    <div class="print-header-banner">
      <div class="print-logo-row">
        <span class="print-title">Minefolio 资产与财务综合报告</span>
        <span class="print-date">生成时间：{{ printDate }}</span>
      </div>
      <div class="print-sub-row">
        <span>核算月份：{{ reportMonth }}</span>
        <span>核算基准币种：CNY (人民币)</span>
      </div>
    </div>

    <PageHeader :title="t('nav.reports')">
      <template #actions>
        <el-button type="primary" class="action-btn" @click="handlePrint">
          <el-icon><Printer /></el-icon> 打印 / 导出 PDF
        </el-button>
      </template>
    </PageHeader>

    <el-tabs class="premium-tabs" type="card">
      <el-tab-pane label="收支分析">
        <div v-if="!hasExpenseData" class="mf-empty-state">
          <div class="mf-empty-circle"></div>
          <p>暂无收支数据，完成第一笔交易后这里会出现图表</p>
        </div>
        <template v-else>
          <div class="tab-layout">
            <el-row :gutter="16" class="tab-row">
              <!-- 月度收支报表 -->
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>月度收支</h3>
                    <div style="display: flex; align-items: center; gap: 8px">
                      <el-date-picker
                        v-model="reportMonth"
                        type="month"
                        value-format="YYYY-MM"
                        size="small"
                        class="date-picker-subtle"
                        :clearable="false"
                        @change="loadMonthlyReport"
                      />
                      <el-button
                        size="small"
                        link
                        type="primary"
                        @click="
                          copilotStore.askWithContext(
                            `结合 ${reportMonth} 月度收支与类别占比解读财务变化原因`,
                          )
                        "
                      >
                        <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> AI 解读
                      </el-button>
                    </div>
                  </div>

                  <div class="metric-cards">
                    <div class="metric-card">
                      <div class="metric-label">总收入</div>
                      <div
                        class="metric-value"
                        :class="positiveAmountClass(monthly?.total_income, 'income-text')"
                      >
                        {{ formatCurrency(monthly?.total_income ?? 0) }}
                      </div>
                    </div>
                    <div class="metric-card">
                      <div class="metric-label">总支出</div>
                      <div
                        class="metric-value"
                        :class="positiveAmountClass(monthly?.total_expense, 'expense-text')"
                      >
                        {{ formatCurrency(monthly?.total_expense ?? 0) }}
                      </div>
                    </div>
                    <div class="metric-card highlight">
                      <div class="metric-label">结余</div>
                      <div class="metric-value" :class="amountClass(monthly?.balance)">
                        {{ formatCurrency(monthly?.balance ?? 0) }}
                      </div>
                    </div>
                  </div>

                  <div class="chart-container">
                    <ExpenseCategoryPie
                      v-if="hasMonthlyExpenseCategories"
                      :data="monthly?.by_category ?? []"
                    />
                    <div v-else class="mf-empty-state mf-empty-sm">
                      <div class="mf-empty-circle"></div>
                      <p>本月暂无支出分类数据</p>
                    </div>
                  </div>
                </div>
              </el-col>

              <!-- 收支趋势 -->
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>收支趋势（近6月）</h3>
                  </div>
                  <div class="chart-container">
                    <ExpenseTrendBar v-if="trend?.labels?.length" :data="trend" />
                    <div v-else class="mf-empty-state mf-empty-sm">
                      <div class="mf-empty-circle"></div>
                      <p>近 6 个月暂无收支趋势数据</p>
                    </div>
                  </div>
                </div>
              </el-col>
            </el-row>

            <el-row :gutter="16" class="tab-row">
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>标签支出分析</h3>
                  </div>
                  <div class="table-container">
                    <el-table
                      :data="tagBreakdown?.items ?? []"
                      height="100%"
                      class="premium-table-small"
                      :header-cell-style="{ background: 'var(--mf-primary-light)' }"
                    >
                      <el-table-column
                        prop="tag_name"
                        label="标签"
                        min-width="120"
                        show-overflow-tooltip
                      >
                        <template #default="{ row }">
                          <el-tag size="small" effect="plain" class="tag-plain">{{
                            row.tag_name
                          }}</el-tag>
                        </template>
                      </el-table-column>
                      <el-table-column prop="amount" label="金额" width="120" align="right">
                        <template #default="{ row }">
                          <span class="mono-text mf-amount-mask">{{
                            formatCurrency(row.amount)
                          }}</span>
                        </template>
                      </el-table-column>
                      <el-table-column prop="pct" label="占比" width="100" align="right">
                        <template #default="{ row }">
                          <div class="pct-cell">
                            <span>{{ (row.pct ?? 0).toFixed(1) }}%</span>
                            <el-progress
                              :percentage="row.pct ?? 0"
                              :show-text="false"
                              :stroke-width="4"
                            />
                          </div>
                        </template>
                      </el-table-column>
                      <el-table-column prop="count" label="次数" width="80" align="center" />
                      <template #empty>
                        <div class="mf-empty-state mf-empty-sm">
                          <div class="mf-empty-circle"></div>
                          <p>暂无标签支出数据</p>
                        </div>
                      </template>
                    </el-table>
                  </div>
                </div>
              </el-col>
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>交易表现</h3>
                  </div>
                  <div class="perf-grid">
                    <div class="perf-item">
                      <div class="perf-label">总交易笔数</div>
                      <div
                        class="perf-value"
                        :class="(perf?.total_trades ?? 0) > 0 ? '' : 'zero-text'"
                      >
                        {{ perf?.total_trades ?? 0 }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">总收益</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="positiveAmountClass(perf?.total_gain, 'gain-text')"
                      >
                        {{ formatCurrency(perf?.total_gain ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">总亏损</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="positiveAmountClass(perf?.total_loss, 'loss-text')"
                      >
                        {{ formatCurrency(perf?.total_loss ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item highlight">
                      <div class="perf-label">净收益</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="amountClass(perf?.net_gain, 'gain-text', 'loss-text')"
                      >
                        {{ formatCurrency(perf?.net_gain ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">已实现盈亏</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="amountClass(perf?.realized_pnl, 'gain-text', 'loss-text')"
                      >
                        {{ formatCurrency(perf?.realized_pnl ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">浮动盈亏</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="amountClass(perf?.floating_pnl, 'gain-text', 'loss-text')"
                      >
                        {{ formatCurrency(perf?.floating_pnl ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">持仓市值</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="positiveAmountClass(perf?.total_market_value, 'asset-text')"
                      >
                        {{ formatCurrency(perf?.total_market_value ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">持仓成本</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="(perf?.total_cost_basis_remaining ?? 0) > 0 ? '' : 'zero-text'"
                      >
                        {{ formatCurrency(perf?.total_cost_basis_remaining ?? 0) }}
                      </div>
                    </div>
                  </div>
                </div>
              </el-col>
            </el-row>
          </div>
        </template>
      </el-tab-pane>

      <el-tab-pane label="资产分析">
        <div v-if="!hasAssetData" class="mf-empty-state">
          <div class="mf-empty-circle"></div>
          <p>暂无资产数据，先添加资产账户</p>
        </div>
        <template v-else>
          <div class="tab-layout">
            <el-row :gutter="16" class="tab-row">
              <!-- 资产趋势 -->
              <el-col :xs="24" :md="16">
                <div class="report-card">
                  <div class="card-header">
                    <h3>净资产趋势</h3>
                    <div style="display: flex; align-items: center; gap: 8px">
                      <div class="radio-group-subtle">
                        <el-radio-group v-model="trendPeriod" size="small">
                          <el-radio-button value="30d">近30天</el-radio-button>
                          <el-radio-button value="90d">近90天</el-radio-button>
                          <el-radio-button value="365d">近1年</el-radio-button>
                        </el-radio-group>
                      </div>
                      <el-button
                        size="small"
                        link
                        type="primary"
                        @click="
                          copilotStore.askWithContext(
                            `基于近 ${trendPeriod} 净值趋势给出下月资产配置与储蓄建议`,
                          )
                        "
                      >
                        <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> AI 解读
                      </el-button>
                    </div>
                  </div>
                  <div class="chart-container">
                    <AssetTrendLine v-if="assetTrend?.labels?.length" :data="assetTrend" />
                    <div v-else class="mf-empty-state mf-empty-sm">
                      <div class="mf-empty-circle"></div>
                      <p>暂无净资产趋势数据</p>
                    </div>
                  </div>
                </div>
              </el-col>

              <!-- 资产分布 -->
              <el-col :xs="24" :md="8">
                <div class="report-card">
                  <div class="card-header">
                    <h3>资产分布</h3>
                  </div>

                  <div class="asset-summary-list">
                    <div class="summary-item">
                      <span class="label">总资产</span>
                      <span
                        class="value mf-amount-mask"
                        :class="positiveAmountClass(assetBreakdown?.total_assets, 'asset-text')"
                        >{{ formatCurrency(assetBreakdown?.total_assets ?? 0) }}</span
                      >
                    </div>
                    <div class="summary-item">
                      <span class="label">总负债</span>
                      <span
                        class="value mf-amount-mask"
                        :class="
                          positiveAmountClass(
                            Math.abs(assetBreakdown?.total_liabilities ?? 0),
                            'liability-text',
                          )
                        "
                        >{{ formatCurrency(assetBreakdown?.total_liabilities ?? 0) }}</span
                      >
                    </div>
                    <div class="summary-item total">
                      <span class="label">净资产</span>
                      <span
                        class="value mf-amount-mask"
                        :class="
                          amountClass(assetBreakdown?.net_worth, 'asset-text', 'expense-text')
                        "
                        >{{ formatCurrency(assetBreakdown?.net_worth ?? 0) }}</span
                      >
                    </div>
                  </div>

                  <el-divider border-style="dashed" style="margin: 12px 0" />

                  <div class="chart-container">
                    <AssetBreakdownPie v-if="assetPieData.length > 0" :data="assetPieData" />
                    <div v-else class="mf-empty-state mf-empty-sm">
                      <div class="mf-empty-circle"></div>
                      <p>暂无资产分布明细</p>
                    </div>
                  </div>
                </div>
              </el-col>
            </el-row>
          </div>
        </template>
      </el-tab-pane>

      <!-- 外汇与汇兑损益 -->
      <el-tab-pane label="外汇与汇兑损益">
        <div v-if="!hasFxData" class="mf-empty-state">
          <div class="mf-empty-circle"></div>
          <p>暂无外币资产，添加非 CNY 币种（如 USD / HKD / EUR）的资产后查看汇兑损益</p>
        </div>
        <template v-else-if="fxPnlData">
          <div class="tab-layout">
            <!-- 汇兑指标卡片 -->
            <div class="metric-cards fx-metrics">
              <div class="metric-card">
                <div class="metric-label">境外资产现值 (折算 CNY)</div>
                <div class="metric-value">
                  {{ formatCurrency(fxPnlData.total_foreign_market_base) }}
                </div>
              </div>
              <div class="metric-card">
                <div class="metric-label">境外资产原成本 (折算 CNY)</div>
                <div class="metric-value">
                  {{ formatCurrency(fxPnlData.total_foreign_cost_base) }}
                </div>
              </div>
              <div class="metric-card">
                <div class="metric-label">资产自身价格盈亏</div>
                <div
                  class="metric-value"
                  :class="amountClass(fxPnlData.total_asset_pnl_base, 'gain-text', 'loss-text')"
                >
                  {{ fxPnlData.total_asset_pnl_base > 0 ? '+' : ''
                  }}{{ formatCurrency(fxPnlData.total_asset_pnl_base) }}
                </div>
              </div>
              <div class="metric-card highlight">
                <div class="metric-label">纯汇率波动损益 (FX PnL)</div>
                <div
                  class="metric-value"
                  :class="amountClass(fxPnlData.total_fx_pnl_base, 'gain-text', 'loss-text')"
                >
                  {{ fxPnlData.total_fx_pnl_base > 0 ? '+' : ''
                  }}{{ formatCurrency(fxPnlData.total_fx_pnl_base) }}
                </div>
              </div>
              <div class="metric-card">
                <div class="metric-label">综合总盈亏 (CNY)</div>
                <div
                  class="metric-value"
                  :class="amountClass(fxPnlData.total_combined_pnl_base, 'gain-text', 'loss-text')"
                >
                  {{ fxPnlData.total_combined_pnl_base > 0 ? '+' : ''
                  }}{{ formatCurrency(fxPnlData.total_combined_pnl_base) }}
                </div>
              </div>
            </div>

            <!-- 外汇明细表格 -->
            <div class="report-card fx-table-card">
              <div class="card-header">
                <h3>外币资产汇兑收益与价格回报拆解</h3>
              </div>
              <el-table :data="fxPnlData.assets" stripe size="small" class="premium-table">
                <el-table-column
                  prop="asset_name"
                  label="资产名称"
                  min-width="140"
                  show-overflow-tooltip
                />
                <el-table-column prop="currency" label="币种" width="80" align="center" />
                <el-table-column prop="cost_basis_orig" label="原币成本" width="110" align="right">
                  <template #default="{ row }"
                    ><span class="mf-amount-mask">{{
                      Number(row.cost_basis_orig).toLocaleString()
                    }}</span></template
                  >
                </el-table-column>
                <el-table-column
                  prop="current_value_orig"
                  label="原币现值"
                  width="110"
                  align="right"
                >
                  <template #default="{ row }"
                    ><span class="mf-amount-mask">{{
                      Number(row.current_value_orig).toLocaleString()
                    }}</span></template
                  >
                </el-table-column>
                <el-table-column prop="cost_fx_rate" label="买入汇率" width="100" align="right">
                  <template #default="{ row }">{{ Number(row.cost_fx_rate).toFixed(4) }}</template>
                </el-table-column>
                <el-table-column prop="current_fx_rate" label="当前汇率" width="100" align="right">
                  <template #default="{ row }">{{
                    Number(row.current_fx_rate).toFixed(4)
                  }}</template>
                </el-table-column>
                <el-table-column
                  prop="asset_pnl_base"
                  label="资产标的盈亏 (¥)"
                  width="130"
                  align="right"
                >
                  <template #default="{ row }">
                    <span
                      :class="[
                        'mf-amount-mask',
                        amountClass(row.asset_pnl_base, 'gain-text', 'loss-text'),
                      ]"
                    >
                      {{ row.asset_pnl_base > 0 ? '+' : ''
                      }}{{ Number(row.asset_pnl_base).toFixed(2) }}
                    </span>
                  </template>
                </el-table-column>
                <el-table-column
                  prop="fx_pnl_base"
                  label="汇率波动损益 (¥)"
                  width="130"
                  align="right"
                >
                  <template #default="{ row }">
                    <span
                      :class="[
                        'mf-amount-mask',
                        amountClass(row.fx_pnl_base, 'gain-text', 'loss-text'),
                      ]"
                    >
                      {{ row.fx_pnl_base > 0 ? '+' : '' }}{{ Number(row.fx_pnl_base).toFixed(2) }}
                    </span>
                  </template>
                </el-table-column>
                <el-table-column
                  prop="combined_pnl_base"
                  label="综合总回报 (¥)"
                  width="130"
                  align="right"
                >
                  <template #default="{ row }">
                    <span
                      :class="[
                        'mf-amount-mask',
                        amountClass(row.combined_pnl_base, 'gain-text', 'loss-text'),
                      ]"
                    >
                      {{ row.combined_pnl_base > 0 ? '+' : ''
                      }}{{ Number(row.combined_pnl_base).toFixed(2) }}
                    </span>
                  </template>
                </el-table-column>
              </el-table>
            </div>
          </div>
        </template>
      </el-tab-pane>
    </el-tabs>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, onMounted, watch } from 'vue'
import { useRoute } from 'vue-router'
import { ElMessage } from 'element-plus'
import { Icon } from '@iconify/vue'
import { Printer } from '@element-plus/icons-vue'
import { reportsApi } from '@/api/reports'
import { t } from '@/utils/locale'
import PageHeader from '@/components/PageHeader.vue'
import ExpenseCategoryPie from '@/components/ExpenseCategoryPie.vue'
import ExpenseTrendBar from '@/components/ExpenseTrendBar.vue'
import AssetTrendLine from '@/components/AssetTrendLine.vue'
import AssetBreakdownPie from '@/components/AssetBreakdownPie.vue'
import { formatCurrency, localThisMonth, amountClass, positiveAmountClass } from '@/utils/format'
import { useCopilotStore } from '@/stores/copilot'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'
import type { FxPnlReport } from '@/types'

const route = useRoute()
const copilotStore = useCopilotStore()
const MONTH_QUERY_RE = /^(19|20)\d{2}-(0[1-9]|1[0-2])$/

const loading = ref(true)
const reportMonth = ref(
  typeof route?.query?.month === 'string' && MONTH_QUERY_RE.test(route.query.month)
    ? route.query.month
    : localThisMonth(),
)
const trendPeriod = ref('30d')

watch(
  () => route?.query?.month,
  (val) => {
    if (typeof val === 'string' && MONTH_QUERY_RE.test(val) && val !== reportMonth.value) {
      reportMonth.value = val
      void loadMonthlyReport()
    }
  },
)

usePageCopilotContext(() => ({
  context: {
    page_key: 'reports',
    month: reportMonth.value,
    filters: { period: trendPeriod.value },
  },
  label: `财务报表 · ${reportMonth.value}`,
  suggestions: [
    {
      id: 'rep-month',
      label: '解读本月收支与净资产变动',
      mode: 'send',
      prompt: `结合 ${reportMonth.value} 月度收支与类别占比解读本月财务变化原因`,
    },
    {
      id: 'rep-review',
      label: '月末财务深度复盘',
      mode: 'workflow',
      workflowId: 'wf_monthly_review',
      workflowParams: { month: reportMonth.value },
    },
    {
      id: 'rep-trend',
      label: '基于走势给出下月配置建议',
      mode: 'send',
      prompt: `基于近 ${trendPeriod.value} 净值曲线给出下月配置与储蓄建议`,
    },
  ],
}))

useDataRefresh(['expenses', 'transactions', 'assets', 'reports'], loadAll)
const monthly = ref<any>(null)
const trend = ref<any>(null)
const assetTrend = ref<any>(null)
const assetBreakdown = ref<any>(null)
const tagBreakdown = ref<any>(null)
const perf = ref<any>(null)
const fxPnlData = ref<FxPnlReport | null>(null)

const hasMonthlyExpenseCategories = computed(() => {
  const cats = monthly.value?.by_category
  if (!Array.isArray(cats) || cats.length === 0) return false
  return cats.some((c: any) => {
    const t = c?.expense_type ?? c?.type
    return (!t || t === 'expense') && Number(c?.amount || 0) > 0
  })
})

const hasExpenseData = computed(() => {
  const m = monthly.value
  const hasMonthly = Boolean(
    m &&
    (Number(m.total_income || 0) !== 0 ||
      Number(m.total_expense || 0) !== 0 ||
      (m.by_category?.length ?? 0) > 0 ||
      (m.daily_breakdown?.length ?? 0) > 0),
  )
  const hasTrend = Boolean(trend.value?.labels?.length)
  const hasTags = Boolean(tagBreakdown.value?.items?.length)
  const hasPerf = Boolean(perf.value && Number(perf.value.total_trades || 0) > 0)
  return hasMonthly || hasTrend || hasTags || hasPerf
})

const hasAssetData = computed(() => {
  const ab = assetBreakdown.value
  return Boolean(
    ab &&
    (Number(ab.total_assets || 0) !== 0 ||
      Number(ab.total_liabilities || 0) !== 0 ||
      Number(ab.net_worth || 0) !== 0 ||
      (ab.assets?.length ?? 0) > 0 ||
      (ab.liabilities?.length ?? 0) > 0),
  )
})

const assetPieData = computed(() => {
  const rows = assetBreakdown.value?.assets ?? []
  return rows.map((a: any) => ({
    category_name: a.category_name ?? a.name ?? '未分类',
    value: Number(a.value) || 0,
    pct: Number(a.pct) || 0,
  }))
})

const hasFxData = computed(() => Boolean(fxPnlData.value?.assets?.length))

let loadAllReqSeq = 0
let trendReqSeq = 0
let monthlyReqSeq = 0

async function loadAll() {
  const seq = ++loadAllReqSeq
  loading.value = true
  if (!reportMonth.value) reportMonth.value = localThisMonth()
  const y = parseInt(reportMonth.value.slice(0, 4))
  const mVal = parseInt(reportMonth.value.slice(5, 7))
  try {
    const [m, t, at, ab, tb, p, fx] = await Promise.allSettled([
      reportsApi.expenseMonthly(y, mVal),
      reportsApi.expenseTrend(6),
      reportsApi.assetTrend(trendPeriod.value),
      reportsApi.assetBreakdown(),
      reportsApi.expenseTag(y, mVal),
      reportsApi.transactionPerformance(),
      reportsApi.fxPnl('CNY'),
    ])
    if (seq !== loadAllReqSeq) return
    if (m.status === 'fulfilled') monthly.value = m.value
    if (t.status === 'fulfilled') trend.value = t.value
    if (at.status === 'fulfilled') assetTrend.value = at.value
    if (ab.status === 'fulfilled') assetBreakdown.value = ab.value
    if (tb.status === 'fulfilled') tagBreakdown.value = tb.value
    if (p.status === 'fulfilled') perf.value = p.value
    if (fx.status === 'fulfilled') fxPnlData.value = fx.value

    const results = [m, t, at, ab, tb, p, fx]
    const failures = results.filter((r) => r.status === 'rejected')
    if (failures.length > 0) {
      ElMessage.warning(`部分报表数据加载失败（${failures.length}/${results.length}）`)
    }
  } catch (e: any) {
    if (seq === loadAllReqSeq) {
      ElMessage.error(e?.response?.data?.message || '报表数据加载失败')
    }
  } finally {
    if (seq === loadAllReqSeq) {
      loading.value = false
    }
  }
}

async function loadMonthlyReport() {
  if (!reportMonth.value) reportMonth.value = localThisMonth()
  const seq = ++monthlyReqSeq
  const y = parseInt(reportMonth.value.slice(0, 4))
  const mVal = parseInt(reportMonth.value.slice(5, 7))
  try {
    const [m, tb] = await Promise.allSettled([
      reportsApi.expenseMonthly(y, mVal),
      reportsApi.expenseTag(y, mVal),
    ])
    if (seq !== monthlyReqSeq) return
    if (m.status === 'fulfilled') monthly.value = m.value
    if (tb.status === 'fulfilled') tagBreakdown.value = tb.value
  } catch {
    // http interceptor handles error toast
  }
}

watch(trendPeriod, async (period) => {
  const seq = ++trendReqSeq
  try {
    const res = await reportsApi.assetTrend(period)
    if (seq === trendReqSeq) {
      assetTrend.value = res
    }
  } catch {
    // http interceptor handles error toast
  }
})

const printDate = computed(() => {
  const now = new Date()
  const y = now.getFullYear()
  const m = String(now.getMonth() + 1).padStart(2, '0')
  const d = String(now.getDate()).padStart(2, '0')
  const hh = String(now.getHours()).padStart(2, '0')
  const mm = String(now.getMinutes()).padStart(2, '0')
  return `${y}-${m}-${d} ${hh}:${mm}`
})

function handlePrint() {
  window.print()
}

onMounted(loadAll)
</script>

<style scoped>
.reports-page {
  background-color: var(--mf-background);
  height: 100%;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  box-sizing: border-box;
}

.premium-tabs {
  flex: 1;
  min-height: 0;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

:deep(.premium-tabs.el-tabs--card > .el-tabs__header) {
  border-bottom: none;
  margin-bottom: 16px;
  flex-shrink: 0;
}

:deep(.premium-tabs.el-tabs--card > .el-tabs__header .el-tabs__nav) {
  border: none;
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 4px;
  box-shadow: var(--mf-shadow-sm);
}

:deep(.premium-tabs.el-tabs--card > .el-tabs__header .el-tabs__item) {
  border: none !important;
  border-radius: var(--mf-radius-md);
  margin: 0 4px;
  font-weight: 500;
  color: var(--mf-text-muted);
  transition: all 0.3s;
}

:deep(.premium-tabs.el-tabs--card > .el-tabs__header .el-tabs__item.is-active) {
  background: var(--mf-surface-muted);
  color: var(--mf-text-main);
}

:deep(.premium-tabs > .el-tabs__content) {
  flex: 1;
  min-height: 0;
  overflow: hidden;
}

:deep(.premium-tabs .el-tab-pane) {
  height: 100%;
  min-height: 0;
  overflow: hidden;
}

.tab-layout {
  height: 100%;
  display: flex;
  flex-direction: column;
  gap: 16px;
  min-height: 0;
  overflow: hidden;
}

.tab-row {
  flex: 1;
  min-height: 0;
  display: flex;
}

.tab-row > .el-col {
  display: flex;
  flex-direction: column;
  min-height: 0;
  height: 100%;
}

.report-card {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 16px 20px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
  display: flex;
  flex-direction: column;
  flex: 1;
  min-height: 0;
  overflow: hidden;
}

.card-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 12px;
  flex-shrink: 0;
}

.card-header h3 {
  margin: 0;
  font-size: 15px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.metric-cards {
  display: flex;
  flex-wrap: wrap;
  gap: 12px;
  margin-bottom: 12px;
  flex-shrink: 0;
}

.metric-card {
  flex: 1;
  min-width: 120px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-md);
  padding: 6px 12px;
}

.metric-label {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-bottom: 2px;
}

.metric-value {
  font-size: 16px;
  font-weight: 700;
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
}

.chart-container {
  flex: 1;
  min-height: 0;
  width: 100%;
  position: relative;
  overflow: hidden;
}

.date-picker-subtle :deep(.el-input__wrapper) {
  box-shadow: none;
  background: var(--mf-surface-muted);
  border-radius: var(--mf-radius-md);
}

.radio-group-subtle :deep(.el-radio-button__inner) {
  border: none;
  background: transparent;
  box-shadow: none !important;
}

.radio-group-subtle :deep(.el-radio-button.is-active .el-radio-button__inner) {
  background-color: var(--mf-surface-muted);
  color: var(--mf-text-main);
  border-radius: var(--mf-radius-md);
}

.asset-summary-list {
  display: flex;
  flex-direction: column;
  gap: 12px;
  margin-bottom: 12px;
  flex-shrink: 0;
}

.summary-item {
  display: flex;
  justify-content: space-between;
  align-items: center;
}

.summary-item .label {
  color: var(--mf-text-muted);
  font-size: 13px;
}

.summary-item .value {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-weight: 600;
  font-size: 15px;
}

.summary-item.total .label {
  font-weight: 600;
  color: var(--mf-text-main);
}

.summary-item.total .value {
  font-size: 16px;
  font-weight: 700;
}

.perf-grid {
  display: grid;
  grid-template-columns: 1fr 1fr;
  gap: 8px 12px;
  flex: 1;
  min-height: 0;
  align-content: stretch;
}

.perf-item {
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-md);
  padding: 6px 12px;
  display: flex;
  flex-direction: column;
  justify-content: center;
}

.perf-label {
  font-size: 11px;
  color: var(--mf-text-muted);
  margin-bottom: 2px;
}

.perf-value {
  font-size: 15px;
  font-weight: 700;
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
}

.premium-table-small {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-primary-light);
}

.table-container {
  flex: 1;
  min-height: 0;
  width: 100%;
  overflow: hidden;
  display: flex;
  flex-direction: column;
}

.table-container :deep(.el-table) {
  flex: 1;
  min-height: 0;
  height: 100%;
}

.table-container :deep(.el-table__body-wrapper) {
  overflow-y: auto;
}

.premium-table-small :deep(.el-table th.el-table__cell) {
  background-color: var(--mf-primary-light) !important;
  color: var(--mf-text-muted) !important;
  border-bottom: 1px solid var(--mf-border) !important;
}

.premium-table-small :deep(.el-table td.el-table__cell) {
  border-bottom: 1px solid var(--mf-border);
  color: var(--mf-text-main);
}

.premium-table-small :deep(.el-table__body tr:hover > td) {
  background-color: rgba(0, 212, 255, 0.04) !important;
}

.mono-text {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-weight: 500;
}

.pct-cell {
  display: flex;
  flex-direction: column;
  gap: 4px;
}

.pct-cell span {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.tag-plain {
  border: none;
  background: var(--mf-surface-muted);
}

/* UI Refinement: custom empty state */
.mf-empty-state {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  padding: 48px 24px;
  gap: 16px;
}
.mf-empty-state.mf-empty-sm {
  padding: 12px;
  gap: 8px;
}
.mf-empty-state.mf-empty-sm .mf-empty-circle {
  width: 56px;
  height: 56px;
}
.mf-empty-circle {
  width: 64px;
  height: 64px;
  border-radius: 50%;
  background: radial-gradient(circle at 30% 30%, var(--mf-primary-light), var(--mf-accent-light));
  border: 1px solid var(--mf-primary-border);
  box-shadow: var(--mf-shadow-glow);
}
.mf-empty-state p {
  color: var(--mf-text-muted);
  font-size: 13px;
  text-align: center;
  margin: 0;
}

.fx-metrics {
  margin-bottom: 16px;
}
.fx-table-card {
  flex: 1;
  min-height: 0;
}

.print-header-banner {
  display: none;
}

.header-actions {
  display: flex;
  align-items: center;
  gap: 8px;
}

.action-btn {
  border-radius: var(--mf-radius-md);
  font-weight: 500;
  padding: 8px 16px;
  transition: var(--mf-transition);
}

.action-btn:hover {
  transform: translateY(-1px);
}

@media (max-width: 1200px) {
  .reports-page {
    overflow-y: auto;
    height: auto;
    min-height: 100%;
  }
  .premium-tabs,
  :deep(.premium-tabs > .el-tabs__content),
  :deep(.premium-tabs .el-tab-pane) {
    overflow: visible;
    height: auto;
    flex: none;
  }
  .tab-layout {
    overflow-y: visible;
    height: auto;
    min-height: 100%;
  }
  .tab-row {
    flex: none;
    height: auto;
    flex-direction: column;
  }
  .tab-row > .el-col {
    height: auto;
    min-height: 0;
    margin-bottom: 16px;
  }
  .report-card {
    min-height: 0;
    height: auto;
    overflow: visible;
  }
  .chart-container {
    min-height: 300px;
  }
  .table-container :deep(.el-table) {
    height: auto !important;
  }
}
</style>

<style>
@media print {
  /* Hide application shell elements when printing */
  .aside,
  .sidebar,
  .el-aside,
  .header,
  .el-header,
  .command-palette-btn,
  .search-command-btn,
  .floating-batch-bar,
  .el-dialog__wrapper,
  .el-overlay,
  .page-header .header-actions,
  .el-tabs__header,
  .date-picker-subtle,
  .radio-group-subtle {
    display: none !important;
  }

  html,
  body,
  #app,
  .layout-container,
  .main-container,
  .main,
  .reports-page,
  .tab-layout {
    height: auto !important;
    min-height: auto !important;
    overflow: visible !important;
    padding: 0 !important;
    margin: 0 !important;
    background: #ffffff !important;
    color: #0f172a !important;
  }

  .reports-page {
    display: block !important;
  }

  .print-header-banner {
    display: block !important;
    margin-bottom: 24px;
    padding-bottom: 14px;
    border-bottom: 2px solid #0f172a;
  }

  .print-logo-row {
    display: flex;
    justify-content: space-between;
    align-items: center;
    font-size: 20px;
    font-weight: 700;
    color: #0f172a;
  }

  .print-title {
    font-size: 20px;
    font-weight: 700;
  }

  .print-date {
    font-size: 12px;
    color: #64748b;
    font-weight: normal;
  }

  .print-sub-row {
    display: flex;
    justify-content: space-between;
    margin-top: 6px;
    font-size: 13px;
    color: #475569;
  }

  .report-card {
    box-shadow: none !important;
    border: 1px solid #cbd5e1 !important;
    break-inside: avoid;
    page-break-inside: avoid;
    margin-bottom: 20px !important;
    background: #ffffff !important;
  }

  .metric-card {
    border: 1px solid #e2e8f0 !important;
    background: #f8fafc !important;
    box-shadow: none !important;
  }

  .chart-container {
    break-inside: avoid;
    page-break-inside: avoid;
  }

  /* Force exact colors for prints and PDF generation */
  * {
    -webkit-print-color-adjust: exact !important;
    print-color-adjust: exact !important;
  }
}
</style>
