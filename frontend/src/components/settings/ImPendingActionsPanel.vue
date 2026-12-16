<template>
  <div class="pending-actions-section">
    <div class="pending-header">
      <div class="pending-title-row">
        <Icon icon="ph:tray-arrow-down-bold" width="18" class="pending-icon" />
        <h4>{{ t('settings.imPendingTitle') }}</h4>
        <el-tag size="small" :type="pendingActions.length > 0 ? 'warning' : 'info'" round>
          {{ pendingActions.length }}
        </el-tag>
      </div>
      <el-button size="small" :loading="loading" @click="fetchPendingActions">
        <Icon icon="ph:arrows-clockwise" width="14" style="margin-right: 4px" />
        {{ t('common.refresh') }}
      </el-button>
    </div>

    <p class="export-hint">{{ t('settings.imPendingDesc') }}</p>

    <el-alert
      v-if="notFoundCode"
      type="warning"
      show-icon
      closable
      style="margin-bottom: 12px"
      :title="t('settings.imPendingCodeNotFound', { code: notFoundCode })"
      @close="notFoundCode = ''"
    />

    <div v-loading="loading" class="pending-list-wrap">
      <div v-if="pendingActions.length === 0" class="pending-empty">
        {{ t('settings.imPendingEmpty') }}
      </div>

      <div v-else class="pending-cards">
        <div
          v-for="item in pendingActions"
          :key="item.code"
          class="pending-card"
          :class="{ 'is-highlighted': normalizedHighlight === item.code.toUpperCase() }"
        >
          <div class="pending-card-top">
            <div class="pending-badges">
              <el-tag
                size="small"
                :type="item.source === 'receipt_ocr' ? 'warning' : 'info'"
                effect="light"
              >
                {{
                  item.source === 'receipt_ocr'
                    ? t('settings.imPendingSourceOcr')
                    : t('settings.imPendingSourceChat')
                }}
              </el-tag>
              <el-tag size="small" effect="plain">
                {{ actionTypeLabel(item.action_type) }}
              </el-tag>
              <el-tag size="small" type="info" effect="plain">
                {{ platformLabel(item.platform) }}
              </el-tag>
              <span class="mono pending-code">{{ item.code }}</span>
            </div>

            <el-tag
              size="small"
              :type="getRemainingSeconds(item) <= 60 ? 'danger' : 'success'"
              effect="plain"
            >
              {{ formatExpires(item) }}
            </el-tag>
          </div>

          <div class="pending-summary-row">
            <span class="pending-amount">{{ formatSummaryAmount(item) }}</span>
            <span class="pending-detail">{{ formatSummaryDetail(item) }}</span>
          </div>

          <div v-if="item.summary?.note || item.args?.note" class="pending-note">
            {{ String(item.summary?.note || item.args?.note || '') }}
          </div>

          <div class="pending-actions-row">
            <el-button
              size="small"
              type="primary"
              :loading="busyCode === item.code"
              :disabled="getRemainingSeconds(item) <= 0"
              @click="handleDirectConfirm(item)"
            >
              {{ t('settings.imPendingConfirmBtn') }}
            </el-button>
            <el-button
              size="small"
              plain
              :disabled="busyCode === item.code || getRemainingSeconds(item) <= 0"
              @click="openEditDrawer(item)"
            >
              {{ t('settings.imPendingEditConfirmBtn') }}
            </el-button>
            <el-popconfirm
              :title="t('settings.imPendingCancelConfirm', { code: item.code })"
              confirm-button-type="danger"
              @confirm="handleCancel(item)"
            >
              <template #reference>
                <el-button size="small" type="danger" link :loading="busyCode === item.code">
                  {{ t('settings.imPendingCancelBtn') }}
                </el-button>
              </template>
            </el-popconfirm>
          </div>
        </div>
      </div>
    </div>

    <ImPendingEditDrawer
      v-model="drawerVisible"
      :action="editingAction"
      :submitting="Boolean(editingAction && busyCode === editingAction.code)"
      :is-mobile="compact"
      @confirm="handleDrawerConfirm"
    />
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, ref, watch } from 'vue'
import { Icon } from '@iconify/vue'
import { t } from '@/utils/locale'
import type { ImPendingActionItem, ImPendingActionOverrides } from '@/api/im'
import { useImPendingActions } from '@/composables/useImPendingActions'
import ImPendingEditDrawer from '@/components/settings/ImPendingEditDrawer.vue'

const props = defineProps<{
  highlightCode?: string
  compact?: boolean
}>()

const {
  pendingActions,
  loading,
  loadedOnce,
  busyCode,
  getRemainingSeconds,
  formatRemaining,
  fetchPendingActions,
  confirmAction,
  cancelAction,
} = useImPendingActions()

const drawerVisible = ref(false)
const editingAction = ref<ImPendingActionItem | null>(null)
const openedDeepLinkCode = ref('')
const notFoundCode = ref('')

const normalizedHighlight = computed(() => (props.highlightCode || '').trim().toUpperCase())

function actionTypeLabel(actionType: string): string {
  if (actionType === 'transfer') return t('settings.imPendingTypeTransfer')
  if (actionType === 'transaction') return t('settings.imPendingTypeTransaction')
  return t('settings.imPendingTypeExpense')
}

function platformLabel(platform: string): string {
  if (platform === 'qq') return 'QQ'
  if (platform === 'wechat') return t('settings.imBotPlatformWechat')
  return platform
}

function formatExpires(item: ImPendingActionItem): string {
  const sec = getRemainingSeconds(item)
  if (sec <= 0) return t('settings.imPendingExpired')
  return t('settings.imPendingExpiresIn', { time: formatRemaining(sec) })
}

function formatSummaryAmount(item: ImPendingActionItem): string {
  const s = item.summary || {}
  const a = item.args || {}
  const rawAmt = String(s.amount ?? a.amount ?? '').trim()
  const currency = String(s.currency ?? a.currency ?? '').trim()
  if (!rawAmt) return '-'
  return currency ? `${currency} ${rawAmt}` : rawAmt
}

function formatSummaryDetail(item: ImPendingActionItem): string {
  const s = item.summary || {}
  const a = item.args || {}
  const parts: string[] = []
  if (item.action_type === 'transfer') {
    const from = s.from_asset_name || (a.from_asset_id ? `#${a.from_asset_id}` : '')
    const to = s.to_asset_name || (a.to_asset_id ? `#${a.to_asset_id}` : '')
    if (from || to) parts.push(`${from || '?'} → ${to || '?'}`)
  } else if (item.action_type === 'transaction') {
    const asset = s.asset_name || (a.asset_id ? `#${a.asset_id}` : '')
    const txType = s.transaction_type || String(a.transaction_type || '')
    const qty = s.quantity || (a.quantity ? String(a.quantity) : '')
    if (txType) parts.push(txType.toUpperCase())
    if (asset) parts.push(asset)
    if (qty) parts.push(`× ${qty}`)
  } else {
    if (s.category_name) parts.push(s.category_name)
    if (s.asset_name) parts.push(s.asset_name)
  }
  const dateStr = s.date || (typeof a.date === 'string' ? a.date : '')
  if (dateStr) parts.push(dateStr)
  return parts.join(' · ')
}

function openEditDrawer(item: ImPendingActionItem) {
  editingAction.value = item
  drawerVisible.value = true
}

async function handleDirectConfirm(item: ImPendingActionItem) {
  await confirmAction(item)
}

async function handleDrawerConfirm(code: string, overrides: ImPendingActionOverrides) {
  const target = pendingActions.value.find((entry) => entry.code === code) || editingAction.value
  if (!target) return
  const ok = await confirmAction(target, overrides)
  if (ok) {
    drawerVisible.value = false
    editingAction.value = null
  }
}

async function handleCancel(item: ImPendingActionItem) {
  await cancelAction(item)
}

watch(
  [normalizedHighlight, pendingActions, loadedOnce],
  ([code, list, loaded]) => {
    if (!code) {
      notFoundCode.value = ''
      return
    }
    const matched = list.find((item) => item.code.toUpperCase() === code)
    if (matched) {
      notFoundCode.value = ''
      if (openedDeepLinkCode.value !== code) {
        openedDeepLinkCode.value = code
        openEditDrawer(matched)
      }
      return
    }
    if (loaded && openedDeepLinkCode.value !== code) {
      notFoundCode.value = code
    }
  },
  { immediate: true },
)

onMounted(() => {
  void fetchPendingActions()
})

defineExpose({
  refresh: fetchPendingActions,
})
</script>

<style scoped>
.pending-actions-section {
  background: var(--mf-card-bg);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 18px 20px;
  margin-bottom: 24px;
}

.pending-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 12px;
  margin-bottom: 6px;
}

.pending-title-row {
  display: flex;
  align-items: center;
  gap: 8px;
}

.pending-title-row h4 {
  margin: 0;
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.pending-icon {
  color: var(--mf-primary);
}

.export-hint {
  margin: 0 0 12px 0;
  font-size: 13px;
  color: var(--mf-text-muted);
  line-height: 1.5;
}

.pending-empty {
  font-size: 13px;
  color: var(--mf-text-muted);
  padding: 10px 0;
}

.pending-cards {
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.pending-card {
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  padding: 12px 14px;
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.pending-card.is-highlighted {
  border-color: var(--mf-primary);
  background: var(--mf-primary-light);
}

.pending-card-top {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
}

.pending-badges {
  display: flex;
  align-items: center;
  gap: 6px;
  flex-wrap: wrap;
}

.pending-code {
  font-size: 12px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.pending-summary-row {
  display: flex;
  align-items: baseline;
  gap: 10px;
  flex-wrap: wrap;
}

.pending-amount {
  font-size: 16px;
  font-weight: 700;
  color: var(--mf-text-main);
}

.pending-detail {
  font-size: 13px;
  color: var(--mf-text-regular);
}

.pending-note {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.pending-actions-row {
  display: flex;
  align-items: center;
  gap: 10px;
  flex-wrap: wrap;
}

.mono {
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
}
</style>
