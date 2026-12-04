<template>
  <div v-if="staleResult" class="health-banner is-warning">
    <div class="health-banner-main">
      <strong>健康检查完成：</strong>
      <span>
        失效关联 {{ staleResult.stale_count }} 条，长期未命中冷事实 {{ staleResult.cold_count }} 条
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
        一键归档冷事实 ({{ staleResult.cold_memory_ids.length }})
      </el-button>
      <el-button link size="small" @click="emit('close-stale')">关闭</el-button>
    </div>
  </div>

  <div v-if="consolidateResult" class="health-banner is-info">
    <div class="health-banner-main">
      <strong>记忆整理完成：</strong>
      <span>
        衰减归档 {{ consolidateResult.decayed_count }} 条，超龄候选
        {{ consolidateResult.candidate_expired_count }} 条，合并归档
        {{ consolidateResult.merged_archived_count }} 条
      </span>
    </div>
    <div class="health-banner-actions">
      <el-button link size="small" @click="emit('close-consolidate')">关闭</el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import type { AiMemoryConsolidateResult, AiMemoryStaleResult } from '@/api/ai-memory'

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
