<template>
  <div v-loading="loading" class="reports-page">
    <!-- 打印专属抬头横幅（仅在打印/导出 PDF 时呈现） -->
    <div class="print-header-banner">
      <div class="print-logo-row">
        <span class="print-title">{{ t('viewsPortfolio.reports.printTitle') }}</span>
        <span class="print-date">{{
          t('viewsPortfolio.reports.printGeneratedAt', { date: printDate })
        }}</span>
      </div>
      <div class="print-sub-row">
        <span>{{ t('viewsPortfolio.reports.printMonth', { month: reportMonth }) }}</span>
        <span>{{ t('viewsPortfolio.reports.printCurrency') }}</span>
      </div>
    </div>

    <PageHeader>
      <template #actions>
        <el-button type="primary" class="action-btn" @click="handlePrint">
          <el-icon><Printer /></el-icon> {{ t('viewsPortfolio.reports.printExportBtn') }}
        </el-button>
      </template>
    </PageHeader>

    <el-tabs v-model="activeTab" class="premium-tabs" type="card">
      <el-tab-pane name="expense" :label="t('viewsPortfolio.reports.tabs.expense')">
        <CardGridSkeleton v-if="loading && !hasExpenseData" variant="metrics" :count="4" />
        <EmptyState
          v-else-if="!hasExpenseData"
          icon="ph:chart-pie-slice-duotone"
          :title="t('viewsPortfolio.reports.emptyAll')"
        />
        <template v-else>
          <div class="tab-layout">
            <el-row :gutter="16" class="tab-row">
              <!-- 月度收支报表 -->
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>{{ t('viewsPortfolio.reports.monthlyTitle') }}</h3>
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
                            t('viewsPortfolio.reports.aiPrompt', { month: reportMonth }),
                          )
                        "
                      >
                        <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" />
                        {{ t('viewsPortfolio.reports.aiInterpret') }}
                      </el-button>
                    </div>
                  </div>

                  <div class="metric-cards">
                    <div class="metric-card">
                      <div class="metric-label">{{ t('viewsPortfolio.reports.totalIncome') }}</div>
                      <div
                        class="metric-value tabular-nums mf-amount-mask"
                        :class="positiveAmountClass(monthly?.total_income, 'income-text')"
                      >
                        {{ formatCurrency(monthly?.total_income ?? 0) }}
                      </div>
                    </div>
                    <div class="metric-card">
                      <div class="metric-label">{{ t('viewsPortfolio.reports.totalExpense') }}</div>
                      <div
                        class="metric-value tabular-nums mf-amount-mask"
                        :class="positiveAmountClass(monthly?.total_expense, 'expense-text')"
                      >
                        {{ formatCurrency(monthly?.total_expense ?? 0) }}
                      </div>
                    </div>
                    <div class="metric-card highlight">
                      <div class="metric-label">{{ t('viewsPortfolio.reports.balance') }}</div>
                      <div
                        class="metric-value tabular-nums mf-amount-mask"
                        :class="amountClass(monthly?.balance)"
                      >
                        {{ formatCurrency(monthly?.balance ?? 0) }}
                      </div>
                    </div>
                  </div>

                  <div class="chart-container">
                    <ExpenseCategoryPie
                      v-if="hasMonthlyExpenseCategories"
                      :data="monthly?.by_category ?? []"
                    />
                    <EmptyState
                      v-else
                      compact
                      icon="ph:chart-donut-duotone"
                      :title="t('viewsPortfolio.reports.emptyMonthlyCategory')"
                    />
                  </div>
                </div>
              </el-col>

              <!-- 收支趋势 -->
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>{{ t('viewsPortfolio.reports.trendTitle') }}</h3>
                  </div>
                  <div class="chart-container">
                    <ExpenseTrendBar v-if="trend?.labels?.length" :data="trend" />
                    <EmptyState
                      v-else
                      compact
                      icon="ph:chart-bar-duotone"
                      :title="t('viewsPortfolio.reports.emptyTrend')"
                    />
                  </div>
                </div>
              </el-col>
            </el-row>

            <el-row :gutter="16" class="tab-row">
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>{{ t('viewsPortfolio.reports.tagBreakdownTitle') }}</h3>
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
                        :label="t('viewsPortfolio.reports.colTag')"
                        min-width="120"
                        show-overflow-tooltip
                      >
                        <template #default="{ row }">
                          <el-tag size="small" effect="plain" class="tag-plain">{{
                            row.tag_name
                          }}</el-tag>
                        </template>
                      </el-table-column>
                      <el-table-column
                        prop="amount"
                        width="120"
                        align="right"
                        :label="t('viewsPortfolio.reports.colAmount')"
                      >
                        <template #default="{ row }">
                          <span class="mono-text mf-amount-mask">{{
                            formatCurrency(row.amount)
                          }}</span>
                        </template>
                      </el-table-column>
                      <el-table-column
                        prop="pct"
                        width="100"
                        align="right"
                        :label="t('viewsPortfolio.reports.colPct')"
                      >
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
                      <el-table-column
                        prop="count"
                        width="80"
                        align="center"
                        :label="t('viewsPortfolio.reports.colCount')"
                      />
                      <template #empty>
                        <EmptyState
                          compact
                          icon="ph:tag-duotone"
                          :title="t('viewsPortfolio.reports.emptyTags')"
                        />
                      </template>
                    </el-table>
                  </div>
                </div>
              </el-col>
              <el-col :xs="24" :lg="12">
                <div class="report-card">
                  <div class="card-header">
                    <h3>{{ t('viewsPortfolio.reports.tradingPerfTitle') }}</h3>
                  </div>
                  <div class="perf-grid">
                    <div class="perf-item">
                      <div class="perf-label">
                        {{ t('viewsPortfolio.reports.perfTotalTrades') }}
                      </div>
                      <div
                        class="perf-value"
                        :class="(perf?.total_trades ?? 0) > 0 ? '' : 'zero-text'"
                      >
                        {{ perf?.total_trades ?? 0 }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">{{ t('viewsPortfolio.reports.perfTotalGain') }}</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="positiveAmountClass(perf?.total_gain, 'gain-text')"
                      >
                        {{ formatCurrency(perf?.total_gain ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">{{ t('viewsPortfolio.reports.perfTotalLoss') }}</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="positiveAmountClass(perf?.total_loss, 'loss-text')"
                      >
                        {{ formatCurrency(perf?.total_loss ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item highlight">
                      <div class="perf-label">{{ t('viewsPortfolio.reports.perfNetGain') }}</div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="amountClass(perf?.net_gain, 'gain-text', 'loss-text')"
                      >
                        {{ formatCurrency(perf?.net_gain ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">
                        {{ t('viewsPortfolio.reports.perfRealizedPnl') }}
                      </div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="amountClass(perf?.realized_pnl, 'gain-text', 'loss-text')"
                      >
                        {{ formatCurrency(perf?.realized_pnl ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">
                        {{ t('viewsPortfolio.reports.perfFloatingPnl') }}
                      </div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="amountClass(perf?.floating_pnl, 'gain-text', 'loss-text')"
                      >
                        {{ formatCurrency(perf?.floating_pnl ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">
                        {{ t('viewsPortfolio.reports.perfMarketValue') }}
                      </div>
                      <div
                        class="perf-value mf-amount-mask"
                        :class="positiveAmountClass(perf?.total_market_value, 'asset-text')"
                      >
                        {{ formatCurrency(perf?.total_market_value ?? 0) }}
                      </div>
                    </div>
                    <div class="perf-item">
                      <div class="perf-label">{{ t('viewsPortfolio.reports.perfCostBasis') }}</div>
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

      <el-tab-pane name="asset" :label="t('viewsPortfolio.reports.tabs.asset')">
        <ReportsAssetTab
          v-model:trend-period="trendPeriod"
          :has-asset-data="hasAssetData"
          :asset-trend="assetTrend"
          :asset-breakdown="assetBreakdown"
          :asset-pie-data="assetPieData"
        />
      </el-tab-pane>

      <!-- 投资绩效与基准对比 -->
      <el-tab-pane name="performance" :label="t('viewsPortfolio.reports.tabs.performance')">
        <ReportsPerformanceTab
          v-model:period="analyticsPeriod"
          v-model:benchmark="analyticsBenchmark"
          :analytics="portfolioAnalytics"
          :loading="analyticsLoading"
        />
      </el-tab-pane>

      <!-- 目标配置与再平衡 -->
      <el-tab-pane name="rebalance" :label="t('viewsPortfolio.reports.tabs.rebalance')">
        <ReportsRebalanceTab
          v-model:dimension="rebalanceDimension"
          v-model:threshold="rebalanceThreshold"
          v-model:additional-cash="rebalanceAdditionalCash"
          :report="portfolioRebalance"
          :loading="rebalanceLoading"
          :saving="rebalanceSaving"
          @save="saveTargetAllocations"
        />
      </el-tab-pane>

      <!-- 外汇与汇兑损益 -->
      <el-tab-pane name="fx" :label="t('viewsPortfolio.reports.tabs.fx')">
        <ReportsFxTab :has-fx-data="hasFxData" :fx-pnl-data="fxPnlData" />
      </el-tab-pane>
    </el-tabs>
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import { Printer } from '@element-plus/icons-vue'
import PageHeader from '@/components/PageHeader.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import EmptyState from '@/components/EmptyState.vue'
import ExpenseCategoryPie from '@/components/ExpenseCategoryPie.vue'
import ExpenseTrendBar from '@/components/ExpenseTrendBar.vue'
import ReportsAssetTab from '@/components/reports/ReportsAssetTab.vue'
import ReportsPerformanceTab from '@/components/reports/ReportsPerformanceTab.vue'
import ReportsRebalanceTab from '@/components/reports/ReportsRebalanceTab.vue'
import ReportsFxTab from '@/components/reports/ReportsFxTab.vue'
import { formatCurrency, amountClass, positiveAmountClass } from '@/utils/format'
import { useReportsPage } from '@/composables/useReportsPage'
import { useI18n } from '@/composables/useI18n'
import '@/styles/reports-print.css'

const { t } = useI18n()

const {
  copilotStore,
  loading,
  activeTab,
  reportMonth,
  trendPeriod,
  analyticsPeriod,
  analyticsBenchmark,
  analyticsLoading,
  portfolioAnalytics,
  rebalanceDimension,
  rebalanceThreshold,
  rebalanceAdditionalCash,
  rebalanceLoading,
  rebalanceSaving,
  portfolioRebalance,
  monthly,
  trend,
  assetTrend,
  assetBreakdown,
  tagBreakdown,
  perf,
  fxPnlData,
  hasMonthlyExpenseCategories,
  hasExpenseData,
  hasAssetData,
  assetPieData,
  hasFxData,
  printDate,
  loadMonthlyReport,
  saveTargetAllocations,
  handlePrint,
} = useReportsPage()
</script>

<style scoped>
.reports-page {
  background-color: var(--mf-background);
  height: 100%;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  gap: 12px;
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

.date-picker-subtle :deep(.el-input__wrapper) {
  box-shadow: none;
  background: var(--mf-surface-muted);
  border-radius: var(--mf-radius-md);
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
  font-family: var(--mf-font-mono);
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
  background-color: rgba(var(--mf-primary-rgb), 0.04) !important;
}

.mono-text {
  font-family: var(--mf-font-mono);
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

.print-header-banner {
  display: none;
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
  .table-container :deep(.el-table) {
    height: auto !important;
  }
}
</style>

<style>
.reports-page .tab-layout {
  height: 100%;
  display: flex;
  flex-direction: column;
  gap: 16px;
  min-height: 0;
  overflow: hidden;
}

.reports-page .tab-row {
  flex: 1;
  min-height: 0;
  display: flex;
}

.reports-page .tab-row > .el-col {
  display: flex;
  flex-direction: column;
  min-height: 0;
  height: 100%;
}

.reports-page .report-card {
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

.reports-page .card-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 12px;
  flex-shrink: 0;
}

.reports-page .card-header h3 {
  margin: 0;
  font-family: var(--mf-font-serif);
  font-size: 16px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.reports-page .metric-cards {
  display: flex;
  flex-wrap: wrap;
  gap: 12px;
  margin-bottom: 12px;
  flex-shrink: 0;
}

.reports-page .metric-card {
  flex: 1;
  min-width: 120px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-md);
  padding: 6px 12px;
}

.reports-page .metric-label {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-bottom: 2px;
}

.reports-page .metric-value {
  font-size: 16px;
  font-weight: 700;
  font-family: var(--mf-font-mono);
}

.reports-page .chart-container {
  flex: 1;
  min-height: 0;
  width: 100%;
  position: relative;
  overflow: hidden;
}

@media (max-width: 1200px) {
  .reports-page .tab-layout {
    overflow-y: visible;
    height: auto;
    min-height: 100%;
  }
  .reports-page .tab-row {
    flex: none;
    height: auto;
    flex-direction: column;
  }
  .reports-page .tab-row > .el-col {
    height: auto;
    min-height: 0;
    margin-bottom: 16px;
  }
  .reports-page .report-card {
    min-height: 0;
    height: auto;
    overflow: visible;
  }
  .reports-page .chart-container {
    min-height: 300px;
  }
}
</style>
