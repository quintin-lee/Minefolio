<template>
  <aside class="chat-sidebar" :class="{ 'is-collapsed': !showSidebar }">
    <div class="sidebar-header">
      <div class="sidebar-title">
        <Icon icon="ph:chat-circle-text-bold" />
        <span>历史会话</span>
        <span v-if="chat.sessions.length > 0" class="session-count"
          >({{ chat.sessions.length }})</span
        >
      </div>
      <div class="sidebar-header-actions">
        <el-tooltip content="新建会话" placement="bottom" :show-after="300">
          <button class="icon-header-btn" aria-label="新建会话" @click="handleNewChat">
            <Icon icon="ph:plus-bold" />
          </button>
        </el-tooltip>
        <el-tooltip content="收起会话列表" placement="bottom" :show-after="300">
          <button
            class="icon-close-btn"
            title="收起会话列表"
            aria-label="收起会话列表"
            @click="emit('close')"
          >
            <Icon icon="ph:sidebar-simple" />
          </button>
        </el-tooltip>
      </div>
    </div>
    <div v-if="chat.sessions.length > 3" class="session-search-wrap">
      <Icon icon="ph:magnifying-glass" class="session-search-icon" />
      <input
        v-model="sessionSearch"
        class="session-search-input"
        placeholder="搜索会话..."
        aria-label="搜索会话"
      />
      <button
        v-if="sessionSearch"
        class="session-search-clear"
        title="清空"
        @click="sessionSearch = ''"
      >
        <Icon icon="ph:x" />
      </button>
    </div>
    <div v-loading="loadingSessions" class="session-list">
      <template v-if="groupedSessions.length > 0">
        <template v-for="group in groupedSessions" :key="group.label">
          <div class="session-group-label" :class="{ 'pinned-group-label': group.isPinnedGroup }">
            {{ group.label }}
          </div>
          <div
            v-for="s in group.items"
            :key="s.id"
            class="session-item"
            :class="{
              active: chat.currentSessionId === s.id,
              pinned: chat.isSessionPinned(s.id),
            }"
            role="listitem"
            @click="emit('select-session', s.id)"
          >
            <div v-if="editingSessionId === s.id" class="session-rename-box" @click.stop>
              <input
                v-model="renameTitle"
                v-focus
                class="session-rename-input"
                @keydown.enter="saveRename(s.id)"
                @keydown.esc="cancelRename"
                @blur="saveRename(s.id)"
              />
            </div>
            <template v-else>
              <div class="session-item-content">
                <div class="session-title" :title="s.title" @dblclick.stop="startRename(s)">
                  <span v-if="getSessionTag(s.title)" class="session-scenario-tag" :title="s.title">
                    {{ getSessionTag(s.title) }}
                  </span>
                  <span class="session-title-text">{{ s.title }}</span>
                  <Icon
                    v-if="chat.isSessionPinned(s.id)"
                    icon="ph:push-pin-fill"
                    class="session-pin-icon"
                    title="已置顶"
                  />
                </div>
                <div class="session-meta">{{ formatTime(s.updated_at) }}</div>
              </div>
              <div class="session-item-actions" @click.stop>
                <el-tooltip
                  :content="chat.isSessionPinned(s.id) ? '取消置顶' : '置顶会话'"
                  placement="top"
                  :show-after="300"
                >
                  <button
                    class="item-action-btn pin-btn"
                    :class="{ 'is-pinned': chat.isSessionPinned(s.id) }"
                    :title="chat.isSessionPinned(s.id) ? '取消置顶' : '置顶会话'"
                    @click.stop="chat.togglePinSession(s.id)"
                  >
                    <Icon
                      :icon="chat.isSessionPinned(s.id) ? 'ph:push-pin-slash' : 'ph:push-pin'"
                    />
                  </button>
                </el-tooltip>
                <el-dropdown trigger="click" placement="bottom-end">
                  <button class="item-action-btn session-more-btn" title="更多操作">
                    <Icon icon="ph:dots-three-vertical-bold" />
                  </button>
                  <template #dropdown>
                    <el-dropdown-menu class="session-action-dropdown">
                      <el-dropdown-item @click="chat.togglePinSession(s.id)">
                        <Icon
                          :icon="chat.isSessionPinned(s.id) ? 'ph:push-pin-slash' : 'ph:push-pin'"
                          class="dropdown-item-icon"
                        />
                        <span>{{ chat.isSessionPinned(s.id) ? '取消置顶' : '置顶会话' }}</span>
                      </el-dropdown-item>
                      <el-dropdown-item @click="handleExportSingleSession(s)">
                        <Icon icon="ph:download-simple" class="dropdown-item-icon" />
                        <span>导出为 Markdown</span>
                      </el-dropdown-item>
                      <el-dropdown-item @click="startRename(s)">
                        <Icon icon="ph:pencil-simple" class="dropdown-item-icon" />
                        <span>重命名</span>
                      </el-dropdown-item>
                      <el-dropdown-item
                        divided
                        class="danger-item"
                        @click="handleDeleteSession(s.id)"
                      >
                        <Icon icon="ph:trash" class="dropdown-item-icon" />
                        <span>删除会话</span>
                      </el-dropdown-item>
                    </el-dropdown-menu>
                  </template>
                </el-dropdown>
              </div>
            </template>
          </div>
        </template>
      </template>
      <div v-if="filteredSessions.length === 0 && !loadingSessions" class="empty-sessions">
        <Icon icon="ph:chats" class="empty-sessions-icon" />
        <span>{{ sessionSearch ? '无匹配会话' : '暂无历史会话' }}</span>
      </div>
    </div>
  </aside>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useChatStore } from '@/stores/chat'
import { getMessages } from '@/api/ai'
import { buildSessionMarkdown, downloadMarkdownFile } from '@/composables/chat/useChatExport'
import { localToday } from '@/utils/format'

defineProps<{
  showSidebar: boolean
  loadingSessions: boolean
}>()

const emit = defineEmits<{
  close: []
  'new-chat': []
  'select-session': [id: number]
  'export-current': []
}>()

const chat = useChatStore()

function handleNewChat() {
  emit('new-chat')
}
const sessionSearch = ref('')
const editingSessionId = ref<number | null>(null)
const renameTitle = ref('')

const vFocus = {
  mounted: (el: HTMLElement) => el.focus(),
}

const filteredSessions = computed(() => {
  const q = sessionSearch.value.trim().toLowerCase()
  if (!q) return chat.sessions
  return chat.sessions.filter((s) => s.title.toLowerCase().includes(q))
})

function getSessionTag(title: string): string | null {
  if (!title) return null
  if (/体检|健康|诊断/.test(title)) return '📊'
  if (/记账|消费|支出|调拨/.test(title)) return '🧾'
  if (/行情|汇率|定投|复利/.test(title)) return '📈'
  return null
}

interface SessionGroup {
  label: string
  isPinnedGroup?: boolean
  items: typeof chat.sessions
}

const groupedSessions = computed<SessionGroup[]>(() => {
  const allFiltered = filteredSessions.value
  const pinnedItems: typeof chat.sessions = []
  const regularItems: typeof chat.sessions = []

  for (const s of allFiltered) {
    if (chat.isSessionPinned(s.id)) {
      pinnedItems.push(s)
    } else {
      regularItems.push(s)
    }
  }

  const result: SessionGroup[] = []
  if (pinnedItems.length > 0) {
    result.push({
      label: '📌 置顶会话',
      isPinnedGroup: true,
      items: pinnedItems,
    })
  }

  const now = Date.now()
  const DAY = 86400000
  const groups: Record<string, typeof chat.sessions> = {}
  const order: string[] = []
  for (const s of regularItems) {
    const t = new Date(s.updated_at).getTime()
    const diff = now - t
    let label: string
    if (diff < DAY) label = '今天'
    else if (diff < 2 * DAY) label = '昨天'
    else if (diff < 7 * DAY) label = '近 7 天'
    else if (diff < 30 * DAY) label = '近 30 天'
    else label = '更早'
    if (!groups[label]) {
      groups[label] = []
      order.push(label)
    }
    groups[label]!.push(s)
  }

  for (const label of order) {
    result.push({ label, items: groups[label]! })
  }
  return result
})

function startRename(s: { id: number; title: string }) {
  editingSessionId.value = s.id
  renameTitle.value = s.title
}

async function saveRename(id: number) {
  if (editingSessionId.value === null) return
  const title = renameTitle.value.trim()
  editingSessionId.value = null
  if (title) {
    await chat.renameSession(id, title)
    ElMessage.success('会话重命名成功')
  }
}

function cancelRename() {
  editingSessionId.value = null
}

async function handleDeleteSession(id: number) {
  try {
    await ElMessageBox.confirm('确定删除此会话记录？', '提示', { type: 'warning' })
    await chat.deleteSessionById(id)
    ElMessage.success('会话已删除')
  } catch {
    /* cancelled */
  }
}

async function handleExportSingleSession(s: { id: number; title: string }) {
  if (s.id === chat.currentSessionId && chat.messages.length > 0) {
    emit('export-current')
    return
  }

  try {
    const res = await getMessages(s.id, 1, 100)
    const msgs = (res && (res as any).list) || []
    if (msgs.length === 0) {
      ElMessage.info('该会话暂无消息内容')
      return
    }
    const safeTitle = (s.title || 'Minefolio-Chat').replace(/[\\/:*?"<>|]/g, '_')
    downloadMarkdownFile(`${safeTitle}-${localToday()}.md`, buildSessionMarkdown(s.title, msgs))
    ElMessage.success(`会话「${s.title || 'Minefolio-Chat'}」已导出为 Markdown 文件！`)
  } catch {
    ElMessage.error('导出失败，请稍后重试')
  }
}

function formatTime(dateStr?: string): string {
  if (!dateStr) return ''
  try {
    const d = new Date(dateStr)
    if (isNaN(d.getTime())) return ''
    const now = new Date()
    const diff = now.getTime() - d.getTime()
    if (diff < 60000) return '刚刚'
    if (diff < 3600000) return `${Math.floor(diff / 60000)}分钟前`
    if (diff < 86400000) return `${Math.floor(diff / 3600000)}小时前`
    return d.toLocaleDateString()
  } catch {
    return ''
  }
}
</script>

<style scoped src="@/styles/chat/chat-shell.css"></style>
<style scoped src="@/styles/chat/chat-messages.css"></style>
<style scoped src="@/styles/chat/chat-input.css"></style>
