<template>
  <div v-if="staleResult" class="health-banner is-warning">
    <div class="health-banner-main">
      <strong>{{ t('settingsAi.health.staleDone') }}</strong>
      <span>
        {{
          t('settingsAi.health.staleSummary', {
            stale: staleResult.stale_count,
            cold: staleResult.cold_count,
          })
        }}
      </span>
    </div>
    <div class="health-banner-actions">
      <el-button
        v-if="staleResult.cold_memory_ids.length > 0"
        size="small"
        type="warning"
        plain
        :loading="batchRunning"
        @click="emit('archive-cold')"
      >
        {{ t('settingsAi.health.archiveColdBtn', { count: staleResult.cold_memory_ids.length }) }}
      </el-button>
      <el-button link size="small" @click="emit('close-stale')">{{
        t('settingsAi.health.close')
      }}</el-button>
    </div>
  </div>

  <div v-if="consolidateResult" class="health-banner is-info">
    <div class="health-banner-main">
      <strong>{{ t('settingsAi.health.consolidateDone') }}</strong>
      <span>
        {{
          t('settingsAi.health.consolidateSummary', {
            decayed: consolidateResult.decayed_count,
            expired: consolidateResult.candidate_expired_count,
            merged: consolidateResult.merged_archived_count,
          })
        }}
      </span>
    </div>
    <div class="health-banner-actions">
      <el-button link size="small" @click="emit('close-consolidate')">{{
        t('settingsAi.health.close')
      }}</el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import type { AiMemoryConsolidateResult, AiMemoryStaleResult } from '@/api/ai-memory'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

defineProps<{
  staleResult: AiMemoryStaleResult | null
  consolidateResult: AiMemoryConsolidateResult | null
  batchRunning: boolean
}>()

const emit = defineEmits<{
  'archive-cold': []
  'close-stale': []
  'close-consolidate': []
}>()
</script>

<style scoped>
.health-banner {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
  padding: 8px 12px;
  margin-bottom: 10px;
  border-radius: 8px;
  font-size: 12.5px;
}
.health-banner.is-warning {
  background: var(--el-color-warning-light-9);
  border: 1px solid var(--el-color-warning-light-7);
}
.health-banner.is-info {
  background: var(--el-color-primary-light-9);
  border: 1px solid var(--el-color-primary-light-7);
}
.health-banner-actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}
</style>
