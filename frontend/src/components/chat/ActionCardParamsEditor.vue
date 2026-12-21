<template>
  <!-- Daily Expense Form -->
  <div v-if="actionData.action_type === 'daily_expense'" class="form-grid">
    <div class="form-item amount-item">
      <label>金额</label>
      <el-input-number
        :model-value="form.amount"
        :min="0.01"
        :step="10"
        :precision="2"
        :disabled="isReadonly"
        class="full-width"
        placeholder="金额"
        @update:model-value="updateField('amount', $event ?? 0)"
      />
    </div>

    <div class="form-item">
      <label>类型</label>
      <el-select
        :model-value="form.type"
        :disabled="isReadonly"
        class="full-width"
        @update:model-value="updateField('type', $event)"
      >
        <el-option label="支出" value="expense" />
        <el-option label="收入" value="income" />
      </el-select>
    </div>

    <div class="form-item">
      <label>分类</label>
      <el-select
        :model-value="form.category_id"
        :disabled="isReadonly"
        filterable
        placeholder="选择分类"
        class="full-width"
        @update:model-value="updateField('category_id', $event)"
      >
        <el-option
          v-for="cat in availableCategories"
          :key="cat.id"
          :label="cat.name"
          :value="cat.id"
        />
      </el-select>
    </div>

    <div class="form-item">
      <label>账户</label>
      <el-select
        :model-value="form.asset_id"
        :disabled="isReadonly"
        filterable
        placeholder="选择账户"
        class="full-width"
        @update:model-value="updateField('asset_id', $event)"
      >
        <el-option
          v-for="asset in availableAssets"
          :key="asset.id"
          :label="`${assetLabel(asset)} (${maskAmountText('¥' + Number(asset.current_value).toFixed(2))})`"
          :value="asset.id"
        />
      </el-select>
    </div>

    <div class="form-item">
      <label>日期</label>
      <el-date-picker
        :model-value="form.date"
        type="datetime"
        value-format="YYYY-MM-DD HH:mm:ss"
        :disabled="isReadonly"
        class="full-width"
        placeholder="日期"
        @update:model-value="updateField('date', $event || '')"
      />
    </div>

    <div class="form-item full-row">
      <label>备注</label>
      <el-input
        :model-value="form.note"
        :disabled="isReadonly"
        placeholder="备注信息 (可选)"
        maxlength="100"
        @update:model-value="updateField('note', $event)"
      />
    </div>
  </div>

  <!-- Transfer Form -->
  <div v-else-if="actionData.action_type === 'transfer'" class="form-grid">
    <div class="form-item amount-item full-row">
      <label>转账金额</label>
      <el-input-number
        :model-value="form.amount"
        :min="0.01"
        :step="100"
        :precision="2"
        :disabled="isReadonly"
        class="full-width"
        @update:model-value="updateField('amount', $event ?? 0)"
      />
    </div>

    <div class="form-item">
      <label>转出账户</label>
      <el-select
        :model-value="form.from_asset_id"
        :disabled="isReadonly"
        filterable
        placeholder="转出账户"
        class="full-width"
        @update:model-value="updateField('from_asset_id', $event)"
      >
        <el-option
          v-for="asset in availableAssets"
          :key="asset.id"
          :label="`${assetLabel(asset)} (${maskAmountText('¥' + Number(asset.current_value).toFixed(2))})`"
          :value="asset.id"
        />
      </el-select>
    </div>

    <div class="form-item">
      <label>转入账户</label>
      <el-select
        :model-value="form.to_asset_id"
        :disabled="isReadonly"
        filterable
        placeholder="转入账户"
        class="full-width"
        @update:model-value="updateField('to_asset_id', $event)"
      >
        <el-option
          v-for="asset in availableAssets"
          :key="asset.id"
          :label="`${assetLabel(asset)} (${maskAmountText('¥' + Number(asset.current_value).toFixed(2))})`"
          :value="asset.id"
        />
      </el-select>
    </div>

    <div class="form-item">
      <label>转账日期</label>
      <el-date-picker
        :model-value="form.date"
        type="datetime"
        value-format="YYYY-MM-DD HH:mm:ss"
        :disabled="isReadonly"
        class="full-width"
        @update:model-value="updateField('date', $event || '')"
      />
    </div>

    <div class="form-item full-row">
      <label>转账备注</label>
      <el-input
        :model-value="form.note"
        :disabled="isReadonly"
        placeholder="转账备注 (如还信用卡、理财等)"
        maxlength="100"
        @update:model-value="updateField('note', $event)"
      />
    </div>
  </div>

  <!-- Create Category Summary -->
  <div v-else-if="actionData.action_type === 'create_category'" class="form-grid">
    <div class="form-item">
      <label>分类名称</label>
      <div class="readonly-field">{{ actionData.data.name || '—' }}</div>
    </div>
    <div class="form-item">
      <label>分类类型</label>
      <div class="readonly-field">{{ categoryTypeLabel }}</div>
    </div>
    <div v-if="actionData.data.currency" class="form-item">
      <label>默认币种</label>
      <div class="readonly-field">{{ actionData.data.currency }}</div>
    </div>
    <div v-if="actionData.data.parent_id" class="form-item">
      <label>父分类 ID</label>
      <div class="readonly-field">#{{ actionData.data.parent_id }}</div>
    </div>
  </div>

  <!-- Create Tag Summary -->
  <div v-else-if="actionData.action_type === 'create_tag'" class="form-grid">
    <div class="form-item">
      <label>标签名称</label>
      <div class="readonly-field">{{ actionData.data.name || '—' }}</div>
    </div>
    <div class="form-item">
      <label>标签颜色</label>
      <div class="readonly-field tag-color-row">
        <span class="color-dot" :style="{ backgroundColor: actionData.data.color || '#c8a46b' }" />
        <span>{{ actionData.data.color || '#c8a46b' }}</span>
      </div>
    </div>
  </div>

  <!-- Savings Goal Summary -->
  <div v-else-if="actionData.action_type === 'savings_goal'" class="form-grid">
    <div class="form-item">
      <label>目标名称</label>
      <div class="readonly-field">{{ actionData.data.name || '—' }}</div>
    </div>
    <div class="form-item">
      <label>目标金额</label>
      <div class="readonly-field mf-amount-mask">
        ¥{{ Number(actionData.data.target_amount || 0).toFixed(2) }}
      </div>
    </div>
    <div class="form-item">
      <label>当前已攒</label>
      <div class="readonly-field mf-amount-mask">
        ¥{{ Number(actionData.data.current_amount || 0).toFixed(2) }}
      </div>
    </div>
    <div class="form-item">
      <label>截止日期</label>
      <div class="readonly-field">{{ actionData.data.deadline || '未指定' }}</div>
    </div>
    <div v-if="actionData.data.note" class="form-item full-row">
      <label>备注</label>
      <div class="readonly-field">{{ actionData.data.note }}</div>
    </div>
  </div>

  <!-- Investment Transaction Summary -->
  <div v-else-if="actionData.action_type === 'transaction'" class="form-grid">
    <div class="form-item">
      <label>交易类型</label>
      <div class="readonly-field">
        {{
          actionData.data.transaction_type
            ? getTransactionTypeLabel(actionData.data.transaction_type)
            : '—'
        }}
      </div>
    </div>
    <div class="form-item">
      <label>交易金额</label>
      <div class="readonly-field mf-amount-mask">
        ¥{{ Number(actionData.data.amount || 0).toFixed(2) }}
      </div>
    </div>
    <div class="form-item">
      <label>标的资产</label>
      <div class="readonly-field">
        {{ actionData.data.asset_name || `#${actionData.data.asset_id || 0}` }}
      </div>
    </div>
    <div v-if="actionData.data.linked_asset_id" class="form-item">
      <label>关联资金账户</label>
      <div class="readonly-field">
        {{ actionData.data.linked_asset_name || `#${actionData.data.linked_asset_id}` }}
      </div>
    </div>
    <div v-if="Number(actionData.data.quantity || 0) > 0" class="form-item">
      <label>成交份额 / 单价</label>
      <div class="readonly-field mf-amount-mask">
        {{ actionData.data.quantity }} × ¥{{ Number(actionData.data.price || 0).toFixed(4) }}
      </div>
    </div>
    <div class="form-item">
      <label>交易日期</label>
      <div class="readonly-field">{{ actionData.data.date || '—' }}</div>
    </div>
    <div v-if="actionData.data.note" class="form-item full-row">
      <label>备注</label>
      <div class="readonly-field">{{ actionData.data.note }}</div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { assetLabel } from '@/utils/format'
import { maskAmountText } from '@/stores/display-settings'
import { getTransactionTypeLabel } from '@/utils/transaction-types'
import type { ProposedAction } from '@/components/ActionCard.vue'
import type { Asset, Category } from '@/types'

type ActionFormField =
  | 'type'
  | 'amount'
  | 'category_id'
  | 'asset_id'
  | 'from_asset_id'
  | 'to_asset_id'
  | 'date'
  | 'fee'
  | 'note'

defineProps<{
  actionData: ProposedAction
  form: {
    type: string
    amount: number
    category_id: number | undefined
    asset_id: number | undefined
    from_asset_id: number | undefined
    to_asset_id: number | undefined
    date: string
    fee: number
    note: string
  }
  availableAssets: Asset[]
  availableCategories: Category[]
  isReadonly: boolean
  categoryTypeLabel: string
}>()

const emit = defineEmits<{
  'update-field': [field: ActionFormField, value: unknown]
}>()

function updateField(field: ActionFormField, value: unknown) {
  emit('update-field', field, value)
}
</script>

<style scoped>
.form-grid {
  display: grid;
  grid-template-columns: repeat(2, 1fr);
  gap: 12px;
}

.form-item {
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.form-item label {
  font-size: 11.5px;
  color: var(--mf-text-muted);
  font-weight: 500;
}

.form-item.full-row {
  grid-column: span 2;
}

.full-width {
  width: 100% !important;
}

.readonly-field {
  min-height: 32px;
  display: flex;
  align-items: center;
  padding: 4px 10px;
  border-radius: 8px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  font-size: 13px;
  color: var(--mf-text-main);
}

.tag-color-row {
  gap: 8px;
}

.color-dot {
  width: 12px;
  height: 12px;
  border-radius: 50%;
  flex-shrink: 0;
}

@media (max-width: 640px) {
  .form-grid {
    grid-template-columns: 1fr;
  }
  .form-item.full-row {
    grid-column: span 1;
  }
}
</style>
