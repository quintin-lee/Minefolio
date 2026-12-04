<template>
  <div class="message-avatar">
    <Icon :icon="msg.role === 'user' ? 'ph:user-bold' : 'ph:robot-bold'" />
  </div>
  <div class="message-bubble-wrap">
    <template v-if="msg.role === 'user'">
      <div v-if="isEditing" class="user-edit-box">
        <textarea
          :value="editDraft"
          class="user-edit-input"
          rows="2"
          placeholder="编辑后按 Enter 发送，Esc 取消"
          @input="emit('update:editDraft', ($event.target as HTMLTextAreaElement).value)"
          @keydown.enter.exact.prevent="emit('confirm-edit')"
          @keydown.esc="emit('cancel-edit')"
        ></textarea>
        <div class="user-edit-actions">
          <el-button size="small" @click="emit('cancel-edit')">取消</el-button>
          <el-button
            size="small"
            type="primary"
            :disabled="!editDraft.trim()"
            @click="emit('confirm-edit')"
            >发送</el-button
          >
        </div>
      </div>
      <template v-else>
        <div class="message-content">
          <div v-if="msg.images?.length" class="user-msg-images">
            <img
              v-for="(imgSrc, imgIdx) in msg.images"
              :key="imgIdx"
              :src="imgSrc"
              :alt="`附件图片 ${imgIdx + 1}`"
              class="user-msg-thumb"
            />
          </div>
          <div v-if="msg.content">{{ msg.content }}</div>
        </div>
        <div v-if="!isGlobalStreaming" class="message-actions user-actions">
          <button
            class="msg-action-btn"
            title="复制"
            aria-label="复制消息"
            @click="emit('copy', msg.content)"
          >
            <Icon icon="ph:copy" />
            <span>复制</span>
          </button>
          <button
            class="msg-action-btn"
            title="编辑并重发"
            aria-label="编辑并重发"
            @click="emit('start-edit', msg.content)"
          >
            <Icon icon="ph:pencil-simple" />
            <span>编辑</span>
          </button>
        </div>
      </template>
    </template>
    <template v-else>
      <div
        v-if="
          !msg.content &&
          isGlobalStreaming &&
          !msg.workflowData &&
          !msg.workflowConfig &&
          !msg.thinking_content &&
          !msg.tool_calls?.length
        "
        class="message-content thinking"
      >
        <span class="pulse-dot"></span>
        <span class="pulse-dot"></span>
        <span class="pulse-dot"></span>
        <span class="thinking-text">思考中...</span>
      </div>
      <div v-else class="message-content" :class="{ 'streaming-active': isRowStreaming }">
        <ChatMessageContent
          :message-id="msg.id"
          :content="msg.content"
          :thinking-content="msg.thinking_content"
          :tool-calls="msg.tool_calls"
          :memory-refs="msg.memory_refs"
          :workflow-data="msg.workflowData"
          :workflow-config="msg.workflowConfig"
          :is-streaming="isRowStreaming"
          :enable-buffer="enableBuffer"
          :extracted-item-ids="extractedItemIds"
          @open-panel-item="emit('open-panel-item', $event)"
          @entity-hover="emit('entity-hover', $event)"
          @entity-leave="emit('entity-leave')"
          @entity-click="emit('entity-click', $event)"
          @action-executed="emit('action-executed', $event)"
        />
      </div>
      <div v-if="msg.usage" class="message-usage">
        <span v-if="msg.usage.total_tokens"
          >⚡ {{ msg.usage.total_tokens.toLocaleString() }} tokens · ${{
            msg.usage.cost_usd.toFixed(4)
          }}</span
        >
        <span v-if="msg.usage.elapsed_ms"> · {{ (msg.usage.elapsed_ms / 1000).toFixed(1) }}s</span>
        <span
          v-if="msg.usage.finish_reason && msg.usage.finish_reason !== 'stop'"
          class="budget-tag"
          :title="'结束原因: ' + msg.usage.finish_reason"
          >{{ msg.usage.finish_reason }}</span
        >
      </div>
      <div v-if="msg.error" class="message-error">
        <Icon icon="ph:warning-circle-fill" />
        <span>{{ msg.error }}</span>
      </div>
      <div
        v-if="(msg.content || msg.thinking_content || msg.error) && !isGlobalStreaming"
        class="message-actions"
      >
        <button
          v-if="msg.content || msg.thinking_content"
          class="msg-action-btn"
          title="复制回答"
          aria-label="复制回答"
          @click="emit('copy', msg.content || msg.thinking_content || '')"
        >
          <Icon icon="ph:copy" />
          <span>复制</span>
        </button>
        <button
          v-if="isLast"
          class="msg-action-btn"
          title="重新生成"
          aria-label="重新生成"
          @click="emit('regenerate')"
        >
          <Icon icon="ph:arrows-counter-clockwise" />
          <span>重新生成</span>
        </button>
        <button
          v-if="(msg.content && msg.content.startsWith('⚠️')) || msg.error"
          class="msg-action-btn"
          title="重试"
          aria-label="重试"
          @click="emit('retry', msg.id)"
        >
          <Icon icon="ph:arrow-clockwise" />
          <span>重试</span>
        </button>
      </div>

      <div
        v-if="isLast && !isGlobalStreaming && followUpSuggestions.length > 0"
        class="followup-chips-wrap"
      >
        <div class="followup-title">
          <Icon icon="ph:sparkle-fill" class="followup-icon" />
          <span>建议下一步探索</span>
        </div>
        <div class="followup-chips-list">
          <button
            v-for="(chip, chipIdx) in followUpSuggestions"
            :key="chipIdx"
            type="button"
            class="followup-chip-btn"
            @click="emit('select-followup', chip)"
          >
            <Icon :icon="chip.icon || 'ph:arrow-elbow-down-right-bold'" class="chip-icon" />
            <span>{{ chip.text }}</span>
          </button>
        </div>
      </div>
    </template>
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import ChatMessageContent from '@/components/ChatMessageContent.vue'
import type { EntityTargetPayload } from '@/composables/chat/useChatEntityPopover'
import type { FollowupChip } from '@/composables/chat/useChatInputController'
import type { AiMessage } from '@/api/ai'

defineProps<{
  msg: AiMessage
  isLast: boolean
  isGlobalStreaming: boolean
  isRowStreaming: boolean
  isEditing: boolean
  editDraft: string
  enableBuffer: boolean
  extractedItemIds: string[]
  followUpSuggestions: FollowupChip[]
}>()

const emit = defineEmits<{
  'update:editDraft': [val: string]
  'start-edit': [content: string]
  'cancel-edit': []
  'confirm-edit': []
  copy: [text: string]
  regenerate: []
  retry: [msgId: number]
  'open-panel-item': [itemId: string]
  'entity-hover': [payload: EntityTargetPayload]
  'entity-leave': []
  'entity-click': [payload: EntityTargetPayload]
  'action-executed': [payload: { draftToken: string }]
  'select-followup': [chip: FollowupChip]
}>()
</script>

<style scoped src="@/styles/chat/chat-shell.css"></style>
<style scoped src="@/styles/chat/chat-messages.css"></style>
<style scoped src="@/styles/chat/chat-input.css"></style>
