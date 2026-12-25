<template>
  <el-drawer v-model="visible" direction="btt" size="88%" :with-header="false" class="mobile-sheet">
    <div class="sheet-head">
      <strong>{{
        record
          ? t('viewsMobileCore.mobileComponents.transactionSheet.editTitle')
          : t('viewsMobileCore.mobileComponents.transactionSheet.addTitle')
      }}</strong>
      <el-button text @click="visible = false">{{
        t('viewsMobileCore.mobileComponents.common.close')
      }}</el-button>
    </div>
    <el-form label-position="top" class="sheet-form">
      <el-form-item
        :label="
          isTransferOut
            ? t('viewsMobileCore.mobileComponents.transactionSheet.fromAssetLabel')
            : t('viewsMobileCore.mobileComponents.transactionSheet.assetLabel')
        "
      >
        <el-cascader
          :model-value="form.asset_id"
          :options="targetAssetCascaderOptions as unknown as CascaderOption[]"
          :props="{
            emitPath: false,
            value: 'value',
            label: 'label',
            children: 'children',
            disabled: 'disabled',
          }"
          filterable
          clearable
          separator=" / "
          :placeholder="
            isTransferOut
              ? t('viewsMobileCore.mobileComponents.transactionSheet.fromAssetPlaceholder')
              : t('viewsMobileCore.mobileComponents.transactionSheet.assetPlaceholder')
          "
          style="width: 100%"
          @update:model-value="form.asset_id = normalizeAssetId($event)"
        />
      </el-form-item>
      <el-form-item
        v-if="!isCorporateActionType(form.transaction_type)"
        :label="
          isTransferOut
            ? t('viewsMobileCore.mobileComponents.transactionSheet.toAssetLabel')
            : t('viewsMobileCore.mobileComponents.transactionSheet.linkedAssetLabel')
        "
      >
        <el-cascader
          :model-value="form.linked_asset_id"
          :options="linkedAssetCascaderOptions as unknown as CascaderOption[]"
          :props="{
            emitPath: false,
            value: 'value',
            label: 'label',
            children: 'children',
            disabled: 'disabled',
          }"
          filterable
          clearable
          separator=" / "
          :placeholder="
            isTransferOut
              ? t('viewsMobileCore.mobileComponents.transactionSheet.toAssetPlaceholder')
              : t('viewsMobileCore.mobileComponents.transactionSheet.linkedAssetPlaceholder')
          "
          style="width: 100%"
          @update:model-value="form.linked_asset_id = normalizeAssetId($event)"
        />
      </el-form-item>
      <el-alert
        v-if="overdraftPreview?.willOverdraft"
        type="warning"
        :closable="false"
        show-icon
        class="overdraft-alert"
        style="margin-bottom: 12px"
      >
        <template #title>{{
          t('viewsMobileCore.mobileComponents.transactionSheet.overdraftAlertTitle', {
            balance: formatCurrency(overdraftPreview.projectedBalance, overdraftPreview.currency),
          })
        }}</template>
        <div class="opening-sheet-hint">
          {{
            t('viewsMobileCore.mobileComponents.transactionSheet.overdraftAlertDesc', {
              current: formatCurrency(overdraftPreview.currentBalance, overdraftPreview.currency),
              debit: formatCurrency(overdraftPreview.requiredDebit, overdraftPreview.currency),
            })
          }}
        </div>
      </el-alert>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.transactionSheet.typeLabel')">
        <el-select v-model="form.transaction_type" style="width: 100%">
          <el-option
            v-for="tOpt in typeOptions"
            :key="tOpt.value"
            :label="tOpt.label"
            :value="tOpt.value"
          />
        </el-select>
      </el-form-item>
      <el-form-item
        v-if="form.transaction_type === 'buy'"
        :label="t('viewsMobileCore.mobileComponents.transactionSheet.openingLabel')"
      >
        <div class="opening-sheet-row">
          <el-switch v-model="form.is_opening" />
          <span class="opening-sheet-hint">{{
            t('viewsMobileCore.mobileComponents.transactionSheet.openingHint')
          }}</span>
        </div>
      </el-form-item>
      <el-alert
        v-if="showMobileDeviationAlert"
        type="warning"
        :closable="false"
        show-icon
        style="margin-bottom: 12px"
      >
        <template #title>{{
          t('viewsMobileCore.mobileComponents.transactionSheet.deviationAlertTitle')
        }}</template>
        <el-button size="small" type="warning" plain @click="form.is_opening = true">
          {{ t('viewsMobileCore.mobileComponents.transactionSheet.setOpeningBtn') }}
        </el-button>
      </el-alert>
      <el-form-item
        v-if="!allowsZeroAmountType(form.transaction_type)"
        :label="t('viewsMobileCore.mobileComponents.transactionSheet.amountLabel')"
      >
        <el-input-number
          v-model="form.amount"
          :precision="2"
          :step="1"
          :min="0"
          style="width: 100%"
        />
      </el-form-item>
      <el-form-item
        v-if="!isTransferOut"
        :label="t('viewsMobileCore.mobileComponents.transactionSheet.categoryLabel')"
      >
        <el-select
          v-model="form.category_id"
          filterable
          clearable
          :placeholder="t('viewsMobileCore.mobileComponents.common.optional')"
          style="width: 100%"
        >
          <el-option v-for="c in categories" :key="c.id" :label="c.name" :value="Number(c.id)" />
        </el-select>
      </el-form-item>
      <el-form-item
        v-if="!isTransferOut && !allowsZeroAmountType(form.transaction_type)"
        :label="t('viewsMobileCore.mobileComponents.transactionSheet.priceLabel')"
      >
        <el-input-number
          v-model="form.price_per_unit"
          :precision="4"
          :step="0.01"
          style="width: 100%"
        />
      </el-form-item>
      <el-form-item v-if="!isTransferOut" :label="quantityFieldLabel">
        <el-input-number v-model="form.quantity" :precision="4" :step="1" style="width: 100%" />
      </el-form-item>
      <el-form-item
        v-if="form.transaction_type === 'buy' || form.transaction_type === 'sell'"
        :label="t('viewsMobileCore.mobileComponents.transactionSheet.feeLabel')"
      >
        <el-input-number v-model="form.fee" :precision="2" :step="1" :min="0" style="width: 100%" />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.currencyLabel')">
        <el-input
          v-model="form.currency"
          :placeholder="t('viewsMobileCore.mobileComponents.common.optional')"
        />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.transactionSheet.dateLabel')">
        <el-date-picker
          v-model="form.transaction_date"
          type="datetime"
          value-format="YYYY-MM-DD HH:mm:ss"
          :editable="false"
          style="width: 100%"
        />
      </el-form-item>
      <el-form-item
        v-if="!isTransferOut"
        :label="t('viewsMobileCore.mobileComponents.transactionSheet.directionLabel')"
      >
        <el-radio-group v-model="form.source_type">
          <el-radio-button value="">{{
            t('viewsMobileCore.mobileComponents.transactionSheet.directionAuto')
          }}</el-radio-button>
          <el-radio-button value="income">{{
            t('viewsMobileCore.mobileComponents.transactionSheet.directionIncome')
          }}</el-radio-button>
          <el-radio-button value="expense">{{
            t('viewsMobileCore.mobileComponents.transactionSheet.directionExpense')
          }}</el-radio-button>
        </el-radio-group>
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.noteLabel')">
        <el-input
          v-model="form.note"
          :placeholder="t('viewsMobileCore.mobileComponents.common.optional')"
        />
      </el-form-item>
    </el-form>
    <el-button type="primary" size="large" :loading="saving" class="save-btn" @click="save">{{
      t('common.save')
    }}</el-button>
  </el-drawer>
</template>

<script setup lang="ts">
import { computed, reactive, ref, watch } from 'vue'
import { getActivePinia } from 'pinia'
import { ElMessage, ElMessageBox, type CascaderOption } from 'element-plus'
import { useI18n } from '@/composables/useI18n'
import { useMarketStore } from '@/stores/market'
import { maskAmountText } from '@/stores/display-settings'
import { offlineApi } from '@/utils/offline-http'
import { extractErrorMessage } from '@/utils/error-i18n'
import { emitDataUpdated } from '@/utils/data-events'
import { isTransferableAsset, submitMobileTransfer } from '@/utils/mobile-transfer'
import { buildAssetCascaderOptions, formatAssetLeafBase } from '@/utils/asset-cascader'
import { isOpeningPriceDeviation } from '@/utils/daily-pnl-display'
import { computeBuyOverdraftPreview } from '@/utils/transaction-overdraft'
import { buildTransactionRequestPayload } from '@/utils/transaction-payload'
import { formatCurrency, localNow, normalizeDateTime } from '@/utils/format'
import {
  TRANSACTION_TYPES,
  allowsZeroAmountType,
  isCorporateActionType,
} from '@/utils/transaction-types'
import type { Transaction, Asset, Category, TransactionType } from '@/types'

const { t } = useI18n()
const props = defineProps<{
  modelValue: boolean
  record?: Transaction | null
  assets: Asset[]
  categories: Category[]
}>()
const emit = defineEmits<{ (e: 'update:modelValue', v: boolean): void; (e: 'saved'): void }>()

const visible = computed({
  get: () => props.modelValue,
  set: (v: boolean) => emit('update:modelValue', v),
})
const saving = ref(false)
const typeOptions = computed(() =>
  TRANSACTION_TYPES.filter(({ value }) => {
    if (!props.record) return value !== 'transfer_in'
    if (value === 'transfer_out' || value === 'transfer_in') {
      return value === props.record.transaction_type
    }
    return true
  }).map(({ value }) => ({ value, label: t(`transactions.types.${value}`) })),
)

const assetCategoryList = computed(() => {
  const assetCats = props.categories.filter(
    (c) => c.type === 'asset' || (!c.type && Boolean(c.asset_type)),
  )
  return assetCats.length > 0 ? assetCats : props.categories
})

function formatMobileAssetLeaf(a: Asset): string {
  const valText = maskAmountText(formatCurrency(Number(a.current_value || 0), a.currency))
  return `${formatAssetLeafBase(a)} (${valText})`
}

const candidateAssets = computed(() =>
  isTransferOut.value ? props.assets.filter(isTransferableAsset) : props.assets,
)

const targetAssetCascaderOptions = computed(() =>
  buildAssetCascaderOptions({
    assets: candidateAssets.value,
    categories: assetCategoryList.value,
    formatAssetLabel: formatMobileAssetLeaf,
  }),
)

const linkedAssetCascaderOptions = computed(() =>
  buildAssetCascaderOptions({
    assets: candidateAssets.value,
    categories: assetCategoryList.value,
    isAssetDisabled: (a) => Number(a.id) === Number(form.asset_id),
    formatAssetLabel: formatMobileAssetLeaf,
  }),
)

function normalizeAssetId(val: unknown): number | null {
  if (val == null || val === '') return null
  const n = Number(val)
  return Number.isFinite(n) ? n : null
}

const quantityFieldLabel = computed(() => {
  if (form.transaction_type === 'split')
    return t('viewsMobileCore.mobileComponents.transactionSheet.splitRatioLabel')
  if (form.transaction_type === 'reverse_split')
    return t('viewsMobileCore.mobileComponents.transactionSheet.reverseSplitRatioLabel')
  if (form.transaction_type === 'stock_dividend')
    return t('viewsMobileCore.mobileComponents.transactionSheet.stockDividendQtyLabel')
  return t('viewsMobileCore.mobileComponents.transactionSheet.quantityLabel')
})

function makeForm() {
  return {
    asset_id: null as number | null,
    linked_asset_id: null as number | null,
    category_id: null as number | null,
    transaction_type: 'deposit' as TransactionType,
    amount: 0,
    price_per_unit: 0,
    quantity: 0,
    fee: 0,
    currency: '',
    transaction_date: localNow(),
    source_type: '' as 'income' | 'expense' | '',
    is_opening: false,
    note: '',
  }
}
const form = reactive(makeForm())

const isTransferOut = computed(() => form.transaction_type === 'transfer_out')

const showMobileDeviationAlert = computed(() => {
  if (form.transaction_type !== 'buy' || form.is_opening) return false
  const asset = props.assets.find((a) => Number(a.id) === Number(form.asset_id))
  return isOpeningPriceDeviation(form.price_per_unit, asset?.net_value)
})

const overdraftPreview = computed(() => {
  const linked =
    form.linked_asset_id == null
      ? null
      : props.assets.find((a) => Number(a.id) === Number(form.linked_asset_id))
  return computeBuyOverdraftPreview({
    transactionType: form.transaction_type,
    linkedAsset: linked ?? null,
    amount: form.amount,
    fee: form.fee,
    currency: form.currency || linked?.currency || 'CNY',
    rates: getActivePinia() ? useMarketStore().rates : {},
    editingRecord: props.record ?? null,
  })
})

const isTradeType = (t: TransactionType) => t === 'buy' || t === 'sell'

watch(
  () => form.transaction_type,
  (next) => {
    if (!isTradeType(next)) {
      form.fee = 0
    }
    if (next === 'transfer_out') {
      if (form.asset_id != null) {
        const picked = props.assets.find((a) => Number(a.id) === Number(form.asset_id))
        if (picked && !isTransferableAsset(picked)) form.asset_id = null
      }
      if (form.linked_asset_id != null) {
        const pickedLinked = props.assets.find((a) => Number(a.id) === Number(form.linked_asset_id))
        if (
          (pickedLinked && !isTransferableAsset(pickedLinked)) ||
          Number(form.linked_asset_id) === Number(form.asset_id)
        ) {
          form.linked_asset_id = null
        }
      }
    }
  },
)

watch(
  () => props.modelValue,
  (open) => {
    if (!open) return
    Object.assign(form, makeForm())
    const r = props.record
    if (!r) return
    form.asset_id = Number(r.asset_id)
    form.linked_asset_id = r.linked_asset_id == null ? null : Number(r.linked_asset_id)
    form.category_id = r.category_id == null ? null : Number(r.category_id)
    form.transaction_type = r.transaction_type
    form.amount = Number(r.amount)
    form.price_per_unit = Number(r.price_per_unit ?? 0)
    form.quantity = Number(r.quantity ?? 0)
    form.fee = isTradeType(r.transaction_type) ? Number(r.fee ?? 0) : 0
    form.currency = r.currency ?? ''
    form.transaction_date = normalizeDateTime(r.transaction_date, localNow())
    form.is_opening = Boolean(r.is_opening)
    form.note = r.note ?? ''
  },
)

async function save() {
  if (saving.value) return
  if (!form.asset_id) {
    ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.assetRequired'))
    return
  }
  const zeroAmt = allowsZeroAmountType(form.transaction_type)
  if (form.transaction_type === 'split' || form.transaction_type === 'reverse_split') {
    if (!form.quantity || form.quantity <= 1) {
      ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.splitRatioInvalid'))
      return
    }
  } else if (form.transaction_type === 'stock_dividend') {
    if (!form.quantity || form.quantity <= 0) {
      ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.stockDividendInvalid'))
      return
    }
  } else if (form.transaction_type === 'drip') {
    if (!form.quantity || form.quantity <= 0 || !form.price_per_unit || form.price_per_unit <= 0) {
      ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.dripInvalid'))
      return
    }
    if (!form.amount || form.amount <= 0) {
      form.amount = Number((form.quantity * form.price_per_unit).toFixed(2))
    }
  } else if (!form.amount || form.amount <= 0) {
    ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.amountInvalid'))
    return
  }
  if (!form.transaction_date) {
    ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.dateRequired'))
    return
  }
  if (isTransferOut.value) {
    if (!form.linked_asset_id) {
      ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.linkedAssetRequired'))
      return
    }
    if (Number(form.linked_asset_id) === Number(form.asset_id)) {
      ElMessage.warning(t('viewsMobileCore.mobileComponents.transactionSheet.sameAccountWarning'))
      return
    }
  }
  let allowOverdraft = false
  if (overdraftPreview.value?.willOverdraft) {
    const ov = overdraftPreview.value
    try {
      await ElMessageBox.confirm(
        t('viewsMobileCore.mobileComponents.transactionSheet.overdraftConfirmMessage', {
          name: ov.assetName,
          current: formatCurrency(ov.currentBalance, ov.currency),
          debit: formatCurrency(ov.requiredDebit, ov.currency),
          balance: formatCurrency(ov.projectedBalance, ov.currency),
        }),
        t('viewsMobileCore.mobileComponents.transactionSheet.overdraftConfirmTitle'),
        {
          confirmButtonText: t(
            'viewsMobileCore.mobileComponents.transactionSheet.overdraftConfirmBtn',
          ),
          cancelButtonText: t('common.cancel'),
          type: 'warning',
        },
      )
      allowOverdraft = true
    } catch {
      return
    }
  }
  const payload = buildTransactionRequestPayload(
    {
      asset_id: form.asset_id,
      linked_asset_id: form.linked_asset_id,
      transaction_type: form.transaction_type,
      amount: zeroAmt ? 0 : Number(form.amount || 0),
      quantity: Number(form.quantity || 0),
      price_per_unit: zeroAmt ? 0 : Number(form.price_per_unit || 0),
      fee: isTradeType(form.transaction_type) ? Number(form.fee || 0) : 0,
      transaction_date: form.transaction_date,
      note: form.note ?? '',
      category_id: form.category_id,
      currency: form.currency || '',
      is_opening: Boolean(form.is_opening),
    },
    Boolean(props.record),
    allowOverdraft,
  ) as unknown as Record<string, unknown>
  if (form.source_type) payload.source_type = form.source_type
  // 注意：不写入 direction，本地列由服务端根据 transaction_type 回填
  saving.value = true
  try {
    if (!props.record && isTransferOut.value) {
      const selectedAsset = props.assets.find((a) => Number(a.id) === Number(form.asset_id))
      const currency = selectedAsset?.currency || 'CNY'
      await submitMobileTransfer({
        from_asset_id: Number(form.asset_id),
        to_asset_id: Number(form.linked_asset_id),
        amount: Number(form.amount),
        currency,
        transfer_date: form.transaction_date,
        note: form.note.trim() || t('viewsMobileCore.expenseQuickSheet.defaultTransferNote'),
      })
      emitDataUpdated(['transactions', 'assets', 'reports'], 'quick-record')
    } else if (props.record) {
      await offlineApi.put(`/transactions/${props.record.id}`, payload)
    } else {
      await offlineApi.post('/transactions', payload)
    }
    emit('saved')
    visible.value = false
  } catch (err: unknown) {
    ElMessage.error(
      extractErrorMessage(err, t('viewsMobileCore.mobileComponents.common.saveFailed')),
    )
  } finally {
    saving.value = false
  }
}
</script>

<style scoped>
.sheet-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 4px 0 8px;
}
.sheet-form {
  padding-top: 8px;
}
.save-btn {
  width: 100%;
  margin-top: 8px;
}
.opening-sheet-row {
  display: flex;
  align-items: center;
  gap: 10px;
}
.opening-sheet-hint {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}
</style>
