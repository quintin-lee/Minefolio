<template>
  <el-drawer v-model="modelValue" direction="ltr" size="82%" :with-header="false">
    <div class="session-head">
      <strong>{{ t('viewsMobileCore.chat.historySessionsTitle') }}</strong>
      <el-button text @click="modelValue = false">{{
        t('viewsMobileCore.chat.closeBtn')
      }}</el-button>
    </div>
    <div
      v-for="s in sessions"
      :key="s.id"
      class="session-item"
      :class="{ active: s.id === currentSessionId }"
      @click="emit('select', s.id)"
    >
      <span class="session-title">{{
        s.title || t('viewsMobileCore.chat.sessionFallbackTitle', { id: s.id })
      }}</span>
      <div class="session-item-actions" @click.stop>
        <button
          v-if="canRename"
          type="button"
          class="session-act-btn"
          :aria-label="t('viewsMobileCore.chat.renameSessionAria')"
          @click="handleRename(s)"
        >
          <Icon icon="ph:pencil-simple" />
        </button>
        <button
          v-if="canDelete"
          type="button"
          class="session-act-btn danger"
          :aria-label="t('viewsMobileCore.chat.deleteSessionAria')"
          @click="handleDelete(s.id)"
        >
          <Icon icon="ph:trash" />
        </button>
      </div>
    </div>
    <div v-if="sessions.length === 0" class="session-empty">
      {{ t('viewsMobileCore.chat.emptySessions') }}
    </div>
  </el-drawer>
</template>

<script setup lang="ts">
import { ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import { useI18n } from '@/composables/useI18n'
import type { AiSession } from '@/api/ai'

const { t } = useI18n()

/* 双向绑定 prop，避免直接 mutate prop 触发 vue/no-mutating-props */
const modelValue = defineModel<boolean>()

const { sessions, currentSessionId, canRename, canDelete } = defineProps<{
  sessions: AiSession[]
  currentSessionId: number | null
  canRename: boolean
  canDelete: boolean
}>()

const emit = defineEmits<{
  (e: 'select', id: number): void
  (e: 'rename', session: { id: number; title?: string }): void
  (e: 'delete', id: number): void
}>()

async function handleRename(s: { id: number; title?: string }) {
  try {
    const res = await ElMessageBox.prompt(
      t('viewsMobileCore.chat.renamePromptMessage'),
      t('viewsMobileCore.chat.renamePromptTitle'),
      {
        confirmButtonText: t('viewsMobileCore.chat.confirmBtn'),
        cancelButtonText: t('viewsMobileCore.chat.cancelBtn'),
        inputValue: s.title || '',
      },
    )
    const title = res.value?.trim()
    if (title) {
      emit('rename', { id: s.id, title })
    }
  } catch {
    /* cancelled */
  }
}

async function handleDelete(id: number) {
  try {
    await ElMessageBox.confirm(
      t('viewsMobileCore.chat.deleteConfirmMessage'),
      t('viewsMobileCore.chat.deleteConfirmTitle'),
      { type: 'warning' },
    )
    emit('delete', id)
  } catch {
    /* cancelled */
  }
}
</script>

<style scoped>
.session-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 0 12px;
}
.session-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 11px 8px;
  border-bottom: 1px solid var(--mf-border);
  font-size: 13px;
  cursor: pointer;
}
.session-title {
  flex: 1;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.session-item.active {
  color: var(--mf-primary);
  font-weight: 600;
}
.session-item-actions {
  display: flex;
  align-items: center;
  gap: 4px;
  flex-shrink: 0;
}
.session-act-btn {
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  padding: 4px 6px;
  cursor: pointer;
  font-size: 14px;
}
.session-act-btn.danger {
  color: var(--mf-danger);
}
.session-empty {
  padding: 24px 0;
  text-align: center;
  color: var(--mf-text-secondary);
  font-size: 13px;
}
</style>
