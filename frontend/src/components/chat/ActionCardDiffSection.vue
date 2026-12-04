<template>
  <div>
    <div v-if="actionData.data.danger_warning" class="danger-warning-box">
      <Icon icon="ph:warning-bold" class="danger-warning-icon" />
      <div class="danger-warning-content">
        <div class="danger-warning-title">{{ actionData.data.danger_warning }}</div>
        <div v-if="actionData.data.target_summary" class="danger-warning-target">
          目标对象：{{ actionData.data.target_summary }}
        </div>
      </div>
    </div>
    <div v-else-if="actionData.data.target_summary" class="target-summary-line">
      <Icon icon="ph:target-bold" class="summary-icon" />
      <span>{{ actionData.data.target_summary }}</span>
    </div>

    <div v-if="diffItems.length > 0" class="diff-table">
      <div class="diff-header">
        <span>修改字段</span>
        <span>修改前</span>
        <span>修改后</span>
      </div>
      <div v-for="(item, idx) in diffItems" :key="item.field || idx" class="diff-row">
        <span class="diff-label">{{ item.label || item.field }}</span>
        <span class="diff-before" :class="{ 'mf-amount-mask': item.is_amount }">{{
          item.before ?? '—'
        }}</span>
        <span class="diff-after" :class="{ 'mf-amount-mask': item.is_amount }">{{
          item.after ?? '—'
        }}</span>
      </div>
    </div>

    <div v-else-if="detailItems.length > 0" class="form-grid">
      <div v-for="(item, idx) in detailItems" :key="`${item.label}-${idx}`" class="form-item">
        <label>{{ item.label }}</label>
        <div class="readonly-field" :class="{ 'mf-amount-mask': item.is_amount }">
          {{ item.value }}
        </div>
      </div>
    </div>

    <div v-else-if="fallbackDetails.length > 0" class="form-grid">
      <div v-for="(item, idx) in fallbackDetails" :key="`${item.label}-${idx}`" class="form-item">
        <label>{{ item.label }}</label>
        <div class="readonly-field" :class="{ 'mf-amount-mask': item.is_amount }">
          {{ item.value }}
        </div>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { Icon } from '@iconify/vue'
import type { ActionDetailItem, ActionDiffItem, ProposedAction } from '@/components/ActionCard.vue'

const props = defineProps<{
  actionData: ProposedAction
}>()

const diffItems = computed<ActionDiffItem[]>(() => {
  return Array.isArray(props.actionData.data.diff) ? props.actionData.data.diff : []
})

const detailItems = computed<ActionDetailItem[]>(() => {
  return Array.isArray(props.actionData.data.target_details)
    ? props.actionData.data.target_details
    : []
})

const fallbackDetails = computed<ActionDetailItem[]>(() => {
  const d = props.actionData.data
  const items: ActionDetailItem[] = []
  if (d.name) items.push({ label: '名称', value: String(d.name) })
  if (d.asset_type) items.push({ label: '类型', value: String(d.asset_type) })
  if (d.currency) items.push({ label: '币种', value: String(d.currency) })
  if (d.monthly_limit !== undefined)
    items.push({
      label: '月度预算',
      value: `¥${Number(d.monthly_limit).toFixed(2)}`,
      is_amount: true,
    })
  if (d.alert_threshold_pct !== undefined)
    items.push({ label: '预警阈值', value: `${Number(d.alert_threshold_pct)}%` })
  if (d.amount !== undefined && d.monthly_limit === undefined)
    items.push({ label: '金额', value: `¥${Number(d.amount).toFixed(2)}`, is_amount: true })
  if (d.frequency) items.push({ label: '定投频率', value: String(d.frequency) })
  if (d.target_asset_name) items.push({ label: '目标资产', value: String(d.target_asset_name) })
  if (d.funding_asset_name) items.push({ label: '扣款账户', value: String(d.funding_asset_name) })
  if (d.category_name) items.push({ label: '分类', value: String(d.category_name) })
  if (d.date) items.push({ label: '日期', value: String(d.date) })
  if (d.note) items.push({ label: '备注', value: String(d.note) })
  return items
})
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

.danger-warning-box {
  display: flex;
  align-items: flex-start;
  gap: 8px;
  padding: 10px 12px;
  margin-bottom: 10px;
  border-radius: 8px;
  background: rgba(var(--mf-danger-rgb), 0.1);
  border: 1px solid rgba(var(--mf-danger-rgb), 0.28);
  color: var(--mf-danger);
  font-size: 12.5px;
  line-height: 1.45;
}

.danger-warning-icon {
  font-size: 16px;
  flex-shrink: 0;
  margin-top: 2px;
  color: var(--mf-danger);
}

.danger-warning-title {
  font-weight: 600;
}

.danger-warning-target {
  margin-top: 2px;
  font-size: 12px;
  opacity: 0.9;
}

.target-summary-line {
  display: flex;
  align-items: center;
  gap: 6px;
  padding: 6px 10px;
  margin-bottom: 10px;
  border-radius: 8px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  font-size: 12.5px;
  font-weight: 500;
  color: var(--mf-text-main);
}

.summary-icon {
  font-size: 14px;
  color: var(--el-color-primary);
  flex-shrink: 0;
}

.diff-table {
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  overflow: hidden;
  font-size: 12.5px;
}

.diff-header,
.diff-row {
  display: grid;
  grid-template-columns: 1fr 1fr 1fr;
  gap: 8px;
  padding: 7px 10px;
  align-items: center;
}

.diff-header {
  background: var(--mf-surface-muted);
  font-weight: 600;
  color: var(--mf-text-secondary);
  font-size: 11.5px;
  border-bottom: 1px solid var(--mf-border);
}

.diff-row {
  border-bottom: 1px solid var(--mf-border);
}

.diff-row:last-child {
  border-bottom: none;
}

.diff-label {
  color: var(--mf-text-main);
  font-weight: 500;
}

.diff-before {
  color: var(--mf-text-muted);
  text-decoration: line-through;
  word-break: break-word;
}

.diff-after {
  color: var(--mf-success);
  font-weight: 600;
  word-break: break-word;
}

@media (max-width: 640px) {
  .form-grid {
    grid-template-columns: 1fr;
  }
}
</style>
