<template>
  <div class="transactions-page">
    <PageHeader>
      <template #actions>
        <el-button type="primary" class="action-btn" @click="openDialog()">
          <el-icon><Plus /></el-icon> {{ t('transactions.addTransaction') }}
        </el-button>
        <el-tooltip :content="t('transactions.exportCsv')" placement="bottom">
          <el-button :icon="Download" circle class="action-icon-btn" @click="exportCsv" />
        </el-tooltip>
        <el-tooltip :content="t('viewsCore.transactionsPage.importBillTip')" placement="bottom">
          <el-button
            :icon="Upload"
            circle
            class="action-icon-btn"
            @click="importDialogVisible = true"
          />
        </el-tooltip>
      </template>
    </PageHeader>

    <el-row :gutter="16" class="summary-cards">
      <el-col :xs="24" :sm="12" :lg="6">
        <div
          class="summary-card-with-bar"
          :class="monthlyTotalVolume > 0 ? 'bar-cyan' : 'bar-neutral'"
        >
          <SummaryCard
            :label="t('transactions.monthlyVolume')"
            :value="formatCurrency(monthlyTotalVolume)"
            :type="monthlyTotalVolume > 0 ? 'highlight' : 'neutral'"
            extra-class="font-mono"
            :loading="loading && !hasLoaded"
          />
        </div>
      </el-col>
      <el-col :xs="24" :sm="12" :lg="6">
        <div
          class="summary-card-with-bar"
          :class="monthlyInflows > 0 ? 'bar-income' : 'bar-neutral'"
        >
          <SummaryCard
            :label="t('transactions.monthlyInflows')"
            :value="monthlyInflows > 0 ? '+' + formatCurrency(monthlyInflows) : formatCurrency(0)"
            :type="monthlyInflows > 0 ? 'income' : 'neutral'"
            extra-class="font-mono"
            :loading="loading && !hasLoaded"
          />
        </div>
      </el-col>
      <el-col :xs="24" :sm="12" :lg="6">
        <div
          class="summary-card-with-bar"
          :class="monthlyOutflows > 0 ? 'bar-expense' : 'bar-neutral'"
        >
          <SummaryCard
            :label="t('transactions.monthlyOutflows')"
            :value="monthlyOutflows > 0 ? '-' + formatCurrency(monthlyOutflows) : formatCurrency(0)"
            :type="monthlyOutflows > 0 ? 'expense' : 'neutral'"
            extra-class="font-mono"
            :loading="loading && !hasLoaded"
          />
        </div>
      </el-col>
      <el-col :xs="24" :sm="12" :lg="6">
        <div class="summary-card-with-bar" :class="monthlyCount > 0 ? 'bar-amber' : 'bar-neutral'">
          <SummaryCard
            :label="t('transactions.monthlyCount')"
            :value="`${monthlyCount}${t('viewsCore.transactionsPage.countSuffix')}`"
            :type="monthlyCount > 0 ? 'highlight' : 'neutral'"
            extra-class="font-mono"
            :maskable="false"
            :loading="loading && !hasLoaded"
          />
        </div>
      </el-col>
    </el-row>

    <div class="main-panel">
      <div class="filter-panel">
        <TransactionsFilterBar
          :filters="filters"
          :assets="assets"
          :category-tree="categoryTree"
          :transaction-types="transactionTypes"
          @update-filter="(k, v) => ((filters as Record<string, unknown>)[k] = v)"
          @search="handleSearch"
          @reset="resetFilters"
        />
      </div>

      <div class="table-container">
        <div class="table-scroll-x">
          <el-table
            ref="tableRef"
            v-loading="loading && transactions.length > 0"
            :data="transactions"
            class="premium-table stream-table"
            row-class-name="premium-row"
            header-cell-class-name="premium-header"
            @selection-change="handleSelectionChange"
          >
            <el-table-column type="selection" width="42" align="center" />
            <el-table-column prop="transaction_date" :label="t('common.date')" width="160" />
            <el-table-column
              prop="asset_name"
              :label="t('transactions.assetAccount')"
              min-width="124"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <div class="asset-cell-stack">
                  <span class="asset-main-name">{{ row.asset_name }}</span>
                  <span v-if="isCompactTable && row.linked_asset_name" class="linked-sub-hint">
                    {{
                      t('viewsCore.transactionsPage.linkedHint', { name: row.linked_asset_name })
                    }}
                  </span>
                </div>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isCompactTable"
              prop="linked_asset_name"
              :label="t('viewsCore.transactionsPage.linkedAccount')"
              min-width="116"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <el-tag
                  v-if="row.linked_asset_name"
                  size="small"
                  type="warning"
                  effect="light"
                  class="type-badge"
                  round
                >
                  {{ row.linked_asset_name }}
                </el-tag>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column prop="transaction_type" :label="t('transactions.type')" width="118">
              <template #default="{ row }">
                <div style="display: inline-flex; align-items: center; gap: 4px; flex-wrap: wrap">
                  <el-tag
                    :type="typeTag(row.transaction_type)"
                    effect="light"
                    class="type-badge"
                    round
                  >
                    {{ typeLabel(row.transaction_type) }}
                  </el-tag>
                  <el-tag v-if="row.is_opening" size="small" type="info" effect="plain" round>
                    {{ t('viewsCore.transactionsPage.openTag') }}
                  </el-tag>
                </div>
              </template>
            </el-table-column>
            <el-table-column
              prop="category_name"
              :label="t('transactions.category')"
              min-width="96"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <span v-if="row.category_name" class="category-pill">{{ row.category_name }}</span>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column
              prop="amount"
              :label="t('viewsCore.transactionsPage.txAmount')"
              width="134"
              align="right"
            >
              <template #default="{ row }">
                <div class="amount-cell-stack">
                  <span
                    :class="[
                      'mono-amount',
                      isIncomeType(row.transaction_type) ? 'income-text' : 'expense-text',
                    ]"
                  >
                    {{ isIncomeType(row.transaction_type) ? '+' : '-'
                    }}{{ formatCurrency(row.amount, row.currency) }}
                  </span>
                  <span
                    v-if="isNarrowTable && (row.quantity > 0 || row.price_per_unit > 0)"
                    class="trade-sub-hint mf-amount-mask font-mono"
                  >
                    {{ formatCurrency(row.price_per_unit || 0, row.currency) }} ×
                    {{ row.quantity || 0 }}
                  </span>
                </div>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isNarrowTable"
              :label="t('viewsCore.transactionsPage.unitPriceQty')"
              min-width="132"
              align="center"
            >
              <template #default="{ row }">
                <div
                  v-if="row.quantity > 0 || row.price_per_unit > 0"
                  class="trade-detail mf-amount-mask font-mono"
                >
                  <span class="price-tag">{{
                    formatCurrency(row.price_per_unit || 0, row.currency)
                  }}</span>
                  <span class="times">×</span>
                  <span class="qty-tag">{{ row.quantity || 0 }}</span>
                </div>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column
              v-if="showFeeCol && !isCompactTable"
              :label="t('viewsCore.transactionsPage.fee')"
              width="88"
              align="right"
            >
              <template #default="{ row }">
                <span v-if="row.fee && row.fee > 0" class="mono-amount expense-text">{{
                  formatCurrency(row.fee, row.currency)
                }}</span>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isCompactTable"
              prop="currency"
              :label="t('common.currency')"
              width="72"
              align="center"
            >
              <template #default="{ row }">
                <el-tag size="small" type="info" effect="plain">{{ row.currency || 'CNY' }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isCompactTable"
              prop="note"
              :label="t('common.note')"
              min-width="130"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <span>{{ row.note || '-' }}</span>
              </template>
            </el-table-column>
            <el-table-column :label="t('common.action')" width="88" align="center" fixed="right">
              <template #default="{ row }">
                <div class="action-buttons">
                  <el-tooltip :content="t('common.edit')" placement="top">
                    <el-button
                      link
                      type="primary"
                      size="small"
                      :icon="Edit"
                      @click="openDialog(asTxn(row))"
                    />
                  </el-tooltip>
                  <el-tooltip :content="t('common.delete')" placement="top">
                    <el-button
                      link
                      type="danger"
                      size="small"
                      :icon="Delete"
                      @click="handleDelete(asTxn(row))"
                    />
                  </el-tooltip>
                </div>
              </template>
            </el-table-column>
            <template #empty>
              <TableSkeleton v-if="loading" :columns="6" />
              <EmptyState
                v-else
                icon="ph:arrows-left-right-duotone"
                :title="t('viewsCore.transactionsPage.emptyTitle')"
                :description="t('viewsCore.transactionsPage.emptyDesc')"
              >
                <el-button type="primary" :icon="Plus" @click="openDialog()">{{
                  t('viewsCore.transactionsPage.emptyCta')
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

    <transition name="slide-up">
      <div v-if="selectedTransactions.length > 0" class="floating-batch-bar">
        <div class="batch-bar-left">
          <span class="selected-badge">{{ selectedTransactions.length }}</span>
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

    <TransactionFormDialog
      v-model:visible="dialogVisible"
      v-model:step="step"
      :editing-id="editingId"
      :editing-transaction="editingTransaction"
      :saving="saving"
      :form="form"
      :rules="rules"
      :transaction-types="transactionTypes"
      :currency-options="currencyOptions"
      :category-tree="categoryTree"
      :asset-categories="assetCategories"
      :quantity-unit="quantityUnit"
      :selectable-target-assets="selectableTargetAssets"
      :selectable-linked-assets="selectableLinkedAssets"
      :linked-account-label="linkedAccountLabel"
      :is-trading-type="isTradingType"
      :target-asset-option-label="targetAssetOptionLabel"
      @update-field="updateFormField"
      @type-change="onTransactionTypeChange"
      @asset-change="onAssetChange"
      @cat-change="onCatChange"
      @calculate-amount="calculateAmount"
      @next-step="nextStep"
      @submit="submitTransactionForm"
    />

    <TransactionImportDialog
      v-model:visible="importDialogVisible"
      @imported="
        () => {
          loadData()
          loadAssets()
        }
      "
    />
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()
import { Delete, Download, Edit, Plus, Upload } from '@element-plus/icons-vue'
import { formatCurrency } from '@/utils/format'
import PageHeader from '@/components/PageHeader.vue'
import SummaryCard from '@/components/SummaryCard.vue'
import EmptyState from '@/components/EmptyState.vue'
import TableSkeleton from '@/components/TableSkeleton.vue'
import TransactionsFilterBar from '@/components/transactions/TransactionsFilterBar.vue'
import TransactionFormDialog from '@/components/transactions/TransactionFormDialog.vue'
import TransactionImportDialog from '@/components/transactions/TransactionImportDialog.vue'
import { useTransactionsPage } from '@/composables/useTransactionsPage'
import type { Transaction } from '@/types'

const asTxn = (row: unknown): Transaction => row as Transaction

const tableRef = ref()

const {
  loading,
  hasLoaded,
  saving,
  dialogVisible,
  importDialogVisible,
  editingId,
  editingTransaction,
  step,
  selectedTransactions,
  isBatchDeleting,
  transactions,
  assets,
  page,
  pageSize,
  total,
  filters,
  form,
  rules,
  categoryTree,
  assetCategories,
  monthlyTotalVolume,
  monthlyInflows,
  monthlyOutflows,
  monthlyCount,
  transactionTypes,
  currencyOptions,
  quantityUnit,
  showFeeCol,
  isCompactTable,
  isNarrowTable,
  selectableTargetAssets,
  selectableLinkedAssets,
  linkedAccountLabel,
  isIncomeType,
  isTradingType,
  typeLabel,
  typeTag,
  calculateAmount,
  targetAssetOptionLabel,
  updateFormField,
  onAssetChange,
  onTransactionTypeChange,
  onCatChange,
  nextStep,
  resetFilters,
  handleSearch,
  handleSizeChange,
  loadAssets,
  loadData,
  openDialog,
  submitTransactionForm,
  handleDelete,
  handleSelectionChange,
  clearSelection,
  handleBatchDelete,
  handleBatchExport,
  exportCsv,
} = useTransactionsPage({ tableRef })
</script>

<style scoped>
.transactions-page {
  background-color: var(--mf-background);
  min-height: 100%;
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.action-btn {
  border-radius: var(--mf-radius-md);
  padding: 8px 16px;
  font-weight: 500;
}

.summary-cards {
  flex-shrink: 0;
  row-gap: 12px;
}

.summary-card-with-bar {
  position: relative;
  padding-left: 3px;
}
.summary-card-with-bar::before {
  content: '';
  position: absolute;
  left: 0;
  top: 0;
  bottom: 0;
  width: 3px;
  border-radius: 2px 0 0 2px;
}
.bar-cyan::before {
  background: var(--mf-primary);
}
.bar-income::before {
  background: var(--mf-income);
}
.bar-expense::before {
  background: var(--mf-expense);
}
.bar-amber::before {
  background: var(--mf-warning);
}
.bar-neutral::before {
  background: var(--mf-border);
}

.action-icon-btn {
  background: var(--mf-surface) !important;
  border-color: var(--mf-border) !important;
  color: var(--mf-text-muted) !important;
}
.action-icon-btn:hover {
  border-color: var(--mf-border-hover) !important;
  color: var(--mf-primary) !important;
}

.font-mono {
  font-family: var(--mf-font-mono);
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

.filter-panel {
  margin-bottom: 16px;
  flex-shrink: 0;
}

.filter-panel :deep(.el-form-item) {
  margin-bottom: 8px;
  margin-right: 16px;
}

.filter-panel :deep(.filter-select) {
  width: 170px;
}

.filter-panel :deep(.filter-date) {
  width: 260px;
}

.table-container {
  overflow: visible;
  display: flex;
  flex-direction: column;
}

.table-scroll-x {
  overflow-x: auto;
  width: 100%;
}

.asset-cell-stack,
.amount-cell-stack {
  display: flex;
  flex-direction: column;
  min-width: 0;
}
.amount-cell-stack {
  align-items: flex-end;
}

.asset-main-name,
.linked-sub-hint {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.linked-sub-hint,
.trade-sub-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
}
.trade-sub-hint {
  white-space: nowrap;
}

.premium-table {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-primary-light);
}
.premium-table .el-table__row {
  position: relative;
  transition: background 0.2s ease;
}
.premium-table .el-table__row:hover td:first-child::before {
  content: '';
  position: absolute;
  left: 0;
  top: 0;
  bottom: 0;
  width: 2px;
  background: var(--mf-primary);
  border-radius: 0 2px 2px 0;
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

.category-pill {
  background: var(--mf-primary-light);
  color: var(--mf-text-regular);
  padding: 3px 10px;
  border-radius: var(--mf-radius-pill);
  font-size: 12px;
  border: 1px solid var(--mf-primary-border);
  display: inline-flex;
  align-items: center;
}

.mono-amount {
  font-family: var(--mf-font-mono);
  font-weight: 600;
  font-size: 14px;
  color: var(--mf-text-main);
  white-space: nowrap;
  word-break: keep-all;
  font-variant-numeric: tabular-nums;
}

.trade-detail {
  font-size: 13px;
  color: var(--mf-text-muted);
  white-space: nowrap;
  word-break: keep-all;
  font-variant-numeric: tabular-nums;
}

.stream-table :deep(th.el-table-fixed-column--right) {
  background-color: var(--mf-table-sticky-header-bg) !important;
  z-index: 3 !important;
}

.stream-table :deep(td.el-table-fixed-column--right) {
  background-color: var(--mf-table-sticky-bg) !important;
  z-index: 2 !important;
}

.stream-table :deep(.el-table__row:hover > td.el-table-fixed-column--right) {
  background-color: var(--mf-table-sticky-hover-bg) !important;
}

.stream-table.is-scrolling-left :deep(.el-table-fixed-column--right.is-first-column),
.stream-table.is-scrolling-middle :deep(.el-table-fixed-column--right.is-first-column) {
  box-shadow: -8px 0 16px -6px rgba(0, 0, 0, 0.35);
  border-left: 1px solid var(--mf-border-subtle);
}

.price-tag {
  color: var(--mf-primary);
}
.times {
  margin: 0 4px;
  color: var(--mf-text-placeholder);
}
.qty-tag {
  color: var(--mf-success);
}
.muted-text {
  color: var(--mf-text-muted);
}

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

@media (max-width: 768px) {
  .filter-panel {
    position: sticky;
    top: 0;
    z-index: var(--mf-z-header, 20);
    background: var(--mf-surface);
    backdrop-filter: blur(12px);
  }
  .floating-batch-bar {
    bottom: calc(16px + env(safe-area-inset-bottom));
    padding: 10px 14px;
    border-radius: var(--mf-radius-lg);
    gap: 8px 12px;
  }
  .transactions-page {
    height: auto;
    overflow: visible;
  }
  .main-panel {
    overflow: visible;
  }
  .filter-panel :deep(.el-form-item) {
    width: 100%;
    margin-right: 0;
    margin-bottom: 12px;
  }
  .filter-panel :deep(.filter-select),
  .filter-panel :deep(.el-cascader),
  .filter-panel :deep(.el-select),
  .filter-panel :deep(.el-date-editor),
  .filter-panel :deep(.filter-date.el-date-editor--daterange) {
    width: 100% !important;
    max-width: 100%;
  }
  .stream-table :deep(.el-table__body-wrapper) {
    overflow-x: auto !important;
  }
  .pagination-bar {
    position: static;
  }
}

@media (max-width: 640px) {
  .stream-table :deep(.el-table__fixed-right),
  .stream-table :deep(.el-table__fixed-right-patch),
  :deep(.el-table-fixed-column--right) {
    position: static !important;
  }
}
</style>
