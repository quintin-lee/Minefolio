<template>
  <el-dialog
    :model-value="visible"
    :title="editingId ? '编辑交易记录' : '新增交易记录'"
    width="540px"
    class="premium-dialog"
    destroy-on-close
    @update:model-value="emit('update:visible', $event)"
  >
    <el-form
      ref="formRef"
      :model="form"
      :rules="rules"
      label-width="90px"
      class="premium-form"
      label-position="top"
    >
      <el-steps
        v-if="!editingId"
        :active="step"
        finish-status="success"
        align-center
        style="margin-bottom: 24px"
      >
        <el-step title="基础信息" description="选择类型并填写核心字段" />
        <el-step title="完整信息" description="选择账户、分类和日期" />
      </el-steps>

      <template v-if="step === 0 || editingId">
        <el-row :gutter="16">
          <el-col :span="24">
            <el-form-item label="交易类型" prop="transaction_type">
              <el-select
                :model-value="form.transaction_type"
                style="width: 100%"
                @update:model-value="onTypeSelect"
              >
                <el-option
                  v-for="tt in transactionTypes"
                  :key="tt.value"
                  :label="tt.label"
                  :value="tt.value"
                />
              </el-select>
            </el-form-item>
          </el-col>
        </el-row>

        <el-row
          v-if="form.transaction_type === 'split' || form.transaction_type === 'reverse_split'"
          :gutter="16"
          class="trading-fields"
        >
          <el-col :span="24">
            <el-form-item
              :label="
                form.transaction_type === 'split'
                  ? '拆分比例（例：1 拆 4 填 4）'
                  : '合并比例（例：10 合 1 填 10）'
              "
            >
              <el-input-number
                :model-value="form.quantity"
                :precision="4"
                :min="1.0001"
                style="width: 100%"
                :controls="false"
                placeholder="例如 2 或 4"
                @update:model-value="onQtyUpdate"
              />
            </el-form-item>
            <div class="opening-toggle-hint" style="margin-top: -6px; margin-bottom: 10px">
              {{
                form.transaction_type === 'split'
                  ? '持仓份额按比例放大、净值同比例除权下调，总持仓成本保持不变'
                  : '持仓份额按比例合并缩减、净值同比例上调，总持仓成本保持不变'
              }}
            </div>
          </el-col>
        </el-row>

        <el-row
          v-else-if="form.transaction_type === 'stock_dividend'"
          :gutter="16"
          class="trading-fields"
        >
          <el-col :span="24">
            <el-form-item :label="`获配新增${quantityUnit ? quantityUnit + '数' : '数量'}`">
              <el-input-number
                :model-value="form.quantity"
                :precision="4"
                :min="0.0001"
                style="width: 100%"
                :controls="false"
                placeholder="0.0000"
                @update:model-value="onQtyUpdate"
              />
            </el-form-item>
            <div class="opening-toggle-hint" style="margin-top: -6px; margin-bottom: 10px">
              送股/红股直接增加持仓份额（零新增成本，自动摊薄单位成本并除权调整净值）
            </div>
          </el-col>
        </el-row>

        <el-row
          v-else-if="isTradingType(form.transaction_type) || form.transaction_type === 'drip'"
          :gutter="16"
          class="trading-fields"
        >
          <el-col :xs="24" :sm="8">
            <el-form-item
              :label="
                form.transaction_type === 'drip'
                  ? `再投单价 (${quantityUnit ? '元/' + quantityUnit : '单价'})`
                  : `交易单价 (${quantityUnit ? '元/' + quantityUnit : '单价'})`
              "
            >
              <el-input-number
                :model-value="form.price_per_unit"
                :precision="4"
                :min="0"
                style="width: 100%"
                :controls="false"
                placeholder="0.0000"
                @update:model-value="onPriceUpdate"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="24" :sm="8">
            <el-form-item :label="form.transaction_type === 'drip' ? '再投股数' : '交易数量'">
              <el-input-number
                :model-value="form.quantity"
                :precision="4"
                :min="0"
                style="width: 100%"
                :controls="false"
                placeholder="0.0000"
                @update:model-value="onQtyUpdate"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="24" :sm="8">
            <el-form-item label="手续费">
              <el-input-number
                :model-value="form.fee"
                :precision="2"
                :min="0"
                style="width: 100%"
                :controls="false"
                placeholder="0.00"
                @update:model-value="emit('update-field', 'fee', $event ?? 0)"
              />
            </el-form-item>
          </el-col>
          <el-col v-if="form.amount > 0" :span="24">
            <div
              style="
                font-size: 12px;
                color: var(--el-text-color-secondary);
                margin-top: -6px;
                margin-bottom: 10px;
              "
            >
              {{ form.transaction_type === 'drip' ? '再投分红金额：' : '预计成交总额：'
              }}{{ formatCurrency(form.amount, form.currency) }}
            </div>
          </el-col>
          <el-col v-if="form.transaction_type === 'drip'" :span="24">
            <div class="opening-toggle-hint" style="margin-top: -4px; margin-bottom: 10px">
              分红自动再投资：增加持仓份额与成本基础，不扣减外部资金账户余额
            </div>
          </el-col>
          <el-col v-if="form.transaction_type === 'buy'" :span="24">
            <div class="opening-toggle-box">
              <el-checkbox
                :model-value="form.is_opening"
                @update:model-value="emit('update-field', 'is_opening', Boolean($event))"
              >
                期初持仓补录
              </el-checkbox>
              <span class="opening-toggle-hint">
                补录历史已有老仓，保留累计成本与浮盈，不将历史价差计入建仓当日盈亏
              </span>
            </div>
          </el-col>
        </el-row>

        <el-row v-else :gutter="16">
          <el-col :span="24">
            <el-form-item label="交易金额" prop="amount">
              <el-input-number
                :model-value="form.amount"
                :precision="2"
                :min="0.01"
                style="width: 100%"
                :controls="false"
                placeholder="0.00"
                @update:model-value="emit('update-field', 'amount', $event ?? 0)"
              />
            </el-form-item>
          </el-col>
        </el-row>
      </template>

      <template v-if="step === 1 || editingId">
        <template v-if="editingId">
          <el-divider style="margin: 8px 0 16px" />
        </template>
        <el-alert
          v-if="editingId"
          type="info"
          :closable="false"
          show-icon
          title="修改金额/类型将自动联动计算并更新关联资产的账户余额"
          style="margin-bottom: 16px"
        />

        <el-row :gutter="16">
          <el-col :xs="24" :sm="14">
            <el-form-item
              :label="isInvestmentPositionType(form.transaction_type) ? '投资标的资产' : '资产账户'"
              prop="asset_id"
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
                :placeholder="
                  isInvestmentPositionType(form.transaction_type)
                    ? '选择投资标的（账户 / 分类 / 资产）'
                    : '选择资产账户（账户 / 分类 / 资产）'
                "
                style="width: 100%"
                filterable
                clearable
                separator=" / "
                @update:model-value="onAssetSelect"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="24" :sm="10">
            <el-form-item label="结算币种" prop="currency">
              <el-select
                :model-value="form.currency"
                placeholder="默认 CNY"
                style="width: 100%"
                @update:model-value="emit('update-field', 'currency', $event)"
              >
                <el-option v-for="cur in currencyOptions" :key="cur" :label="cur" :value="cur" />
              </el-select>
            </el-form-item>
          </el-col>
        </el-row>

        <el-row v-if="!isCorporateActionType(form.transaction_type)" :gutter="16">
          <el-col :span="24">
            <el-form-item :label="linkedAccountLabel" prop="linked_asset_id">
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
                placeholder="选择资金账户（可选）"
                clearable
                style="width: 100%"
                filterable
                separator=" / "
                @update:model-value="onLinkedAssetSelect"
              />
              <div
                v-if="form.transaction_type === 'buy' && form.is_opening"
                class="opening-sub-hint"
              >
                期初补录通常无需扣减当前资金账户余额，可留空
              </div>
              <el-alert
                v-if="overdraftPreview?.willOverdraft"
                type="warning"
                :closable="false"
                show-icon
                class="overdraft-alert"
                style="margin-top: 8px"
              >
                <template #title>
                  扣款账户「{{ overdraftPreview.assetName }}」余额不足，扣款后将变为
                  {{ formatCurrency(overdraftPreview.projectedBalance, overdraftPreview.currency) }}
                </template>
                <div class="opening-sub-hint" style="margin-top: 0">
                  当前可用余额
                  {{ formatCurrency(overdraftPreview.currentBalance, overdraftPreview.currency) }}，
                  本次买入含手续费需扣款
                  {{ formatCurrency(overdraftPreview.requiredDebit, overdraftPreview.currency) }}。
                  保存时将二次确认是否透支，或可更换资金账户/留空扣款账户。
                </div>
              </el-alert>
            </el-form-item>
          </el-col>
        </el-row>

        <el-alert
          v-if="showOpeningDeviationAlert"
          type="warning"
          :closable="false"
          show-icon
          style="margin-bottom: 14px"
        >
          <template #title>
            买入单价（{{ form.price_per_unit }}）与标的当前净值（{{
              Number(selectedTargetAsset?.net_value || 0).toFixed(4)
            }}）偏差超过 20%
          </template>
          <div class="deviation-alert-body">
            <span>若为历史持仓补录，建议开启「期初持仓补录」，避免建仓当日收益率失真。</span>
            <el-button
              type="warning"
              size="small"
              plain
              @click="emit('update-field', 'is_opening', true)"
            >
              设为期初补录
            </el-button>
          </div>
        </el-alert>

        <el-row :gutter="16">
          <el-col :xs="24" :sm="12">
            <el-form-item label="交易分类" prop="category_id">
              <el-cascader
                :model-value="form._catPath"
                :options="categoryTree as unknown as CascaderOption[]"
                :props="{ checkStrictly: true, value: 'id', label: 'name', children: 'children' }"
                placeholder="选择交易分类"
                style="width: 100%"
                clearable
                @update:model-value="onCatSelect"
              />
            </el-form-item>
          </el-col>
          <el-col :xs="24" :sm="12">
            <el-form-item label="交易日期" prop="transaction_date">
              <el-date-picker
                :model-value="form.transaction_date"
                type="datetime"
                value-format="YYYY-MM-DD HH:mm:ss"
                style="width: 100%"
                placeholder="选择日期"
                @update:model-value="emit('update-field', 'transaction_date', $event || '')"
              />
            </el-form-item>
          </el-col>
        </el-row>

        <el-form-item label="备注说明">
          <el-input
            :model-value="form.note"
            type="textarea"
            :rows="2"
            placeholder="添加交易备注说明..."
            @update:model-value="emit('update-field', 'note', $event)"
          />
        </el-form-item>
      </template>
    </el-form>

    <template #footer>
      <div class="dialog-footer">
        <el-button class="cancel-btn" @click="emit('update:visible', false)">取消</el-button>
        <el-button v-if="!editingId && step > 0" @click="emit('update:step', step - 1)"
          >上一步</el-button
        >
        <el-button v-if="!editingId && step === 0" type="primary" @click="emit('next-step')"
          >下一步</el-button
        >
        <el-button
          v-else
          type="primary"
          class="save-btn"
          :loading="saving"
          @click="emit('submit', formRef)"
        >
          保存记录
        </el-button>
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { getActivePinia } from 'pinia'
import type { CascaderOption, FormInstance, FormRules } from 'element-plus'
import { formatCurrency } from '@/utils/format'
import { buildAssetCascaderOptions, formatAssetLeafBase } from '@/utils/asset-cascader'
import { isOpeningPriceDeviation } from '@/utils/daily-pnl-display'
import { computeBuyOverdraftPreview } from '@/utils/transaction-overdraft'
import { isCorporateActionType, isInvestmentPositionType } from '@/utils/transaction-types'
import { maskAmountText } from '@/stores/display-settings'
import { useMarketStore } from '@/stores/market'
import type { TransactionFormState } from '@/composables/useTransactionsPage'
import type { CategoryCascaderNode } from '@/utils/category-tree'
import type { Asset, Category, Transaction } from '@/types'

const props = defineProps<{
  visible: boolean
  editingId: number | null
  editingTransaction?: Transaction | null
  step: number
  saving: boolean
  form: TransactionFormState
  rules: FormRules
  transactionTypes: { value: Transaction['transaction_type']; label: string }[]
  currencyOptions: string[]
  categoryTree: CategoryCascaderNode[]
  assetCategories?: Category[]
  quantityUnit: string
  selectableTargetAssets: Asset[]
  selectableLinkedAssets: Asset[]
  linkedAccountLabel: string
  isTradingType: (t: string) => boolean
  targetAssetOptionLabel: (a: Asset) => string
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  'update:step': [v: number]
  'update-field': [field: keyof TransactionFormState, value: unknown]
  'type-change': [type: string]
  'asset-change': [assetId: number | null]
  'cat-change': [val: number | number[] | null | undefined]
  'calculate-amount': []
  'next-step': []
  submit: [formEl: FormInstance | undefined]
}>()

const formRef = ref<FormInstance>()

const selectedTargetAsset = computed(
  () => props.selectableTargetAssets.find((a) => a.id === props.form.asset_id) ?? null,
)

const showOpeningDeviationAlert = computed(
  () =>
    props.form.transaction_type === 'buy' &&
    !props.form.is_opening &&
    isOpeningPriceDeviation(props.form.price_per_unit, selectedTargetAsset.value?.net_value),
)

const selectedLinkedAsset = computed(
  () => props.selectableLinkedAssets.find((a) => a.id === props.form.linked_asset_id) ?? null,
)

const targetAssetCascaderOptions = computed(() =>
  buildAssetCascaderOptions({
    assets: props.selectableTargetAssets,
    categories: props.assetCategories,
    isAssetDisabled: (a) =>
      props.form.transaction_type === 'sell' && !props.editingId && Number(a.quantity || 0) <= 0,
    formatAssetLabel: (a) => {
      const valText = maskAmountText(formatCurrency(a.current_value, a.currency))
      const base = formatAssetLeafBase(a)
      if (isInvestmentPositionType(props.form.transaction_type)) {
        const qty = Number(a.quantity || 0)
        const suffix =
          props.form.transaction_type === 'sell' && !props.editingId && qty <= 0
            ? '无持仓'
            : `持仓 ${maskAmountText(String(qty))}`
        return `${base} (${suffix}, ${valText})`
      }
      return `${base} (${valText})`
    },
  }),
)

const linkedAssetCascaderOptions = computed(() =>
  buildAssetCascaderOptions({
    assets: props.selectableLinkedAssets,
    categories: props.assetCategories,
    isAssetDisabled: (a) => a.id === props.form.asset_id,
    formatAssetLabel: (a) =>
      `${formatAssetLeafBase(a)} (${maskAmountText(formatCurrency(a.current_value, a.currency))})`,
  }),
)

const overdraftPreview = computed(() =>
  computeBuyOverdraftPreview({
    transactionType: props.form.transaction_type,
    linkedAsset: selectedLinkedAsset.value,
    amount: props.form.amount,
    fee: props.form.fee,
    currency: props.form.currency,
    rates: getActivePinia() ? useMarketStore().rates : {},
    editingRecord: props.editingTransaction ?? null,
  }),
)

function onTypeSelect(val: Transaction['transaction_type']) {
  emit('update-field', 'transaction_type', val)
  emit('type-change', val)
}

function onPriceUpdate(val: number | undefined) {
  emit('update-field', 'price_per_unit', val ?? 0)
  emit('calculate-amount')
}

function onQtyUpdate(val: number | undefined) {
  emit('update-field', 'quantity', val ?? 0)
  emit('calculate-amount')
}

function normalizeAssetId(val: unknown): number | null {
  if (val == null || val === '') return null
  const n = Number(val)
  return Number.isFinite(n) ? n : null
}

function onAssetSelect(val: unknown) {
  const id = normalizeAssetId(val)
  emit('update-field', 'asset_id', id)
  emit('asset-change', id)
}

function onLinkedAssetSelect(val: unknown) {
  emit('update-field', 'linked_asset_id', normalizeAssetId(val))
}

function onCatSelect(val: unknown) {
  const path = Array.isArray(val) ? (val as number[]) : []
  emit('update-field', '_catPath', path)
  emit('cat-change', path.length ? path : typeof val === 'number' ? val : null)
}
</script>

<style scoped>
.trading-fields {
  background: var(--mf-surface-muted);
  padding: 12px 12px 0 12px;
  border-radius: var(--mf-radius-md);
  border: 1px solid var(--mf-border);
  margin-bottom: 16px;
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}

.opening-toggle-box {
  display: flex;
  flex-direction: column;
  gap: 2px;
  padding-bottom: 12px;
}

.opening-toggle-hint,
.opening-sub-hint {
  font-size: 12px;
  color: var(--el-text-color-secondary);
  line-height: 1.4;
}

.opening-sub-hint {
  margin-top: 4px;
}

.deviation-alert-body {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  flex-wrap: wrap;
}
</style>
