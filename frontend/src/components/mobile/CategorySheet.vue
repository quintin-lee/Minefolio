<template>
  <el-drawer v-model="visible" direction="btt" size="78%" :with-header="false" class="mobile-sheet">
    <div class="sheet-head">
      <strong>{{
        record
          ? t('viewsMobileCore.mobileComponents.categorySheet.editTitle')
          : t('viewsMobileCore.mobileComponents.categorySheet.addTitle')
      }}</strong>
      <el-button text @click="visible = false">{{
        t('viewsMobileCore.mobileComponents.common.close')
      }}</el-button>
    </div>
    <el-form label-position="top" class="sheet-form">
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.nameLabel')">
        <el-input
          v-model="form.name"
          :placeholder="t('viewsMobileCore.mobileComponents.categorySheet.namePlaceholder')"
        />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.categorySheet.typeLabel')">
        <el-select v-model="form.type" style="width: 100%">
          <el-option
            v-for="item in types"
            :key="item.value"
            :label="item.label"
            :value="item.value"
          />
        </el-select>
      </el-form-item>
      <el-form-item
        v-if="form.type === 'asset'"
        :label="t('viewsMobileCore.mobileComponents.categorySheet.assetSubTypeLabel')"
      >
        <el-input
          v-model="form.asset_type"
          :placeholder="t('viewsMobileCore.mobileComponents.categorySheet.assetSubTypePlaceholder')"
        />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.categorySheet.parentLabel')">
        <el-select
          v-model="form.parent_id"
          filterable
          clearable
          :disabled="Boolean(record)"
          :placeholder="t('viewsMobileCore.mobileComponents.categorySheet.parentPlaceholder')"
          style="width: 100%"
        >
          <el-option v-for="c in candidates" :key="c.id" :label="c.name" :value="Number(c.id)" />
        </el-select>
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.currencyLabel')">
        <el-input v-model="form.currency" placeholder="CNY" />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.iconLabel')">
        <el-input
          v-model="form.icon"
          :placeholder="t('viewsMobileCore.mobileComponents.common.optional')"
        />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.mobileComponents.accountSheet.sortLabel')">
        <el-input-number v-model="form.sort_order" :step="1" style="width: 100%" />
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
import type { Category } from '@/types'

const { t } = useI18n()
const props = defineProps<{
  modelValue: boolean
  record?: Category | null
  categories: Category[]
}>()
const emit = defineEmits<{ (e: 'update:modelValue', v: boolean): void; (e: 'saved'): void }>()

const visible = computed({
  get: () => props.modelValue,
  set: (v: boolean) => emit('update:modelValue', v),
})
const saving = ref(false)
const types = computed(() => [
  { value: 'asset', label: t('viewsMobileCore.mobileComponents.categorySheet.types.asset') },
  { value: 'expense', label: t('viewsMobileCore.mobileComponents.categorySheet.types.expense') },
  { value: 'income', label: t('viewsMobileCore.mobileComponents.categorySheet.types.income') },
  {
    value: 'transaction',
    label: t('viewsMobileCore.mobileComponents.categorySheet.types.transaction'),
  },
])
const candidates = computed(() => props.categories.filter((c) => c.id !== props.record?.id))
const form = reactive({
  name: '',
  type: 'expense',
  asset_type: '',
  parent_id: null as number | null,
  currency: 'CNY',
  icon: '',
  sort_order: 0,
})

watch(
  () => props.modelValue,
  (open) => {
    if (!open) return
    const r = props.record
    form.name = r?.name ?? ''
    form.type = r?.type ?? 'expense'
    form.asset_type = r?.asset_type ?? ''
    form.parent_id = r?.parent_id == null ? null : Number(r.parent_id)
    form.currency = r?.currency ?? 'CNY'
    form.icon = r?.icon ?? ''
    form.sort_order = Number(r?.sort_order ?? 0)
  },
)

async function save() {
  if (!form.name.trim()) {
    ElMessage.warning(t('viewsMobileCore.mobileComponents.categorySheet.nameRequired'))
    return
  }
  const payload: Record<string, unknown> = {
    name: form.name.trim(),
    type: form.type,
    currency: form.currency || 'CNY',
    sort_order: form.sort_order,
  }
  if (form.type === 'asset' && form.asset_type) payload.asset_type = form.asset_type
  if (form.parent_id != null) payload.parent_id = form.parent_id
  if (props.record) payload.icon = form.icon
  else if (form.icon) payload.icon = form.icon
  saving.value = true
  try {
    if (props.record) await offlineApi.put(`/categories/${props.record.id}`, payload)
    else await offlineApi.post('/categories', payload)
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
