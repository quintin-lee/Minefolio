<template>
  <div class="workflow-bar-wrapper" :class="{ 'is-collapsed': isWorkflowCollapsed }">
    <WorkflowBar />
  </div>

  <div
    class="chat-input-box"
    :class="{ 'is-dragover': isDragOver }"
    style="position: relative"
    @paste="handlePaste"
    @dragover.prevent="emit('update:isDragOver', true)"
    @dragleave.prevent="emit('update:isDragOver', false)"
    @drop.prevent="handleDrop"
  >
    <div v-if="attachedImage" class="attachment-pill">
      <div class="attachment-thumb-wrap">
        <img :src="attachedImage.dataUrl" class="attachment-thumb" alt="票据截图" />
      </div>
      <div class="attachment-meta">
        <span class="attachment-name" :title="attachedImage.name">{{ attachedImage.name }}</span>
        <span class="attachment-size">{{ attachedImage.sizeText }} · 待 AI 多模态识别</span>
      </div>
      <button
        type="button"
        class="attachment-remove-btn"
        title="移除图片"
        aria-label="移除图片"
        @click="emit('remove-attachment')"
      >
        <Icon icon="ph:x-bold" />
      </button>
    </div>

    <WorkflowSlashMenu
      ref="slashMenuRef"
      :visible="showSlashMenu"
      :query="slashQuery"
      @select="emit('select-workflow', $event)"
      @close="emit('update:showSlashMenu', false)"
    />
    <AssetMentionMenu
      ref="mentionMenuRef"
      :visible="showMentionMenu"
      :query="mentionQuery"
      @select="emit('select-mention', $event)"
      @close="emit('update:showMentionMenu', false)"
    />
    <textarea
      ref="textareaRef"
      :value="inputText"
      :disabled="isStreaming || isScanningReceipt"
      maxlength="2000"
      placeholder="输入财务咨询、收支分析，或按 Ctrl+V 粘贴截图/票据... (Enter 发送，Shift+Enter 换行)"
      rows="1"
      @input="onTextareaInput"
      @keydown="emit('keydown', $event)"
    ></textarea>
    <div class="input-bottom-bar">
      <div class="input-bottom-left">
        <label
          class="input-attach-btn"
          :class="{ 'has-file': !!attachedImage }"
          title="上传或粘贴截图/票据/持仓图 (Ctrl+V)"
        >
          <Icon icon="ph:image-square-bold" class="btn-icon" />
          <span>{{ attachedImage ? '更换图片' : '上传图片' }}</span>
          <input
            type="file"
            accept="image/*"
            style="display: none"
            @change="emit('file-select', $event)"
          />
        </label>
        <button
          type="button"
          class="input-thinking-btn"
          :class="{ active: enableThinking }"
          :title="
            enableThinking ? '深度思考模式已开启 (点击关闭)' : '深度思考模式已关闭 (点击开启)'
          "
          aria-label="切换深度思考模式"
          @click="emit('toggle-thinking')"
        >
          <Icon :icon="enableThinking ? 'ph:brain-fill' : 'ph:brain'" class="btn-icon" />
          <span>深度思考</span>
          <span v-if="enableThinking" class="thinking-dot"></span>
        </button>
      </div>
      <div class="input-bottom-right">
        <span
          class="char-count"
          :class="{ near: inputText.length > 1800, over: inputText.length > 2000 }"
          >{{ inputText.length }} / 2000</span
        >
        <span v-if="!isStreaming && !isScanningReceipt" class="input-hint"
          >↵ 发送 · ⇧↵ 换行 · Esc 停止</span
        >
        <span v-else-if="isScanningReceipt" class="input-hint scanning-hint"
          >正在多模态智能识别票据中...</span
        >
        <el-button v-if="isStreaming" type="danger" class="send-btn stop-btn" @click="emit('stop')">
          <Icon icon="ph:stop-circle-bold" class="send-icon" />
          <span>停止生成</span>
        </el-button>
        <el-button
          v-else
          type="primary"
          class="send-btn"
          :loading="isScanningReceipt"
          :disabled="(!inputText.trim() && !attachedImage) || isScanningReceipt"
          @click="emit('send')"
        >
          <Icon v-if="!isScanningReceipt" icon="ph:paper-plane-tilt-fill" class="send-icon" />
          <span>{{ isScanningReceipt ? '识别中' : '发送' }}</span>
        </el-button>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { Icon } from '@iconify/vue'
import WorkflowBar from '@/components/WorkflowBar.vue'
import WorkflowSlashMenu from '@/components/WorkflowSlashMenu.vue'
import AssetMentionMenu, { type MentionItem } from '@/components/AssetMentionMenu.vue'
import type { WorkflowDef } from '@/types'

interface AttachedImagePreview {
  dataUrl: string
  name: string
  sizeText: string
}

defineProps<{
  inputText: string
  attachedImage: AttachedImagePreview | null
  isDragOver: boolean
  isScanningReceipt: boolean
  isWorkflowCollapsed: boolean
  showSlashMenu: boolean
  slashQuery: string
  showMentionMenu: boolean
  mentionQuery: string
  isStreaming: boolean
  enableThinking: boolean
}>()

const emit = defineEmits<{
  'update:inputText': [value: string]
  'update:isDragOver': [value: boolean]
  'update:showSlashMenu': [value: boolean]
  'update:showMentionMenu': [value: boolean]
  paste: [e: ClipboardEvent]
  drop: [e: DragEvent]
  'file-select': [e: Event]
  'remove-attachment': []
  'toggle-thinking': []
  send: []
  stop: []
  input: []
  keydown: [e: KeyboardEvent]
  'select-workflow': [wf: WorkflowDef]
  'select-mention': [item: MentionItem]
}>()

const textareaRef = ref<HTMLTextAreaElement | null>(null)
const slashMenuRef = ref<InstanceType<typeof WorkflowSlashMenu> | null>(null)
const mentionMenuRef = ref<InstanceType<typeof AssetMentionMenu> | null>(null)

function onTextareaInput(e: Event) {
  const val = (e.target as HTMLTextAreaElement).value
  emit('update:inputText', val)
  emit('input')
}

function handlePaste(e: ClipboardEvent) {
  emit('paste', e)
}

function handleDrop(e: DragEvent) {
  emit('drop', e)
}

defineExpose({
  textareaRef,
  slashMenuRef,
  mentionMenuRef,
})
</script>

<style scoped src="@/styles/chat/chat-shell.css"></style>
<style scoped src="@/styles/chat/chat-messages.css"></style>
<style scoped src="@/styles/chat/chat-input.css"></style>
