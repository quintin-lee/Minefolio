<template>
  <el-dialog
    :model-value="visible"
    :title="editingId ? '编辑分类' : '新增分类'"
    width="480px"
    class="premium-dialog"
    :show-close="false"
    destroy-on-close
    @update:model-value="emit('update:visible', $event)"
  >
    <el-form ref="formRef" :model="form" :rules="rules" label-width="90px" class="premium-form">
      <el-form-item label="分类名称" prop="name">
        <el-input
          :model-value="form.name"
          placeholder="输入分类名称"
          @update:model-value="emit('update-field', 'name', $event)"
        />
      </el-form-item>

      <el-form-item label="图标">
        <el-select
          :model-value="form.icon"
          clearable
          style="width: 100%"
          placeholder="选择图标"
          @update:model-value="emit('update-field', 'icon', $event || '')"
        >
          <el-option
            v-for="ic in iconOptions"
            :key="ic.value"
            :label="ic.value"
            :value="ic.value"
          />
        </el-select>
      </el-form-item>

      <el-form-item label="分类大类" prop="type">
        <el-select :model-value="form.type" style="width: 100%" @update:model-value="onTypeSelect">
          <el-option label="资产分类" value="asset" />
          <el-option label="支出分类" value="expense" />
          <el-option label="收入分类" value="income" />
          <el-option label="交易分类" value="transaction" />
        </el-select>
      </el-form-item>

      <el-form-item label="上级分类">
        <el-cascader
          :model-value="form._parentPath"
          :options="parentOptions as unknown as CascaderOption[]"
          :props="{ value: 'id', label: 'name', checkStrictly: true }"
          placeholder="无（一级分类）"
          style="width: 100%"
          @update:model-value="onParentSelect"
        />
      </el-form-item>

      <el-form-item v-if="form.type === 'asset'" label="资产类型" prop="asset_type">
        <el-select
          :model-value="form.asset_type"
          style="width: 100%"
          @update:model-value="emit('update-field', 'asset_type', $event)"
        >
          <el-option v-for="at in assetTypes" :key="at.value" :label="at.label" :value="at.value" />
        </el-select>
      </el-form-item>

      <el-form-item label="币种">
        <el-select
          :model-value="form.currency"
          style="width: 100%"
          @update:model-value="emit('update-field', 'currency', $event)"
        >
          <el-option label="CNY" value="CNY" />
          <el-option label="USD" value="USD" />
          <el-option label="EUR" value="EUR" />
        </el-select>
      </el-form-item>
      <el-form-item label="排序">
        <el-input-number
          :model-value="form.sort_order"
          :min="0"
          style="width: 100%"
          :controls="false"
          @update:model-value="emit('update-field', 'sort_order', $event ?? 0)"
        />
      </el-form-item>
    </el-form>
    <template #footer>
      <div class="dialog-footer">
        <el-button class="cancel-btn" @click="emit('update:visible', false)">取消</el-button>
        <el-button
          type="primary"
          class="save-btn"
          :loading="saving"
          @click="emit('submit', formRef)"
          >保存分类</el-button
        >
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import type { CascaderOption, FormInstance, FormRules } from 'element-plus'
import type { CategoryFormState } from '@/composables/useCategoriesPage'
import type { Category, CategoryType } from '@/types'

defineProps<{
  visible: boolean
  editingId: number | null
  saving: boolean
  form: CategoryFormState
  rules: FormRules
  iconOptions: { label: string; value: string }[]
  assetTypes: { label: string; value: string }[]
  parentOptions: Category[]
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  'update-field': [field: keyof CategoryFormState, value: unknown]
  'form-type-change': []
  'parent-change': [val: number[] | null | undefined]
  submit: [formEl: FormInstance | undefined]
}>()

const formRef = ref<FormInstance>()

function onTypeSelect(val: CategoryType) {
  emit('update-field', 'type', val)
  emit('form-type-change')
}

function onParentSelect(val: unknown) {
  const path = Array.isArray(val) ? (val as number[]) : []
  emit('update-field', '_parentPath', path)
  emit('parent-change', path.length ? path : null)
}
</script>

<style scoped>
.premium-form .el-form-item {
  margin-bottom: 18px;
}

.premium-form :deep(.el-input__wrapper) {
  border-radius: var(--mf-radius-sm);
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}

.cancel-btn,
.save-btn {
  border-radius: var(--mf-radius-md);
  padding: 8px 20px;
}

.save-btn {
  box-shadow: 0 4px 12px var(--mf-primary-light);
}
</style>
