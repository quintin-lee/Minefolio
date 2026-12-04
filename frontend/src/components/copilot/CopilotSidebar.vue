<template>
  <template v-if="shouldRender">
    <div v-if="isOverlay" class="copilot-backdrop" @click="copilot.close()" />
    <aside
      class="copilot-sidebar"
      :class="{ 'is-overlay': isOverlay }"
      :style="sidebarStyle"
      aria-label="AI Copilot 侧栏"
    >
      <div
        v-if="!isOverlay"
        class="copilot-resize-handle"
        role="separator"
        aria-orientation="vertical"
        @mousedown.prevent="startResize"
      />

      <header class="copilot-header">
        <div class="header-title-group">
          <Icon icon="ph:sparkle-duotone" class="header-sparkle" />
          <el-select
            :model-value="chat.currentSessionId ?? undefined"
            placeholder="当前新对话"
            size="small"
            class="session-select"
            @change="handleSelectSession"
          >
            <el-option
              v-for="s in chat.sessions"
              :key="s.id"
              :label="s.title || '新对话'"
              :value="s.id"
            />
          </el-select>
        </div>

        <div class="header-actions">
          <el-tooltip
            :content="
              chat.isRatioOnlyLockedByServer
                ? '服务端已全局锁定纯比例模式（仅传比例）'
                : chat.effectivePrivacyMode === 'ratio_only'
                  ? '纯比例模式已开启（不发送真实金额）'
                  : '切换纯比例隐私模式（仅向 AI 发送占比）'
            "
            placement="bottom"
          >
            <el-button
              text
              size="small"
              :type="chat.effectivePrivacyMode === 'ratio_only' ? 'success' : 'default'"
              aria-label="切换纯比例隐私模式"
              @click="handleTogglePrivacyMode"
            >
              <Icon
                :icon="
                  chat.effectivePrivacyMode === 'ratio_only' ? 'ph:shield-check-fill' : 'ph:shield'
                "
              />
            </el-button>
          </el-tooltip>
          <el-tooltip content="长期财务记忆与预算" placement="bottom">
            <el-button
              text
              size="small"
              aria-label="长期财务记忆与预算"
              @click="memoryDrawerVisible = true"
            >
              <Icon icon="ph:brain-bold" />
            </el-button>
          </el-tooltip>
          <el-tooltip content="新建对话" placement="bottom">
            <el-button text size="small" aria-label="新建对话" @click="chat.createNewSession()">
              <Icon icon="ph:plus-bold" />
            </el-button>
          </el-tooltip>
          <el-tooltip content="在完整对话页打开" placement="bottom">
            <el-button text size="small" aria-label="在完整对话页打开" @click="openFullChat">
              <Icon icon="ph:arrows-out-simple-bold" />
            </el-button>
          </el-tooltip>
          <el-tooltip content="关闭 Copilot (⌘J)" placement="bottom">
            <el-button text size="small" aria-label="关闭 Copilot" @click="copilot.close()">
              <Icon icon="ph:x-bold" />
            </el-button>
          </el-tooltip>
        </div>
      </header>

      <CopilotContextBar />

      <div ref="messagesRef" class="copilot-messages">
        <div v-if="chat.messages.length === 0" class="copilot-empty">
          <Icon icon="ph:sparkle-duotone" class="empty-icon" />
          <p class="empty-title">Minefolio AI 财务助手</p>
          <p class="empty-sub">已连接当前页面上下文，点击上方推荐问题或直接输入提问。</p>
        </div>

        <div
          v-for="msg in chat.messages"
          :key="msg.id"
          class="copilot-msg"
          :class="`is-${msg.role}`"
        >
          <div v-if="msg.role === 'user'" class="user-bubble">
            <div v-if="msg.images?.length" class="copilot-user-images">
              <img
                v-for="(imgSrc, imgIdx) in msg.images"
                :key="imgIdx"
                :src="imgSrc"
                :alt="`附件图片 ${imgIdx + 1}`"
                class="copilot-user-thumb"
              />
            </div>
            <span v-if="msg.content">{{ msg.content }}</span>
          </div>
          <div v-else class="assistant-bubble">
            <ChatMessageContent
              :message-id="msg.id"
              :content="msg.content"
              :thinking-content="msg.thinking_content"
              :is-streaming="chat.isStreaming && msg.id === lastAssistantId"
              :tool-calls="msg.tool_calls"
              :memory-refs="msg.memory_refs"
              :workflow-data="msg.workflowData"
              :workflow-config="msg.workflowConfig"
              :compact="true"
              @action-executed="handleActionExecuted(msg, $event)"
            />
            <div v-if="msg.error" class="msg-error-bar">
              <span>{{ msg.error }}</span>
              <el-button
                v-if="msg.id === lastAssistantId && !chat.isStreaming"
                type="primary"
                link
                size="small"
                @click="chat.regenerateLastMessage()"
              >
                重试
              </el-button>
            </div>
          </div>
        </div>
      </div>

      <CopilotComposer :models-loaded="hasBootstrapped" />
    </aside>

    <el-drawer v-model="memoryDrawerVisible" title="长期财务记忆与预算" size="420px" append-to-body>
      <AiMemoryManager />
    </el-drawer>
  </template>
</template>

<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useCopilotStore } from '@/stores/copilot'
import { useChatStore } from '@/stores/chat'
import ChatMessageContent from '@/components/ChatMessageContent.vue'
import CopilotContextBar from '@/components/copilot/CopilotContextBar.vue'
import CopilotComposer from '@/components/copilot/CopilotComposer.vue'
import AiMemoryManager from '@/components/settings/AiMemoryManager.vue'
import { markMessageActionExecuted } from '@/utils/chat-action-state'
import type { AiMessage } from '@/api/ai'

const route = useRoute()
const router = useRouter()
const copilot = useCopilotStore()
const chat = useChatStore()

function handleTogglePrivacyMode() {
  if (chat.isRatioOnlyLockedByServer) {
    ElMessage.info('服务端已全局启用纯比例隐私模式，如需调整请前往设置页')
    return
  }
  chat.toggleRatioOnlyMode()
}

const memoryDrawerVisible = ref(false)
const viewportWidth = ref(typeof window !== 'undefined' ? window.innerWidth : 1440)
const hasBootstrapped = ref(false)
const isBootstrapping = ref(false)
const messagesRef = ref<HTMLElement | null>(null)

const isOverlay = computed(() => viewportWidth.value < 1280)
const shouldRender = computed(() => copilot.isOpen && route.path !== '/chat')
const sidebarStyle = computed(() => (isOverlay.value ? {} : { width: `${copilot.panelWidth}px` }))
const lastAssistantId = computed(() => {
  for (let i = chat.messages.length - 1; i >= 0; i--) {
    if (chat.messages[i]?.role === 'assistant') return chat.messages[i]!.id
  }
  return null
})

function handleWindowResize() {
  viewportWidth.value = window.innerWidth
}

function handleActionExecuted(msg: AiMessage, payload: { draftToken: string }) {
  if (!payload?.draftToken) return
  markMessageActionExecuted(msg, payload.draftToken)
}

let isUnmounted = false

watch(
  shouldRender,
  async (visible) => {
    if (visible && !hasBootstrapped.value && !isBootstrapping.value) {
      isBootstrapping.value = true
      try {
        const results = await Promise.allSettled([
          chat.fetchModels(),
          chat.fetchSessions(),
          chat.fetchSettings?.(),
        ])
        if (
          !isUnmounted &&
          (results[0]?.status === 'fulfilled' || results[1]?.status === 'fulfilled')
        ) {
          hasBootstrapped.value = true
        }
      } finally {
        if (!isUnmounted) {
          isBootstrapping.value = false
        }
      }
    }
  },
  { immediate: true },
)

watch(
  () => [chat.messages.length, chat.messages[chat.messages.length - 1]?.content?.length ?? 0],
  async () => {
    await nextTick()
    if (messagesRef.value) {
      messagesRef.value.scrollTop = messagesRef.value.scrollHeight
    }
  },
)

let resizing = false
let startX = 0
let startWidth = 400

function onMouseMove(e: MouseEvent) {
  if (!resizing) return
  const delta = startX - e.clientX
  copilot.setPanelWidth(startWidth + delta)
}

function stopResize() {
  if (!resizing) return
  resizing = false
  window.removeEventListener('mousemove', onMouseMove)
  window.removeEventListener('mouseup', stopResize)
}

function startResize(e: MouseEvent) {
  resizing = true
  startX = e.clientX
  startWidth = copilot.panelWidth
  window.addEventListener('mousemove', onMouseMove)
  window.addEventListener('mouseup', stopResize)
}

function handleSelectSession(sessionId: number) {
  if (sessionId && sessionId !== chat.currentSessionId) {
    void chat.selectSession(sessionId)
  }
}

function openFullChat() {
  void router.push('/chat')
}

onMounted(() => {
  if (typeof window !== 'undefined') {
    window.addEventListener('resize', handleWindowResize)
  }
})

onBeforeUnmount(() => {
  isUnmounted = true
  stopResize()
  if (typeof window !== 'undefined') {
    window.removeEventListener('resize', handleWindowResize)
  }
})
</script>

<style scoped>
.copilot-backdrop {
  position: fixed;
  inset: 0;
  background: rgba(15, 23, 42, 0.35);
  z-index: 1990;
}

.copilot-sidebar {
  position: relative;
  flex-shrink: 0;
  height: 100vh;
  display: flex;
  flex-direction: column;
  background: var(--mf-surface-card);
  border-left: 1px solid var(--mf-border);
  z-index: 20;
}

.copilot-sidebar.is-overlay {
  position: fixed;
  top: 0;
  right: 0;
  width: min(420px, 92vw);
  z-index: 2000;
  box-shadow: -8px 0 28px rgba(0, 0, 0, 0.16);
}

.copilot-resize-handle {
  position: absolute;
  left: -3px;
  top: 0;
  bottom: 0;
  width: 6px;
  cursor: col-resize;
  z-index: 25;
}

.copilot-resize-handle:hover {
  background: var(--el-color-primary-light-5);
}

.copilot-header {
  height: 52px;
  padding: 0 12px;
  border-bottom: 1px solid var(--mf-border);
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.header-title-group {
  display: flex;
  align-items: center;
  gap: 8px;
  min-width: 0;
  flex: 1;
}

.header-sparkle {
  color: var(--el-color-primary);
  font-size: 18px;
  flex-shrink: 0;
}

.session-select {
  max-width: 190px;
}

.header-actions {
  display: flex;
  align-items: center;
  gap: 2px;
}

.copilot-messages {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  padding: 14px;
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.copilot-empty {
  margin: auto 0;
  text-align: center;
  padding: 24px 12px;
  color: var(--mf-text-muted);
}

.empty-icon {
  font-size: 28px;
  color: var(--el-color-primary);
  margin-bottom: 8px;
}

.empty-title {
  margin: 0 0 6px;
  font-family: var(--mf-font-serif);
  font-size: 16px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.empty-sub {
  margin: 0;
  font-size: 12.5px;
  line-height: 1.5;
}

.copilot-msg.is-user {
  align-self: flex-end;
  max-width: 86%;
}

.user-bubble {
  padding: 8px 12px;
  border-radius: 12px 12px 2px 12px;
  background: var(--mf-surface-hover);
  border: 1px solid var(--mf-primary-border);
  color: var(--mf-text-main);
  font-size: 13px;
  line-height: 1.5;
  white-space: pre-wrap;
  word-break: break-word;
}
.copilot-user-images {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 6px;
}
.copilot-user-thumb {
  max-width: 130px;
  max-height: 130px;
  border-radius: 8px;
  object-fit: cover;
}

.assistant-bubble {
  width: 100%;
}

.msg-error-bar {
  margin-top: 6px;
  padding: 6px 10px;
  border-radius: 8px;
  font-size: 12px;
  background: var(--el-color-danger-light-9);
  color: var(--el-color-danger);
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}
</style>
