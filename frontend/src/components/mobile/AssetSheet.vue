<template>
  <el-drawer v-model="visible" direction="btt" size="82%" :with-header="false" class="mobile-sheet">
    <div class="sheet-head">
      <strong>{{
        record
          ? t('viewsMobileCore.mobileComponents.assetSheet.editTitle')
          : t('viewsMobileCore.mobileComponents.assetSheet.addTitle')
      }}</strong>
      <el-button text @click="visible = false">{{
        t('viewsMobileCore.mobileComponents.common.close')
      }}</el-button>
    </div>
    <el-form label-position="top" class="sheet-form">
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.nameLabel')">
        <el-input
          v-model="form.name"
          :placeholder="t('viewsMobileCore.mobileComponents.assetSheet.namePlaceholder')"
        />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.assetSheet.categoryLabel')">
        <el-select
          v-model="form.category_id"
          filterable
          :disabled="Boolean(record)"
          :placeholder="t('viewsMobileCore.mobileComponents.assetSheet.categoryPlaceholder')"
          style="width: 100%"
        >
          <el-option v-for="c in categories" :key="c.id" :label="c.name" :value="Number(c.id)" />
        </el-select>
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.assetSheet.accountLabel')">
        <el-select
          v-model="form.account_id"
          filterable
          clearable
          :placeholder="t('viewsMobileCore.mobileComponents.common.optional')"
          style="width: 100%"
        >
          <el-option v-for="a in accounts" :key="a.id" :label="a.name" :value="Number(a.id)" />
        </el-select>
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.assetSheet.currentValueLabel')">
        <el-input-number
          v-model="form.current_value"
          :precision="2"
          :step="1"
          style="width: 100%"
        />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.assetSheet.quantityLabel')">
        <el-input-number v-model="form.quantity" :precision="4" :step="1" style="width: 100%" />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.assetSheet.costBasisLabel')">
        <el-input-number v-model="form.cost_basis" :precision="2" :step="1" style="width: 100%" />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.currencyLabel')">
        <el-input v-model="form.currency" placeholder="CNY" />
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
import { ElMessage } from 'element-plus'
import { useI18n } from '@/composables/useI18n'
import { offlineApi } from '@/utils/offline-http'
import { extractErrorMessage } from '@/utils/error-i18n'
import type { Asset, Account, Category } from '@/types'

const { t } = useI18n()

const props = defineProps<{
  modelValue: boolean
  record?: Asset | null
  categories: Category[]
  accounts: Account[]
}>()
const emit = defineEmits<{ (e: 'update:modelValue', v: boolean): void; (e: 'saved'): void }>()

const visible = computed({
  get: () => props.modelValue,
  set: (v: boolean) => emit('update:modelValue', v),
})
const saving = ref(false)
const form = reactive({
  name: '',
  category_id: 0 as number | null,
  account_id: null as number | null,
  current_value: 0,
  quantity: 0,
  cost_basis: 0,
  net_value: 0,
  currency: 'CNY',
  note: '',
})

watch(
  () => props.modelValue,
  (open) => {
    if (!open) return
    const r = props.record
    form.name = r?.name ?? ''
    form.category_id = r ? Number(r.category_id) : null
    form.account_id = r?.account_id == null ? null : Number(r.account_id)
    form.current_value = Number(r?.current_value ?? 0)
    form.quantity = Number(r?.quantity ?? 0)
    form.cost_basis = Number(r?.cost_basis ?? 0)
    form.net_value = Number(r?.net_value ?? 0)
    form.currency = r?.currency ?? 'CNY'
    form.note = r?.note ?? ''
  },
)

async function save() {
  if (!form.name.trim() || !form.category_id) {
    ElMessage.warning(t('viewsMobileCore.mobileComponents.assetSheet.requiredWarning'))
    return
  }
  const payload: Record<string, unknown> = {
    name: form.name.trim(),
    category_id: form.category_id,
    currency: form.currency || 'CNY',
    current_value: form.current_value,
    quantity: form.quantity,
    cost_basis: form.cost_basis,
    net_value: form.net_value,
    note: form.note,
  }
  if (props.record) payload.account_id = form.account_id ?? 0
  else if (form.account_id != null) payload.account_id = form.account_id
  saving.value = true
  try {
    if (props.record) await offlineApi.put(`/assets/${props.record.id}`, payload)
    else await offlineApi.post('/assets', payload)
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
</style>
