<template>
  <el-dialog
    v-model="visible"
    :title="t('recurring.confirmDialog.title')"
    width="480px"
    class="premium-dialog"
    destroy-on-close
  >
    <div v-if="occurrence">
      <el-descriptions :column="1" border size="small">
        <el-descriptions-item :label="t('recurring.confirmDialog.billName')">
          {{ occurrence.bill_name || `#${occurrence.bill_id}` }}
        </el-descriptions-item>
        <el-descriptions-item :label="t('recurring.confirmDialog.periodDate')">
          {{ occurrence.period_date }}
        </el-descriptions-item>
        <el-descriptions-item :label="t('recurring.confirmDialog.plannedTotal')">
          <strong class="mf-amount-mask">
            {{ occurrence.currency || 'CNY' }} {{ occurrence.total_amount }}
          </strong>
        </el-descriptions-item>
      </el-descriptions>

      <el-form label-width="110px" style="margin-top: 16px">
        <el-form-item :label="t('recurring.confirmDialog.actualDate')">
          <el-date-picker
            v-model="form.actual_date"
            type="date"
            value-format="YYYY-MM-DD"
            style="width: 100%"
          />
        </el-form-item>
        <el-form-item :label="t('recurring.confirmDialog.actualPrincipal')">
          <el-input v-model="form.actual_principal" />
        </el-form-item>
        <el-form-item :label="t('recurring.confirmDialog.actualInterest')">
          <el-input v-model="form.actual_interest" />
        </el-form-item>
        <el-form-item :label="t('recurring.confirmDialog.actualFee')">
          <el-input v-model="form.actual_fee" />
        </el-form-item>
        <el-form-item :label="t('recurring.confirmDialog.fundingAsset')">
          <el-select v-model="form.funding_asset_id" filterable style="width: 100%">
            <el-option
              v-for="a in fundingAssets"
              :key="a.id"
              :label="`${assetLabel(a)} (${a.currency})`"
              :value="a.id"
            />
          </el-select>
        </el-form-item>
        <el-form-item :label="t('recurring.confirmDialog.actualTotalPreview')">
          <strong class="mf-amount-mask">
            {{ occurrence.currency || 'CNY' }} {{ actualTotalPreview }}
          </strong>
        </el-form-item>
        <el-form-item :label="t('recurring.confirmDialog.note')">
          <el-input v-model="form.note" />
        </el-form-item>
      </el-form>
    </div>

    <template #footer>
      <el-button @click="visible = false">{{ t('recurring.actions.cancel') }}</el-button>
      <el-button type="primary" :loading="submitting" @click="submit">
        {{ t('recurring.confirmDialog.submitBtn') }}
      </el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, reactive, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { recurringApi } from '@/api/recurring'
import { useI18n } from '@/composables/useI18n'
import { assetLabel, localToday } from '@/utils/format'
import { extractErrorMessage } from '@/utils/error-i18n'
import { isLiabilityAsset } from '@/composables/useRecurringBills'
import type { Asset, RecurringOccurrence } from '@/types'

const props = defineProps<{ assets: Asset[] }>()
const emit = defineEmits<{ (e: 'success'): void }>()

const { t } = useI18n()

const visible = ref(false)
const submitting = ref(false)
const occurrence = ref<RecurringOccurrence | null>(null)

const form = reactive({
  actual_date: localToday(),
  actual_principal: '0.00',
  actual_interest: '0.00',
  actual_fee: '0.00',
  funding_asset_id: undefined as number | undefined,
  note: '',
})

const fundingAssets = computed(() => props.assets.filter((a) => !isLiabilityAsset(a)))

const actualTotalPreview = computed(() => {
  const sum =
    (Number(form.actual_principal) || 0) +
    (Number(form.actual_interest) || 0) +
    (Number(form.actual_fee) || 0)
  return sum.toFixed(2)
})

function open(occ: RecurringOccurrence) {
  occurrence.value = occ
  form.actual_date = localToday()
  form.actual_principal = occ.principal_amount || occ.total_amount || '0.00'
  form.actual_interest = occ.interest_amount || '0.00'
  form.actual_fee = occ.fee_amount || '0.00'
  form.funding_asset_id = occ.funding_asset_id || fundingAssets.value[0]?.id
  form.note = ''
  visible.value = true
}

async function submit() {
  if (!occurrence.value) return
  submitting.value = true
  try {
    await recurringApi.confirmOccurrence(occurrence.value.id, {
      actual_date: form.actual_date,
      actual_principal: form.actual_principal,
      actual_interest: form.actual_interest,
      actual_fee: form.actual_fee,
      funding_asset_id: form.funding_asset_id,
      note: form.note || undefined,
    })
    ElMessage.success(t('recurring.messages.confirmed'))
    visible.value = false
    emit('success')
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, t('recurring.messages.confirmFailed')))
  } finally {
    submitting.value = false
  }
}

defineExpose({ open })
</script>
