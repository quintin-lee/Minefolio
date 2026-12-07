<template>
  <div class="recurring-mobile-tab">
    <el-alert
      v-if="shortfallWarnings.length > 0"
      type="warning"
      show-icon
      :closable="false"
      class="mb-alert"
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
      <div class="banner-hdr">
        <span>{{ t('recurring.pendingBannerTitle', { count: pendingItems.length }) }}</span>
      </div>
      <div v-for="occ in pendingItems" :key="occ.id" class="pending-card">
        <div class="p-info">
          <div class="p-title">{{ occ.bill_name || `#${occ.bill_id}` }}</div>
          <div class="p-sub">
            {{ occ.period_date }} ·
            <span class="mf-amount-mask">{{ occ.currency || 'CNY' }} {{ occ.total_amount }}</span>
          </div>
        </div>
        <div class="p-actions">
          <el-button
            type="success"
            size="small"
            :disabled="!isOnline"
            @click="confirmSheetRef?.open(occ)"
          >
            {{ t('recurring.actions.confirm') }}
          </el-button>
          <el-button
            text
            size="small"
            :disabled="!isOnline"
            :loading="actionBusyId === occ.id"
            @click="handleSkip(occ)"
          >
            {{ t('recurring.actions.skip') }}
          </el-button>
        </div>
      </div>
    </div>

    <div v-loading="loading && bills.length > 0" class="card-list">
      <EmptyState
        v-if="!loading && bills.length === 0"
        compact
        icon="ph:receipt-duotone"
        :title="t('recurring.emptyTitle')"
        :description="t('recurring.emptyDesc')"
      />

      <div v-for="bill in bills" :key="bill.id" class="plan-card">
        <div class="card-top">
          <div class="plan-name-wrap">
            <span class="plan-name">{{ bill.name }}</span>
            <el-tag size="small" :type="bill.status === 'active' ? 'success' : 'info'">
              {{ t(`recurring.statuses.${bill.status}`) }}
            </el-tag>
          </div>
          <div class="plan-amount mf-amount-mask">
            {{ bill.currency }} {{ bill.amount }}
            <span class="freq">/ {{ t(`recurring.frequencies.${bill.frequency}`) }}</span>
          </div>
        </div>

        <div class="card-meta">
          <div class="meta-row">
            <span class="lbl">{{ t('recurring.cols.type') }}</span>
            <span class="val">{{ t(`recurring.billTypes.${bill.bill_type}`) }}</span>
            <span class="lbl ml">{{
              t('recurring.labels.duePrefix', { date: bill.next_due_date })
            }}</span>
          </div>
          <div v-if="bill.total_periods > 0" class="meta-row">
            <span class="lbl">{{ t('recurring.cols.progress') }}</span>
            <span class="val">
              {{
                t('recurring.labels.periodsProgress', {
                  done: bill.completed_periods,
                  total: bill.total_periods,
                })
              }}
            </span>
          </div>
        </div>

        <div class="card-actions">
          <el-button
            v-if="bill.status === 'active' || bill.status === 'paused'"
            text
            type="primary"
            :disabled="!isOnline"
            @click="handleToggle(bill)"
          >
            {{
              bill.status === 'active'
                ? t('recurring.actions.pause')
                : t('recurring.actions.resume')
            }}
          </el-button>
          <el-button text type="primary" :disabled="!isOnline" @click="billSheetRef?.open(bill)">
            {{ t('recurring.actions.edit') }}
          </el-button>
          <el-button text type="danger" :disabled="!isOnline" @click="handleDelete(bill)">
            {{ t('recurring.actions.delete') }}
          </el-button>
        </div>
      </div>
    </div>

    <RecurringBillSheet ref="billSheetRef" :assets="assets" @success="onChanged" />
    <RecurringConfirmSheet ref="confirmSheetRef" :assets="assets" @success="onChanged" />
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import RecurringBillSheet from './RecurringBillSheet.vue'
import RecurringConfirmSheet from './RecurringConfirmSheet.vue'
import { useI18n } from '@/composables/useI18n'
import { useRecurringBills } from '@/composables/useRecurringBills'
import { extractErrorMessage } from '@/utils/error-i18n'
import type { Asset, RecurringBill, RecurringOccurrence } from '@/types'

defineProps<{ assets: Asset[]; isOnline: boolean }>()
const emit = defineEmits<{ (e: 'changed'): void }>()

const { t } = useI18n()
const {
  bills,
  pendingItems,
  shortfallWarnings,
  loading,
  actionBusyId,
  loadAll,
  toggleStatus,
  deleteBill,
  skipOccurrence,
} = useRecurringBills()

const billSheetRef = ref<{ open: (bill?: RecurringBill) => void } | null>(null)
const confirmSheetRef = ref<{ open: (occ: RecurringOccurrence) => void } | null>(null)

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

defineExpose({ openCreate: () => billSheetRef.value?.open(), reload: loadAll })
</script>

<style scoped src="@/styles/plans-mobile.css"></style>
<style scoped>
.mb-alert {
  margin-bottom: 12px;
}
.shortfall-line {
  font-size: 12px;
  margin-top: 2px;
}
</style>
