<template>
  <el-dialog
    :model-value="visible"
    :title="editingId ? '编辑收支' : '新增收支'"
    width="500px"
    class="premium-dialog"
    :show-close="false"
    @update:model-value="emit('update:visible', $event)"
  >
    <el-form ref="formRef" :model="form" :rules="rules" label-width="90px" class="premium-form">
      <el-form-item label="类型" prop="expense_type">
        <el-radio-group
          :model-value="form.expense_type"
          class="type-radio-group"
          @update:model-value="emit('update-field', 'expense_type', $event)"
        >
          <el-radio-button value="income">收入</el-radio-button>
          <el-radio-button value="expense">支出</el-radio-button>
        </el-radio-group>
      </el-form-item>
      <el-form-item label="分类" prop="category_id">
        <el-cascader
          :key="form.expense_type"
          :model-value="form._catPath"
          :options="categoryTree as unknown as CascaderOption[]"
          :props="{ checkStrictly: true, value: 'id', label: 'name', children: 'children' }"
          placeholder="选择分类"
          style="width: 100%"
          clearable
          @update:model-value="onCatSelect"
        />
      </el-form-item>
      <el-form-item label="关联资产" prop="asset_id">
        <el-select
          :model-value="form.asset_id"
          placeholder="选择资产"
          style="width: 100%"
          filterable
          @update:model-value="emit('update-field', 'asset_id', $event ?? null)"
        >
          <el-option
            v-for="a in allAssets"
            :key="a.id"
            :label="`${assetLabel(a)}（${maskAmountText(`${a.currency} ${Number(a.current_value).toFixed(2)}`)}）`"
            :value="Number(a.id)"
          >
            <span>{{ assetLabel(a) }}</span>
            <el-tag
              v-if="
                a.asset_type === 'loan' ||
                a.asset_type === 'credit_card' ||
                a.asset_type === 'other_liability'
              "
              size="small"
              type="warning"
              effect="light"
              style="margin-left: 8px"
              >负债</el-tag
            >
            <span
              class="mf-amount-mask"
              style="float: right; color: var(--mf-text-muted); font-size: 13px"
              >{{ a.currency }} {{ Number(a.current_value).toFixed(2) }}</span
            >
          </el-option>
        </el-select>
      </el-form-item>
      <el-form-item label="金额" prop="amount">
        <el-input-number
          :model-value="form.amount"
          :precision="2"
          :min="0.01"
          style="width: 100%"
          :controls="false"
          class="hero-amount-input"
          @update:model-value="emit('update-field', 'amount', $event ?? 0)"
        />
      </el-form-item>
      <el-form-item label="日期" prop="expense_date">
        <el-date-picker
          :model-value="form.expense_date"
          type="datetime"
          value-format="YYYY-MM-DD HH:mm:ss"
          style="width: 100%"
          @update:model-value="emit('update-field', 'expense_date', $event || '')"
        />
      </el-form-item>
      <el-form-item label="标签">
        <TagPicker
          :model-value="form.tags"
          @update:model-value="emit('update-field', 'tags', $event)"
        />
      </el-form-item>
      <el-form-item label="备注">
        <el-input
          :model-value="form.note"
          type="textarea"
          :rows="3"
          placeholder="添加备注..."
          @update:model-value="emit('update-field', 'note', $event)"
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
          >保存记录</el-button
        >
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import type { CascaderOption, FormInstance, FormRules } from 'element-plus'
import TagPicker from '@/components/TagPicker.vue'
import { assetLabel } from '@/utils/format'
import { maskAmountText } from '@/stores/display-settings'
import type { ExpenseFormState } from '@/composables/useDailyExpensesPage'
import type { CategoryCascaderNode } from '@/utils/category-tree'
import type { Asset } from '@/types'

defineProps<{
  visible: boolean
  editingId: number | null
  saving: boolean
  form: ExpenseFormState
  rules: FormRules
  categoryTree: CategoryCascaderNode[]
  allAssets: Asset[]
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  'update-field': [field: keyof ExpenseFormState, value: unknown]
  'cat-change': [val: number[] | null | undefined]
  submit: [formEl: FormInstance | undefined]
}>()

const formRef = ref<FormInstance>()

function onCatSelect(val: unknown) {
  const path = Array.isArray(val) ? (val as number[]) : []
  emit('update-field', '_catPath', path)
  emit('cat-change', path.length ? path : null)
}
</script>

<style scoped>
.premium-form .el-form-item {
  margin-bottom: 24px;
}

.type-radio-group :deep(.el-radio-button__inner) {
  border-radius: var(--mf-radius-md) !important;
  margin-right: 12px;
  border: 1px solid var(--mf-border);
  box-shadow: none !important;
  padding: 10px 24px;
  font-weight: 500;
}

.type-radio-group :deep(.el-radio-button.is-active .el-radio-button__inner) {
  background: linear-gradient(135deg, var(--mf-primary), var(--mf-accent)) !important;
  border-color: var(--mf-primary) !important;
  color: var(--mf-on-primary) !important;
  font-weight: 600;
}

.premium-form :deep(.el-input__wrapper) {
  background-color: var(--mf-surface-muted) !important;
  box-shadow: 0 0 0 1px var(--mf-border) inset !important;
  border-radius: var(--mf-radius-md);
  padding: 6px 12px;
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}

.cancel-btn,
.save-btn {
  border-radius: var(--mf-radius-md);
  font-weight: 500;
}

.save-btn {
  padding: 8px 24px;
}
</style>
