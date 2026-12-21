<template>
  <div class="assets-page">
    <PageHeader>
      <template #actions>
        <el-button plain class="action-btn" @click="openAccountDialog()">
          <el-icon><Wallet /></el-icon> {{ t('viewsCore.assetsPage.accountsBtn') }}
        </el-button>
        <el-button
          v-if="allActiveAccounts.length > 0"
          plain
          class="action-btn"
          @click="openReconcileDialog()"
        >
          <el-icon><Finished /></el-icon> {{ t('viewsCore.assetsPage.reconcileBtn') }}
        </el-button>
        <el-button
          type="success"
          plain
          class="action-btn"
          :loading="syncingAll"
          @click="handleSyncAll"
        >
          <el-icon><Refresh /></el-icon>
          {{
            syncAllTask.running.value
              ? t('viewsCore.assetsPage.syncingPct', { progress: syncAllTask.progress.value })
              : t('viewsCore.assetsPage.syncBtn')
          }}
        </el-button>
        <el-button type="primary" class="action-btn" @click="openDialog()">
          <el-icon><Plus /></el-icon> {{ t('assets.addAsset') }}
        </el-button>
      </template>
    </PageHeader>

    <!-- 总资产概览 -->
    <div class="summary-grid-3 asset-summary">
      <SummaryCard
        :label="t('dashboard.totalAssets')"
        :value="formatCurrency(totalAssets)"
        :type="totalAssets > 0 ? 'asset' : 'neutral'"
        :loading="loading && !hasLoaded"
      />
      <SummaryCard
        :label="t('dashboard.totalLiabilities')"
        :value="formatCurrency(totalLiabilities)"
        :type="Math.abs(totalLiabilities) > 0 ? 'liability' : 'neutral'"
        :loading="loading && !hasLoaded"
      />
      <SummaryCard
        :label="t('dashboard.netWorth')"
        :value="formatCurrency(netWorth)"
        :type="netWorth > 0 ? 'asset' : netWorth < 0 ? 'expense' : 'neutral'"
        :loading="loading && !hasLoaded"
      />
    </div>

    <!-- 资产列表（按账户分组） -->
    <div class="table-container">
      <div class="account-list-scroll">
        <TableSkeleton v-if="loading && groupedAccounts.length === 0" :rows="5" :columns="4" />
        <div v-else-if="groupedAccounts.length === 0" class="empty-state">
          <EmptyState
            icon="ph:wallet-duotone"
            :title="t('viewsCore.assetsPage.emptyTitle')"
            :description="t('viewsCore.assetsPage.emptyDesc')"
          >
            <el-button type="primary" :icon="Plus" @click="openDialog()">{{
              t('assets.addAsset')
            }}</el-button>
          </EmptyState>
        </div>
        <div
          v-for="group in groupedAccounts"
          :id="'account-group-' + group.key"
          :key="group.key"
          class="account-group"
          :class="{ 'highlight-pulse': highlightedTarget === group.key }"
        >
          <div class="account-group-header" @click="toggleGroup(group.key)">
            <div class="group-title">
              <span class="account-avatar"><Icon :icon="group.icon || 'ph:wallet'" /></span>
              <div class="group-name-wrap">
                <span class="group-name">{{ group.label }}</span>
                <span v-if="group.institution" class="institution-tag">{{
                  group.institution
                }}</span>
                <el-tag v-if="group.archived" size="small" type="info">{{
                  t('viewsCore.assetsPage.archivedTag')
                }}</el-tag>
              </div>
            </div>
            <div class="group-meta">
              <span class="group-count">{{
                t('viewsCore.assetsPage.assetCount', { count: group.assets.length })
              }}</span>
              <span v-if="group.subtotalCny !== 0" class="group-subtotal mono-amount"
                >≈ ¥{{
                  group.subtotalCny.toLocaleString('zh-CN', {
                    minimumFractionDigits: 2,
                    maximumFractionDigits: 2,
                  })
                }}</span
              >
              <el-tooltip
                v-if="group.editable && group.account"
                :content="t('viewsCore.assetsPage.reconcileBtn')"
                placement="top"
              >
                <el-button
                  class="group-edit"
                  type="success"
                  link
                  :icon="Finished"
                  @click.stop="openReconcileDialog(group.account)"
                />
              </el-tooltip>
              <el-tooltip
                v-if="group.editable"
                :content="t('viewsCore.assetsPage.editAccountTip')"
                placement="top"
              >
                <el-button
                  class="group-edit"
                  type="primary"
                  link
                  :icon="Edit"
                  @click.stop="openAccountDialog(group.account)"
                />
              </el-tooltip>
              <el-icon class="group-chevron">
                <ArrowDown v-if="!expandedGroups.has(group.key)" />
                <ArrowUp v-else />
              </el-icon>
            </div>
          </div>
          <div v-if="expandedGroups.has(group.key)" class="account-group-body">
            <div
              v-for="a in group.assets"
              :id="'asset-row-' + a.id"
              :key="a.id"
              class="asset-row"
              :class="{ 'highlight-pulse': highlightedTarget === 'asset-' + a.id }"
            >
              <div class="asset-name-cell">
                <span class="asset-icon"
                  ><Icon :icon="ASSET_TYPE_ICONS[a.asset_type ?? ''] ?? 'ph:briefcase'"
                /></span>
                <div class="asset-name-group">
                  <span class="asset-name">{{ a.name }}</span>
                  <span v-if="a.symbol" class="asset-symbol-sub">
                    <el-tag size="small" effect="plain" class="symbol-tag">{{ a.symbol }}</el-tag>
                    <span v-if="a.last_sync_at" class="last-sync-time">{{
                      t('viewsCore.assetsPage.syncedAt', { time: a.last_sync_at.slice(5, 16) })
                    }}</span>
                  </span>
                  <span
                    v-if="hasInvestmentAssets && isInvestmentType(a.asset_type)"
                    class="asset-sub-meta mf-amount-mask"
                  >
                    {{
                      t('viewsCore.assetsPage.sharesTotalCost', {
                        qty: Number(a.quantity ?? 0).toFixed(2),
                      })
                    }}
                    {{ formatCurrency(Number(a.cost_basis ?? 0), a.currency)
                    }}<template v-if="Number(a.quantity ?? 0) > 0">{{
                      t('viewsCore.assetsPage.unitCostWrap', {
                        unitCost: (Number(a.cost_basis ?? 0) / Number(a.quantity)).toFixed(4),
                      })
                    }}</template>
                    {{
                      t('viewsCore.assetsPage.netValueInline', {
                        nav: Number(a.net_value ?? 0).toFixed(4),
                      })
                    }}
                  </span>
                </div>
              </div>
              <span class="asset-cat">{{ a.category_name }}</span>
              <div class="value-col">
                <span class="mono-amount">{{ formatCurrency(a.current_value, a.currency) }}</span>
                <span
                  v-if="a.currency && a.currency !== 'CNY' && exchangeRates[a.currency]"
                  class="cny-converted-hint mf-amount-mask"
                >
                  ≈ ¥{{
                    (Number(a.current_value) * (exchangeRates[a.currency] || 1)).toLocaleString(
                      'zh-CN',
                      { minimumFractionDigits: 2, maximumFractionDigits: 2 },
                    )
                  }}
                </span>
              </div>
              <div class="row-actions">
                <el-tooltip
                  v-if="a.symbol"
                  :content="t('viewsCore.assetsPage.syncLatestTip')"
                  placement="top"
                >
                  <el-button
                    link
                    type="success"
                    size="small"
                    :loading="syncingId === a.id"
                    :icon="Refresh"
                    @click="handleSyncSingle(a)"
                  />
                </el-tooltip>
                <el-tooltip
                  v-if="a.symbol || isInvestmentType(a.asset_type)"
                  :content="t('viewsCore.assetsPage.historyChartTip')"
                  placement="top"
                >
                  <el-button
                    link
                    type="warning"
                    size="small"
                    :icon="TrendCharts"
                    @click="openHistoryChart(a)"
                  />
                </el-tooltip>
                <el-tooltip :content="t('common.edit')" placement="top">
                  <el-button link type="primary" size="small" :icon="Edit" @click="openDialog(a)" />
                </el-tooltip>
                <el-tooltip :content="t('common.delete')" placement="top">
                  <el-button
                    link
                    type="danger"
                    size="small"
                    :icon="Delete"
                    @click="handleDelete(a)"
                  />
                </el-tooltip>
              </div>
            </div>
            <div v-if="group.assets.length === 0" class="group-empty">
              {{ t('viewsCore.assetsPage.noAssetsInGroup') }}
            </div>
          </div>
        </div>
        <el-button
          v-if="groupedAccounts.length > 0"
          class="add-account-cta"
          plain
          @click="openAccountDialog()"
        >
          <el-icon><Wallet /></el-icon> {{ t('viewsCore.assetsPage.newAccountBtn') }}
        </el-button>
      </div>
      <div v-if="accountTotal > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="accountPage"
          v-model:page-size="accountPageSize"
          :total="accountTotal"
          :page-sizes="[10, 20, 50]"
          layout="total, sizes, prev, pager, next"
          background
          size="small"
          @current-change="loadAccounts"
          @size-change="handleAccountSizeChange"
        />
      </div>
    </div>

    <AssetFormDialog
      v-model:visible="dialogVisible"
      :editing-id="editingId"
      :saving="saving"
      :form="form"
      :rules="rules"
      :asset-category-options="assetCategoryOptions"
      :account-options="allActiveAccounts.length ? allActiveAccounts : accounts"
      @update-field="updateFormField"
      @cat-change="onCatChange"
      @select-symbol="handleSymbolSelect"
      @submit="submitAssetForm"
    />

    <!-- 净值走势图对话框 -->
    <el-dialog
      v-model="historyDialogVisible"
      :title="t('viewsCore.assetsPage.historyDialogTitle')"
      width="680px"
      class="premium-dialog"
      destroy-on-close
    >
      <PriceHistoryChart
        v-if="selectedHistoryAsset"
        :asset-id="selectedHistoryAsset.id"
        :asset-name="selectedHistoryAsset.name"
        :currency="selectedHistoryAsset.currency"
      />
    </el-dialog>

    <!-- 账户管理对话框 -->
    <AccountDialog
      v-model:visible="accountDialogVisible"
      :account="editingAccount"
      @saved="handleAccountSaved"
    />

    <!-- 账户余额对账对话框 -->
    <AccountReconcileDialog
      v-model:visible="reconcileDialogVisible"
      :account="reconcilingAccount"
      :accounts="allActiveAccounts"
      @reconciled="handleAccountSaved"
    />
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()
import {
  ArrowDown,
  ArrowUp,
  Delete,
  Edit,
  Finished,
  Plus,
  Refresh,
  TrendCharts,
  Wallet,
} from '@element-plus/icons-vue'
import { Icon } from '@iconify/vue'
import PageHeader from '@/components/PageHeader.vue'
import SummaryCard from '@/components/SummaryCard.vue'
import EmptyState from '@/components/EmptyState.vue'
import TableSkeleton from '@/components/TableSkeleton.vue'
import PriceHistoryChart from '@/components/PriceHistoryChart.vue'
import AccountDialog from '@/components/AccountDialog.vue'
import AccountReconcileDialog from '@/components/assets/AccountReconcileDialog.vue'
import AssetFormDialog from '@/components/assets/AssetFormDialog.vue'
import type { Account } from '@/types'
import { formatCurrency } from '@/utils/format'
import { ASSET_TYPE_ICONS, useAssetsPage } from '@/composables/useAssetsPage'

const {
  syncAllTask,
  assetCategoryOptions,
  dialogVisible,
  historyDialogVisible,
  selectedHistoryAsset,
  editingId,
  loading,
  hasLoaded,
  saving,
  syncingAll,
  syncingId,
  accounts,
  allActiveAccounts,
  accountPage,
  accountPageSize,
  accountTotal,
  accountDialogVisible,
  editingAccount,
  expandedGroups,
  exchangeRates,
  highlightedTarget,
  form,
  rules,
  totalAssets,
  totalLiabilities,
  netWorth,
  hasInvestmentAssets,
  groupedAccounts,
  isInvestmentType,
  loadAccounts,
  handleAccountSizeChange,
  toggleGroup,
  openAccountDialog,
  handleAccountSaved,
  openHistoryChart,
  handleSyncAll,
  handleSyncSingle,
  handleSymbolSelect,
  openDialog,
  updateFormField,
  onCatChange,
  submitAssetForm,
  handleDelete,
} = useAssetsPage()

const reconcileDialogVisible = ref(false)
const reconcilingAccount = ref<Account | null>(null)

function openReconcileDialog(acc?: Account | null) {
  reconcilingAccount.value = acc ?? null
  reconcileDialogVisible.value = true
}
</script>

<style scoped>
.assets-page {
  background-color: var(--mf-background);
  flex: 1;
  height: 100%;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.summary-grid-3 {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 16px;
  flex-shrink: 0;
}

@media (max-width: 640px) {
  .summary-grid-3 {
    grid-template-columns: 1fr;
    gap: 10px;
  }
}

.action-btn {
  border-radius: var(--mf-radius-md);
  font-weight: 500;
  padding: 10px 16px;
  transition: all 0.2s ease;
}

.asset-name-cell {
  display: flex;
  align-items: center;
  gap: 10px;
  min-width: 0;
}

.asset-icon {
  font-size: 20px;
  color: var(--el-color-primary);
  display: flex;
  align-items: center;
  flex-shrink: 0;
}

.asset-name-group {
  display: flex;
  flex-direction: column;
  gap: 2px;
  min-width: 0;
}

.asset-name {
  font-weight: 500;
  color: var(--el-text-color-primary);
}

.asset-symbol-sub {
  display: flex;
  align-items: center;
  gap: 6px;
}

.symbol-tag {
  font-family: var(--mf-font-mono);
  font-size: 11px;
}

.last-sync-time {
  font-size: 11px;
  color: var(--el-text-color-secondary);
}

.mono-amount {
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
  font-weight: 500;
}

.cny-converted-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-variant-numeric: tabular-nums;
  margin-top: 2px;
}

.action-buttons {
  display: flex;
  justify-content: center;
  gap: 4px;
}

.investment-hint {
  font-size: 12px;
  color: var(--el-text-color-secondary);
  margin-top: -8px;
  margin-bottom: 14px;
  margin-left: 95px;
}

.cost-warning-alert {
  margin-bottom: 14px;
  margin-left: 95px;
  width: calc(100% - 95px);
}

.asset-summary {
  flex-shrink: 0;
}

.table-container {
  overflow: hidden;
  display: flex;
  flex-direction: column;
  flex: 1;
  min-height: 0;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
  border-radius: var(--mf-radius-lg);
  padding: 16px;
}

.account-list-scroll {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  scrollbar-gutter: stable;
  display: flex;
  flex-direction: column;
}

.pagination-bar {
  display: flex;
  justify-content: flex-end;
  padding-top: 12px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
  flex-shrink: 0;
}
.account-group {
  flex-shrink: 0;
  background: var(--el-bg-color);
  border: 1px solid var(--el-border-color-lighter);
  border-radius: var(--mf-radius-md, 8px);
  overflow: hidden;
  margin-bottom: 12px;
}

.account-group-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 12px 16px;
  cursor: pointer;
  user-select: none;
  background: var(--el-fill-color-lighter);
}

.group-title {
  display: flex;
  align-items: center;
  gap: 10px;
}

.account-avatar {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 36px;
  height: 36px;
  border-radius: 8px;
  background: var(--el-color-primary-light-8);
  color: var(--el-color-primary);
  font-size: 18px;
}

.group-name-wrap {
  display: flex;
  align-items: center;
  gap: 8px;
}

.group-name {
  font-weight: 600;
  font-size: 14px;
  color: var(--el-text-color-primary);
  white-space: nowrap;
  word-break: keep-all;
}

.institution-tag {
  font-size: 11px;
  padding: 1px 8px;
  border-radius: 999px;
  background: var(--mf-primary-light);
  color: var(--el-text-color-secondary);
  border: 1px solid var(--mf-primary-border);
}

.group-meta {
  display: flex;
  align-items: center;
  gap: 14px;
}

.group-count {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}

.group-subtotal {
  font-size: 14px;
  color: var(--el-color-primary);
}

.group-chevron {
  color: var(--el-text-color-secondary);
}

.account-group-body {
  padding: 8px 12px;
  max-height: 420px;
  overflow-y: auto;
  scrollbar-gutter: stable;
}

.asset-row {
  display: grid;
  grid-template-columns: minmax(220px, 1.4fr) 100px minmax(160px, 1fr) 150px;
  align-items: center;
  gap: 12px;
  padding: 10px 8px;
  border-bottom: 1px solid var(--el-border-color-lighter);
}

.asset-row:last-child {
  border-bottom: none;
}

.asset-cat {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}

.asset-sub-meta {
  font-size: 11px;
  color: var(--el-text-color-secondary);
}

.row-actions {
  display: flex;
  gap: 4px;
  justify-content: flex-end;
}

.value-col {
  display: flex;
  flex-direction: column;
  align-items: flex-end;
}

.group-empty {
  padding: 20px;
  text-align: center;
  color: var(--el-text-color-secondary);
  font-size: 13px;
}

.add-account-cta {
  flex-shrink: 0;
  width: 100%;
  margin-top: 4px;
  border-style: dashed;
}

.empty-state {
  flex-shrink: 0;
  text-align: center;
  color: var(--el-text-color-secondary);
  padding: 48px 0;
}

@keyframes entityPulse {
  0% {
    box-shadow: 0 0 0 0 rgba(var(--mf-primary-rgb), 0.6);
  }
  50% {
    box-shadow: 0 0 0 8px rgba(var(--mf-primary-rgb), 0.25);
  }
  100% {
    box-shadow: 0 0 0 0 transparent;
  }
}

.highlight-pulse {
  animation: entityPulse 2s ease-out;
  border-color: var(--mf-primary) !important;
  background: var(--mf-primary-light) !important;
  border-radius: var(--mf-radius-md, 8px);
}

@media (max-width: 768px) {
  .assets-page {
    flex: none;
    height: auto;
    min-height: 100%;
    overflow: visible;
  }
  .table-container {
    flex: none;
    overflow: visible;
  }
  .account-list-scroll {
    flex: none;
    overflow: visible;
  }
  .account-group-body {
    overflow-x: hidden;
  }
  .asset-row {
    grid-template-columns: minmax(0, 1fr) auto;
    grid-template-areas:
      'name value'
      'cat actions';
    gap: 6px 12px;
    align-items: start;
  }
  .asset-name-cell {
    grid-area: name;
    min-width: 0;
  }
  .value-col {
    grid-area: value;
  }
  .asset-cat {
    grid-area: cat;
    align-self: center;
  }
  .row-actions {
    grid-area: actions;
    justify-content: flex-end;
  }
  .header-actions {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
  }
  .header-actions .action-btn {
    padding: 6px 10px;
    font-size: 12px;
  }
  .account-group-header {
    flex-direction: column;
    align-items: flex-start;
    gap: 10px;
  }
  .group-meta {
    width: 100%;
    justify-content: space-between;
  }
}
</style>
