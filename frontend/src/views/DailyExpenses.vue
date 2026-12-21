<template>
  <div class="daily-expenses-page">
    <PageHeader>
      <template #actions>
        <el-button type="primary" class="action-btn" @click="openDialog()">
          <el-icon><Plus /></el-icon> {{ t('viewsCore.dailyExpensesPage.addRecord') }}
        </el-button>
        <el-button class="action-btn" @click="receiptScanVisible = true">
          <el-icon><Camera /></el-icon> {{ t('viewsCore.dailyExpensesPage.scanReceipt') }}
        </el-button>
        <el-button class="action-btn" @click="exportCsv">
          <el-icon><Download /></el-icon> {{ t('transactions.exportCsv') }}
        </el-button>
        <el-button class="action-btn" @click="importDialogVisible = true">
          <el-icon><Upload /></el-icon> {{ t('viewsCore.dailyExpensesPage.importBill') }}
        </el-button>
      </template>
    </PageHeader>

    <el-row :gutter="16" class="daily-content-row">
      <!-- 左侧：记账列表 -->
      <el-col :xs="24" :lg="16" class="daily-main-col">
        <div class="main-panel">
          <div class="filter-panel">
            <el-form :inline="true" class="premium-filters">
              <el-form-item :label="t('viewsCore.dailyExpensesPage.typeLabel')">
                <el-select
                  v-model="filters.type"
                  :placeholder="t('viewsCore.commonAll')"
                  clearable
                  class="filter-select"
                >
                  <el-option :label="t('dailyExpenses.income')" value="income" />
                  <el-option :label="t('dailyExpenses.expense')" value="expense" />
                </el-select>
              </el-form-item>
              <el-form-item :label="t('common.month')">
                <el-date-picker
                  v-model="filters.month"
                  type="month"
                  :placeholder="t('viewsCore.dailyExpensesPage.selectMonth')"
                  value-format="YYYY-MM"
                  class="filter-date"
                />
              </el-form-item>
              <el-form-item class="filter-actions">
                <el-button type="primary" class="search-btn" @click="handleSearch">{{
                  t('viewsCore.commonQuery')
                }}</el-button>
                <el-button
                  plain
                  @click="copilotStore.askWithContext(t('viewsCore.dailyExpensesPage.aiPrompt'))"
                >
                  <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" />
                  {{ t('viewsCore.dailyExpensesPage.aiAnalyze') }}
                </el-button>
              </el-form-item>
            </el-form>
          </div>

          <!-- 月度汇总 -->
          <el-row :gutter="16" class="monthly-summary">
            <el-col :xs="24" :sm="8">
              <SummaryCard
                :label="t('viewsCore.dailyExpensesPage.monthIncome')"
                :value="formatCurrency(monthSummary?.total_income ?? 0)"
                :type="(monthSummary?.total_income ?? 0) > 0 ? 'income' : 'neutral'"
                :loading="loading && !monthSummary"
              />
            </el-col>
            <el-col :xs="24" :sm="8">
              <SummaryCard
                :label="t('viewsCore.dailyExpensesPage.monthExpense')"
                :value="formatCurrency(monthSummary?.total_expense ?? 0)"
                :type="(monthSummary?.total_expense ?? 0) > 0 ? 'expense' : 'neutral'"
                :loading="loading && !monthSummary"
              />
            </el-col>
            <el-col :xs="24" :sm="8">
              <SummaryCard
                :label="t('viewsCore.dailyExpensesPage.monthBalance')"
                :value="formatCurrency(monthSummary?.balance ?? 0)"
                :type="
                  (monthSummary?.balance ?? 0) > 0
                    ? 'income'
                    : (monthSummary?.balance ?? 0) < 0
                      ? 'expense'
                      : 'neutral'
                "
                :loading="loading && !monthSummary"
              />
            </el-col>
          </el-row>

          <div class="table-container">
            <div class="table-scroll-x">
              <el-table
                ref="tableRef"
                v-loading="loading && expenses.length > 0"
                :data="expenses"
                class="premium-table stream-table"
                row-class-name="premium-row"
                header-cell-class-name="premium-header"
                @selection-change="handleSelectionChange"
              >
                <el-table-column type="selection" width="42" align="center" />
                <el-table-column prop="expense_date" :label="t('common.date')" width="160" />
                <el-table-column
                  v-if="!isNarrowTable"
                  prop="asset_name"
                  :label="t('viewsCore.dailyExpensesPage.linkedAsset')"
                  min-width="104"
                  show-overflow-tooltip
                />
                <el-table-column
                  prop="category_name"
                  :label="t('viewsCore.commonCategory')"
                  min-width="112"
                  show-overflow-tooltip
                >
                  <template #default="{ row }">
                    <div class="category-cell-stack">
                      <span class="category-main-name">{{ row.category_name }}</span>
                      <span
                        v-if="isCompactTable && (row.note || (isNarrowTable && row.asset_name))"
                        class="category-sub-hint"
                      >
                        {{
                          [isNarrowTable ? row.asset_name : '', row.note]
                            .filter(Boolean)
                            .join(' · ')
                        }}
                      </span>
                    </div>
                  </template>
                </el-table-column>
                <el-table-column
                  prop="expense_type"
                  :label="t('viewsCore.dailyExpensesPage.typeLabel')"
                  width="84"
                >
                  <template #default="{ row }">
                    <el-tag
                      :type="row.expense_type === 'income' ? 'success' : 'danger'"
                      effect="light"
                      class="type-badge"
                      round
                    >
                      {{
                        row.expense_type === 'income'
                          ? t('dailyExpenses.income')
                          : t('dailyExpenses.expense')
                      }}
                    </el-tag>
                  </template>
                </el-table-column>
                <el-table-column
                  prop="amount"
                  :label="t('common.amount')"
                  min-width="112"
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
                      }}{{ formatCurrency(row.amount) }}
                    </span>
                  </template>
                </el-table-column>
                <el-table-column
                  v-if="!isCompactTable"
                  prop="note"
                  :label="t('common.note')"
                  min-width="110"
                  show-overflow-tooltip
                />
                <el-table-column
                  v-if="!isCompactTable"
                  :label="t('dailyExpenses.tags')"
                  min-width="96"
                >
                  <template #default="{ row }">
                    <div class="tag-list">
                      <el-tag
                        v-for="tag in normalizeTags(row.tags)"
                        :key="tag.id || tag.name"
                        :color="tag.color"
                        size="small"
                        effect="dark"
                        class="custom-tag"
                      >
                        {{ tag.name }}
                      </el-tag>
                    </div>
                  </template>
                </el-table-column>
                <el-table-column
                  :label="t('common.action')"
                  width="104"
                  align="center"
                  fixed="right"
                >
                  <template #default="{ row }">
                    <div class="action-buttons">
                      <el-button link type="primary" @click="openDialog(asExpense(row))">{{
                        t('common.edit')
                      }}</el-button>
                      <el-button link type="danger" @click="handleDelete(asExpense(row))">{{
                        t('common.delete')
                      }}</el-button>
                    </div>
                  </template>
                </el-table-column>
                <template #empty>
                  <TableSkeleton v-if="loading" :columns="5" />
                  <EmptyState
                    v-else
                    icon="ph:receipt-duotone"
                    :title="t('viewsCore.dailyExpensesPage.emptyTitle')"
                    :description="t('viewsCore.dailyExpensesPage.emptyDesc')"
                  >
                    <el-button type="primary" :icon="Plus" @click="openDialog()">{{
                      t('viewsCore.dashboardRecordOne')
                    }}</el-button>
                  </EmptyState>
                </template>
              </el-table>
            </div>
            <div v-if="total > 0" class="pagination-bar">
              <el-pagination
                v-model:current-page="page"
                v-model:page-size="pageSize"
                :total="total"
                :page-sizes="[10, 20, 50, 100]"
                layout="total, sizes, prev, pager, next, jumper"
                background
                @current-change="loadData"
                @size-change="handleSizeChange"
              />
            </div>
          </div>
        </div>
      </el-col>

      <!-- 右侧：月度图表 -->
      <el-col :xs="24" :lg="8" class="daily-charts-col">
        <div class="chart-panel">
          <h3 class="panel-title">{{ t('viewsCore.dailyExpensesPage.trendTitle') }}</h3>
          <MonthlyChart :data="monthSummary" />
        </div>
        <div class="chart-panel">
          <h3 class="panel-title">{{ t('reports.categoryBreakdown') }}</h3>
          <ExpenseCategoryPie :data="monthSummary?.by_category ?? []" />
        </div>
      </el-col>
    </el-row>

    <!-- 批量操作悬浮条 -->
    <transition name="slide-up">
      <div v-if="selectedExpenses.length > 0" class="floating-batch-bar">
        <div class="batch-bar-left">
          <span class="selected-badge">{{ selectedExpenses.length }}</span>
          <span>{{ t('viewsCore.commonSelectedCount') }}</span>
        </div>
        <div class="batch-bar-actions">
          <el-button
            size="small"
            type="danger"
            :loading="isBatchDeleting"
            @click="handleBatchDelete"
          >
            <el-icon><Delete /></el-icon> {{ t('viewsCore.commonBatchDelete') }}
          </el-button>
          <el-button size="small" @click="handleBatchExport">
            <el-icon><Download /></el-icon> {{ t('viewsCore.commonExportSelected') }}
          </el-button>
          <el-button size="small" link @click="clearSelection">{{
            t('viewsCore.commonCancelSelection')
          }}</el-button>
        </div>
      </div>
    </transition>

    <!-- 新增/编辑对话框 -->
    <DailyExpenseFormDialog
      v-model:visible="dialogVisible"
      :editing-id="editingId"
      :saving="saving"
      :form="form"
      :rules="rules"
      :category-tree="categoryTree"
      :all-assets="allAssets"
      @update-field="updateFormField"
      @cat-change="onCatChange"
      @submit="submitExpenseForm"
    />

    <DailyExpenseImportDialog v-model:visible="importDialogVisible" @imported="loadData" />

    <!-- AI 票据拍照识别记账对话框 -->
    <ReceiptScannerModal v-model="receiptScanVisible" @created="loadData" />
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { Icon } from '@iconify/vue'
import { Camera, Delete, Download, Plus, Upload } from '@element-plus/icons-vue'
import PageHeader from '@/components/PageHeader.vue'
import MonthlyChart from '@/components/MonthlyChart.vue'
import ExpenseCategoryPie from '@/components/ExpenseCategoryPie.vue'
import ReceiptScannerModal from '@/components/ReceiptScannerModal.vue'
import SummaryCard from '@/components/SummaryCard.vue'
import EmptyState from '@/components/EmptyState.vue'
import TableSkeleton from '@/components/TableSkeleton.vue'
import DailyExpenseFormDialog from '@/components/expenses/DailyExpenseFormDialog.vue'
import DailyExpenseImportDialog from '@/components/expenses/DailyExpenseImportDialog.vue'
import { formatCurrency } from '@/utils/format'
import { useDailyExpensesPage } from '@/composables/useDailyExpensesPage'
import { useI18n } from '@/composables/useI18n'
import type { DailyExpense } from '@/types'

const { t } = useI18n()
const asExpense = (row: unknown): DailyExpense => row as DailyExpense
const tableRef = ref()

const {
  copilotStore,
  expenses,
  allAssets,
  page,
  pageSize,
  total,
  receiptScanVisible,
  dialogVisible,
  importDialogVisible,
  editingId,
  loading,
  saving,
  selectedExpenses,
  isBatchDeleting,
  monthSummary,
  filters,
  isCompactTable,
  isNarrowTable,
  form,
  rules,
  categoryTree,
  normalizeTags,
  loadData,
  handleSearch,
  handleSizeChange,
  updateFormField,
  onCatChange,
  openDialog,
  submitExpenseForm,
  handleDelete,
  handleSelectionChange,
  clearSelection,
  handleBatchDelete,
  handleBatchExport,
  exportCsv,
} = useDailyExpensesPage({ tableRef })
</script>

<style scoped>
.daily-expenses-page {
  background-color: var(--mf-background);
  min-height: 100%;
  display: flex;
  flex-direction: column;
  gap: 16px;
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

.filter-panel {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 20px 24px;
  margin-bottom: 24px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
}

.premium-filters {
  display: flex;
  flex-wrap: wrap;
  gap: 16px;
}

.premium-filters :deep(.el-form-item) {
  margin-bottom: 0;
  margin-right: 0;
}

.premium-filters :deep(.el-form-item__label) {
  font-weight: 500;
  color: var(--mf-text-regular);
}

.filter-select {
  width: 170px;
}

.filter-date {
  width: 260px;
}

.filter-actions {
  margin-left: auto;
}

.search-btn {
  border-radius: var(--mf-radius-md);
}

.monthly-summary {
  margin-bottom: 24px;
  row-gap: 12px;
}

.summary-value {
  font-size: 24px;
  font-weight: 700;
  font-family: var(--mf-font-mono);
  letter-spacing: -0.5px;
}

.main-panel {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 20px 24px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
  display: flex;
  flex-direction: column;
}

.table-container {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 12px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
  overflow: visible;
  display: flex;
  flex-direction: column;
}

.table-scroll-x {
  overflow-x: auto;
  width: 100%;
}

.premium-table {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-primary-light);
}

.pagination-bar {
  position: sticky;
  bottom: 0;
  z-index: 10;
  background: var(--mf-table-sticky-bg);
  display: flex;
  justify-content: flex-end;
  padding: 12px 0;
  margin-top: 12px;
  border-top: 1px solid var(--mf-border);
  flex-shrink: 0;
}

:deep(.premium-header th) {
  background-color: var(--mf-primary-light) !important;
  color: var(--mf-text-muted) !important;
  font-weight: 600;
  text-transform: uppercase;
  font-size: 12px;
  letter-spacing: 0.5px;
  padding: 12px 0;
  border-bottom: 1px solid var(--mf-border) !important;
}

:deep(.premium-row) {
  transition: all 0.2s ease;
}

:deep(.premium-row td) {
  border-bottom: 1px solid var(--mf-border);
  padding: 16px 0;
  color: var(--mf-text-main);
}

:deep(.premium-row:hover > td) {
  background-color: var(--mf-surface-hover) !important;
}

.type-badge {
  font-weight: 600;
  padding: 4px 12px;
  border-radius: 12px;
}

.mono-amount {
  font-family: var(--mf-font-mono);
  font-weight: 600;
  font-size: 15px;
  white-space: nowrap;
  font-variant-numeric: tabular-nums;
  word-break: keep-all;
}

.table-container :deep(.el-table__fixed-right),
.table-container :deep(.el-table__fixed-right-patch) {
  background: var(--mf-surface-card) !important;
  box-shadow: -4px 0 12px rgba(0, 0, 0, 0.15);
}

.table-container :deep(.el-table__fixed-right .el-table__cell) {
  background: var(--mf-surface-card) !important;
}

.tag-list {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.custom-tag {
  border: none;
  border-radius: 6px;
  padding: 2px 8px;
  font-weight: 500;
  box-shadow: var(--mf-shadow-sm);
}

.action-buttons {
  display: flex;
  gap: 10px;
  justify-content: center;
  white-space: nowrap;
}

.category-cell-stack {
  display: flex;
  flex-direction: column;
  min-width: 0;
}

.category-main-name {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.category-sub-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.daily-charts-col {
  display: flex;
  flex-direction: column;
  gap: 20px;
}

.chart-panel {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 24px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
}

.panel-title {
  margin: 0 0 20px 0;
  font-family: var(--mf-font-serif);
  font-size: 17px;
  font-weight: 600;
  color: var(--mf-text-main);
}

:deep(.premium-dialog) {
  border-radius: var(--mf-radius-xl);
  overflow: hidden;
  box-shadow: var(--mf-shadow-lg);
}

:deep(.premium-dialog .el-dialog__header) {
  margin: 0;
  padding: 24px;
  border-bottom: 1px solid var(--mf-border);
  background: var(--mf-surface);
}

:deep(.premium-dialog .el-dialog__title) {
  font-weight: 600;
  font-size: 18px;
  color: var(--mf-text-main);
}

:deep(.premium-dialog .el-dialog__body) {
  padding: 32px 24px;
  background: var(--mf-background);
}

:deep(.premium-dialog .el-dialog__footer) {
  padding: 16px 24px;
  border-top: 1px solid var(--mf-border);
  background: var(--mf-surface);
  margin: 0;
}

/* Natural vertical page flow inside Layout .main */

.floating-batch-bar {
  position: fixed;
  bottom: 32px;
  left: calc(50% + var(--mf-sidebar-width, 0px) / 2);
  transform: translateX(-50%);
  z-index: var(--mf-z-floating, 120);
  display: flex;
  flex-wrap: wrap;
  justify-content: center;
  align-items: center;
  gap: 10px 20px;
  max-width: calc(100vw - 24px);
  box-sizing: border-box;
  padding: 10px 20px;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 40px;
  box-shadow: var(--mf-shadow-lg);
  backdrop-filter: blur(12px);
}

.batch-bar-left {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 14px;
  font-weight: 500;
  color: var(--mf-text-main);
}

.selected-badge {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 22px;
  height: 22px;
  padding: 0 6px;
  border-radius: 11px;
  background-color: var(--mf-primary);
  color: var(--mf-on-primary);
  font-size: 12px;
  font-weight: 600;
}

.batch-bar-actions {
  display: flex;
  align-items: center;
  gap: 10px;
}

.slide-up-enter-active,
.slide-up-leave-active {
  transition: all 0.3s cubic-bezier(0.16, 1, 0.3, 1);
}

.slide-up-enter-from,
.slide-up-leave-to {
  opacity: 0;
  transform: translate(-50%, 20px);
}

@media (max-width: 1320px) {
  .daily-content-row > .daily-main-col,
  .daily-content-row > .daily-charts-col {
    flex: 0 0 100%;
    max-width: 100%;
  }
  .daily-content-row > .daily-main-col {
    margin-bottom: 16px;
  }
  .daily-charts-col {
    display: grid;
    grid-template-columns: repeat(2, minmax(0, 1fr));
    gap: 16px;
  }
}

@media (max-width: 768px) {
  .daily-charts-col {
    grid-template-columns: 1fr;
  }
  .filter-panel {
    position: sticky;
    top: 0;
    z-index: var(--mf-z-header, 20);
    background: var(--mf-surface);
    backdrop-filter: blur(12px);
  }
  .table-container :deep(.el-table__body-wrapper) {
    overflow-x: auto !important;
  }
  .floating-batch-bar {
    bottom: calc(16px + env(safe-area-inset-bottom));
    padding: 10px 14px;
    border-radius: var(--mf-radius-lg);
    gap: 8px 12px;
  }
  .pagination-bar {
    position: static;
  }
}

@media (max-width: 640px) {
  .table-container :deep(.el-table__fixed-right),
  .table-container :deep(.el-table__fixed-right-patch),
  :deep(.el-table-fixed-column--right) {
    position: static !important;
  }
}
</style>
