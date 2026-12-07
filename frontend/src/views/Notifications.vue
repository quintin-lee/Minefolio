<template>
  <div class="notifications-page">
    <PageHeader
      :title="isMobileRoute ? t('nav.notifications') : undefined"
      :icon="isMobileRoute ? 'ph:bell-duotone' : undefined"
      :subtitle="t('viewsPortfolio.notifications.subtitle')"
    >
      <template #actions>
        <el-button plain :disabled="!isOnline || unreadCount === 0" @click="handleMarkAllRead">
          <Icon icon="ph:checks" class="btn-icon" />
          {{ t('viewsPortfolio.notifications.markAllReadBtn') }}
        </el-button>
        <el-button plain :disabled="!isOnline" @click="handleClearRead">
          <Icon icon="ph:broom" class="btn-icon" />
          {{ t('viewsPortfolio.notifications.clearReadBtn') }}
        </el-button>
        <el-button plain :disabled="!isOnline" @click="loadNotifications">
          <Icon icon="ph:arrows-clockwise" class="btn-icon" />
          {{ t('viewsPortfolio.notifications.refreshBtn') }}
        </el-button>
      </template>
    </PageHeader>

    <el-alert
      v-if="!isOnline"
      type="warning"
      show-icon
      :title="t('viewsPortfolio.notifications.offlineAlert')"
      :closable="false"
    />

    <div class="filter-bar">
      <div class="filter-categories">
        <button
          v-for="cat in categoryOptions"
          :key="cat.value || 'all'"
          type="button"
          class="cat-chip"
          :class="{ active: selectedCategory === cat.value }"
          @click="selectCategory(cat.value)"
        >
          {{ cat.label }}
        </button>
      </div>

      <div class="filter-toggles">
        <el-switch
          v-model="unreadOnly"
          :active-text="t('viewsPortfolio.notifications.unreadOnlyLabel')"
          @change="handleFilterChange"
        />
        <el-switch
          v-if="(ledgerStore?.currentLedgerId ?? 0) > 0"
          v-model="currentLedgerOnly"
          :active-text="t('viewsPortfolio.notifications.currentLedgerOnlyLabel')"
          @change="handleFilterChange"
        />
      </div>
    </div>

    <div v-loading="loading && items.length > 0" class="notifications-list-container">
      <div class="notifications-scroll-area">
        <CardGridSkeleton v-if="loading && items.length === 0" variant="list" :count="4" />
        <div v-else-if="items.length > 0" class="notifications-list">
          <div
            v-for="item in items"
            :key="item.id"
            class="notif-card"
            :class="{
              'is-unread': !item.is_read,
              'is-expanded': expandedId === item.id,
            }"
            @click="toggleExpand(item)"
          >
            <div class="notif-header">
              <div class="notif-meta-left">
                <span v-if="!item.is_read" class="unread-dot" />
                <el-tag :type="severityTagType(item.severity)" size="small" effect="light">
                  {{ categoryLabel(item.category) }}
                </el-tag>
                <el-tag v-if="item.ledger_id > 0" size="small" type="info" effect="plain">
                  {{
                    item.ledger_name ||
                    t('viewsPortfolio.notifications.ledgerFallbackName', { id: item.ledger_id })
                  }}
                </el-tag>
                <span class="notif-time">{{ formatTimestamp(item.created_at) }}</span>
              </div>
              <div class="notif-meta-actions" @click.stop>
                <el-button
                  v-if="!item.is_read"
                  text
                  type="primary"
                  :disabled="!isOnline"
                  @click="handleMarkRead(item)"
                >
                  {{ t('viewsPortfolio.notifications.markReadBtn') }}
                </el-button>
                <el-button v-if="item.action_url" text type="primary" @click="handleNavigate(item)">
                  {{ t('viewsPortfolio.notifications.viewBtn') }}
                </el-button>
                <el-button
                  text
                  type="danger"
                  class="delete-notif-btn"
                  :aria-label="t('viewsPortfolio.notifications.deleteAriaLabel')"
                  :loading="deletingId === item.id"
                  :disabled="!isOnline || deletingId === item.id"
                  @click="handleDelete(item)"
                >
                  <Icon icon="ph:trash" class="btn-icon" />
                  {{ t('viewsPortfolio.notifications.deleteBtn') }}
                </el-button>
              </div>
            </div>

            <div class="notif-title">{{ item.title }}</div>

            <!-- eslint-disable vue/no-v-html -- rendered via renderSafeMarkdown (DOMPurify) -->
            <div
              v-if="expandedId === item.id && item.content"
              class="notif-body"
              v-html="expandedContentHtml"
            ></div>
            <!-- eslint-enable vue/no-v-html -->
            <div v-else-if="item.content" class="notif-preview">
              {{ stripPreview(item.content) }}
            </div>
          </div>
        </div>

        <EmptyState
          v-else-if="!loading"
          icon="ph:bell-slash-duotone"
          :title="t('viewsPortfolio.notifications.emptyTitle')"
          :description="t('viewsPortfolio.notifications.emptyDesc')"
        />
      </div>

      <div v-if="total > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="currentPage"
          v-model:page-size="pageSize"
          :total="total"
          :page-sizes="[10, 20, 50]"
          layout="total, sizes, prev, pager, next"
          background
          @current-change="loadNotifications"
          @size-change="handlePageSizeChange"
        />
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, watch, onMounted, onUnmounted } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import type { NotificationCategory, NotificationItem, NotificationSeverity } from '@/types'
import { listNotifications } from '@/api/notifications'
import { useNotificationStore } from '@/stores/notification'
import { useLedgerStore } from '@/stores/ledger'
import { renderSafeMarkdown } from '@/utils/markdown'
import { useI18n } from '@/composables/useI18n'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'

const { t } = useI18n()

const route = useRoute()
const router = useRouter()
const notificationStore = useNotificationStore()

let ledgerStore: ReturnType<typeof useLedgerStore> | null = null
try {
  ledgerStore = useLedgerStore()
} catch {
  ledgerStore = null
}

const isOnline = ref(typeof navigator !== 'undefined' ? navigator.onLine : true)
const isMobileRoute = computed(() => route.path.startsWith('/m/'))

const loading = ref(false)
const items = ref<NotificationItem[]>([])
const total = ref(0)
const unreadCount = ref(0)
const currentPage = ref(1)
const pageSize = ref(20)
const selectedCategory = ref<NotificationCategory | ''>('')
const unreadOnly = ref(false)
const currentLedgerOnly = ref(false)
const expandedId = ref<number>(-1)
const deletingId = ref<number>(-1)

const categoryOptions = computed<{ label: string; value: NotificationCategory | '' }[]>(() => [
  { label: t('viewsPortfolio.notifications.catAll'), value: '' },
  { label: t('viewsPortfolio.notifications.catScheduler'), value: 'scheduler' },
  { label: t('viewsPortfolio.notifications.catMarketPulse'), value: 'market_pulse' },
  { label: t('viewsPortfolio.notifications.catInsight'), value: 'insight' },
  { label: t('viewsPortfolio.notifications.catDca'), value: 'dca' },
  { label: t('viewsPortfolio.notifications.catTask'), value: 'task' },
  { label: t('viewsPortfolio.notifications.catLedger'), value: 'ledger' },
  { label: t('viewsPortfolio.notifications.catSystem'), value: 'system' },
])

function categoryLabel(cat: NotificationCategory | string): string {
  return (
    categoryOptions.value.find((o) => o.value === cat)?.label ||
    t('viewsPortfolio.notifications.catSystem')
  )
}

function severityTagType(
  sev: NotificationSeverity | string,
): 'info' | 'success' | 'warning' | 'danger' {
  if (sev === 'success') return 'success'
  if (sev === 'warning') return 'warning'
  if (sev === 'error') return 'danger'
  return 'info'
}

function formatTimestamp(ts?: string): string {
  if (!ts) return ''
  return ts.replace('T', ' ').slice(0, 19)
}

function stripPreview(text: string): string {
  return text.replace(/[#>*`_\-\n\r]+/g, ' ').trim()
}

const expandedContentHtml = computed(() => {
  if (expandedId.value === -1) return ''
  const item = items.value.find((it) => it.id === expandedId.value)
  if (!item || !item.content) return ''
  return renderSafeMarkdown(item.content)
})

let reqSeq = 0
let isUnmounted = false

function activeLedgerScope(): number | undefined {
  if (!currentLedgerOnly.value) return undefined
  const lid = ledgerStore?.currentLedgerId ?? 0
  return lid > 0 ? lid : undefined
}

async function loadNotifications() {
  const seq = ++reqSeq
  loading.value = true
  try {
    const res = await listNotifications({
      page: currentPage.value,
      pageSize: pageSize.value,
      unreadOnly: unreadOnly.value,
      category: selectedCategory.value,
      ledgerId: activeLedgerScope(),
    })
    if (isUnmounted || seq !== reqSeq) return
    items.value = res.list
    total.value = res.total
    unreadCount.value = res.unread_count
    if (!currentLedgerOnly.value) {
      notificationStore.syncUnreadCount(res.unread_count)
    }
  } catch (err: unknown) {
    if (isUnmounted || seq !== reqSeq) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(
      e?.response?.data?.message || e?.message || t('viewsPortfolio.notifications.loadFailed'),
    )
  } finally {
    if (!isUnmounted && seq === reqSeq) {
      loading.value = false
    }
  }
}

function selectCategory(cat: NotificationCategory | '') {
  selectedCategory.value = cat
  currentPage.value = 1
  loadNotifications()
}

function handleFilterChange() {
  currentPage.value = 1
  loadNotifications()
}

function handlePageSizeChange() {
  currentPage.value = 1
  loadNotifications()
}

async function toggleExpand(item: NotificationItem) {
  if (expandedId.value === item.id) {
    expandedId.value = -1
    return
  }
  expandedId.value = item.id
  if (!item.is_read) {
    await handleMarkRead(item, true)
  }
}

async function handleMarkRead(item: NotificationItem, silent = false) {
  if (item.is_read) return
  const prevLocalUnread = unreadCount.value
  item.is_read = 1
  if (unreadCount.value > 0) unreadCount.value -= 1
  try {
    await notificationStore.markRead(item.id, true)
    if (!silent) {
      ElMessage.success(t('viewsPortfolio.notifications.markedRead'))
    }
  } catch (err: unknown) {
    item.is_read = 0
    unreadCount.value = prevLocalUnread
    if (!silent) {
      const e = err as { response?: { data?: { message?: string } }; message?: string }
      ElMessage.error(
        e?.response?.data?.message || e?.message || t('viewsPortfolio.notifications.opFailed'),
      )
    }
  }
}

async function handleMarkAllRead() {
  try {
    await notificationStore.markAllRead({
      category: selectedCategory.value,
      ledgerId: activeLedgerScope(),
    })
    ElMessage.success(t('viewsPortfolio.notifications.markedAllRead'))
    await loadNotifications()
  } catch (err: unknown) {
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(
      e?.response?.data?.message || e?.message || t('viewsPortfolio.notifications.opFailed'),
    )
  }
}

async function handleClearRead() {
  try {
    await ElMessageBox.confirm(
      t('viewsPortfolio.notifications.clearConfirmMessage'),
      t('viewsPortfolio.notifications.clearConfirmTitle'),
      {
        type: 'warning',
        confirmButtonText: t('viewsPortfolio.notifications.clearConfirmBtn'),
        cancelButtonText: t('viewsPortfolio.notifications.clearCancelBtn'),
      },
    )
  } catch {
    return
  }
  try {
    const res = await notificationStore.clearRead({
      category: selectedCategory.value,
      ledgerId: activeLedgerScope(),
    })
    ElMessage.success(t('viewsPortfolio.notifications.clearedCount', { count: res.deleted }))
    currentPage.value = 1
    await loadNotifications()
  } catch (err: unknown) {
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(
      e?.response?.data?.message || e?.message || t('viewsPortfolio.notifications.clearFailed'),
    )
  }
}

async function handleDelete(item: NotificationItem) {
  if (deletingId.value === item.id) return
  deletingId.value = item.id
  try {
    await notificationStore.remove(item.id, !item.is_read)
    if (isUnmounted) return
    if (expandedId.value === item.id) {
      expandedId.value = -1
    }
    if (items.value.length <= 1 && currentPage.value > 1) {
      currentPage.value -= 1
    }
    ElMessage.success(t('viewsPortfolio.notifications.deletedSuccess'))
    await loadNotifications()
  } catch (err: unknown) {
    if (isUnmounted) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(
      e?.response?.data?.message || e?.message || t('viewsPortfolio.notifications.deleteFailed'),
    )
  } finally {
    if (!isUnmounted) {
      deletingId.value = -1
    }
  }
}

async function handleNavigate(item: NotificationItem) {
  const wasUnread = !item.is_read
  await notificationStore.openAndNavigate(item, router, isMobileRoute.value)
  if (wasUnread && item.is_read && unreadCount.value > 0) {
    unreadCount.value -= 1
  }
}

function handleOnline() {
  isOnline.value = true
}
function handleOffline() {
  isOnline.value = false
}

if (ledgerStore) {
  watch(
    () => ledgerStore.currentLedgerId,
    (nextId, prevId) => {
      if (nextId !== prevId && currentLedgerOnly.value) {
        currentPage.value = 1
        loadNotifications()
      }
    },
  )
}

onMounted(() => {
  isUnmounted = false
  window.addEventListener('online', handleOnline)
  window.addEventListener('offline', handleOffline)
  loadNotifications()
})

onUnmounted(() => {
  isUnmounted = true
  window.removeEventListener('online', handleOnline)
  window.removeEventListener('offline', handleOffline)
})
</script>

<style scoped>
.notifications-page {
  height: 100%;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  gap: 14px;
}

.btn-icon {
  margin-right: 4px;
  font-size: 15px;
}

.filter-bar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 10px;
}

.filter-categories {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.cat-chip {
  padding: 5px 12px;
  border-radius: 999px;
  border: 1px solid var(--el-border-color-lighter);
  background: var(--el-bg-color);
  color: var(--el-text-color-regular);
  font-size: 12px;
  cursor: pointer;
  transition: all 0.15s ease;
}

.cat-chip:hover {
  border-color: var(--el-color-primary-light-5);
  color: var(--el-color-primary);
}

.cat-chip.active {
  background: var(--el-color-primary-light-9);
  border-color: var(--el-color-primary);
  color: var(--el-color-primary);
  font-weight: 600;
}

.filter-toggles {
  display: flex;
  align-items: center;
  gap: 14px;
}

.notifications-list-container {
  flex: 1;
  min-height: 0;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.notifications-scroll-area {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  scrollbar-gutter: stable;
  padding-right: 4px;
}

.notifications-list {
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.notif-card {
  background: var(--el-bg-color);
  border: 1px solid var(--el-border-color-lighter);
  border-radius: 12px;
  padding: 16px 18px;
  cursor: pointer;
  transition: all 0.18s ease;
}

.notif-card:hover {
  border-color: var(--el-color-primary-light-5);
  box-shadow: 0 4px 14px rgba(0, 0, 0, 0.05);
}

.notif-card.is-unread {
  border-left: 3px solid var(--el-color-primary);
}

.notif-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 8px;
  margin-bottom: 8px;
}

.notif-meta-left {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}

.unread-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background: var(--el-color-primary);
}

.notif-time {
  font-size: 12px;
  color: var(--el-text-color-placeholder);
  font-family: var(--font-mono, monospace);
}

.notif-meta-actions {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.notif-title {
  font-size: 15px;
  font-weight: 600;
  color: var(--el-text-color-primary);
  margin-bottom: 6px;
}

.notif-preview {
  font-size: 13px;
  color: var(--el-text-color-secondary);
  line-height: 1.55;
  display: -webkit-box;
  -webkit-line-clamp: 2;
  -webkit-box-orient: vertical;
  overflow: hidden;
}

.notif-body {
  margin-top: 10px;
  padding: 12px 14px;
  background: var(--el-fill-color-light);
  border-radius: 8px;
  font-size: 13px;
  line-height: 1.65;
  color: var(--el-text-color-regular);
  max-height: 400px;
  overflow-y: auto;
}

.pagination-bar {
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
  padding-top: 12px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
}

@media (max-width: 768px) {
  .notifications-page {
    height: auto;
    min-height: 100%;
    overflow: visible;
    padding-bottom: 16px;
  }
  .notifications-list-container {
    flex: none;
    overflow: visible;
  }
  .notifications-scroll-area {
    flex: none;
    overflow: visible;
    padding-right: 0;
  }
  .notif-card {
    padding: 14px;
  }
  .notif-body {
    max-height: none;
  }
}
</style>
