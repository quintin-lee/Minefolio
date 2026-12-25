<template>
  <el-drawer v-model="visible" direction="btt" size="75%" :with-header="false" class="quick-sheet">
    <div class="sheet-body">
      <div class="sheet-header-actions">
        <div class="type-switch">
          <el-radio-group v-model="form.expense_type">
            <el-radio-button value="expense">{{
              t('viewsMobileCore.expenseQuickSheet.expenseType')
            }}</el-radio-button>
            <el-radio-button value="income">{{
              t('viewsMobileCore.expenseQuickSheet.incomeType')
            }}</el-radio-button>
            <el-radio-button v-if="!props.record" value="transfer">{{
              t('viewsMobileCore.expenseQuickSheet.transferType')
            }}</el-radio-button>
          </el-radio-group>
        </div>
        <el-button
          v-if="!isTransferMode"
          type="primary"
          plain
          :loading="scanning"
          class="ocr-btn"
          @click="triggerFilePick"
        >
          <Icon icon="ph:camera-bold" class="ocr-icon" />
          {{ t('viewsMobileCore.expenseQuickSheet.ocrScanBtn') }}
        </el-button>
        <input
          v-if="!isTransferMode"
          ref="fileInputRef"
          type="file"
          accept="image/*"
          capture="environment"
          style="display: none"
          @change="onFileSelected"
        />
      </div>

      <div class="amount-input">
        <span class="currency">{{ selectedCurrencySymbol }}</span>
        <input
          ref="amountRef"
          v-model="form.amount"
          type="text"
          inputmode="decimal"
          placeholder="0.00"
          class="amount-field"
        />
      </div>

      <el-form label-position="top">
        <el-form-item
          v-if="!isTransferMode"
          :label="t('viewsMobileCore.expenseQuickSheet.categoryLabel')"
        >
          <el-cascader
            v-model="form.category_id"
            :options="categoryTree as unknown as CascaderOption[]"
            :props="{
              checkStrictly: true,
              emitPath: false,
              value: 'id',
              label: 'name',
              children: 'children',
            }"
            :placeholder="t('viewsMobileCore.expenseQuickSheet.categoryPlaceholder')"
            style="width: 100%"
            clearable
            filterable
          />
        </el-form-item>
        <el-form-item
          :label="
            isTransferMode
              ? t('viewsMobileCore.expenseQuickSheet.fromAssetLabel')
              : t('viewsMobileCore.expenseQuickSheet.assetLabel')
          "
        >
          <el-select
            v-model="form.asset_id"
            filterable
            :placeholder="
              isTransferMode
                ? t('viewsMobileCore.expenseQuickSheet.fromAssetPlaceholder')
                : t('viewsMobileCore.expenseQuickSheet.assetPlaceholder')
            "
            style="width: 100%"
          >
            <el-option
              v-for="a in selectableAssets"
              :key="a.id"
              :label="assetLabel(a)"
              :value="Number(a.id)"
            />
          </el-select>
        </el-form-item>
        <el-form-item
          v-if="isTransferMode"
          :label="t('viewsMobileCore.expenseQuickSheet.toAssetLabel')"
        >
          <el-select
            v-model="form.target_asset_id"
            filterable
            :placeholder="t('viewsMobileCore.expenseQuickSheet.toAssetPlaceholder')"
            style="width: 100%"
          >
            <el-option
              v-for="a in selectableAssets"
              :key="a.id"
              :label="assetLabel(a)"
              :value="Number(a.id)"
              :disabled="Number(a.id) === Number(form.asset_id)"
            />
          </el-select>
        </el-form-item>
        <el-form-item :label="t('viewsMobileCore.expenseQuickSheet.dateLabel')">
          <el-date-picker
            v-model="form.expense_date"
            type="datetime"
            value-format="YYYY-MM-DD HH:mm:ss"
            :editable="false"
            style="width: 100%"
          />
        </el-form-item>
        <el-form-item :label="t('viewsMobileCore.expenseQuickSheet.noteLabel')">
          <el-input
            v-model="form.note"
            :placeholder="
              isTransferMode
                ? t('viewsMobileCore.expenseQuickSheet.transferNotePlaceholder')
                : t('viewsMobileCore.expenseQuickSheet.notePlaceholder')
            "
          />
        </el-form-item>
        <el-form-item
          v-if="!isTransferMode"
          :label="t('viewsMobileCore.expenseQuickSheet.tagsLabel')"
        >
          <TagPicker ref="tagPickerRef" v-model="form.tags" size="default" />
        </el-form-item>
      </el-form>

      <el-button type="primary" size="large" :loading="saving" class="save-btn" @click="save">{{
        t('viewsMobileCore.expenseQuickSheet.saveBtn')
      }}</el-button>
    </div>
  </el-drawer>
</template>

<script setup lang="ts">
import { ref, reactive, computed, onMounted, onBeforeUnmount, nextTick, watch } from 'vue'
import { ElMessage, type CascaderOption } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useCategoryStore } from '@/stores/category'
import { useLedgerStore } from '@/stores/ledger'
import { assetsApi } from '@/api/assets'
import { offlineApi } from '@/utils/offline-http'
import { receiptsApi } from '@/api/receipts'
import { query, rowsFrom } from '@/db/local'
import { localNow, assetLabel, normalizeDateTime } from '@/utils/format'
import { prepareCategoryTree, isIdInTree, findCategoryByName } from '@/utils/category-tree'
import { extractErrorMessage } from '@/utils/error-i18n'
import { emitDataUpdated } from '@/utils/data-events'
import { isTransferableAsset, submitMobileTransfer } from '@/utils/mobile-transfer'
import { useI18n } from '@/composables/useI18n'
import TagPicker, { type PickedTag } from '@/components/TagPicker.vue'
import type { DailyExpense, Category, Asset } from '@/types'

const { t } = useI18n()

const props = defineProps<{
  modelValue?: boolean
  record?: DailyExpense | null
  initialType?: 'expense' | 'income' | 'transfer'
}>()
const emit = defineEmits<{ (e: 'saved'): void; (e: 'update:modelValue', v: boolean): void }>()

const visible = computed({
  get: () => props.modelValue ?? false,
  set: (v: boolean) => emit('update:modelValue', v),
})
const amountRef = ref<HTMLInputElement | null>(null)
const fileInputRef = ref<HTMLInputElement | null>(null)
const tagPickerRef = ref<InstanceType<typeof TagPicker> | null>(null)
const saving = ref(false)
const scanning = ref(false)
const offlineCategories = ref<Category[]>([])
const assets = ref<Asset[]>([])
const categoryStore = useCategoryStore()
const ledgerStore = useLedgerStore()

const form = reactive({
  expense_type: 'expense' as 'income' | 'expense' | 'transfer',
  category_id: null as number | null,
  asset_id: null as number | null,
  target_asset_id: null as number | null,
  amount: '' as string | number,
  expense_date: localNow(),
  note: '',
  tags: [] as PickedTag[],
})

const isTransferMode = computed(() => form.expense_type === 'transfer')

const selectableAssets = computed(() =>
  isTransferMode.value ? assets.value.filter(isTransferableAsset) : assets.value,
)

const rawCategories = computed<Category[]>(() => {
  if (categoryStore.incomeExpenseCategories.length > 0) {
    return categoryStore.incomeExpenseCategories
  }
  return offlineCategories.value
})

const categoryTree = computed(() => {
  if (form.expense_type === 'transfer') return []
  return prepareCategoryTree(rawCategories.value, form.expense_type)
})

const CURRENCY_SYMBOLS: Record<string, string> = {
  CNY: '¥',
  JPY: '¥',
  USD: '$',
  EUR: '€',
  GBP: '£',
  HKD: 'HK$',
}

const selectedCurrencySymbol = computed(() => {
  const cur = assets.value.find((a) => Number(a.id) === Number(form.asset_id))?.currency || 'CNY'
  return CURRENCY_SYMBOLS[cur] || `${cur} `
})

watch(
  () => form.expense_type,
  (newType, oldType) => {
    if (oldType !== undefined && newType !== oldType) {
      if (newType === 'transfer') {
        form.category_id = null
        form.target_asset_id = null
        if (form.asset_id != null) {
          const picked = assets.value.find((a) => Number(a.id) === Number(form.asset_id))
          if (picked && !isTransferableAsset(picked)) {
            form.asset_id = null
          }
        }
      } else if (form.category_id && !isIdInTree(categoryTree.value, form.category_id)) {
        form.category_id = null
      }
    }
  },
)

watch(
  () => form.asset_id,
  (newAssetId) => {
    if (
      newAssetId != null &&
      form.target_asset_id != null &&
      Number(form.target_asset_id) === Number(newAssetId)
    ) {
      form.target_asset_id = null
    }
  },
)

function triggerFilePick() {
  fileInputRef.value?.click()
}

let activeScanReader: FileReader | null = null
let activeScanAbort: AbortController | null = null
let scanSeq = 0
let isUnmounted = false

function cancelActiveScan() {
  scanSeq += 1
  activeScanReader?.abort()
  activeScanReader = null
  activeScanAbort?.abort()
  activeScanAbort = null
  scanning.value = false
}

onBeforeUnmount(() => {
  isUnmounted = true
  cancelActiveScan()
})

async function onFileSelected(e: Event) {
  const file = (e.target as HTMLInputElement).files?.[0]
  if (!file) return
  if (!file.type.startsWith('image/')) {
    ElMessage.warning(t('viewsMobileCore.expenseQuickSheet.selectReceiptWarning'))
    if (fileInputRef.value) fileInputRef.value.value = ''
    return
  }

  cancelActiveScan()
  const mySeq = scanSeq
  scanning.value = true
  const reader = new FileReader()
  activeScanReader = reader
  reader.onload = async () => {
    if (isUnmounted || mySeq !== scanSeq || activeScanReader !== reader) return
    activeScanReader = null
    const base64 = reader.result as string
    const abortCtrl = typeof AbortController !== 'undefined' ? new AbortController() : null
    activeScanAbort = abortCtrl
    try {
      const res = await receiptsApi.scan(
        { image: base64 },
        abortCtrl ? { signal: abortCtrl.signal } : undefined,
      )
      if (isUnmounted || mySeq !== scanSeq) return
      if (res) {
        if (res.amount > 0) form.amount = res.amount
        if (res.date) form.expense_date = normalizeDateTime(res.date, localNow())
        if (res.type) form.expense_type = res.type
        if (res.category_id && isIdInTree(categoryTree.value, Number(res.category_id))) {
          form.category_id = Number(res.category_id)
        } else if (res.category_name) {
          const matched = findCategoryByName(categoryTree.value, res.category_name)
          if (matched) form.category_id = Number(matched.id)
        }
        const noteParts = [res.counterparty, res.description].filter(Boolean)
        if (noteParts.length > 0) {
          form.note = noteParts.join(' - ')
        }
        ElMessage.success(
          t('viewsMobileCore.expenseQuickSheet.scanSuccess', { amount: res.amount || 0 }),
        )
      }
    } catch (err: unknown) {
      if (isUnmounted || mySeq !== scanSeq || abortCtrl?.signal.aborted) return
      ElMessage.error(extractErrorMessage(err, t('viewsMobileCore.expenseQuickSheet.scanFailed')))
    } finally {
      if (activeScanAbort === abortCtrl) activeScanAbort = null
      if (!isUnmounted && mySeq === scanSeq) {
        scanning.value = false
        if (fileInputRef.value) fileInputRef.value.value = ''
      }
    }
  }
  reader.onerror = () => {
    if (activeScanReader !== reader) return
    activeScanReader = null
    scanning.value = false
    if (fileInputRef.value) fileInputRef.value.value = ''
    ElMessage.error(t('viewsMobileCore.expenseQuickSheet.readImageFailed'))
  }
  reader.readAsDataURL(file)
}

function normalizeTags(raw: unknown): PickedTag[] {
  if (!raw) return []
  let list: unknown = raw
  if (typeof raw === 'string') {
    try {
      list = JSON.parse(raw)
    } catch {
      return []
    }
  }
  if (!Array.isArray(list)) return []
  return list
    .filter((tagItem): tagItem is Record<string, unknown> =>
      Boolean(
        tagItem &&
        typeof tagItem === 'object' &&
        typeof (tagItem as { name?: unknown }).name === 'string' &&
        (tagItem as { name: string }).name.trim(),
      ),
    )
    .map((tagItem) => ({
      id: Number(tagItem.id || 0),
      name: String(tagItem.name).trim(),
      color: tagItem.color ? String(tagItem.color) : undefined,
    }))
}

function populateForm() {
  if (props.record) {
    form.expense_type = props.record.expense_type
    form.category_id = Number(props.record.category_id)
    form.asset_id = Number(props.record.asset_id)
    form.target_asset_id = null
    form.amount = props.record.amount
    form.expense_date = normalizeDateTime(props.record.expense_date, localNow())
    form.note = props.record.note ?? ''
    form.tags = normalizeTags(props.record.tags)
  } else {
    form.expense_type = props.initialType ?? 'expense'
    form.category_id = null
    form.asset_id = null
    form.target_asset_id = null
    form.amount = ''
    form.expense_date = localNow()
    form.note = ''
    form.tags = []
  }
}

watch(
  () => props.modelValue,
  (val) => {
    if (val) {
      populateForm()
      tagPickerRef.value?.reload()
      nextTick(() => {
        amountRef.value?.focus()
      })
    }
  },
  { immediate: true },
)

watch(
  () => props.record,
  () => {
    if (props.modelValue) {
      populateForm()
    }
  },
)

onMounted(async () => {
  try {
    await categoryStore.loadCategories()
  } catch {
    if (isUnmounted) return
    try {
      const currentLedgerId = ledgerStore.currentLedgerId || 0
      const res = query(
        'SELECT * FROM categories WHERE __deleted = 0 AND (ledger_id = ? OR ledger_id = 0 OR ledger_id IS NULL)',
        [currentLedgerId],
      )
      const rows = rowsFrom(res) as unknown as Category[]
      offlineCategories.value = rows.filter((c) => c.type === 'income' || c.type === 'expense')
    } catch (e) {
      console.error('[ExpenseQuickSheet] load local categories failed:', e)
    }
  }
  if (isUnmounted) return

  try {
    const res = await assetsApi.list({ page_size: 500 })
    if (isUnmounted) return
    assets.value = res.list
  } catch {
    if (isUnmounted) return
    try {
      const currentLedgerId = ledgerStore.currentLedgerId || 0
      const res = query(
        `SELECT a.*, ac.name AS account_name, c.asset_type AS asset_type
         FROM assets a
         LEFT JOIN accounts ac ON ac.id = a.account_id AND ac.__deleted = 0
         LEFT JOIN categories c ON c.id = a.category_id AND c.__deleted = 0
         WHERE a.__deleted = 0 AND (a.ledger_id = ? OR a.ledger_id = 0)`,
        [currentLedgerId],
      )
      assets.value = rowsFrom(res) as unknown as Asset[]
    } catch (e) {
      console.error('[ExpenseQuickSheet] load local assets failed:', e)
    }
  }
  if (isUnmounted) return

  // Only populate defaults when the user has not already opened and typed into the sheet.
  if (!props.modelValue || (!form.amount && !form.note && form.tags.length === 0)) {
    populateForm()
  }
  if (props.modelValue) {
    await nextTick()
    if (!isUnmounted) {
      amountRef.value?.focus()
    }
  }
})

function isPersistedTagId(id: number): boolean {
  if (id > 0) return true
  if (id === 0) return false
  try {
    return (
      rowsFrom(query('SELECT 1 FROM tags WHERE id = ? AND __deleted = 0 LIMIT 1', [id])).length > 0
    )
  } catch {
    return false
  }
}

async function save() {
  if (saving.value) return
  const amt = Number(form.amount)
  if (!Number.isFinite(amt) || amt <= 0)
    return ElMessage.warning(t('viewsMobileCore.expenseQuickSheet.invalidAmountWarning'))
  if (isTransferMode.value) {
    if (!form.asset_id || !form.target_asset_id)
      return ElMessage.warning(
        t('viewsMobileCore.expenseQuickSheet.missingTransferAccountsWarning'),
      )
    if (Number(form.asset_id) === Number(form.target_asset_id))
      return ElMessage.warning(t('viewsMobileCore.expenseQuickSheet.sameTransferAccountWarning'))
    saving.value = true
    const selectedAsset = assets.value.find((a) => Number(a.id) === Number(form.asset_id))
    const currency = selectedAsset?.currency || 'CNY'
    try {
      const res = await submitMobileTransfer({
        from_asset_id: Number(form.asset_id),
        to_asset_id: Number(form.target_asset_id),
        amount: amt,
        currency,
        transfer_date: form.expense_date,
        note: form.note.trim() || t('viewsMobileCore.expenseQuickSheet.defaultTransferNote'),
        ledger_id: ledgerStore.currentLedgerId || 0,
      })
      if (!res.offline) {
        ElMessage.success(
          t('viewsMobileCore.expenseQuickSheet.transferSavedSuccess', {
            currency,
            amount: amt,
          }),
        )
      }
      emitDataUpdated(['transactions', 'assets', 'reports'], 'quick-record')
      visible.value = false
      emit('saved')
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, t('viewsMobileCore.expenseQuickSheet.saveFailed')))
    } finally {
      saving.value = false
    }
    return
  }
  if (!form.category_id || !form.asset_id)
    return ElMessage.warning(t('viewsMobileCore.expenseQuickSheet.missingFieldsWarning'))
  saving.value = true
  const selectedAsset = assets.value.find((a) => Number(a.id) === Number(form.asset_id))
  const payload: Record<string, unknown> = {
    expense_type: form.expense_type,
    category_id: form.category_id,
    asset_id: form.asset_id,
    amount: amt,
    currency: selectedAsset?.currency || 'CNY',
    expense_date: form.expense_date,
    note: form.note,
    ledger_id: ledgerStore.currentLedgerId || 0,
    tags: form.tags.map((tagItem) => ({
      ...(isPersistedTagId(tagItem.id) ? { id: tagItem.id } : {}),
      name: tagItem.name,
      ...(tagItem.color ? { color: tagItem.color } : {}),
    })),
  }
  try {
    if (props.record) await offlineApi.put(`/daily-expenses/${props.record.id}`, payload)
    else await offlineApi.post('/daily-expenses', payload)
    ElMessage.success(
      t('viewsMobileCore.expenseQuickSheet.savedSuccess', {
        currency: payload.currency,
        amount: amt,
      }),
    )
    visible.value = false
    emit('saved')
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, t('viewsMobileCore.expenseQuickSheet.saveFailed')))
  } finally {
    saving.value = false
  }
}
</script>

<style scoped>
:deep(.quick-sheet) {
  max-width: 100vw;
  box-sizing: border-box;
}

:deep(.quick-sheet .el-drawer__body) {
  padding: 0 !important;
  box-sizing: border-box;
  overflow-x: hidden;
  max-width: 100vw;
}

.sheet-body {
  box-sizing: border-box;
  width: 100%;
  height: 100%;
  max-width: 100vw;
  overflow-x: hidden;
  overflow-y: auto;
  -webkit-overflow-scrolling: touch;
  padding: 16px;
  padding-bottom: calc(16px + env(safe-area-inset-bottom));
}

.sheet-header-actions {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 16px;
  width: 100%;
  box-sizing: border-box;
}

.type-switch {
  display: flex;
}

.ocr-btn {
  display: flex;
  align-items: center;
  gap: 4px;
  border-radius: 16px;
  font-weight: 600;
}

.ocr-icon {
  font-size: 15px;
}

.amount-input {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-bottom: 20px;
  width: 100%;
  box-sizing: border-box;
}

.currency {
  font-size: 24px;
  color: var(--mf-text-muted);
  flex-shrink: 0;
}

.amount-field {
  flex: 1;
  min-width: 0;
  width: 100%;
  box-sizing: border-box;
  background: transparent;
  border: none;
  border-bottom: 2px solid var(--mf-border);
  color: var(--mf-text-main);
  font-size: 32px;
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
  outline: none;
  text-align: right;
}

.amount-field:focus {
  border-color: var(--mf-primary);
}

:deep(.el-form-item) {
  margin-bottom: 16px;
  width: 100%;
  box-sizing: border-box;
}

:deep(.el-form-item__content) {
  width: 100%;
  min-width: 0;
  box-sizing: border-box;
}

:deep(.el-cascader),
:deep(.el-select),
:deep(.el-date-editor) {
  width: 100% !important;
  max-width: 100% !important;
  box-sizing: border-box;
}

.save-btn {
  width: 100%;
  margin-top: 16px;
  height: 44px;
  font-size: 16px;
  border-radius: var(--mf-radius-md);
  box-sizing: border-box;
}
</style>
