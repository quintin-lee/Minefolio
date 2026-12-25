<template>
  <el-dialog
    :model-value="visible"
    :title="editingId ? '编辑资产' : '新增资产'"
    width="520px"
    class="premium-dialog"
    :show-close="false"
    @update:model-value="emit('update:visible', $event)"
  >
    <el-form ref="formRef" :model="form" :rules="rules" label-width="95px" class="premium-form">
      <el-form-item label="分类" prop="category_id">
        <el-cascader
          :model-value="form._catPath"
          :disabled="Boolean(editingId)"
          :options="assetCategoryOptions as unknown as CascaderOption[]"
          :props="{ checkStrictly: true, value: 'id', label: 'name', children: 'children' }"
          placeholder="选择分类"
          style="width: 100%"
          @update:model-value="onCatSelect"
        />
      </el-form-item>

      <el-form-item label="归属账户">
        <el-select
          :model-value="form.account_id"
          style="width: 100%"
          clearable
          placeholder="默认账户"
          @update:model-value="emit('update-field', 'account_id', $event ?? null)"
        >
          <el-option
            v-for="acc in accountOptions"
            :key="acc.id"
            :label="`${acc.name}${acc.account_no ? '（' + acc.account_no + '）' : ''}`"
            :value="acc.id"
          />
        </el-select>
      </el-form-item>

      <template v-if="form._isInvestment">
        <el-form-item label="标的代码">
          <SymbolSelect
            :model-value="form.symbol"
            @update:model-value="emit('update-field', 'symbol', $event)"
            @select="emit('select-symbol', $event)"
          />
        </el-form-item>
      </template>

      <el-form-item label="资产名称" prop="name">
        <el-input
          :model-value="form.name"
          placeholder="如：招商银行卡、贵州茅台、易方达精选"
          @update:model-value="emit('update-field', 'name', $event)"
        />
      </el-form-item>

      <el-form-item label="账户编号">
        <el-input
          :model-value="form.account_no"
          placeholder="可选"
          @update:model-value="emit('update-field', 'account_no', $event)"
        />
      </el-form-item>

      <el-form-item v-if="!form._isInvestment" label="当前价值" prop="current_value">
        <el-input-number
          :model-value="form.current_value"
          :precision="2"
          :min="0"
          style="width: 100%"
          :controls="false"
          @update:model-value="emit('update-field', 'current_value', $event ?? 0)"
        />
      </el-form-item>

      <template v-if="form._isInvestment">
        <el-form-item label="持有份额">
          <el-input-number
            :model-value="form.quantity"
            :precision="4"
            :min="0"
            style="width: 100%"
            :controls="false"
            :disabled="editingId !== null"
            @update:model-value="emit('update-field', 'quantity', $event ?? 0)"
          />
        </el-form-item>
        <el-form-item label="单位净值">
          <el-input-number
            :model-value="form.net_value"
            :precision="4"
            :min="0"
            style="width: 100%"
            :controls="false"
            @update:model-value="emit('update-field', 'net_value', $event ?? 0)"
          />
        </el-form-item>
        <el-form-item label="成本录入方式">
          <el-radio-group
            :model-value="form._costInputMode"
            size="small"
            @update:model-value="onCostModeChange"
          >
            <el-radio-button value="total">按持仓总成本</el-radio-button>
            <el-radio-button value="unit">按成本单价（自动 × 份额）</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <el-form-item :label="form._costInputMode === 'unit' ? '成本单价' : '持仓总成本'">
          <el-input-number
            :model-value="form.cost_basis"
            :precision="form._costInputMode === 'unit' ? 4 : 2"
            :min="0"
            style="width: 100%"
            :controls="false"
            :placeholder="
              form._costInputMode === 'unit'
                ? '留空默认 = 当前单位净值'
                : '留空默认 = 份额 × 净值（总成本）'
            "
            @update:model-value="emit('update-field', 'cost_basis', $event)"
          />
        </el-form-item>
        <div class="investment-hint">
          <span
            >预计市值 {{ formatCurrency(previewMarketValue, form.currency) }} · 总成本
            {{ formatCurrency(previewTotalCost, form.currency) }}</span
          >
          <template v-if="form.quantity > 0">
            <span>
              · 成本单价 {{ previewUnitCost.toFixed(4) }} · 预计浮盈
              {{ previewFloatingPnl >= 0 ? '+' : ''
              }}{{ formatCurrency(previewFloatingPnl, form.currency) }}</span
            >
          </template>
        </div>
        <el-alert
          v-if="suspiciousUnitCost.suspicious"
          type="warning"
          :closable="false"
          show-icon
          class="cost-warning-alert"
        >
          <template #title>
            当前填写的「持仓总成本」{{
              formatCurrency(Number(form.cost_basis || 0), form.currency)
            }}
            远低于市值
            {{
              formatCurrency(suspiciousUnitCost.marketValue, form.currency)
            }}，疑似误填了成本单价。
          </template>
          <el-button
            type="warning"
            size="small"
            plain
            style="margin-top: 6px"
            @click="convertUnitCostToTotal"
          >
            按单价 {{ Number(form.cost_basis || 0).toFixed(4) }} ×
            {{ form.quantity }} 份换算为总成本
            {{ formatCurrency(suspiciousUnitCost.suggestedTotalCost, form.currency) }}
          </el-button>
        </el-alert>
      </template>

      <el-form-item label="币种">
        <el-select
          :model-value="form.currency"
          style="width: 100%"
          @update:model-value="emit('update-field', 'currency', $event)"
        >
          <el-option label="CNY" value="CNY" />
          <el-option label="USD" value="USD" />
          <el-option label="HKD" value="HKD" />
          <el-option label="EUR" value="EUR" />
        </el-select>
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
          class="save-btn"
          type="primary"
          :loading="saving"
          @click="emit('submit', formRef)"
          >保存资产</el-button
        >
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import type { CascaderOption, FormInstance, FormRules } from 'element-plus'
import SymbolSelect from '@/components/SymbolSelect.vue'
import { formatCurrency } from '@/utils/format'
import { detectSuspiciousUnitCostInput, resolveTotalCostBasis } from '@/utils/investment-cost'
import type { AssetFormState } from '@/composables/useAssetsPage'
import type { CategoryCascaderNode } from '@/utils/category-tree'
import type { Account, MarketSearchItem } from '@/types'

const props = defineProps<{
  visible: boolean
  editingId: number | null
  saving: boolean
  form: AssetFormState
  rules: FormRules
  assetCategoryOptions: CategoryCascaderNode[]
  accountOptions: Account[]
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  'update-field': [field: keyof AssetFormState, value: unknown]
  'cat-change': [val: number[] | null | undefined]
  'select-symbol': [item: MarketSearchItem]
  submit: [formEl: FormInstance | undefined]
}>()

const formRef = ref<FormInstance>()

const previewMarketValue = computed(() =>
  Number(((Number(props.form.quantity) || 0) * (Number(props.form.net_value) || 0)).toFixed(2)),
)
const previewTotalCost = computed(() =>
  resolveTotalCostBasis({
    mode: props.form._costInputMode,
    quantity: props.form.quantity,
    netValue: props.form.net_value,
    inputValue: props.form.cost_basis,
  }),
)
const previewUnitCost = computed(() =>
  props.form.quantity > 0 ? previewTotalCost.value / props.form.quantity : 0,
)
const previewFloatingPnl = computed(() =>
  Number((previewMarketValue.value - previewTotalCost.value).toFixed(2)),
)
const suspiciousUnitCost = computed(() =>
  detectSuspiciousUnitCostInput({
    mode: props.form._costInputMode,
    quantity: props.form.quantity,
    netValue: props.form.net_value,
    totalCost: props.form.cost_basis,
  }),
)

function onCostModeChange(nextMode: string | number | boolean | undefined) {
  if (nextMode !== 'unit' && nextMode !== 'total') return
  emit('update-field', '_costInputMode', nextMode)
  const qty = Number(props.form.quantity) || 0
  if (qty <= 0 || props.form.cost_basis == null) return
  if (nextMode === 'unit') {
    emit('update-field', 'cost_basis', Number((props.form.cost_basis / qty).toFixed(4)))
  } else {
    emit('update-field', 'cost_basis', Number((props.form.cost_basis * qty).toFixed(2)))
  }
}

function convertUnitCostToTotal() {
  if (!suspiciousUnitCost.value.suspicious) return
  emit('update-field', 'cost_basis', suspiciousUnitCost.value.suggestedTotalCost)
}

function onCatSelect(val: unknown) {
  const path = Array.isArray(val) ? (val as number[]) : []
  emit('update-field', '_catPath', path)
  emit('cat-change', path.length ? path : null)
}
</script>

<style scoped>
.investment-hint {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin: -6px 0 14px 95px;
}

.cost-warning-alert {
  margin: 0 0 14px 95px;
  width: auto;
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}
</style>
