<template>
  <div class="memory-card" :class="{ 'is-disabled': !isBool(memory.enabled) }">
    <el-checkbox
      :model-value="selected"
      class="memory-check"
      @update:model-value="emit('toggle-select', memory.id)"
    />
    <div class="memory-main">
      <div class="memory-meta">
        <el-tag size="small" :type="kindTagType(memory.kind)">{{ kindLabel(memory.kind) }}</el-tag>
        <el-tag size="small" effect="plain" type="info">
          {{ memory.ledger_id > 0 ? ledgerLabel : t('settingsAi.card.globalScope') }}
        </el-tag>
        <el-tag v-if="isBool(memory.pinned)" size="small" type="warning">{{
          t('settingsAi.card.pinned')
        }}</el-tag>
        <el-tag v-if="isBool(memory.locked)" size="small" type="danger" effect="plain">
          {{ t('settingsAi.card.locked') }}
        </el-tag>
        <el-tag v-if="isExpired" size="small" type="info" effect="plain">{{
          t('settingsAi.card.expired')
        }}</el-tag>
        <el-tag v-if="memory.stale_reason" size="small" type="danger">
          {{ memory.stale_reason }}
        </el-tag>
        <el-tag v-if="archiveReasonLabel" size="small" type="info" effect="plain">
          {{ archiveReasonLabel }}
        </el-tag>
        <el-tag
          v-if="memory.linked_entity_type && memory.linked_entity_id"
          size="small"
          effect="plain"
        >
          {{
            t('settingsAi.card.linkedEntity', {
              type: entityTypeLabel(memory.linked_entity_type),
              id: memory.linked_entity_id,
            })
          }}
        </el-tag>
        <span class="memory-title">{{ memory.title || memory.memory_key }}</span>
        <span class="memory-source">{{
          memory.source === 'ai' ? t('settingsAi.card.sourceAi') : t('settingsAi.card.sourceManual')
        }}</span>
        <span v-if="memory.hit_count" class="memory-hits">{{
          t('settingsAi.card.hits', { count: memory.hit_count })
        }}</span>
        <el-button
          v-if="memory.source_session_id && memory.source_session_id > 0"
          link
          size="small"
          type="primary"
          @click="emit('open-session', memory.source_session_id)"
        >
          {{ t('settingsAi.card.sourceSession', { id: memory.source_session_id }) }}
        </el-button>
        <button
          type="button"
          class="lock-chip-btn"
          :class="{ 'is-locked': isBool(memory.locked) }"
          :title="
            isBool(memory.locked)
              ? t('settingsAi.card.lockTitleLocked')
              : t('settingsAi.card.lockTitleUnlocked')
          "
          @click="emit('toggle-lock', memory)"
        >
          <Icon :icon="isBool(memory.locked) ? 'ph:lock-simple-fill' : 'ph:lock-simple-open'" />
          <span>{{
            isBool(memory.locked) ? t('settingsAi.card.unlock') : t('settingsAi.card.lock')
          }}</span>
        </button>
      </div>
      <div class="memory-content">{{ memory.content }}</div>
      <div
        v-if="memory.status === 'candidate' || memory.status === 'archived'"
        class="lifecycle-row"
      >
        <el-button
          v-if="memory.status === 'candidate'"
          type="success"
          size="small"
          plain
          @click="emit('approve', memory)"
        >
          {{ t('settingsAi.card.approveBtn') }}
        </el-button>
        <el-button
          v-if="memory.status === 'archived'"
          type="primary"
          size="small"
          plain
          @click="emit('restore', memory)"
        >
          {{ t('settingsAi.card.restoreBtn') }}
        </el-button>
      </div>
    </div>
    <div class="memory-actions">
      <el-button
        text
        size="small"
        :title="
          isBool(memory.pinned) ? t('settingsAi.card.unpinTitle') : t('settingsAi.card.pinTitle')
        "
        @click="emit('toggle-pin', memory)"
      >
        <Icon :icon="isBool(memory.pinned) ? 'ph:push-pin-fill' : 'ph:push-pin'" />
      </el-button>
      <el-button text size="small" @click="emit('edit', memory)">
        <Icon icon="ph:pencil-simple" />
      </el-button>
      <el-button text size="small" type="danger" @click="emit('delete', memory)">
        <Icon icon="ph:trash" />
      </el-button>
      <el-switch
        :model-value="isBool(memory.enabled)"
        size="small"
        @change="(val: string | number | boolean) => emit('toggle-enabled', memory, Boolean(val))"
      />
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { Icon } from '@iconify/vue'
import type { AiMemoryKind, AiUserMemory } from '@/api/ai-memory'
import { useI18n } from '@/composables/useI18n'
import { localToday } from '@/utils/format'

const { t } = useI18n()

const props = defineProps<{
  memory: AiUserMemory
  selected: boolean
  ledgerLabel: string
}>()

const emit = defineEmits<{
  'toggle-select': [id: number]
  'toggle-pin': [mem: AiUserMemory]
  'toggle-enabled': [mem: AiUserMemory, enabled: boolean]
  'toggle-lock': [mem: AiUserMemory]
  approve: [mem: AiUserMemory]
  restore: [mem: AiUserMemory]
  edit: [mem: AiUserMemory]
  delete: [mem: AiUserMemory]
  'open-session': [sessionId: number]
}>()

function isBool(v: number | boolean | undefined): boolean {
  return v === true || Number(v) === 1
}

const isExpired = computed(() => {
  if (!props.memory.expires_at) return false
  return props.memory.expires_at.slice(0, 10) < localToday()
})

const archiveReasonLabel = computed(() => {
  if (props.memory.status !== 'archived' || !props.memory.archive_reason) return ''
  switch (props.memory.archive_reason) {
    case 'decay_unused':
      return t('settingsAi.card.archiveDecay')
    case 'candidate_expired':
      return t('settingsAi.card.archiveCandidateExpired')
    case 'merged_duplicate':
    case 'merged_llm':
      return props.memory.merged_into_id && props.memory.merged_into_id > 0
        ? t('settingsAi.card.archiveMergedInto', { id: props.memory.merged_into_id })
        : t('settingsAi.card.archiveMergedSimilar')
    default:
      return props.memory.archive_reason
  }
})

function kindLabel(kind: AiMemoryKind): string {
  switch (kind) {
    case 'profile':
      return t('settingsAi.card.kindProfile')
    case 'preference':
      return t('settingsAi.card.kindPreference')
    case 'rule':
      return t('settingsAi.card.kindRule')
    default:
      return t('settingsAi.card.kindFact')
  }
}

function kindTagType(kind: AiMemoryKind): 'primary' | 'success' | 'warning' | 'info' {
  switch (kind) {
    case 'profile':
      return 'primary'
    case 'preference':
      return 'success'
    case 'rule':
      return 'warning'
    default:
      return 'info'
  }
}

function entityTypeLabel(entityType: string): string {
  switch (entityType) {
    case 'account':
      return t('settingsAi.card.entityAccount')
    case 'asset':
      return t('settingsAi.card.entityAsset')
    case 'category':
      return t('settingsAi.card.entityCategory')
    case 'ledger':
      return t('settingsAi.card.entityLedger')
    default:
      return entityType
  }
}
</script>

<style scoped>
.memory-card {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
  gap: 10px;
  padding: 12px 14px;
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  background: var(--mf-surface-card);
}

.memory-card.is-disabled {
  opacity: 0.6;
}

.memory-check {
  padding-top: 2px;
  flex-shrink: 0;
}

.memory-main {
  flex: 1;
  min-width: 0;
}

.memory-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 6px;
}

.memory-title {
  font-weight: 600;
  font-size: 13.5px;
  color: var(--mf-text-main);
}

.memory-source,
.memory-hits {
  font-size: 11px;
  color: var(--mf-text-muted);
}

.memory-content {
  font-size: 13px;
  line-height: 1.5;
  color: var(--mf-text-secondary);
  white-space: pre-wrap;
  word-break: break-word;
}

.lock-chip-btn {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  border: 1px solid var(--mf-border);
  border-radius: 4px;
  background: transparent;
  color: var(--mf-text-muted);
  font-size: 11px;
  padding: 1px 6px;
  cursor: pointer;
}
.lock-chip-btn.is-locked {
  color: var(--el-color-danger);
  border-color: var(--el-color-danger-light-5);
}
.lifecycle-row {
  margin-top: 8px;
}
.memory-actions {
  display: flex;
  align-items: center;
  gap: 4px;
  flex-shrink: 0;
}
</style>
