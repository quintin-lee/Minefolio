<template>
  <div class="copilot-composer">
    <div v-if="modelsLoaded && chat.availableModels.length === 0" class="ai-unconfigured-banner">
      <span>尚未配置可用 AI 模型</span>
      <el-button type="primary" link size="small" @click="router.push('/settings')">
        前往设置
      </el-button>
    </div>

    <div class="composer-box">
      <textarea
        ref="textareaRef"
        v-model="inputText"
        class="composer-textarea"
        rows="2"
        maxlength="4000"
        placeholder="针对当前页面提问，Enter 发送 / Shift+Enter 换行..."
        @keydown="handleKeydown"
      />
      <div class="composer-footer">
        <span class="model-hint" :title="chat.currentModel">{{
          chat.currentModel || '默认模型'
        }}</span>
        <div class="composer-actions">
          <el-button
            v-if="chat.isStreaming"
            type="danger"
            plain
            size="small"
            @click="chat.abortCurrentStream()"
          >
            <Icon icon="ph:stop-circle-bold" />
            <span>停止</span>
          </el-button>
          <el-button
            v-else
            type="primary"
            size="small"
            :disabled="!inputText.trim() || (modelsLoaded && chat.availableModels.length === 0)"
            @click="submit"
          >
            <Icon icon="ph:paper-plane-right-fill" />
            <span>发送</span>
          </el-button>
        </div>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { nextTick, ref, watch } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { useCopilotStore } from '@/stores/copilot'
import { useChatStore } from '@/stores/chat'

defineProps<{
  modelsLoaded: boolean
}>()

const router = useRouter()
const copilot = useCopilotStore()
const chat = useChatStore()

const textareaRef = ref<HTMLTextAreaElement | null>(null)
const inputText = ref('')

watch(
  () => copilot.draftText,
  (val) => {
    if (val) {
      inputText.value = copilot.consumeDraftText()
      void nextTick(() => textareaRef.value?.focus())
    }
  },
  { immediate: true },
)

watch(
  () => copilot.focusSeq,
  () => {
    void nextTick(() => textareaRef.value?.focus())
  },
)

function handleKeydown(e: KeyboardEvent) {
  if (e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
    e.preventDefault()
    void submit()
  }
}

async function submit() {
  const text = inputText.value.trim()
  if (!text || chat.isStreaming) return
  inputText.value = ''
  await copilot.sendFromSidebar(text)
}
</script>

<style scoped>
.copilot-composer {
  padding: 10px 14px 12px;
  border-top: 1px solid var(--mf-border);
  background: var(--mf-surface-card, var(--el-bg-color));
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.ai-unconfigured-banner {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 6px 10px;
  border-radius: 8px;
  font-size: 12px;
  background: var(--el-color-warning-light-9);
  color: var(--el-color-warning-dark-2);
}

.composer-box {
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  padding: 8px 10px;
  background: var(--mf-background, var(--el-fill-color-blank));
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.composer-textarea {
  width: 100%;
  border: none;
  outline: none;
  resize: none;
  background: transparent;
  color: var(--mf-text-main);
  font-family: inherit;
  font-size: 13px;
  line-height: 1.5;
}

.composer-footer {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.model-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.composer-actions {
  display: flex;
  align-items: center;
  gap: 6px;
}
</style>
