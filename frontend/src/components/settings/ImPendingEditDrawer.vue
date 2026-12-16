<template>
  <el-drawer
    :model-value="modelValue"
    :title="t('settings.imPendingEditTitle')"
    :size="isMobile ? '94%' : '460px'"
    destroy-on-close
    @update:model-value="emit('update:modelValue', Boolean($event))"
  >
    <div v-if="action" class="pending-edit-body">
      <div class="edit-meta-bar">
        <el-tag size="small" effect="plain" class="mono">{{ action.code }}</el-tag>
        <el-tag size="small" :type="action.source === 'receipt_ocr' ? 'warning' : 'info'">
          {{
            action.source === 'receipt_ocr'
              ? t('settings.imPendingSourceOcr')
              : t('settings.imPendingSourceChat')
          }}
        </el-tag>
      </div>

      <el-alert
        type="info"
        :closable="false"
        show-icon
        :title="t('settings.imPendingEditHint')"
        style="margin-bottom: 16px"
      />

      <el-form v-loading="loadingRefs" label-position="top" class="pending-edit-form">
        <!-- Daily Expense -->
        <template v-if="action.action_type === 'daily_expense'">
          <el-form-item :label="t('settings.imPendingFieldType')">
            <el-radio-group v-model="form.type">
              <el-radio-button value="expense">{{
                t('settings.imPendingFieldExpense')
              }}</el-radio-button>
              <el-radio-button value="income">{{
                t('settings.imPendingFieldIncome')
              }}</el-radio-button>
            </el-radio-group>
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldAmount')">
            <el-input v-model="form.amount" inputmode="decimal" />
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldDate')">
            <el-input v-model="form.date" placeholder="YYYY-MM-DD" />
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldCategory')">
            <el-select v-model="form.category_id" filterable style="width: 100%">
              <el-option
                v-for="cat in filteredCategories"
                :key="cat.id"
                :label="cat.name"
                :value="cat.id"
              />
            </el-select>
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldAccount')">
            <el-select v-model="form.asset_id" filterable style="width: 100%">
              <el-option
                v-for="asset in assets"
                :key="asset.id"
                :label="`${asset.name} (${asset.currency})`"
                :value="asset.id"
              />
            </el-select>
          </el-form-item>
        </template>

        <!-- Transfer -->
        <template v-else-if="action.action_type === 'transfer'">
          <el-form-item :label="t('settings.imPendingFieldAmount')">
            <el-input v-model="form.amount" inputmode="decimal" />
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldFromAccount')">
            <el-select v-model="form.from_asset_id" filterable style="width: 100%">
              <el-option
                v-for="asset in assets"
                :key="asset.id"
                :label="`${asset.name} (${asset.currency})`"
                :value="asset.id"
              />
            </el-select>
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldToAccount')">
            <el-select v-model="form.to_asset_id" filterable style="width: 100%">
              <el-option
                v-for="asset in assets"
                :key="asset.id"
                :label="`${asset.name} (${asset.currency})`"
                :value="asset.id"
              />
            </el-select>
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldDate')">
            <el-input v-model="form.date" placeholder="YYYY-MM-DD" />
          </el-form-item>
        </template>

        <!-- Transaction -->
        <template v-else>
          <el-form-item :label="t('settings.imPendingFieldTxType')">
            <el-select v-model="form.transaction_type" style="width: 100%">
              <el-option
                v-for="opt in txTypeOptions"
                :key="opt.value"
                :label="opt.label"
                :value="opt.value"
              />
            </el-select>
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldAccount')">
            <el-select v-model="form.asset_id" filterable style="width: 100%">
              <el-option
                v-for="asset in assets"
                :key="asset.id"
                :label="`${asset.name} (${asset.currency})`"
                :value="asset.id"
              />
            </el-select>
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldLinkedAccount')">
            <el-select v-model="form.linked_asset_id" filterable clearable style="width: 100%">
              <el-option
                v-for="asset in assets"
                :key="asset.id"
                :label="`${asset.name} (${asset.currency})`"
                :value="asset.id"
              />
            </el-select>
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldQuantity')">
            <el-input v-model="form.quantity" inputmode="decimal" />
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldPrice')">
            <el-input v-model="form.price" inputmode="decimal" />
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldAmount')">
            <el-input v-model="form.amount" inputmode="decimal" />
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldFee')">
            <el-input v-model="form.fee" inputmode="decimal" />
          </el-form-item>

          <el-form-item :label="t('settings.imPendingFieldDate')">
            <el-input v-model="form.date" placeholder="YYYY-MM-DD" />
          </el-form-item>
        </template>

        <el-form-item :label="t('settings.imPendingFieldNote')">
          <el-input v-model="form.note" type="textarea" :rows="2" maxlength="300" show-word-limit />
        </el-form-item>
      </el-form>
    </div>

    <template #footer>
      <div class="drawer-footer">
        <el-button :disabled="submitting" @click="emit('update:modelValue', false)">
          {{ t('common.cancel') }}
        </el-button>
        <el-button type="primary" :loading="submitting" @click="handleSubmit">
          {{ t('settings.imPendingSubmitConfirm') }}
        </el-button>
      </div>
    </template>
  </el-drawer>
</template>

<script setup lang="ts">
import { computed, reactive, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { t } from '@/utils/locale'
import { localToday } from '@/utils/format'
import { assetsApi } from '@/api/assets'
import { useCategoryStore } from '@/stores/category'
import type { ImPendingActionItem, ImPendingActionOverrides } from '@/api/im'
import type { Category } from '@/types'
import type { OaAsset } from '@/types/openapi.generated'

const props = defineProps<{
  modelValue: boolean
  action: ImPendingActionItem | null
  submitting: boolean
  isMobile?: boolean
}>()

const emit = defineEmits<{
  'update:modelValue': [val: boolean]
  confirm: [code: string, overrides: ImPendingActionOverrides]
}>()

const DECIMAL_RE = /^\d+(\.\d{1,8})?$/
const categoryStore = useCategoryStore()
const assets = ref<OaAsset[]>([])
const loadingRefs = ref(false)
let refsLoaded = false

const form = reactive<{
  type: string
  amount: string
  date: string
  category_id: number | undefined
  asset_id: number | undefined
  from_asset_id: number | undefined
  to_asset_id: number | undefined
  transaction_type: string
  linked_asset_id: number | undefined
  quantity: string
  price: string
  fee: string
  note: string
}>({
  type: 'expense',
  amount: '',
  date: localToday(),
  category_id: undefined,
  asset_id: undefined,
  from_asset_id: undefined,
  to_asset_id: undefined,
  transaction_type: 'buy',
  linked_asset_id: undefined,
  quantity: '',
  price: '',
  fee: '',
  note: '',
})

const txTypeOptions = computed(() => [
  { value: 'buy', label: t('settings.imPendingTxBuy') },
  { value: 'sell', label: t('settings.imPendingTxSell') },
  { value: 'dividend', label: t('settings.imPendingTxDividend') },
  { value: 'interest', label: t('settings.imPendingTxInterest') },
  { value: 'deposit', label: t('settings.imPendingTxDeposit') },
  { value: 'withdraw', label: t('settings.imPendingTxWithdraw') },
])

function flattenByType(nodes: Category[], targetType: string): Category[] {
  const seen = new Set<number>()
  const out: Category[] = []
  const visit = (list: Category[]) => {
    for (const item of list) {
      const id = Number(item.id)
      if (!seen.has(id) && item.type === targetType) {
        seen.add(id)
        out.push(item)
      }
      if (Array.isArray(item.children) && item.children.length > 0) {
        visit(item.children)
      }
    }
  }
  visit(nodes)
  return out
}

const filteredCategories = computed(() => flattenByType(categoryStore.allNodes, form.type))

function strField(val: unknown, fallback = ''): string {
  if (typeof val === 'string') return val
  if (typeof val === 'number' && Number.isFinite(val)) return String(val)
  return fallback
}

function numIdField(val: unknown): number | undefined {
  const n = Number(val)
  return Number.isInteger(n) && n > 0 ? n : undefined
}

async function ensureReferenceData() {
  if (refsLoaded) return
  loadingRefs.value = true
  try {
    const tasks: Promise<unknown>[] = []
    if (typeof assetsApi?.list === 'function') {
      tasks.push(
        assetsApi.list({ page: 1, page_size: 200 }).then((res) => {
          const list = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
          assets.value = list
        }),
      )
    }
    if (typeof categoryStore?.loadCategories === 'function') {
      tasks.push(categoryStore.loadCategories())
    }
    await Promise.allSettled(tasks)
    refsLoaded = true
  } catch {
    // Softly ignore in isolated/offline environments
  } finally {
    loadingRefs.value = false
  }
}

watch(
  () => [props.modelValue, props.action] as const,
  ([open, action]) => {
    if (!open || !action) return
    const args = action.args || {}
    const sum = action.summary || {}
    form.type =
      strField(args.type, strField(sum.type, 'expense')) === 'income' ? 'income' : 'expense'
    form.amount = strField(args.amount, strField(sum.amount, ''))
    form.date = strField(args.date ?? args.transaction_date, strField(sum.date, localToday()))
    form.category_id = numIdField(args.category_id)
    form.asset_id = numIdField(args.asset_id)
    form.from_asset_id = numIdField(args.from_asset_id)
    form.to_asset_id = numIdField(args.to_asset_id)
    form.transaction_type = strField(args.transaction_type, strField(sum.transaction_type, 'buy'))
    form.linked_asset_id = numIdField(args.linked_asset_id)
    form.quantity = strField(args.quantity, strField(sum.quantity, ''))
    form.price = strField(args.price, strField(sum.price, ''))
    form.fee = strField(args.fee, strField(sum.fee, ''))
    form.note = strField(args.note, strField(sum.note, ''))
    void ensureReferenceData()
  },
  { immediate: true },
)

function isPositiveDecimal(val: string): boolean {
  const s = val.trim()
  return DECIMAL_RE.test(s) && Number(s) > 0
}

function handleSubmit() {
  if (!props.action) return
  const amt = form.amount.trim()
  if (!isPositiveDecimal(amt)) {
    ElMessage.warning(t('settings.imPendingInvalidAmount'))
    return
  }

  const overrides: ImPendingActionOverrides = {
    amount: amt,
    date: form.date.trim() || localToday(),
    note: form.note.trim(),
  }

  if (props.action.action_type === 'daily_expense') {
    overrides.type = form.type
    if (form.category_id) overrides.category_id = form.category_id
    if (form.asset_id) overrides.asset_id = form.asset_id
  } else if (props.action.action_type === 'transfer') {
    if (form.from_asset_id && form.to_asset_id && form.from_asset_id === form.to_asset_id) {
      ElMessage.warning(t('settings.imPendingInvalidTransferAccounts'))
      return
    }
    if (form.from_asset_id) overrides.from_asset_id = form.from_asset_id
    if (form.to_asset_id) overrides.to_asset_id = form.to_asset_id
  } else {
    overrides.transaction_type = form.transaction_type || 'buy'
    if (form.asset_id) overrides.asset_id = form.asset_id
    if (form.linked_asset_id) overrides.linked_asset_id = form.linked_asset_id
    const qty = form.quantity.trim()
    const price = form.price.trim()
    const fee = form.fee.trim()
    if (qty && isPositiveDecimal(qty)) overrides.quantity = qty
    if (price && isPositiveDecimal(price)) overrides.price = price
    if (fee && DECIMAL_RE.test(fee)) overrides.fee = fee
  }

  emit('confirm', props.action.code, overrides)
}
</script>

<style scoped>
.pending-edit-body {
  padding: 0 4px;
}

.edit-meta-bar {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-bottom: 12px;
}

.mono {
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
}

.drawer-footer {
  display: flex;
  justify-content: flex-end;
  gap: 10px;
}
</style>
