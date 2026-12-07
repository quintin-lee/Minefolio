<template>
  <div
    class="action-card"
    :class="[cardStatus, actionData.action_type, { 'is-danger': isDangerAction }]"
  >
    <!-- Header -->
    <div class="card-header">
      <div class="header-badge">
        <Icon :icon="headerIcon" class="badge-icon" />
        <span class="badge-text">{{ headerTitle }}</span>
      </div>
      <div class="status-indicator">
        <span v-if="cardStatus === 'pending'" class="status-tag pending">待确认</span>
        <span v-else-if="cardStatus === 'executing'" class="status-tag executing">入库中...</span>
        <span v-else-if="cardStatus === 'executed'" class="status-tag executed">
          <Icon icon="ph:check-circle-fill" /> 已入库
        </span>
        <span v-else-if="cardStatus === 'cancelled'" class="status-tag cancelled">已取消</span>
      </div>
    </div>

    <!-- Form Content -->
    <div class="card-body">
      <ActionCardParamsEditor
        v-if="hasCustomParamsEditor"
        :action-data="actionData"
        :form="form"
        :available-assets="availableAssets"
        :available-categories="availableCategories"
        :is-readonly="isReadonly"
        :category-type-label="categoryTypeLabel"
        @update-field="handleUpdateField"
      />
      <ActionCardDiffSection v-else :action-data="actionData" />
    </div>

    <!-- Footer Actions -->
    <div v-if="cardStatus === 'pending'" class="card-footer">
      <el-button size="small" @click="handleCancel">取消</el-button>
      <el-tooltip
        v-if="!draftToken"
        content="该卡片缺少服务端签发的确认令牌（须由 AI 通过 propose 工具发起），为防伪造已禁止写入"
      >
        <el-button type="info" size="small" disabled>
          <Icon icon="ph:shield-warning-bold" class="btn-icon" />
          <span>写入已禁用</span>
        </el-button>
      </el-tooltip>
      <el-button
        v-else
        :type="isDangerAction ? 'danger' : 'primary'"
        size="small"
        :loading="loading"
        class="confirm-btn"
        @click="handleConfirm"
      >
        <Icon
          :icon="
            isDangerAction
              ? ACTION_UI_META[actionData.action_type]?.icon || 'ph:trash-bold'
              : 'ph:lightning-fill'
          "
          class="btn-icon"
        />
        <span>{{ confirmBtnLabel }}</span>
      </el-button>
    </div>

    <!-- Success Message -->
    <div v-if="cardStatus === 'executed'" class="card-success-banner">
      <Icon icon="ph:check-circle" class="success-icon" />
      <span>{{ successBannerText }}</span>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, reactive, computed, onMounted, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { Icon } from '@iconify/vue'
import { assetsApi } from '@/api/assets'
import { confirmAction as confirmAiAction } from '@/api/ai'
import { useCategoryStore } from '@/stores/category'
import { useChatStore } from '@/stores/chat'
import { localNow, normalizeDateTime } from '@/utils/format'
import { extractErrorMessage } from '@/utils/error-i18n'
import { emitDataUpdated, mapActionTypeToDomains } from '@/utils/data-events'
import { ACTION_UI_META, type ActionType } from '@/utils/normalize-action'
import ActionCardDiffSection from '@/components/chat/ActionCardDiffSection.vue'
import ActionCardParamsEditor from '@/components/chat/ActionCardParamsEditor.vue'
import type { Asset, Category } from '@/types'

export interface ActionDiffItem {
  field?: string
  label: string
  before?: string | number
  after?: string | number
  is_amount?: boolean
}

export interface ActionDetailItem {
  label: string
  value: string | number
  is_amount?: boolean
}

export interface ProposedAction {
  action_type: ActionType
  status?: 'proposed' | 'pending' | 'executed' | 'cancelled'
  data: {
    type?: 'expense' | 'income' | 'asset' | 'transaction' | string
    amount?: number
    category_id?: number
    category_name?: string
    asset_id?: number
    asset_name?: string
    date?: string
    note?: string
    from_asset_id?: number
    from_asset_name?: string
    to_asset_id?: number
    to_asset_name?: string
    fee?: number
    name?: string
    color?: string
    parent_id?: number
    asset_type?: string
    currency?: string
    icon?: string
    ledger_id?: number
    goal_id?: number
    target_amount?: number
    current_amount?: number
    deadline?: string
    transaction_type?: string
    linked_asset_id?: number
    linked_asset_name?: string
    quantity?: number
    price?: number
    expense_id?: number
    tx_id?: number
    plan_id?: number
    budget_id?: number
    monthly_limit?: number
    alert_threshold_pct?: number
    frequency?: string
    day_of_period?: number
    target_asset_name?: string
    funding_asset_name?: string
    operation?: 'create' | 'update' | 'delete' | string
    risk_level?: string
    danger_warning?: string
    target_summary?: string
    diff?: ActionDiffItem[]
    target_details?: ActionDetailItem[]
    draft_args_json?: string
    draft_token?: string
    [key: string]: unknown
  }
}

const props = defineProps<{
  actionData: ProposedAction
}>()

const emit = defineEmits<{
  (e: 'executed', action: ProposedAction): void
  (e: 'cancelled'): void
}>()

function notifyExecuted() {
  emitDataUpdated(mapActionTypeToDomains(props.actionData.action_type), 'copilot')
  emit('executed', { ...props.actionData, status: 'executed' })
}

const categoryStore = useCategoryStore()
const chatStore = useChatStore()
const availableAssets = ref<Asset[]>([])
const loading = ref(false)
const cardStatus = ref<'pending' | 'executing' | 'executed' | 'cancelled'>(
  props.actionData.status === 'executed'
    ? 'executed'
    : props.actionData.status === 'cancelled'
      ? 'cancelled'
      : 'pending',
)

watch(
  () => props.actionData.status,
  (newStatus) => {
    if (newStatus === 'executed') {
      cardStatus.value = 'executed'
    } else if (newStatus === 'cancelled') {
      cardStatus.value = 'cancelled'
    } else if (newStatus === 'pending') {
      cardStatus.value = 'pending'
    }
  },
)

const form = reactive({
  type: props.actionData.data.type || 'expense',
  amount: Number(props.actionData.data.amount) || 0,
  category_id: Number(props.actionData.data.category_id) || undefined,
  asset_id: Number(props.actionData.data.asset_id) || undefined,
  from_asset_id: Number(props.actionData.data.from_asset_id) || undefined,
  to_asset_id: Number(props.actionData.data.to_asset_id) || undefined,
  date: normalizeDateTime(props.actionData.data.date, localNow()),
  fee: Number(props.actionData.data.fee) || 0,
  note: props.actionData.data.note || '',
})

function handleUpdateField(field: keyof typeof form, value: unknown) {
  ;(form as Record<string, unknown>)[field] = value
}

const CUSTOM_EDITOR_TYPES = new Set([
  'daily_expense',
  'transfer',
  'create_category',
  'create_tag',
  'savings_goal',
  'transaction',
])

const hasCustomParamsEditor = computed(() => CUSTOM_EDITOR_TYPES.has(props.actionData.action_type))
const draftToken = computed(() => props.actionData.data.draft_token || '')
const isReadonly = computed(() => cardStatus.value !== 'pending' || Boolean(draftToken.value))
const isDangerAction = computed(
  () =>
    Boolean(ACTION_UI_META[props.actionData.action_type]?.danger) ||
    props.actionData.action_type.startsWith('delete_') ||
    props.actionData.data.operation === 'delete',
)

const headerTitle = computed(() => {
  const type = props.actionData.action_type
  if (type === 'daily_expense') {
    return form.type === 'income' ? '拟记日常收入' : '拟记日常支出'
  }
  if (type === 'savings_goal') {
    return Number(props.actionData.data.goal_id || 0) > 0 ? '拟更新储蓄目标' : '拟新建储蓄目标'
  }
  return ACTION_UI_META[type]?.title || '待确认操作'
})

const headerIcon = computed(() => {
  const type = props.actionData.action_type
  if (type === 'daily_expense') {
    return form.type === 'income' ? 'ph:arrow-fat-down-bold' : 'ph:shopping-bag-bold'
  }
  return ACTION_UI_META[type]?.icon || 'ph:check-circle-bold'
})

const categoryTypeLabel = computed(() => {
  const t = String(props.actionData.data.type || 'expense')
  if (t === 'expense') return '支出'
  if (t === 'income') return '收入'
  if (t === 'asset') return '资产'
  if (t === 'transaction') return '交易'
  return t
})

const confirmBtnLabel = computed(() => {
  const type = props.actionData.action_type
  if (type === 'daily_expense' || type === 'transfer') return '确认记账入库'
  if (type === 'savings_goal') return '确认保存目标'
  return ACTION_UI_META[type]?.confirmLabel || '确认执行'
})

const successBannerText = computed(() => {
  const type = props.actionData.action_type
  return ACTION_UI_META[type]?.successBanner || '操作已执行并生效！'
})

const availableCategories = computed<Category[]>(() => {
  if (form.type === 'expense') {
    return categoryStore.expenseCategories.length > 0
      ? categoryStore.expenseCategories
      : categoryStore.allNodes
  }
  if (form.type === 'income') {
    return categoryStore.incomeCategories.length > 0
      ? categoryStore.incomeCategories
      : categoryStore.allNodes
  }
  return categoryStore.allNodes
})

onMounted(async () => {
  try {
    if (!categoryStore.loaded && categoryStore.allNodes.length === 0) {
      await categoryStore.loadCategories()
    }
    const res = await assetsApi.list({ page_size: 100 })
    if (res && res.list) {
      availableAssets.value = res.list
    }
    if (!draftToken.value) {
      if (
        props.actionData.action_type === 'daily_expense' &&
        !form.asset_id &&
        availableAssets.value.length > 0
      ) {
        form.asset_id = availableAssets.value[0]!.id
      }
      if (props.actionData.action_type === 'transfer') {
        if (!form.from_asset_id && availableAssets.value.length > 0) {
          form.from_asset_id = availableAssets.value[0]!.id
        }
        if (!form.to_asset_id && availableAssets.value.length > 1) {
          form.to_asset_id = availableAssets.value[1]!.id
        }
      }
      if (
        props.actionData.action_type === 'daily_expense' &&
        !form.category_id &&
        availableCategories.value.length > 0
      ) {
        form.category_id = availableCategories.value[0]!.id
      }
    }
  } catch {
    // ignore
  }
})

function buildCanonicalArgs(): Record<string, unknown> {
  if (props.actionData.data.draft_args_json) {
    try {
      const parsed = JSON.parse(props.actionData.data.draft_args_json)
      if (parsed && Object.keys(parsed).length > 0) return parsed
    } catch {
      /* fallback below */
    }
  }
  const d = props.actionData.data
  if (props.actionData.action_type === 'create_category') {
    return {
      name: d.name || '',
      type: d.type || 'expense',
      parent_id: Number(d.parent_id || 0),
      asset_type: d.asset_type || 'cash',
      currency: d.currency || 'CNY',
      icon: d.icon || '',
      ledger_id: Number(d.ledger_id || 0),
    }
  }
  if (props.actionData.action_type === 'create_tag') {
    return { name: d.name || '', color: d.color || '#c8a46b' }
  }
  if (props.actionData.action_type === 'savings_goal') {
    return {
      goal_id: Number(d.goal_id || 0),
      name: d.name || '',
      target_amount: Number(d.target_amount || 0),
      current_amount: Number(d.current_amount || 0),
      deadline: d.deadline || '',
      note: d.note || '',
    }
  }
  if (props.actionData.action_type === 'transaction') {
    return {
      transaction_type: d.transaction_type || '',
      amount: Number(d.amount || 0),
      asset_id: Number(d.asset_id || 0),
      linked_asset_id: Number(d.linked_asset_id || 0),
      quantity: Number(d.quantity || 0),
      price: Number(d.price || 0),
      fee: Number(d.fee || 0),
      date: d.date || '',
      note: d.note || '',
    }
  }
  const excluded = new Set([
    'draft_token',
    'draft_args_json',
    'propose_success',
    'action_type',
    'status',
    'diff',
    'target_details',
    'danger_warning',
    'target_summary',
    'operation',
    'risk_level',
    'message',
  ])
  const fallback: Record<string, unknown> = {}
  for (const [k, v] of Object.entries(d)) {
    if (!excluded.has(k) && v !== undefined && v !== null) {
      fallback[k] = v
    }
  }
  return fallback
}

function isReplayMessage(msg: string): boolean {
  return (
    msg.includes('已被使用') || msg.toLowerCase().includes('replay') || msg.includes('consumed')
  )
}

async function handleConfirm() {
  if (loading.value) return
  if (
    (props.actionData.action_type === 'daily_expense' ||
      props.actionData.action_type === 'transfer' ||
      props.actionData.action_type === 'transaction') &&
    form.amount <= 0
  ) {
    ElMessage.warning('请输入有效的金额')
    return
  }

  loading.value = true
  cardStatus.value = 'executing'

  try {
    if (!draftToken.value) {
      cardStatus.value = 'pending'
      loading.value = false
      ElMessage.error('该卡片缺少服务端签发的确认令牌，已阻止写入。请让 AI 重新发起 propose')
      return
    }

    let payload: Record<string, unknown>
    let replayHint = '该操作此前已执行入库'
    if (props.actionData.action_type === 'daily_expense') {
      replayHint = '该操作此前已记账入库'
    } else if (props.actionData.action_type === 'transfer') {
      replayHint = '该操作此前已转账入库'
    }

    if (props.actionData.data.draft_args_json) {
      payload = {
        ...buildCanonicalArgs(),
        action_type: props.actionData.action_type,
      }
    } else if (props.actionData.action_type === 'daily_expense') {
      if (!form.asset_id) {
        ElMessage.warning('请选择扣款或收款账户')
        cardStatus.value = 'pending'
        loading.value = false
        return
      }
      if (!form.category_id) {
        ElMessage.warning('请选择分类')
        cardStatus.value = 'pending'
        loading.value = false
        return
      }
      payload = {
        action_type: 'daily_expense',
        amount: form.amount,
        type: form.type,
        date: form.date,
        category_id: form.category_id,
        asset_id: form.asset_id,
        note: form.note || '',
      }
    } else if (props.actionData.action_type === 'transfer') {
      if (!form.from_asset_id || !form.to_asset_id) {
        ElMessage.warning('请选择转出与转入账户')
        cardStatus.value = 'pending'
        loading.value = false
        return
      }
      if (form.from_asset_id === form.to_asset_id) {
        ElMessage.warning('转出与转入账户不能相同')
        cardStatus.value = 'pending'
        loading.value = false
        return
      }
      payload = {
        action_type: 'transfer',
        amount: form.amount,
        from_asset_id: form.from_asset_id,
        to_asset_id: form.to_asset_id,
        date: form.date,
        note: form.note || '',
      }
    } else {
      payload = {
        ...buildCanonicalArgs(),
        action_type: props.actionData.action_type,
      }
    }

    const res = (await confirmAiAction({
      ...payload,
      action_type: props.actionData.action_type,
      draft_token: draftToken.value,
      session_id: chatStore.currentSessionId ?? undefined,
    })) as unknown as { success?: boolean; error?: string; message?: string }

    if (res?.error || res?.success === false) {
      const errText = res?.error || res?.message || '操作失败，请重试'
      if (isReplayMessage(errText)) {
        cardStatus.value = 'executed'
        ElMessage.info(replayHint)
        notifyExecuted()
        return
      }
      throw new Error(errText)
    }

    categoryStore.invalidate()
    cardStatus.value = 'executed'
    ElMessage.success(successBannerText.value)
    notifyExecuted()
  } catch (err: unknown) {
    const errMsg = extractErrorMessage(err, '操作失败，请重试')
    if (errMsg.includes('已被使用') || errMsg.toLowerCase().includes('replay')) {
      cardStatus.value = 'executed'
      ElMessage.info('该操作此前已记账入库')
      notifyExecuted()
    } else {
      cardStatus.value = 'pending'
      ElMessage.error(errMsg)
    }
  } finally {
    loading.value = false
  }
}

function handleCancel() {
  cardStatus.value = 'cancelled'
  emit('cancelled')
}
</script>

<style scoped>
.action-card {
  margin: 14px 0;
  border-radius: 14px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface);
  backdrop-filter: blur(16px);
  box-shadow: var(--mf-shadow-md);
  overflow: hidden;
  transition: all 0.25s ease;
}

.action-card.pending {
  border-color: var(--mf-border-hover);
  box-shadow:
    var(--mf-shadow-md),
    0 0 16px rgba(var(--mf-primary-rgb), 0.06);
}

.action-card.executed {
  border-color: rgba(var(--mf-success-rgb), 0.4);
  background: rgba(var(--mf-success-rgb), 0.04);
}

.action-card.cancelled {
  opacity: 0.7;
  border-color: var(--mf-border);
}

.card-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  padding: 10px 16px;
  background: var(--mf-surface-muted);
  border-bottom: 1px solid var(--mf-border);
}

.header-badge {
  display: flex;
  align-items: center;
  gap: 8px;
  font-weight: 600;
  font-size: 13.5px;
  color: var(--mf-text-main);
}

.badge-icon {
  font-size: 17px;
  color: var(--mf-primary);
}

.status-tag {
  font-size: 11px;
  padding: 2px 10px;
  border-radius: 20px;
  font-weight: 600;
}

.status-tag.pending {
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.status-tag.executing {
  background: var(--mf-warning-light);
  color: var(--mf-warning);
  border: 1px solid var(--mf-warning-border);
}

.status-tag.executed {
  display: flex;
  align-items: center;
  gap: 4px;
  background: var(--mf-success-light);
  color: var(--mf-success);
  border: 1px solid var(--mf-success-border);
}

.status-tag.cancelled {
  background: var(--mf-surface-muted);
  color: var(--mf-text-muted);
  border: 1px solid var(--mf-border);
}

.card-body {
  padding: 14px 16px;
}

.card-footer {
  display: flex;
  justify-content: flex-end;
  align-items: center;
  gap: 10px;
  padding: 12px 16px;
  background: var(--mf-surface-muted);
  border-top: 1px solid var(--mf-border);
}

.confirm-btn {
  display: flex;
  align-items: center;
  gap: 6px;
  background: linear-gradient(135deg, var(--mf-primary), var(--mf-accent)) !important;
  border: none !important;
  font-weight: 600;
  box-shadow: 0 2px 8px rgba(var(--mf-accent-rgb), 0.22);
  color: var(--mf-on-primary) !important;
}

.confirm-btn:hover {
  opacity: 0.92;
}

.btn-icon {
  font-size: 14px;
}

.card-success-banner {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 10px 16px;
  background: rgba(var(--mf-success-rgb), 0.1);
  color: var(--mf-success);
  font-size: 12.5px;
  font-weight: 500;
  border-top: 1px solid rgba(var(--mf-success-rgb), 0.2);
}

.success-icon {
  font-size: 18px;
  color: var(--mf-success);
}

.action-card.is-danger {
  border-color: rgba(var(--mf-danger-rgb), 0.45);
  background: rgba(var(--mf-danger-rgb), 0.03);
}

.action-card.is-danger .card-header {
  background: rgba(var(--mf-danger-rgb), 0.08);
  border-bottom-color: rgba(var(--mf-danger-rgb), 0.2);
}

.action-card.is-danger .badge-icon,
.action-card.is-danger .badge-text {
  color: var(--mf-danger);
}
</style>
