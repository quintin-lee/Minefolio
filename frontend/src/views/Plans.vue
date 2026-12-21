<template>
  <div class="plans-page">
    <PageHeader>
      <template #actions>
        <el-button
          v-if="activeTab === 'dca'"
          type="primary"
          class="action-btn"
          @click="openDcaDialog()"
        >
          <el-icon><Plus /></el-icon> {{ t('viewsPortfolio.plans.addDcaBtn') }}
        </el-button>
        <el-button
          v-else-if="activeTab === 'recurring'"
          type="primary"
          class="action-btn"
          @click="recurringTabRef?.openCreateDialog()"
        >
          <el-icon><Plus /></el-icon> {{ t('recurring.addBtn') }}
        </el-button>
        <el-button v-else type="primary" class="action-btn" @click="openScheduleDialog()">
          <el-icon><Plus /></el-icon> {{ t('viewsPortfolio.plans.addScheduleBtn') }}
        </el-button>
      </template>
    </PageHeader>

    <!-- 顶部主标签页切换 -->
    <el-tabs v-model="activeTab" class="custom-tabs">
      <el-tab-pane :label="t('viewsPortfolio.plans.tabDca')" name="dca" class="dca-tab-pane">
        <!-- 待办待执行提醒横幅 -->
        <div v-if="pendingExecutions.length > 0" class="pending-banner">
          <div class="banner-title">
            <el-icon class="bell-icon"><BellFilled /></el-icon>
            <span
              >{{ t('viewsPortfolio.plans.pendingBannerPrefix')
              }}<strong>{{ pendingExecutions.length }}</strong
              >{{ t('viewsPortfolio.plans.pendingBannerSuffix') }}</span
            >
          </div>
          <div class="pending-list">
            <div v-for="exec in pendingExecutions" :key="exec.id" class="pending-item">
              <div class="exec-info">
                <span class="plan-name">{{ exec.plan_name }}</span>
                <el-tag size="small" type="info">{{ exec.target_asset_name }}</el-tag>
                <span class="funding-name">{{
                  t('viewsPortfolio.plans.debitPrefix', { name: exec.funding_asset_name })
                }}</span>
                <span class="amount-tag">¥{{ Number(exec.planned_amount).toFixed(2) }}</span>
                <span v-if="exec.target_net_value" class="net-val-tag">{{
                  t('viewsPortfolio.plans.latestNavPrefix', {
                    nav: Number(exec.target_net_value).toFixed(4),
                  })
                }}</span>
              </div>
              <div class="exec-actions">
                <el-button
                  type="success"
                  size="small"
                  :loading="confirmingId === exec.id"
                  @click="handleConfirmDca(exec)"
                >
                  {{ t('viewsPortfolio.plans.confirmBuyBtn') }}
                </el-button>
                <el-button
                  size="small"
                  text
                  :loading="skippingId === exec.id"
                  @click="handleSkipDca(exec)"
                >
                  {{ t('viewsPortfolio.plans.skipBtn') }}
                </el-button>
              </div>
            </div>
          </div>
        </div>

        <!-- 定投计划总览指标 -->
        <el-row :gutter="16" class="summary-cards">
          <el-col :xs="12" :sm="12" :lg="6">
            <SummaryCard
              :label="t('viewsPortfolio.plans.activePlanCountLabel')"
              :value="t('viewsPortfolio.plans.activePlanCountValue', { count: activePlanCount })"
              :type="activePlanCount > 0 ? 'highlight' : 'neutral'"
              :maskable="false"
              :loading="loading && dcaPlans.length === 0"
            />
          </el-col>
          <el-col :xs="12" :sm="12" :lg="6">
            <SummaryCard
              :label="t('viewsPortfolio.plans.totalDcaInvestedLabel')"
              :value="`¥${formatNumber(totalDcaInvested)}`"
              :type="totalDcaInvested > 0 ? 'asset' : 'neutral'"
              :loading="loading && dcaPlans.length === 0"
            />
          </el-col>
          <el-col :xs="12" :sm="12" :lg="6">
            <SummaryCard
              :label="t('viewsPortfolio.plans.totalDcaValueLabel')"
              :value="`¥${formatNumber(totalDcaCurrentValue)}`"
              :type="totalDcaCurrentValue > 0 ? 'asset' : 'neutral'"
              :loading="loading && dcaPlans.length === 0"
            />
          </el-col>
          <el-col :xs="12" :sm="12" :lg="6">
            <SummaryCard
              :label="t('viewsPortfolio.plans.totalDcaPnlLabel')"
              :value="`${totalDcaPnl > 0 ? '+' : totalDcaPnl < 0 ? '-' : ''}¥${formatNumber(Math.abs(totalDcaPnl))}`"
              :badge="`${totalDcaPnlPct > 0 ? '+' : ''}${totalDcaPnlPct.toFixed(2)}%`"
              :badge-type="totalDcaPnl > 0 ? 'gain' : totalDcaPnl < 0 ? 'loss' : 'neutral'"
              :type="totalDcaPnl > 0 ? 'gain' : totalDcaPnl < 0 ? 'loss' : 'neutral'"
              :loading="loading && dcaPlans.length === 0"
            />
          </el-col>
        </el-row>

        <!-- 定投计划列表表格 -->
        <div class="table-container">
          <div class="table-toolbar">
            <el-radio-group v-model="dcaStatus" size="default" @change="handleDcaStatusChange">
              <el-radio-button value="">{{ t('viewsPortfolio.plans.filterAll') }}</el-radio-button>
              <el-radio-button value="active">{{
                t('viewsPortfolio.plans.filterActive')
              }}</el-radio-button>
              <el-radio-button value="paused">{{
                t('viewsPortfolio.plans.filterPaused')
              }}</el-radio-button>
              <el-radio-button value="completed">{{
                t('viewsPortfolio.plans.filterCompleted')
              }}</el-radio-button>
            </el-radio-group>
          </div>

          <div class="table-scroll-x">
            <el-table
              v-loading="loading && dcaPlans.length > 0"
              :data="dcaPlans"
              class="premium-table"
              row-class-name="premium-row"
              header-cell-class-name="premium-header"
            >
              <el-table-column :label="t('viewsPortfolio.plans.colPlanName')" min-width="160">
                <template #default="{ row }">
                  <div class="plan-name-cell">
                    <span class="plan-title">{{ row.name }}</span>
                    <el-tag
                      v-if="row.status === 'active'"
                      size="small"
                      type="success"
                      effect="plain"
                      >{{ t('viewsPortfolio.plans.statusActive') }}</el-tag
                    >
                    <el-tag
                      v-else-if="row.status === 'paused'"
                      size="small"
                      type="warning"
                      effect="plain"
                      >{{ t('viewsPortfolio.plans.statusPaused') }}</el-tag
                    >
                    <el-tag v-else size="small" type="info" effect="plain">{{
                      t('viewsPortfolio.plans.statusCompleted')
                    }}</el-tag>
                  </div>
                </template>
              </el-table-column>

              <el-table-column :label="t('viewsPortfolio.plans.colAssetPair')" min-width="170">
                <template #default="{ row }">
                  <div class="asset-pair-cell">
                    <div class="target-name">
                      <strong>{{ row.target_asset_name }}</strong>
                      <span v-if="row.target_symbol" class="sub-symbol"
                        >({{ row.target_symbol }})</span
                      >
                    </div>
                    <div class="funding-name">
                      {{ t('viewsPortfolio.plans.debitPrefix', { name: row.funding_asset_name }) }}
                    </div>
                  </div>
                </template>
              </el-table-column>

              <el-table-column
                v-if="!isNarrowTable"
                :label="t('viewsPortfolio.plans.colDcaFrequency')"
                width="120"
              >
                <template #default="{ row }">
                  <span>{{ formatFrequency(row.frequency, row.day_of_period) }}</span>
                </template>
              </el-table-column>

              <el-table-column
                :label="t('viewsPortfolio.plans.colPerAmount')"
                width="120"
                align="right"
              >
                <template #default="{ row }">
                  <span class="mono-amount">¥{{ formatNumber(row.amount) }}</span>
                </template>
              </el-table-column>

              <el-table-column
                v-if="!isNarrowTable"
                :label="t('viewsPortfolio.plans.colInvestedPeriods')"
                min-width="140"
                align="right"
              >
                <template #default="{ row }">
                  <div class="mono-amount">¥{{ formatNumber(row.total_invested_amount || 0) }}</div>
                  <div class="sub-count">
                    {{
                      t('viewsPortfolio.plans.periodsUnit', {
                        count: row.executed_periods || 0,
                      })
                    }}
                  </div>
                </template>
              </el-table-column>

              <el-table-column :label="t('viewsPortfolio.plans.colProfitTarget')" min-width="160">
                <template #default="{ row }">
                  <div class="profit-status-cell">
                    <div v-if="row.profit_target_reached" class="profit-badge hit">
                      {{
                        t('viewsPortfolio.plans.profitTargetHit', {
                          rate: (row.profit_rate * 100).toFixed(1),
                        })
                      }}
                    </div>
                    <div v-else-if="row.target_profit_rate > 0" class="profit-badge tracking">
                      {{
                        t('viewsPortfolio.plans.profitTargetTracking', {
                          target: (row.target_profit_rate * 100).toFixed(0),
                          current: row.profit_rate ? (row.profit_rate * 100).toFixed(1) : '0.0',
                        })
                      }}
                    </div>
                    <div v-else class="profit-badge normal">
                      {{
                        t('viewsPortfolio.plans.profitRateOnly', {
                          rate: row.profit_rate ? (row.profit_rate * 100).toFixed(1) : '0.0',
                        })
                      }}
                    </div>
                  </div>
                </template>
              </el-table-column>

              <el-table-column
                :label="t('viewsPortfolio.plans.colActions')"
                width="180"
                align="center"
              >
                <template #default="{ row }">
                  <div class="action-buttons">
                    <el-tooltip :content="t('viewsPortfolio.plans.actionHistory')" placement="top">
                      <el-button
                        link
                        type="info"
                        size="small"
                        :icon="Document"
                        @click="openExecutionsHistory(row as DcaPlan)"
                      />
                    </el-tooltip>
                    <el-tooltip
                      :content="
                        row.status === 'active'
                          ? t('viewsPortfolio.plans.actionPause')
                          : t('viewsPortfolio.plans.actionResume')
                      "
                      placement="top"
                    >
                      <el-button
                        link
                        :type="row.status === 'active' ? 'warning' : 'success'"
                        size="small"
                        :icon="row.status === 'active' ? VideoPause : VideoPlay"
                        @click="togglePlanStatus(row as DcaPlan)"
                      />
                    </el-tooltip>
                    <el-tooltip :content="t('viewsPortfolio.plans.actionEdit')" placement="top">
                      <el-button
                        link
                        type="primary"
                        size="small"
                        :icon="Edit"
                        @click="openDcaDialog(row as DcaPlan)"
                      />
                    </el-tooltip>
                    <el-tooltip :content="t('viewsPortfolio.plans.actionDelete')" placement="top">
                      <el-button
                        link
                        type="danger"
                        size="small"
                        :icon="Delete"
                        @click="handleDeleteDca(row as DcaPlan)"
                      />
                    </el-tooltip>
                  </div>
                </template>
              </el-table-column>
              <template #empty>
                <TableSkeleton v-if="loading" :columns="5" />
                <EmptyState
                  v-else
                  icon="ph:calendar-check-duotone"
                  :title="t('viewsPortfolio.plans.emptyDcaTitle')"
                  :description="t('viewsPortfolio.plans.emptyDcaDesc')"
                >
                  <el-button type="primary" :icon="Plus" @click="openDcaDialog()">{{
                    t('viewsPortfolio.plans.createDcaBtn')
                  }}</el-button>
                </EmptyState>
              </template>
            </el-table>
          </div>

          <div v-if="dcaTotal > 0" class="pagination-bar">
            <el-pagination
              v-model:current-page="dcaPage"
              v-model:page-size="dcaPageSize"
              :total="dcaTotal"
              :page-sizes="[10, 20, 50, 100]"
              layout="total, sizes, prev, pager, next, jumper"
              background
              @current-change="loadPlans"
              @size-change="handleDcaSizeChange"
            />
          </div>
        </div>
      </el-tab-pane>

      <!-- 周期账单与贷款 Tab -->
      <el-tab-pane :label="t('recurring.tabLabel')" name="recurring" class="recurring-tab-pane">
        <RecurringBillsTab
          ref="recurringTabRef"
          :assets="allAssets"
          @changed="onRecurringChanged"
        />
      </el-tab-pane>

      <!-- 现金流日历 Tab -->
      <el-tab-pane
        :label="t('viewsPortfolio.plans.tabCalendar')"
        name="calendar"
        class="calendar-tab-pane"
      >
        <CashflowCalendar
          ref="calendarRef"
          @open-schedule="scheduleDrawerVisible = true"
          @income-recorded="loadData"
        />
      </el-tab-pane>
    </el-tabs>

    <!-- 定投对话框 -->
    <DcaPlanDialog ref="dcaDialogRef" :assets="allAssets" @success="loadData" />

    <!-- 现金流计划对话框 -->
    <CashflowScheduleDialog
      ref="scheduleDialogRef"
      :assets="allAssets"
      @success="onScheduleSaved"
    />

    <!-- 现金流计划管理抽屉 -->
    <el-drawer
      v-model="scheduleDrawerVisible"
      :title="t('viewsPortfolio.plans.drawerTitle')"
      size="min(620px, 92vw)"
    >
      <div class="schedule-drawer-body">
        <div class="drawer-header-actions">
          <el-button type="primary" size="small" @click="openScheduleDialog()">
            <el-icon><Plus /></el-icon> {{ t('viewsPortfolio.plans.addRuleBtn') }}
          </el-button>
        </div>
        <div class="drawer-table-wrap">
          <el-table :data="schedules" height="100%" style="width: 100%">
            <el-table-column
              prop="name"
              :label="t('viewsPortfolio.plans.colItemName')"
              min-width="120"
              show-overflow-tooltip
            />
            <el-table-column :label="t('viewsPortfolio.plans.colFlowTarget')" min-width="140">
              <template #default="{ row }">
                <div>{{ row.source_asset_name }} → {{ row.target_asset_name }}</div>
              </template>
            </el-table-column>
            <el-table-column
              prop="frequency"
              :label="t('viewsPortfolio.plans.colFlowFreq')"
              width="90"
            >
              <template #default="{ row }">
                <el-tag size="small">{{ formatFlowFreq(row.frequency) }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column
              :label="t('viewsPortfolio.plans.colExpectedAmount')"
              width="110"
              align="right"
            >
              <template #default="{ row }">
                <strong class="mf-amount-mask" style="color: var(--mf-gain)"
                  >¥{{ formatNumber(row.expected_amount) }}</strong
                >
              </template>
            </el-table-column>
            <el-table-column
              :label="t('viewsPortfolio.plans.colActions')"
              width="110"
              align="center"
            >
              <template #default="{ row }">
                <el-button
                  link
                  type="primary"
                  size="small"
                  :icon="Edit"
                  @click="openScheduleDialog(row as CashflowSchedule)"
                />
                <el-button
                  link
                  type="danger"
                  size="small"
                  :icon="Delete"
                  @click="handleDeleteSchedule(row as CashflowSchedule)"
                />
              </template>
            </el-table-column>
            <template #empty>
              <EmptyState
                compact
                icon="ph:repeat-duotone"
                :title="t('viewsPortfolio.plans.emptyRulesTitle')"
                :description="t('viewsPortfolio.plans.emptyRulesDesc')"
              >
                <el-button type="primary" :icon="Plus" @click="openScheduleDialog()">{{
                  t('viewsPortfolio.plans.addRuleBtn')
                }}</el-button>
              </EmptyState>
            </template>
          </el-table>
        </div>
        <div v-if="scheduleTotal > 0" class="drawer-pagination">
          <el-pagination
            v-model:current-page="schedulePage"
            v-model:page-size="schedulePageSize"
            :total="scheduleTotal"
            :page-sizes="[10, 20, 50]"
            layout="total, sizes, prev, pager, next"
            background
            size="small"
            @current-change="loadSchedules"
            @size-change="handleScheduleSizeChange"
          />
        </div>
      </div>
    </el-drawer>

    <DcaExecutionHistoryDialog
      v-model:visible="historyDialogVisible"
      :plan-name="selectedPlan?.name"
      :executions="planExecutions"
      :format-number="formatNumber"
    />
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import {
  BellFilled,
  Delete,
  Document,
  Edit,
  Plus,
  VideoPause,
  VideoPlay,
} from '@element-plus/icons-vue'
import PageHeader from '@/components/PageHeader.vue'
import SummaryCard from '@/components/SummaryCard.vue'
import EmptyState from '@/components/EmptyState.vue'
import TableSkeleton from '@/components/TableSkeleton.vue'
import DcaPlanDialog from '@/components/DcaPlanDialog.vue'
import CashflowScheduleDialog from '@/components/CashflowScheduleDialog.vue'
import CashflowCalendar from '@/components/CashflowCalendar.vue'
import RecurringBillsTab from '@/components/plans/RecurringBillsTab.vue'
import DcaExecutionHistoryDialog from '@/components/plans/DcaExecutionHistoryDialog.vue'
import { usePlansPage } from '@/composables/usePlansPage'
import { useI18n } from '@/composables/useI18n'
import type { CashflowSchedule, DcaPlan } from '@/types'

const { t } = useI18n()
const dcaDialogRef = ref()
const scheduleDialogRef = ref()
const calendarRef = ref()
const recurringTabRef = ref<{ openCreateDialog: () => void; reload: () => void } | null>(null)

function onRecurringChanged() {
  calendarRef.value?.reload()
  loadData()
}

const {
  isNarrowTable,
  activeTab,
  allAssets,
  dcaPlans,
  dcaPage,
  dcaPageSize,
  dcaTotal,
  dcaStatus,
  pendingExecutions,
  schedules,
  schedulePage,
  schedulePageSize,
  scheduleTotal,
  confirmingId,
  scheduleDrawerVisible,
  historyDialogVisible,
  selectedPlan,
  planExecutions,
  loading,
  skippingId,
  activePlanCount,
  totalDcaInvested,
  totalDcaCurrentValue,
  totalDcaPnl,
  totalDcaPnlPct,
  formatNumber,
  formatFrequency,
  formatFlowFreq,
  loadPlans,
  handleDcaSizeChange,
  handleDcaStatusChange,
  loadSchedules,
  handleScheduleSizeChange,
  loadData,
  openDcaDialog,
  openScheduleDialog,
  onScheduleSaved,
  handleConfirmDca,
  handleSkipDca,
  togglePlanStatus,
  handleDeleteDca,
  openExecutionsHistory,
  handleDeleteSchedule,
} = usePlansPage({ dcaDialogRef, scheduleDialogRef, calendarRef })
</script>

<style scoped src="@/styles/plans-page.css"></style>
<style scoped>
.plans-page {
  background-color: var(--mf-background);
  min-height: 100%;
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.action-btn {
  border-radius: var(--mf-radius-md);
  font-weight: 500;
  padding: 10px 16px;
}

.custom-tabs {
  display: flex;
  flex-direction: column;
}

.custom-tabs :deep(.el-tabs__header) {
  flex-shrink: 0;
  margin-bottom: 16px;
}

.custom-tabs :deep(.el-tabs__nav-wrap::after) {
  height: 1px;
  background-color: var(--mf-border);
}

.custom-tabs :deep(.el-tabs__content) {
  display: flex;
  flex-direction: column;
  overflow: visible;
}

.custom-tabs :deep(.dca-tab-pane),
.custom-tabs :deep(.calendar-tab-pane) {
  display: flex;
  flex-direction: column;
}

.schedule-drawer-body {
  display: flex;
  flex-direction: column;
  height: 100%;
  min-height: 0;
  overflow: hidden;
}

.drawer-header-actions {
  display: flex;
  justify-content: flex-end;
  flex-shrink: 0;
}

.drawer-table-wrap {
  flex: 1;
  min-height: 0;
  overflow: hidden;
  margin-top: 12px;
}

.drawer-pagination {
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
  padding-top: 12px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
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

.table-scroll-x {
  overflow-x: auto;
  width: 100%;
}
</style>
