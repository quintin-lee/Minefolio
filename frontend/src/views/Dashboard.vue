<template>
  <div class="dashboard">
    <PageHeader>
      <template #actions>
        <el-button
          size="small"
          plain
          @click="copilotStore.askWithContext(t('viewsCore.dashboardAiPrompt'))"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" />
          {{ t('viewsCore.dashboardAiAnalyze') }}
        </el-button>
        <div class="header-currency-selector">
          <span class="curr-label">{{ t('viewsCore.dashboardBaseCurrency') }}:</span>
          <el-radio-group v-model="selectedCurrency" size="small" @change="onCurrencyChange">
            <el-radio-button value="CNY">CNY ¥</el-radio-button>
            <el-radio-button value="USD">USD $</el-radio-button>
            <el-radio-button value="EUR">EUR €</el-radio-button>
            <el-radio-button value="HKD">HKD HK$</el-radio-button>
          </el-radio-group>
        </div>
      </template>
    </PageHeader>

    <!-- 首次加载展示 FinTech 骨架屏 -->
    <DashboardSkeleton v-if="loading && isFirstLoad" />

    <!-- 正常已加载内容 -->
    <div
      v-else
      class="dashboard-content"
      :class="{ 'dashboard-content-loading': loading || refreshing }"
    >
      <!-- 待办定投灵动胶囊 -->
      <DashboardPendingDcaCapsule :count="pendingDcaTasks.length" @handle="router.push('/plans')" />

      <!-- AI 主动财务洞察卡片区 -->
      <ProactiveInsightsCard />

      <!-- 顶部 Bento Grid 资产概览 -->
      <DashboardBentoSummary
        :selected-currency="selectedCurrency"
        :multi-currency="multiCurrency"
        :display-net-worth="displayNetWorth"
        :display-total-assets="displayTotalAssets"
        :display-total-liabilities="displayTotalLiabilities"
        :debt-ratio="debtRatio"
        :current-month-balance="currentMonthBalance?.balance ?? 0"
        :daily-pnl="dailyPnl"
        :daily-pnl-pct="dailyPnlPct"
        :daily-pnl-date="dailyPnlDate"
        :net-worth-change="netWorthChange"
        @quick-record="quickRecordVisible = true"
        @go-holdings="router.push('/holdings')"
        @select-currency="selectCurrency"
      />

      <!-- 中部图表：净资产走势 + 资产配置分布 -->
      <el-row :gutter="16" class="charts-row">
        <el-col :xs="24" :md="14" :lg="15">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">{{ t('dashboard.netWorthTrend') }}</span>
                <span
                  v-if="positionOverview && positionOverview.total_pnl !== 0"
                  class="total-pnl-inline"
                >
                  {{ t('viewsCore.dashboardTotalPnl') }}
                  <span
                    :class="[
                      'mf-amount-mask tabular-nums',
                      amountClass(positionOverview.total_pnl, 'gain-text', 'loss-text'),
                    ]"
                  >
                    {{ positionOverview.total_pnl > 0 ? '+' : ''
                    }}{{ formatCurrencyValue(positionOverview.total_pnl, 'CNY') }}
                  </span>
                </span>
              </div>
            </template>
            <div class="nw-chart-wrap">
              <NetWorthChart :data="summary.trend" min-height="0" />
            </div>
          </el-card>
        </el-col>
        <el-col :xs="24" :md="10" :lg="9">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">{{ t('viewsCore.dashboardAssetAlloc') }}</span>
                <ConcentrationBadge
                  v-if="positionOverview"
                  :hhi="positionOverview.hhi"
                  :max-holding-weight="positionOverview.max_holding_weight"
                />
              </div>
            </template>
            <div class="pie-chart-wrap">
              <AssetBreakdownPie
                :data="assetBreakdownData"
                height="320px"
                @select="handleCategorySelect"
              />
            </div>
          </el-card>
        </el-col>
      </el-row>

      <!-- 下部图表：年度收支 + 最近收支流水 -->
      <el-row :gutter="16" class="charts-row">
        <el-col :xs="24" :md="12">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">{{ t('viewsCore.dashboardYearlyOverview') }}</span>
                <el-date-picker
                  v-model="currentYear"
                  type="year"
                  :placeholder="t('viewsCore.dashboardSelectYear')"
                  size="small"
                  :clearable="false"
                  class="header-date-picker"
                  @change="loadYearly"
                />
              </div>
            </template>
            <div class="bottom-panel-body">
              <YearlyChart :data="yearlyExpenses" min-height="0" />
            </div>
          </el-card>
        </el-col>

        <el-col :xs="24" :md="12">
          <el-card shadow="hover" class="chart-card">
            <template #header>
              <div class="card-header">
                <span class="header-title">{{ t('viewsCore.dashboardRecentExpenses') }}</span>
                <div class="card-header-actions">
                  <el-button link type="primary" size="small" @click="quickRecordVisible = true">
                    + {{ t('viewsCore.dashboardRecordOne') }}
                  </el-button>
                  <el-button
                    link
                    type="primary"
                    size="small"
                    @click="router.push('/daily-expenses')"
                  >
                    {{ t('dashboard.viewAll') }}
                  </el-button>
                </div>
              </div>
            </template>
            <div class="stream-table-wrap">
              <el-table :data="recentExpenses" size="small" height="100%" class="stream-table">
                <el-table-column prop="expense_date" :label="t('common.date')" width="160" />
                <el-table-column
                  prop="category_name"
                  :label="t('viewsCore.commonCategory')"
                  width="110"
                >
                  <template #default="{ row }">
                    <span class="stream-category-pill">{{
                      row.category_name || t('viewsCore.commonUncategorized')
                    }}</span>
                  </template>
                </el-table-column>
                <el-table-column
                  prop="note"
                  :label="t('common.note')"
                  min-width="120"
                  show-overflow-tooltip
                >
                  <template #default="{ row }">
                    <span class="stream-note">{{ row.note || '—' }}</span>
                  </template>
                </el-table-column>
                <el-table-column
                  prop="amount"
                  :label="t('common.amount')"
                  width="130"
                  align="right"
                >
                  <template #default="{ row }">
                    <span
                      :class="[
                        'mono-amount',
                        row.expense_type === 'income' ? 'income-text' : 'expense-text',
                      ]"
                    >
                      {{ row.expense_type === 'income' ? '+' : '-'
                      }}{{
                        formatCurrencyValue(row.amount, (row as DailyExpense).currency || 'CNY')
                      }}
                    </span>
                  </template>
                </el-table-column>
                <template #empty>
                  <EmptyState
                    compact
                    icon="ph:note-pencil-duotone"
                    :title="t('viewsCore.dashboardEmptyTitle')"
                    :description="t('viewsCore.dashboardEmptyDesc')"
                  >
                    <el-button type="primary" size="small" @click="quickRecordVisible = true">{{
                      t('viewsCore.dashboardRecordOne')
                    }}</el-button>
                  </EmptyState>
                </template>
              </el-table>
            </div>
          </el-card>
        </el-col>
      </el-row>
    </div>

    <QuickRecordDialog v-model="quickRecordVisible" @saved="loadDashboard" />
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import { amountClass } from '@/utils/format'
import { useDashboardData, formatCurrencyValue } from '@/composables/useDashboardData'
import type { DailyExpense } from '@/types'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import DashboardSkeleton from '@/components/dashboard/DashboardSkeleton.vue'
import DashboardPendingDcaCapsule from '@/components/dashboard/DashboardPendingDcaCapsule.vue'
import DashboardBentoSummary from '@/components/dashboard/DashboardBentoSummary.vue'
import ProactiveInsightsCard from '@/components/dashboard/ProactiveInsightsCard.vue'
import NetWorthChart from '@/components/NetWorthChart.vue'
import AssetBreakdownPie from '@/components/AssetBreakdownPie.vue'
import YearlyChart from '@/components/YearlyChart.vue'
import ConcentrationBadge from '@/components/ConcentrationBadge.vue'
import QuickRecordDialog from '@/components/QuickRecordDialog.vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

const {
  router,
  copilotStore,
  loading,
  isFirstLoad,
  refreshing,
  quickRecordVisible,
  selectedCurrency,
  multiCurrency,
  positionOverview,
  dailyPnl,
  dailyPnlPct,
  dailyPnlDate,
  summary,
  displayNetWorth,
  displayTotalAssets,
  displayTotalLiabilities,
  assetBreakdownData,
  yearlyExpenses,
  currentMonthBalance,
  recentExpenses,
  pendingDcaTasks,
  currentYear,
  debtRatio,
  netWorthChange,
  handleCategorySelect,
  selectCurrency,
  onCurrencyChange,
  loadDashboard,
  loadYearly,
} = useDashboardData()
</script>

<style scoped>
.dashboard {
  display: flex;
  flex-direction: column;
  gap: var(--mf-spacing-md);
  padding-bottom: 12px;
}

.dashboard-content {
  display: flex;
  flex-direction: column;
  gap: var(--mf-spacing-md);
}

.dashboard-content-loading {
  opacity: 0.65;
  pointer-events: none;
  transition: opacity 0.2s ease;
}

/* 顶部货币切换 */
.header-currency-selector {
  display: flex;
  align-items: center;
  gap: 8px;
}

.curr-label {
  font-size: 13px;
  color: var(--mf-text-muted);
  font-weight: 500;
}

.header-currency-selector :deep(.el-radio-group) {
  background: var(--mf-surface-muted);
  padding: 2px;
  border-radius: var(--mf-radius-md);
  border: 1px solid var(--mf-border-subtle);
}

.header-currency-selector :deep(.el-radio-button__inner) {
  background: transparent;
  border-color: transparent;
  color: var(--mf-text-muted);
  font-size: 12px;
  border-radius: 7px;
  transition: var(--mf-transition);
}

.header-currency-selector :deep(.el-radio-button:hover .el-radio-button__inner) {
  color: var(--mf-primary);
  background: var(--mf-surface-hover);
}

.header-currency-selector :deep(.el-radio-button.is-active .el-radio-button__inner),
.header-currency-selector
  :deep(.el-radio-button__original-radio:checked + .el-radio-button__inner) {
  background: var(--mf-primary) !important;
  border-color: var(--mf-primary) !important;
  color: var(--mf-on-primary) !important;
  font-weight: 600;
  box-shadow: none !important;
}

/* 图表与通用卡片 */
.charts-row {
  row-gap: 16px;
}

.charts-row > .el-col {
  display: flex;
}

.chart-card {
  box-sizing: border-box;
  width: 100%;
  height: 100%;
  display: flex;
  flex-direction: column;
  border-radius: var(--mf-radius-lg);
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
  box-shadow: var(--mf-shadow-sm);
  transition: var(--mf-transition);
}

.chart-card:hover {
  border-color: var(--mf-border-hover);
  box-shadow: var(--mf-shadow-md);
}

.chart-card :deep(.el-card__body) {
  flex: 1;
  display: flex;
  flex-direction: column;
  min-height: 0;
}

:deep(.el-card__header) {
  padding: 14px 20px;
  border-bottom: 1px solid var(--mf-border-subtle);
  background: transparent;
  flex-shrink: 0;
}

.card-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  min-height: 24px;
}

.card-header-actions {
  display: flex;
  align-items: center;
  gap: 8px;
}

.header-title {
  font-family: var(--mf-font-serif);
  font-size: 16px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.total-pnl-inline {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  color: var(--mf-text-muted);
  font-weight: 500;
}

.header-date-picker {
  width: 120px;
}

.nw-chart-wrap {
  height: 320px;
  width: 100%;
  overflow: hidden;
}

.pie-chart-wrap {
  height: 320px;
  width: 100%;
  overflow: hidden;
}

.bottom-panel-body {
  height: 290px;
  width: 100%;
  overflow: hidden;
}

.stream-table-wrap {
  height: 290px;
  width: 100%;
  overflow: hidden;
}

.stream-category-pill {
  font-size: 11px;
  font-weight: 500;
  padding: 2px 9px;
  border-radius: var(--mf-radius-pill);
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.stream-note {
  font-size: 12px;
  color: var(--mf-text-muted);
}

@media (max-width: 768px) {
  .curr-label {
    display: none;
  }
  .header-currency-selector {
    width: 100%;
    overflow-x: auto;
    padding-bottom: 4px;
  }
}
</style>
