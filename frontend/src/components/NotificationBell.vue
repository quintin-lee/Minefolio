<template>
  <div class="notification-bell-wrap">
    <el-tooltip
      content="消息中心"
      placement="bottom"
      :show-after="300"
      :disabled="mode === 'mobile'"
    >
      <button type="button" class="bell-trigger" aria-label="消息中心" @click="handleBellClick">
        <el-badge
          :value="notificationStore.unreadCount"
          :max="99"
          :hidden="notificationStore.unreadCount <= 0"
          class="bell-badge"
        >
          <Icon icon="ph:bell-duotone" class="bell-icon" />
        </el-badge>
      </button>
    </el-tooltip>

    <el-drawer
      v-if="mode === 'desktop'"
      v-model="notificationStore.drawerOpen"
      title="消息中心"
      size="420px"
      append-to-body
      class="notification-drawer"
    >
      <div class="drawer-toolbar">
        <div class="drawer-tabs">
          <button
            type="button"
            class="filter-pill"
            :class="{ active: !unreadOnly }"
            @click="switchTab(false)"
          >
            全部
          </button>
          <button
            type="button"
            class="filter-pill"
            :class="{ active: unreadOnly }"
            @click="switchTab(true)"
          >
            未读
            <span v-if="notificationStore.unreadCount > 0" class="pill-count">
              {{ notificationStore.unreadCount }}
            </span>
          </button>
        </div>
        <div class="drawer-actions">
          <el-button
            text
            type="primary"
            :disabled="notificationStore.unreadCount === 0"
            @click="handleMarkAllRead"
          >
            全部已读
          </el-button>
          <el-button text @click="goAllNotifications">查看全部</el-button>
        </div>
      </div>

      <div v-loading="notificationStore.loadingRecent" class="drawer-body">
        <div v-if="notificationStore.recentItems.length > 0" class="drawer-list">
          <div
            v-for="item in notificationStore.recentItems"
            :key="item.id"
            class="drawer-item"
            :class="{ 'is-unread': !item.is_read }"
            @click="handleItemClick(item)"
          >
            <div class="item-top">
              <span class="severity-dot" :class="`sev-${item.severity}`" />
              <el-tag size="small" effect="light" :type="severityTagType(item.severity)">
                {{ categoryLabel(item.category) }}
              </el-tag>
              <span v-if="item.ledger_id > 0" class="ledger-badge">
                {{ item.ledger_name || `账本 #${item.ledger_id}` }}
              </span>
              <span class="item-time">{{ formatShortTime(item.created_at) }}</span>
              <button
                type="button"
                class="item-delete-btn"
                aria-label="删除通知"
                @click.stop="handleDeleteItem(item.id)"
              >
                <Icon icon="ph:x" />
              </button>
            </div>
            <div class="item-title">{{ item.title }}</div>
            <div v-if="item.content" class="item-preview">{{ stripPreview(item.content) }}</div>
          </div>
        </div>
        <EmptyState
          v-else
          compact
          icon="ph:bell-duotone"
          title="暂无消息通知"
          description="有新的定时提醒或任务通知时会显示在这里"
        />
      </div>

      <template #footer>
        <div class="drawer-footer">
          <el-button class="view-all-btn" plain @click="goAllNotifications">
            进入消息中心（筛选与管理全部消息）
          </el-button>
        </div>
      </template>
    </el-drawer>
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted, onBeforeUnmount } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { ElMessage } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import type { NotificationCategory, NotificationItem, NotificationSeverity } from '@/types'
import { useNotificationStore } from '@/stores/notification'

const props = withDefaults(
  defineProps<{
    mode?: 'desktop' | 'mobile'
  }>(),
  { mode: 'desktop' },
)

const router = useRouter()
const notificationStore = useNotificationStore()
const unreadOnly = ref(false)

const CATEGORY_LABELS: Record<NotificationCategory, string> = {
  scheduler: '定时调度',
  market_pulse: '市场脉搏',
  insight: '财务预警',
  dca: '定投提醒',
  task: '后台任务',
  ledger: '账本协作',
  system: '系统通知',
}

function categoryLabel(cat: NotificationCategory | string): string {
  return CATEGORY_LABELS[cat as NotificationCategory] || '系统通知'
}

function severityTagType(
  sev: NotificationSeverity | string,
): 'info' | 'success' | 'warning' | 'danger' {
  if (sev === 'success') return 'success'
  if (sev === 'warning') return 'warning'
  if (sev === 'error') return 'danger'
  return 'info'
}

function formatShortTime(ts?: string): string {
  if (!ts) return ''
  return ts.replace('T', ' ').slice(5, 16)
}

function stripPreview(text: string): string {
  return text.replace(/[#>*`_\-\n\r]+/g, ' ').trim()
}

async function handleBellClick() {
  if (props.mode === 'mobile') {
    await router.push('/m/notifications')
    return
  }
  notificationStore.drawerOpen = true
  try {
    await notificationStore.fetchRecent(unreadOnly.value)
  } catch {
    ElMessage.error('加载消息列表失败')
  }
}

async function switchTab(onlyUnread: boolean) {
  unreadOnly.value = onlyUnread
  try {
    await notificationStore.fetchRecent(onlyUnread)
  } catch {
    ElMessage.error('加载消息列表失败')
  }
}

async function handleMarkAllRead() {
  try {
    await notificationStore.markAllRead()
    ElMessage.success('已全部标为已读')
    if (unreadOnly.value) {
      await notificationStore.fetchRecent(true)
    }
  } catch {
    ElMessage.error('操作失败')
  }
}

async function handleItemClick(item: NotificationItem) {
  await notificationStore.openAndNavigate(item, router, false)
}

async function handleDeleteItem(id: number) {
  try {
    await notificationStore.remove(id)
  } catch {
    ElMessage.error('删除失败')
  }
}

function goAllNotifications() {
  notificationStore.drawerOpen = false
  router.push('/notifications')
}

onMounted(() => {
  notificationStore.startPolling()
})

onBeforeUnmount(() => {
  notificationStore.stopPolling()
})
</script>

<style scoped>
.notification-bell-wrap {
  display: inline-flex;
  align-items: center;
}

.bell-trigger {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 34px;
  height: 34px;
  border-radius: var(--mf-radius-md);
  border: 1px solid transparent;
  background: transparent;
  color: var(--mf-text-muted);
  cursor: pointer;
  transition: var(--mf-transition);
}

.bell-trigger:hover {
  color: var(--mf-primary);
  border-color: var(--mf-border);
  background: var(--mf-surface-hover);
}

.bell-icon {
  font-size: 18px;
}

.drawer-toolbar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding-bottom: 12px;
  border-bottom: 1px solid var(--el-border-color-lighter);
}

.drawer-tabs {
  display: inline-flex;
  align-items: center;
  gap: 6px;
}

.filter-pill {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 4px 10px;
  border-radius: 999px;
  border: 1px solid var(--el-border-color-lighter);
  background: transparent;
  color: var(--el-text-color-regular);
  font-size: 12px;
  cursor: pointer;
}

.filter-pill.active {
  background: var(--el-color-primary-light-9);
  border-color: var(--el-color-primary-light-5);
  color: var(--el-color-primary);
  font-weight: 600;
}

.pill-count {
  font-size: 11px;
  font-weight: 700;
}

.drawer-actions {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.drawer-body {
  padding-top: 12px;
  min-height: 240px;
}

.drawer-list {
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.drawer-item {
  padding: 12px;
  border-radius: 10px;
  border: 1px solid var(--el-border-color-lighter);
  background: var(--el-bg-color);
  cursor: pointer;
  transition:
    border-color 0.15s ease,
    background-color 0.15s ease;
}

.drawer-item:hover {
  border-color: var(--el-color-primary-light-5);
}

.drawer-item.is-unread {
  border-left: 3px solid var(--el-color-primary);
  background: var(--el-color-primary-light-9);
}

.item-top {
  display: flex;
  align-items: center;
  gap: 6px;
  margin-bottom: 6px;
}

.severity-dot {
  width: 7px;
  height: 7px;
  border-radius: 50%;
  flex-shrink: 0;
}
.sev-info {
  background: var(--el-color-info);
}
.sev-success {
  background: var(--el-color-success);
}
.sev-warning {
  background: var(--el-color-warning);
}
.sev-error {
  background: var(--el-color-danger);
}

.ledger-badge {
  font-size: 11px;
  padding: 1px 6px;
  border-radius: 4px;
  background: var(--el-fill-color);
  color: var(--el-text-color-secondary);
  max-width: 110px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.item-time {
  margin-left: auto;
  font-size: 11px;
  color: var(--el-text-color-placeholder);
  font-family: var(--font-mono, monospace);
}

.item-delete-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  border: none;
  background: transparent;
  color: var(--el-text-color-placeholder);
  cursor: pointer;
  padding: 2px;
  border-radius: 4px;
}

.item-delete-btn:hover {
  color: var(--el-color-danger);
  background: var(--el-color-danger-light-9);
}

.item-title {
  font-size: 13px;
  font-weight: 600;
  color: var(--el-text-color-primary);
  margin-bottom: 4px;
}

.item-preview {
  font-size: 12px;
  color: var(--el-text-color-secondary);
  line-height: 1.45;
  display: -webkit-box;
  -webkit-line-clamp: 2;
  -webkit-box-orient: vertical;
  overflow: hidden;
}

.drawer-footer {
  display: flex;
}

.view-all-btn {
  width: 100%;
}
</style>
