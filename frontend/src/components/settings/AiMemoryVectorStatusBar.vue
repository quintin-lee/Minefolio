<template>
  <div class="vector-status-bar">
    <div class="vector-status-info">
      <Icon icon="ph:database" class="btn-ic" />
      <template v-if="vectorStatus.enabled">
        <span :class="vectorStatus.healthy ? 'vec-ok' : 'vec-err'">
          {{
            vectorStatus.healthy
              ? vectorStatus.driver === 'qdrant'
                ? 'Qdrant 混合检索在线'
                : '向量索引已连接'
              : '向量索引异常'
          }}
        </span>
        <span>
          · 已向量化 {{ vectorStatus.indexed_memories }}/{{ vectorStatus.active_memories }} 条
        </span>
        <span v-if="vectorStatus.pending_outbox > 0">
          · 队列 {{ vectorStatus.pending_outbox }} 条
        </span>
        <span v-if="vectorStatus.failed_outbox && vectorStatus.failed_outbox > 0" class="vec-err">
          · 失败 {{ vectorStatus.failed_outbox }} 条
        </span>
        <span
          v-if="vectorStatus.stale_model_count && vectorStatus.stale_model_count > 0"
          class="vec-warn"
        >
          · 模型变更待重算 {{ vectorStatus.stale_model_count }} 条
        </span>
        <span v-if="vectorStatus.dimension_mismatch" class="vec-err">
          · 维度不匹配 ({{ vectorStatus.collection_dim ?? '?' }} vs
          {{ vectorStatus.expected_dim ?? '?' }})
        </span>
        <span v-if="vectorStatus.privacy_blocked" class="vec-err">
          · 当前隐私模式禁用外置向量
        </span>
      </template>
      <span v-else>向量语义增强未启用（当前使用关键词召回）</span>
    </div>
    <div v-if="vectorStatus.enabled" class="vector-status-actions">
      <el-button
        v-if="vectorStatus.failed_outbox && vectorStatus.failed_outbox > 0"
        size="small"
        type="warning"
        plain
        :loading="retryingFailed"
        @click="emit('retry-failed')"
      >
        重试失败队列
      </el-button>
      <el-button
        v-if="isAdmin && vectorStatus.dimension_mismatch"
        size="small"
        type="danger"
        plain
        :loading="resettingCollection"
        @click="emit('reset-collection')"
      >
        重建集合
      </el-button>
      <el-button size="small" :loading="reindexing" @click="emit('reindex')">重建索引</el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { Icon } from '@iconify/vue'
import type { AiMemoryVectorStatus } from '@/api/ai-memory'
import { useAuthStore } from '@/stores/auth'

defineProps<{
  vectorStatus: AiMemoryVectorStatus
  reindexing?: boolean
  retryingFailed?: boolean
  resettingCollection?: boolean
}>()

const emit = defineEmits<{
  reindex: []
  'retry-failed': []
  'reset-collection': []
}>()

let authStore: ReturnType<typeof useAuthStore> | null = null
try {
  authStore = useAuthStore()
} catch {
  authStore = null
}

const isAdmin = computed(() => Boolean(authStore?.isAdmin))
</script>

<style scoped>
.vector-status-bar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
  padding: 8px 12px;
  margin-bottom: 10px;
  border-radius: 8px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-muted, rgba(148, 163, 184, 0.08));
  font-size: 12.5px;
}
.vector-status-info {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
}
.vector-status-actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
}
.vec-ok {
  color: var(--el-color-success);
}
.vec-warn {
  color: var(--el-color-warning);
}
.vec-err {
  color: var(--el-color-danger);
}
</style>
