<template>
  <div class="recurring-bills-tab">
    <el-alert
      v-if="shortfallWarnings.length > 0"
      type="warning"
      show-icon
      :closable="false"
      class="shortfall-alert"
    >
      <template #title>{{ t('recurring.shortfallBannerTitle', { days: 7 }) }}</template>
      <div v-for="w in shortfallWarnings" :key="w.asset_id" class="shortfall-line">
        <span v-if="w.masked">{{
          t('recurring.shortfallMaskedDetail', { name: w.asset_name })
        }}</span>
        <span v-else>{{
          t('recurring.shortfallDetail', {
            name: w.asset_name,
            currency: w.currency,
            due: w.due_total,
            balance: w.available_balance,
            shortfall: w.shortfall,
          })
        }}</span>
      </div>
    </el-alert>

    <div v-if="pendingItems.length > 0" class="pending-banner">
      <div class="banner-title">
        <el-icon class="bell-icon"><BellFilled /></el-icon>
        <span>{{ t('recurring.pendingBannerTitle', { count: pendingItems.length }) }}</span>
      </div>
      <div class="pending-list">
        <div v-for="occ in pendingItems" :key="occ.id" class="pending-item">
          <div class="occ-info">
            <strong>{{ occ.bill_name || `#${occ.bill_id}` }}</strong>
            <el-tag size="small" type="info">
              {{ t('recurring.labels.periodNo', { no: occ.period_no }) }}
            </el-tag>
            <span class="sub-text">{{
              t('recurring.labels.duePrefix', { date: occ.period_date })
            }}</span>
            <span class="amount-tag mf-amount-mask">
              {{ occ.currency || 'CNY' }} {{ occ.total_amount }}
            </span>
          </div>
          <div class="occ-actions">
            <el-button type="success" size="small" @click="openConfirmDialog(occ)">
              {{ t('recurring.actions.confirm') }}
            </el-button>
            <el-button
              size="small"
              text
              :loading="actionBusyId === occ.id"
              @click="handleSkip(occ)"
            >
              {{ t('recurring.actions.skip') }}
            </el-button>
          </div>
        </div>
      </div>
    </div>

    <div class="table-container">
      <div class="table-toolbar">
        <div class="filter-controls">
          <el-select
            v-model="billTypeFilter"
            clearable
            :placeholder="t('recurring.filters.allTypes')"
            style="width: 170px"
            @change="handleFilterChange"
          >
            <el-option :label="t('recurring.filters.allTypes')" value="" />
            <el-option
              v-for="bt in billTypes"
              :key="bt"
              :label="t(`recurring.billTypes.${bt}`)"
              :value="bt"
            />
          </el-select>

          <el-select
            v-model="statusFilter"
            clearable
            :placeholder="t('recurring.filters.allStatuses')"
            style="width: 150px"
            @change="handleFilterChange"
          >
            <el-option :label="t('recurring.filters.allStatuses')" value="" />
            <el-option
              v-for="st in statuses"
              :key="st"
              :label="t(`recurring.statuses.${st}`)"
              :value="st"
            />
          </el-select>
        </div>

        <el-button type="primary" :icon="Plus" @click="openBillDialog()">
          {{ t('recurring.addBtn') }}
        </el-button>
      </div>

      <el-table v-loading="loading" :data="bills" class="premium-table">
        <el-table-column :label="t('recurring.cols.name')" min-width="170">
          <template #default="{ row }">
            <div class="name-cell">
              <strong>{{ row.name }}</strong>
              <el-tag
                size="small"
                :type="
                  row.status === 'active' ? 'success' : row.status === 'paused' ? 'warning' : 'info'
                "
                effect="plain"
              >
                {{ t(`recurring.statuses.${row.status}`) }}
              </el-tag>
            </div>
          </template>
        </el-table-column>

        <el-table-column :label="t('recurring.cols.type')" width="130">
          <template #default="{ row }">
            <el-tag size="small" effect="light">{{
              t(`recurring.billTypes.${row.bill_type}`)
            }}</el-tag>
          </template>
        </el-table-column>

        <el-table-column :label="t('recurring.cols.accounts')" min-width="180">
          <template #default="{ row }">
            <div>{{ row.funding_asset_name }}</div>
            <div v-if="row.liability_asset_name" class="sub-text">
              → {{ row.liability_asset_name }}
            </div>
          </template>
        </el-table-column>

        <el-table-column :label="t('recurring.cols.amount')" min-width="150" align="right">
          <template #default="{ row }">
            <div class="mono mf-amount-mask">{{ row.currency }} {{ row.amount }}</div>
            <div v-if="Number(row.remaining_principal) > 0" class="sub-text mono mf-amount-mask">
              {{ t('recurring.labels.remainingPrefix') }}: {{ row.remaining_principal }}
            </div>
          </template>
        </el-table-column>

        <el-table-column :label="t('recurring.cols.schedule')" min-width="150">
          <template #default="{ row }">
            <div>{{ t(`recurring.frequencies.${row.frequency}`) }}</div>
            <div class="sub-text">{{ row.next_due_date }}</div>
          </template>
        </el-table-column>

        <el-table-column :label="t('recurring.cols.progress')" width="110" align="center">
          <template #default="{ row }">
            <span v-if="row.total_periods > 0">
              {{
                t('recurring.labels.periodsProgress', {
                  done: row.completed_periods,
                  total: row.total_periods,
                })
              }}
            </span>
            <span v-else>-</span>
          </template>
        </el-table-column>

        <el-table-column :label="t('recurring.cols.autoPost')" width="110" align="center">
          <template #default="{ row }">
            <el-tag size="small" :type="row.auto_post ? 'primary' : 'info'" effect="plain">
              {{
                row.auto_post
                  ? t('recurring.labels.autoPostOn')
                  : t('recurring.labels.manualConfirm')
              }}
            </el-tag>
          </template>
        </el-table-column>

        <el-table-column :label="t('recurring.cols.actions')" width="150" align="center">
          <template #default="{ row }">
            <el-button
              v-if="row.status === 'active' || row.status === 'paused'"
              link
              size="small"
              :type="row.status === 'active' ? 'warning' : 'success'"
              :icon="row.status === 'active' ? VideoPause : VideoPlay"
              :title="
                row.status === 'active'
                  ? t('recurring.actions.pause')
                  : t('recurring.actions.resume')
              "
              @click="handleToggle(row as RecurringBill)"
            />
            <el-button
              link
              size="small"
              type="primary"
              :icon="Edit"
              :title="t('recurring.actions.edit')"
              @click="openBillDialog(row as RecurringBill)"
            />
            <el-button
              link
              size="small"
              type="danger"
              :icon="Delete"
              :title="t('recurring.actions.delete')"
              @click="handleDelete(row as RecurringBill)"
            />
          </template>
        </el-table-column>

        <template #empty>
          <EmptyState
            icon="ph:receipt-duotone"
            :title="t('recurring.emptyTitle')"
            :description="t('recurring.emptyDesc')"
          >
            <el-button type="primary" :icon="Plus" @click="openBillDialog()">
              {{ t('recurring.addBtn') }}
            </el-button>
          </EmptyState>
        </template>
      </el-table>

      <div v-if="total > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="page"
          v-model:page-size="pageSize"
          :total="total"
          :page-sizes="[10, 20, 50]"
          layout="total, sizes, prev, pager, next"
          background
          @current-change="loadBills"
          @size-change="handleFilterChange"
        />
      </div>
    </div>

    <RecurringBillDialog ref="billDialogRef" :assets="assets" @success="onChanged" />
    <RecurringConfirmDialog ref="confirmDialogRef" :assets="assets" @success="onChanged" />
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { BellFilled, Delete, Edit, Plus, VideoPause, VideoPlay } from '@element-plus/icons-vue'
import { useI18n } from '@/composables/useI18n'
import { useRecurringBills } from '@/composables/useRecurringBills'
import { extractErrorMessage } from '@/utils/error-i18n'
import EmptyState from '@/components/EmptyState.vue'
import RecurringBillDialog from './RecurringBillDialog.vue'
import RecurringConfirmDialog from './RecurringConfirmDialog.vue'
import type { Asset, RecurringBill, RecurringOccurrence } from '@/types'

defineProps<{ assets: Asset[] }>()
const emit = defineEmits<{ (e: 'changed'): void }>()

const { t } = useI18n()
const billTypes = [
  'subscription',
  'recurring_expense',
  'loan',
  'installment',
  'credit_card_bill',
] as const
const statuses = ['active', 'paused', 'completed', 'archived'] as const

const {
  bills,
  pendingItems,
  shortfallWarnings,
  total,
  page,
  pageSize,
  billTypeFilter,
  statusFilter,
  loading,
  actionBusyId,
  loadBills,
  loadAll,
  toggleStatus,
  deleteBill,
  skipOccurrence,
} = useRecurringBills()

const billDialogRef = ref<{ open: (bill?: RecurringBill) => void } | null>(null)
const confirmDialogRef = ref<{ open: (occ: RecurringOccurrence) => void } | null>(null)

function openBillDialog(bill?: RecurringBill) {
  billDialogRef.value?.open(bill)
}

function openConfirmDialog(occ: RecurringOccurrence) {
  confirmDialogRef.value?.open(occ)
}

function handleFilterChange() {
  page.value = 1
  void loadBills()
}

async function handleToggle(bill: RecurringBill) {
  try {
    const next = await toggleStatus(bill)
    ElMessage.success(
      next === 'active' ? t('recurring.messages.resumed') : t('recurring.messages.paused'),
    )
    emit('changed')
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, t('recurring.messages.toggleFailed')))
  }
}

async function handleDelete(bill: RecurringBill) {
  try {
    await ElMessageBox.confirm(
      t('recurring.actions.confirmDeleteMsg', { name: bill.name }),
      t('recurring.actions.confirmDeleteTitle'),
      { type: 'warning' },
    )
    await deleteBill(bill.id)
    ElMessage.success(t('recurring.messages.deleted'))
    emit('changed')
  } catch (err: unknown) {
    if (err !== 'cancel') {
      ElMessage.error(extractErrorMessage(err, t('recurring.messages.deleteFailed')))
    }
  }
}

async function handleSkip(occ: RecurringOccurrence) {
  try {
    await ElMessageBox.confirm(
      t('recurring.actions.confirmSkipMsg', {
        name: occ.bill_name || `#${occ.bill_id}`,
        period: occ.period_no,
        date: occ.period_date,
      }),
      t('recurring.actions.confirmSkipTitle'),
      { type: 'warning' },
    )
    await skipOccurrence(occ.id)
    ElMessage.info(t('recurring.messages.skipped'))
    emit('changed')
  } catch (err: unknown) {
    if (err !== 'cancel') {
      ElMessage.error(extractErrorMessage(err, t('recurring.messages.skipFailed')))
    }
  }
}

function onChanged() {
  void loadAll()
  emit('changed')
}

onMounted(() => {
  void loadAll()
})

defineExpose({ openCreateDialog: () => openBillDialog(), reload: loadAll })
</script>

<style scoped>
.recurring-bills-tab {
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.shortfall-line {
  font-size: 13px;
  margin-top: 4px;
}

.pending-banner {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-left: 3px solid var(--mf-warning);
  border-radius: var(--mf-radius-md);
  padding: 12px 16px;
}

.banner-title {
  display: flex;
  align-items: center;
  gap: 8px;
  font-weight: 600;
  margin-bottom: 8px;
}

.pending-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.pending-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  flex-wrap: wrap;
}

.occ-info {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
}

.table-toolbar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 12px;
  flex-wrap: wrap;
  margin-bottom: 12px;
}

.filter-controls {
  display: flex;
  gap: 8px;
  flex-wrap: wrap;
}

.name-cell {
  display: flex;
  align-items: center;
  gap: 6px;
  flex-wrap: wrap;
}

.sub-text {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}

.mono {
  font-family: monospace;
}

.pagination-bar {
  margin-top: 12px;
  display: flex;
  justify-content: flex-end;
}
</style>
