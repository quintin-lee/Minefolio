<template>
  <div class="chat-toolbar" :class="{ 'with-toggle': !showSidebar }">
    <div class="toolbar-left">
      <el-tooltip v-if="!showSidebar" content="展开会话列表" placement="bottom" :show-after="300">
        <button class="toggle-sidebar-btn" aria-label="展开会话列表" @click="emit('open-sidebar')">
          <Icon icon="ph:sidebar-simple" />
        </button>
      </el-tooltip>
    </div>

    <div class="toolbar-center">
      <div class="session-title-wrap" :title="currentSessionTitle" @dblclick="startTopRename">
        <div v-if="editingTopTitle" class="top-rename-box" @click.stop>
          <input
            v-model="topRenameText"
            v-focus
            class="top-rename-input"
            placeholder="输入会话标题..."
            @keydown.enter="saveTopRename"
            @keydown.esc="cancelTopRename"
            @blur="saveTopRename"
          />
        </div>
        <template v-else>
          <span class="top-session-title">{{ currentSessionTitle }}</span>
          <button
            v-if="chat.currentSessionId"
            class="top-rename-btn"
            title="重命名会话"
            aria-label="重命名会话"
            @click.stop="startTopRename"
          >
            <Icon icon="ph:pencil-simple" />
          </button>
        </template>
      </div>

      <div v-if="chat.isStreaming" class="chat-status">
        <span class="status-dot"></span>
        <span class="status-text">生成中</span>
        <button class="stop-gen-btn" title="停止生成 (Esc)" @click="emit('stop')">
          <Icon icon="ph:stop-bold" />
          <span>停止</span>
        </button>
      </div>
    </div>

    <div class="toolbar-right">
      <el-dropdown
        trigger="click"
        placement="bottom-end"
        @command="(val: string) => (selectedModelKey = val)"
      >
        <button
          class="model-pill-btn"
          :title="`当前模型: ${currentModelProvider ? currentModelProvider + ' · ' : ''}${currentModelDisplay}`"
        >
          <Icon icon="ph:cpu-bold" class="model-pill-icon" />
          <span class="model-pill-text">{{ currentModelDisplay }}</span>
          <Icon icon="ph:caret-down-bold" class="model-pill-caret" />
        </button>
        <template #dropdown>
          <el-dropdown-menu class="model-select-dropdown">
            <el-dropdown-item
              v-for="opt in modelOptions"
              :key="opt.value"
              :command="opt.value"
              :class="{ 'is-active-model': selectedModelKey === opt.value }"
            >
              <div class="model-option-card">
                <div class="model-option-meta">
                  <span class="opt-provider-tag">{{ opt.provider_name }}</span>
                  <span class="opt-name-main">{{ opt.model }}</span>
                </div>
                <Icon
                  v-if="selectedModelKey === opt.value"
                  icon="ph:check-bold"
                  class="model-check-icon"
                />
              </div>
            </el-dropdown-item>
          </el-dropdown-menu>
        </template>
      </el-dropdown>

      <div
        v-if="sessionMetrics.totalTokens > 0"
        class="session-stat-pill"
        :title="`本场累计消耗 ${sessionMetrics.totalTokens.toLocaleString()} tokens，预估费用 $${sessionMetrics.totalCostUsd.toFixed(4)}`"
      >
        <Icon icon="ph:lightning-fill" class="stat-icon" />
        <span class="stat-tokens">{{ sessionMetrics.totalTokens.toLocaleString() }}</span>
        <span class="stat-divider">·</span>
        <span class="stat-cost">${{ sessionMetrics.totalCostUsd.toFixed(4) }}</span>
      </div>

      <button
        v-if="panelItemsCount > 0"
        class="toolbar-panel-btn"
        :class="{ active: panelVisible }"
        :title="panelVisible ? '收起分析面板' : '展开分析面板'"
        @click="emit('toggle-panel')"
      >
        <Icon icon="ph:sparkle-bold" class="panel-btn-icon" />
        <span class="panel-badge">{{ panelItemsCount }}</span>
      </button>

      <button class="toolbar-panel-btn" title="长期财务记忆与预算" @click="emit('open-memory')">
        <Icon icon="ph:brain-bold" />
        <span>记忆</span>
      </button>

      <el-tooltip
        :content="
          chat.isRatioOnlyLockedByServer
            ? '服务端已全局锁定纯比例模式（ratio_only），无法发送真实金额'
            : chat.effectivePrivacyMode === 'ratio_only'
              ? '已开启纯比例隐私模式：AI 仅接收占比与结构指标，不接收真实金额与份额'
              : '点击开启纯比例隐私模式：完全不向 AI 发送真实金额与持仓份额'
        "
        placement="bottom"
      >
        <button
          class="toolbar-panel-btn privacy-toggle-btn"
          :class="{ active: chat.effectivePrivacyMode === 'ratio_only' }"
          :aria-pressed="chat.effectivePrivacyMode === 'ratio_only'"
          @click="handleTogglePrivacyMode"
        >
          <Icon
            :icon="
              chat.effectivePrivacyMode === 'ratio_only' ? 'ph:shield-check-fill' : 'ph:shield'
            "
          />
          <span>仅传比例</span>
        </button>
      </el-tooltip>

      <el-button
        type="primary"
        size="small"
        plain
        class="toolbar-action-btn new-chat-btn"
        title="新建会话 (Ctrl+N)"
        @click="handleNewChat"
      >
        <Icon icon="ph:plus-bold" class="btn-icon" />
        <span class="btn-text">新对话</span>
      </el-button>

      <el-dropdown trigger="click" placement="bottom-end">
        <button class="more-menu-btn" title="更多操作" aria-label="更多操作">
          <Icon icon="ph:dots-three-vertical-bold" />
        </button>
        <template #dropdown>
          <el-dropdown-menu class="chat-more-dropdown">
            <el-dropdown-item
              :disabled="chat.messages.length === 0"
              @click="emit('export-markdown')"
            >
              <Icon icon="ph:download-simple" class="dropdown-item-icon" />
              <span>导出 Markdown</span>
            </el-dropdown-item>
            <el-dropdown-item :disabled="chat.messages.length === 0" @click="emit('copy-all')">
              <Icon icon="ph:copy" class="dropdown-item-icon" />
              <span>复制全文</span>
            </el-dropdown-item>
            <el-dropdown-item @click="emit('go-to-traces')">
              <Icon icon="ph:chart-line-up" class="dropdown-item-icon" />
              <span>AI 审计追踪</span>
            </el-dropdown-item>
            <el-dropdown-item
              divided
              :disabled="chat.messages.length === 0"
              class="danger-item"
              @click="emit('clear-chat')"
            >
              <Icon icon="ph:trash" class="dropdown-item-icon" />
              <span>清空本场记录</span>
            </el-dropdown-item>
          </el-dropdown-menu>
        </template>
      </el-dropdown>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useChatStore } from '@/stores/chat'

defineProps<{
  showSidebar: boolean
  panelVisible: boolean
  panelItemsCount: number
  sessionMetrics: {
    totalTokens: number
    totalCostUsd: number
    msgCount: number
  }
}>()

const emit = defineEmits<{
  'open-sidebar': []
  'toggle-panel': []
  'open-memory': []
  'new-chat': []
  'export-markdown': []
  'copy-all': []
  'clear-chat': []
  'go-to-traces': []
  stop: []
}>()

const chat = useChatStore()

function handleNewChat() {
  emit('new-chat')
}
const editingTopTitle = ref(false)
const topRenameText = ref('')

const vFocus = {
  mounted: (el: HTMLElement) => el.focus(),
}

const currentSessionTitle = computed(() => {
  if (!chat.currentSessionId) return '新对话'
  const s = chat.sessions.find((item) => item.id === chat.currentSessionId)
  return s?.title?.trim() || '未命名对话'
})

function startTopRename() {
  if (!chat.currentSessionId) return
  topRenameText.value = currentSessionTitle.value
  editingTopTitle.value = true
}

async function saveTopRename() {
  if (!editingTopTitle.value) return
  const next = topRenameText.value.trim()
  editingTopTitle.value = false
  if (next && next !== currentSessionTitle.value && chat.currentSessionId) {
    await chat.renameSession(chat.currentSessionId, next)
    ElMessage.success('会话重命名成功')
  }
}

function cancelTopRename() {
  editingTopTitle.value = false
}

function handleTogglePrivacyMode() {
  if (chat.isRatioOnlyLockedByServer) {
    ElMessage.info('服务端已全局启用纯比例隐私模式，如需调整请前往设置页')
    return
  }
  chat.toggleRatioOnlyMode()
}

interface FlatModelOption {
  provider_id: string
  provider_name: string
  model: string
  value: string
  label: string
}

const modelOptions = computed<FlatModelOption[]>(() => {
  const list: FlatModelOption[] = []
  chat.availableModels.forEach((p) => {
    const models = p.models && p.models.length > 0 ? p.models : []
    models.forEach((m) => {
      list.push({
        provider_id: p.provider_id,
        provider_name: p.provider_name || p.provider_id,
        model: m,
        value: `${p.provider_id}/${m}`,
        label: `${p.provider_name || p.provider_id} (${m})`,
      })
    })
  })
  if (chat.settings?.default_provider && chat.settings?.default_model) {
    const defKey = `${chat.settings.default_provider}/${chat.settings.default_model}`
    if (!list.some((item) => item.value === defKey)) {
      list.unshift({
        provider_id: chat.settings.default_provider,
        provider_name: chat.settings.default_provider,
        model: chat.settings.default_model,
        value: defKey,
        label: `${chat.settings.default_provider} (${chat.settings.default_model})`,
      })
    }
  }
  return list
})

const selectedModelKey = computed({
  get() {
    if (chat.currentProvider && chat.currentModel) {
      return `${chat.currentProvider}/${chat.currentModel}`
    }
    if (chat.settings?.default_provider && chat.settings?.default_model) {
      return `${chat.settings.default_provider}/${chat.settings.default_model}`
    }
    if (modelOptions.value.length > 0) {
      return modelOptions.value[0]!.value
    }
    return ''
  },
  set(val: string) {
    const slashIdx = val.indexOf('/')
    if (slashIdx > 0 && slashIdx < val.length - 1) {
      chat.setModel(val.slice(slashIdx + 1), val.slice(0, slashIdx))
    } else {
      chat.setModel(val)
    }
  },
})

const currentModelDisplay = computed(() => {
  const currentKey = selectedModelKey.value
  const opt = modelOptions.value.find((o) => o.value === currentKey)
  if (!opt) return '选择模型'
  return opt.model || opt.label
})

const currentModelProvider = computed(() => {
  const currentKey = selectedModelKey.value
  const opt = modelOptions.value.find((o) => o.value === currentKey)
  return opt?.provider_name || ''
})
</script>

<style scoped src="@/styles/chat/chat-shell.css"></style>
<style scoped src="@/styles/chat/chat-messages.css"></style>
<style scoped src="@/styles/chat/chat-input.css"></style>
