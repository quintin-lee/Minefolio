<template>
  <div v-if="copilot.contextLabel || copilot.suggestions.length > 0" class="copilot-context-bar">
    <div class="context-pill-row">
      <div class="context-pill" :class="{ 'is-muted': !copilot.attachPageContext }">
        <Icon icon="ph:map-pin-bold" class="pill-pin" />
        <span class="pill-text">{{ copilot.contextLabel || '通用助手' }}</span>
        <span v-if="ledgerName" class="pill-ledger">· {{ ledgerName }}</span>
      </div>
      <el-tooltip
        :content="
          copilot.attachPageContext
            ? '已附带当前页面上下文（点击关闭）'
            : '未附带当前页面上下文（点击开启）'
        "
        placement="top"
      >
        <el-switch
          v-model="copilot.attachPageContext"
          size="small"
          inline-prompt
          active-text="上下文"
          inactive-text="仅对话"
          aria-label="附带当前页面上下文"
        />
      </el-tooltip>
    </div>

    <div v-if="copilot.suggestions.length > 0" class="suggestion-chips">
      <button
        v-for="s in copilot.suggestions"
        :key="s.id"
        type="button"
        class="suggestion-chip"
        :disabled="chat.isStreaming && s.mode !== 'prefill'"
        @click="copilot.triggerSuggestion(s)"
      >
        <Icon
          :icon="
            s.mode === 'workflow'
              ? 'ph:magic-wand-bold'
              : s.mode === 'prefill'
                ? 'ph:pencil-simple-line-bold'
                : 'ph:sparkle-bold'
          "
          class="chip-icon"
        />
        <span>{{ s.label }}</span>
      </button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { Icon } from '@iconify/vue'
import { useCopilotStore } from '@/stores/copilot'
import { useChatStore } from '@/stores/chat'
import { useLedgerStore } from '@/stores/ledger'

const copilot = useCopilotStore()
const chat = useChatStore()
const ledgerStore = useLedgerStore()

const ledgerName = computed(() => ledgerStore.currentLedger?.name ?? '')
</script>

<style scoped>
.copilot-context-bar {
  padding: 10px 14px;
  border-bottom: 1px solid var(--mf-border);
  background: var(--mf-surface-subtle, rgba(0, 0, 0, 0.02));
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.context-pill-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.context-pill {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  min-width: 0;
  font-size: 12px;
  font-weight: 500;
  color: var(--el-color-primary);
  background: var(--el-color-primary-light-9);
  border: 1px solid var(--el-color-primary-light-7);
  border-radius: 999px;
  padding: 2px 10px;
}

.context-pill.is-muted {
  color: var(--mf-text-muted);
  background: var(--mf-surface-card, transparent);
  border-color: var(--mf-border);
  text-decoration: line-through;
}

.pill-pin {
  flex-shrink: 0;
  font-size: 12px;
}

.pill-text,
.pill-ledger {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.suggestion-chips {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.suggestion-chip {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 4px 10px;
  font-size: 12px;
  line-height: 1.3;
  border-radius: 8px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card, var(--el-bg-color));
  color: var(--mf-text-main);
  cursor: pointer;
  transition:
    border-color 0.15s ease,
    background-color 0.15s ease;
}

.suggestion-chip:hover:not(:disabled) {
  border-color: var(--el-color-primary);
  color: var(--el-color-primary);
}

.suggestion-chip:disabled {
  opacity: 0.5;
  cursor: not-allowed;
}

.chip-icon {
  font-size: 12px;
  color: var(--el-color-primary);
}
</style>
