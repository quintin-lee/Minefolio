<template>
  <el-dialog
    v-model="visible"
    :title="editingId ? t('recurring.editTitle') : t('recurring.createTitle')"
    width="680px"
    class="premium-dialog"
    destroy-on-close
  >
    <el-form ref="formRef" :model="form" label-width="130px" class="premium-form">
      <el-form-item :label="t('recurring.form.name')" required>
        <el-input v-model="form.name" :placeholder="t('recurring.form.namePlaceholder')" />
      </el-form-item>

      <el-row :gutter="12">
        <el-col :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.billType')" required>
            <el-select v-model="form.bill_type" style="width: 100%" @change="onBillTypeChange">
              <el-option
                v-for="bt in billTypes"
                :key="bt"
                :label="t(`recurring.billTypes.${bt}`)"
                :value="bt"
              />
            </el-select>
          </el-form-item>
        </el-col>
        <el-col :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.frequency')" required>
            <el-select v-model="form.frequency" style="width: 100%">
              <el-option
                v-for="fr in frequencies"
                :key="fr"
                :label="t(`recurring.frequencies.${fr}`)"
                :value="fr"
              />
            </el-select>
          </el-form-item>
        </el-col>
      </el-row>

      <el-row :gutter="12">
        <el-col :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.fundingAsset')" required>
            <el-select
              v-model="form.funding_asset_id"
              filterable
              style="width: 100%"
              :placeholder="t('recurring.form.fundingPlaceholder')"
              @change="onFundingChange"
            >
              <el-option
                v-for="a in fundingAssets"
                :key="a.id"
                :label="`${assetLabel(a)} (${a.currency})`"
                :value="a.id"
              />
            </el-select>
          </el-form-item>
        </el-col>
        <el-col v-if="needsLiability" :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.liabilityAsset')" required>
            <el-select
              v-model="form.liability_asset_id"
              filterable
              style="width: 100%"
              :placeholder="t('recurring.form.liabilityPlaceholder')"
            >
              <el-option
                v-for="a in liabilityAssets"
                :key="a.id"
                :label="`${assetLabel(a)} (${a.currency})`"
                :value="a.id"
              />
            </el-select>
          </el-form-item>
        </el-col>
        <el-col v-else :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.category')">
            <el-select
              v-model="form.category_id"
              filterable
              clearable
              style="width: 100%"
              :placeholder="t('recurring.form.categoryPlaceholder')"
            >
              <el-option v-for="c in expenseCategories" :key="c.id" :label="c.name" :value="c.id" />
            </el-select>
          </el-form-item>
        </el-col>
      </el-row>

      <el-row :gutter="12">
        <el-col :xs="24" :sm="12">
          <el-form-item
            :label="
              form.bill_type === 'credit_card_bill'
                ? t('recurring.form.creditCardSuggestedAmount')
                : t('recurring.form.amount')
            "
            required
          >
            <el-input v-model="form.amount" placeholder="0.00" />
          </el-form-item>
        </el-col>
        <el-col v-if="isAmortized" :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.remainingPrincipal')">
            <el-input
              v-model="form.remaining_principal"
              :placeholder="t('recurring.form.remainingPrincipalPlaceholder')"
            />
          </el-form-item>
        </el-col>
      </el-row>

      <template v-if="isAmortized">
        <el-row :gutter="12">
          <el-col :xs="24" :sm="12">
            <el-form-item :label="t('recurring.form.amortMethod')" required>
              <el-select v-model="form.amortization_method" style="width: 100%">
                <el-option
                  v-for="m in amortMethods"
                  :key="m"
                  :label="t(`recurring.amortMethods.${m}`)"
                  :value="m"
                />
              </el-select>
            </el-form-item>
          </el-col>
          <el-col :xs="24" :sm="12">
            <el-form-item :label="t('recurring.form.annualRate')">
              <el-input v-model="form.annual_rate_pct" placeholder="3.60" />
            </el-form-item>
          </el-col>
        </el-row>

        <el-row :gutter="12">
          <el-col :xs="12" :sm="6">
            <el-form-item :label="t('recurring.form.totalPeriods')" required>
              <el-input-number
                v-model="form.total_periods"
                :min="1"
                :max="600"
                style="width: 100%"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="12" :sm="6">
            <el-form-item :label="t('recurring.form.completedPeriods')">
              <el-input-number
                v-model="form.completed_periods"
                :min="0"
                :max="form.total_periods || 600"
                style="width: 100%"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="12" :sm="6">
            <el-form-item :label="t('recurring.form.dayOfPeriod')">
              <el-input-number
                v-model="form.day_of_period"
                :min="1"
                :max="31"
                style="width: 100%"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="12" :sm="6">
            <el-form-item :label="t('recurring.form.leadDays')">
              <el-input-number v-model="form.lead_days" :min="0" :max="30" style="width: 100%" />
            </el-form-item>
          </el-col>
        </el-row>
      </template>

      <template v-else>
        <el-row :gutter="12">
          <el-col :xs="12" :sm="8">
            <el-form-item :label="t('recurring.form.dayOfPeriod')">
              <el-input-number
                v-model="form.day_of_period"
                :min="1"
                :max="31"
                style="width: 100%"
              />
            </el-form-item>
          </el-col>
          <el-col v-if="form.bill_type === 'credit_card_bill'" :xs="12" :sm="8">
            <el-form-item :label="t('recurring.form.statementDay')">
              <el-input-number
                v-model="form.statement_day"
                :min="0"
                :max="31"
                style="width: 100%"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="12" :sm="8">
            <el-form-item :label="t('recurring.form.leadDays')">
              <el-input-number v-model="form.lead_days" :min="0" :max="30" style="width: 100%" />
            </el-form-item>
          </el-col>
        </el-row>
      </template>

      <el-row :gutter="12">
        <el-col :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.startDate')" required>
            <el-date-picker
              v-model="form.start_date"
              type="date"
              value-format="YYYY-MM-DD"
              style="width: 100%"
            />
          </el-form-item>
        </el-col>
        <el-col :xs="24" :sm="12">
          <el-form-item :label="t('recurring.form.autoPost')">
            <el-switch v-model="form.auto_post" :disabled="form.bill_type === 'credit_card_bill'" />
            <div v-if="form.bill_type === 'credit_card_bill'" class="hint-text">
              {{ t('recurring.labels.creditCardHint') }}
            </div>
          </el-form-item>
        </el-col>
      </el-row>

      <el-form-item :label="t('recurring.form.note')">
        <el-input v-model="form.note" :placeholder="t('recurring.form.notePlaceholder')" />
      </el-form-item>

      <div v-if="isAmortized && preview" v-loading="previewLoading" class="preview-panel">
        <div class="preview-title">{{ t('recurring.form.previewTitle') }}</div>
        <div class="preview-summary">
          <div class="pv-stat">
            <span>{{ t('recurring.form.previewFirstPeriod') }}</span>
            <strong>{{ preview.summary.first_period_amount }}</strong>
          </div>
          <div class="pv-stat">
            <span>{{ t('recurring.form.previewInterestTotal') }}</span>
            <strong>{{ preview.summary.interest_total }} / {{ preview.summary.fee_total }}</strong>
          </div>
          <div class="pv-stat">
            <span>{{ t('recurring.form.previewRepaymentTotal') }}</span>
            <strong>{{ preview.summary.repayment_total }}</strong>
          </div>
        </div>
        <el-table :data="preview.schedule.slice(0, 6)" size="small" max-height="200">
          <el-table-column
            prop="period_no"
            :label="t('recurring.form.previewPeriodNo')"
            width="55"
          />
          <el-table-column
            prop="due_date"
            :label="t('recurring.form.previewDueDate')"
            width="105"
          />
          <el-table-column prop="principal_amount" :label="t('recurring.form.previewPrincipal')" />
          <el-table-column prop="interest_amount" :label="t('recurring.form.previewInterest')" />
          <el-table-column prop="total_amount" :label="t('recurring.form.previewTotal')" />
          <el-table-column
            prop="remaining_principal"
            :label="t('recurring.form.previewRemaining')"
          />
        </el-table>
      </div>
    </el-form>

    <template #footer>
      <el-button @click="visible = false">{{ t('recurring.actions.cancel') }}</el-button>
      <el-button type="primary" :loading="saving" @click="submit">
        {{ t('recurring.actions.save') }}
      </el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, reactive, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { recurringApi } from '@/api/recurring'
import { useCategoryStore } from '@/stores/category'
import { useI18n } from '@/composables/useI18n'
import { assetLabel, localToday } from '@/utils/format'
import { extractErrorMessage } from '@/utils/error-i18n'
import {
  isLiabilityAsset,
  requiresLiabilityAsset,
  supportsAmortization,
} from '@/composables/useRecurringBills'
import type {
  AmortizationPreviewResponse,
  Asset,
  RecurringBill,
  RecurringBillCreateRequest,
} from '@/types'

const props = defineProps<{ assets: Asset[] }>()
const emit = defineEmits<{ (e: 'success'): void }>()

const { t } = useI18n()
const categoryStore = useCategoryStore()

const billTypes = [
  'subscription',
  'recurring_expense',
  'loan',
  'installment',
  'credit_card_bill',
] as const
const frequencies = ['weekly', 'biweekly', 'monthly', 'quarterly', 'semi_annual', 'annual'] as const
const amortMethods = [
  'equal_installment',
  'equal_principal',
  'interest_only',
  'fixed_fee_installment',
] as const

const visible = ref(false)
const saving = ref(false)
const editingId = ref<number | null>(null)
const preview = ref<AmortizationPreviewResponse | null>(null)
const previewLoading = ref(false)
let previewTimer: ReturnType<typeof setTimeout> | null = null

const form = reactive({
  name: '',
  bill_type: 'subscription' as RecurringBill['bill_type'],
  funding_asset_id: undefined as number | undefined,
  liability_asset_id: undefined as number | undefined,
  category_id: undefined as number | undefined,
  currency: 'CNY',
  amount: '100.00',
  remaining_principal: '',
  amortization_method: 'equal_installment',
  annual_rate_pct: '3.60',
  total_periods: 12,
  completed_periods: 0,
  frequency: 'monthly',
  day_of_period: 1,
  statement_day: 0,
  start_date: localToday(),
  lead_days: 3,
  auto_post: false,
  note: '',
})

const fundingAssets = computed(() => props.assets.filter((a) => !isLiabilityAsset(a)))
const liabilityAssets = computed(() => props.assets.filter((a) => isLiabilityAsset(a)))
const expenseCategories = computed(() => categoryStore.expenseCategories)
const needsLiability = computed(() => requiresLiabilityAsset(form.bill_type))
const isAmortized = computed(() => supportsAmortization(form.bill_type))

function onFundingChange(id: number | undefined) {
  const found = props.assets.find((a) => a.id === id)
  if (found?.currency) form.currency = found.currency
}

function onBillTypeChange(bt: RecurringBill['bill_type']) {
  if (bt === 'credit_card_bill') {
    form.auto_post = false
    form.amount = '0.00'
  }
}

let previewReqSeq = 0
let isUnmounted = false
let skipNextPreviewWatch = false

async function runPreview() {
  if (!visible.value || !isAmortized.value || isUnmounted) return
  const principal = Number(form.amount)
  if (!Number.isFinite(principal) || principal <= 0 || form.total_periods < 1) {
    previewReqSeq += 1
    preview.value = null
    previewLoading.value = false
    return
  }
  const reqId = ++previewReqSeq
  previewLoading.value = true
  try {
    const res = await recurringApi.previewAmortization({
      principal: form.amount,
      currency: form.currency,
      amortization_method: form.amortization_method,
      annual_rate_pct: form.annual_rate_pct || '0',
      total_periods: form.total_periods,
      start_date: form.start_date || localToday(),
      frequency: form.frequency,
      day_of_period: form.day_of_period,
    })
    if (isUnmounted || reqId !== previewReqSeq) return
    preview.value = res
  } catch {
    if (isUnmounted || reqId !== previewReqSeq) return
    preview.value = null
  } finally {
    if (!isUnmounted && reqId === previewReqSeq) {
      previewLoading.value = false
    }
  }
}

watch(
  () => [
    visible.value,
    form.bill_type,
    form.amount,
    form.amortization_method,
    form.annual_rate_pct,
    form.total_periods,
    form.frequency,
    form.day_of_period,
    form.start_date,
  ],
  () => {
    if (previewTimer) clearTimeout(previewTimer)
    if (skipNextPreviewWatch) {
      skipNextPreviewWatch = false
      return
    }
    if (!visible.value || !isAmortized.value) {
      previewReqSeq += 1
      preview.value = null
      previewLoading.value = false
      return
    }
    previewTimer = setTimeout(() => {
      void runPreview()
    }, 250)
  },
)

onBeforeUnmount(() => {
  isUnmounted = true
  previewReqSeq += 1
  if (previewTimer) clearTimeout(previewTimer)
})

function open(bill?: RecurringBill) {
  void categoryStore.loadCategories()
  preview.value = null
  if (bill) {
    editingId.value = bill.id
    form.name = bill.name
    form.bill_type = bill.bill_type
    form.funding_asset_id = bill.funding_asset_id
    form.liability_asset_id = bill.liability_asset_id ?? undefined
    form.category_id = bill.category_id ?? undefined
    form.currency = bill.currency || 'CNY'
    form.amount = bill.amount
    form.remaining_principal = bill.remaining_principal || ''
    form.amortization_method = bill.amortization_method || 'equal_installment'
    form.annual_rate_pct = bill.annual_rate_pct || '0'
    form.total_periods = bill.total_periods || 12
    form.completed_periods = bill.completed_periods || 0
    form.frequency = bill.frequency || 'monthly'
    form.day_of_period = bill.day_of_period || 1
    form.statement_day = bill.statement_day || 0
    form.start_date = bill.start_date || localToday()
    form.lead_days = bill.lead_days ?? 3
    form.auto_post = bill.bill_type === 'credit_card_bill' ? false : Boolean(bill.auto_post)
    form.note = bill.note || ''
  } else {
    editingId.value = null
    form.name = ''
    form.bill_type = 'subscription'
    form.funding_asset_id = fundingAssets.value[0]?.id
    form.liability_asset_id = liabilityAssets.value[0]?.id
    form.category_id = expenseCategories.value[0]?.id
    form.currency = fundingAssets.value[0]?.currency || 'CNY'
    form.amount = '100.00'
    form.remaining_principal = ''
    form.amortization_method = 'equal_installment'
    form.annual_rate_pct = '3.60'
    form.total_periods = 12
    form.completed_periods = 0
    form.frequency = 'monthly'
    form.day_of_period = 1
    form.statement_day = 0
    form.start_date = localToday()
    form.lead_days = 3
    form.auto_post = false
    form.note = ''
  }
  if (previewTimer) {
    clearTimeout(previewTimer)
    previewTimer = null
  }
  skipNextPreviewWatch = supportsAmortization(form.bill_type)
  visible.value = true
  if (supportsAmortization(form.bill_type)) void runPreview()
}

async function submit() {
  if (
    !form.name.trim() ||
    !form.funding_asset_id ||
    (needsLiability.value && !form.liability_asset_id)
  ) {
    ElMessage.warning(t('recurring.form.validationRequired'))
    return
  }
  saving.value = true
  try {
    const payload: RecurringBillCreateRequest = {
      name: form.name.trim(),
      bill_type: form.bill_type,
      funding_asset_id: form.funding_asset_id,
      liability_asset_id: needsLiability.value ? form.liability_asset_id : undefined,
      category_id: !needsLiability.value ? form.category_id : undefined,
      currency: form.currency,
      amount: form.amount,
      remaining_principal:
        isAmortized.value && form.remaining_principal.trim()
          ? form.remaining_principal.trim()
          : undefined,
      amortization_method: isAmortized.value ? form.amortization_method : 'none',
      annual_rate_pct: isAmortized.value ? form.annual_rate_pct || '0' : '0',
      total_periods: isAmortized.value ? form.total_periods : 0,
      completed_periods: isAmortized.value ? form.completed_periods : 0,
      frequency: form.frequency,
      day_of_period: form.day_of_period,
      statement_day: form.bill_type === 'credit_card_bill' ? form.statement_day : 0,
      start_date: form.start_date,
      lead_days: form.lead_days,
      auto_post: form.bill_type === 'credit_card_bill' ? false : form.auto_post,
      note: form.note,
    }
    if (editingId.value) {
      await recurringApi.updateBill(editingId.value, payload)
      ElMessage.success(t('recurring.messages.updated'))
    } else {
      await recurringApi.createBill(payload)
      ElMessage.success(t('recurring.messages.created'))
    }
    visible.value = false
    emit('success')
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, t('recurring.messages.saveFailed')))
  } finally {
    saving.value = false
  }
}

defineExpose({ open })
</script>

<style scoped>
.hint-text {
  font-size: 12px;
  color: var(--el-text-color-secondary);
  margin-top: 4px;
  line-height: 1.4;
}

.preview-panel {
  margin-top: 12px;
  padding: 12px;
  border-radius: var(--mf-radius-md);
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
}

.preview-title {
  font-size: 13px;
  font-weight: 600;
  margin-bottom: 10px;
}

.preview-summary {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 8px;
  margin-bottom: 10px;
}

.pv-stat {
  display: flex;
  flex-direction: column;
  gap: 2px;
  font-size: 12px;
  color: var(--el-text-color-secondary);
}

.pv-stat strong {
  font-family: monospace;
  font-size: 14px;
  color: var(--mf-text-main);
}
</style>
