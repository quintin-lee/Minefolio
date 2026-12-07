<template>
  <div class="vector-status-bar">
    <div class="vector-status-info">
      <Icon icon="ph:database" class="btn-ic" />
      <template v-if="vectorStatus.enabled">
        <span :class="vectorStatus.healthy ? 'vec-ok' : 'vec-err'">
          {{
            vectorStatus.healthy
              ? vectorStatus.driver === 'qdrant'
                ? t('viewsMobileCore.mobileComponents.vectorStatusBar.qdrantOnline')
                : t('viewsMobileCore.mobileComponents.vectorStatusBar.vectorConnected')
              : t('viewsMobileCore.mobileComponents.vectorStatusBar.vectorError')
          }}
        </span>
        <span>
          {{
            t('viewsMobileCore.mobileComponents.vectorStatusBar.indexedProgress', {
              indexed: vectorStatus.indexed_memories,
              active: vectorStatus.active_memories,
            })
          }}
        </span>
        <span v-if="vectorStatus.pending_outbox > 0">
          {{
            t('viewsMobileCore.mobileComponents.vectorStatusBar.outboxQueue', {
              count: vectorStatus.pending_outbox,
            })
          }}
        </span>
        <span v-if="vectorStatus.failed_outbox && vectorStatus.failed_outbox > 0" class="vec-err">
          {{
            t('viewsMobileCore.mobileComponents.vectorStatusBar.outboxFailed', {
              count: vectorStatus.failed_outbox,
            })
          }}
        </span>
        <span
          v-if="vectorStatus.stale_model_count && vectorStatus.stale_model_count > 0"
          class="vec-warn"
        >
          {{
            t('viewsMobileCore.mobileComponents.vectorStatusBar.staleModelCount', {
              count: vectorStatus.stale_model_count,
            })
          }}
        </span>
        <span v-if="vectorStatus.dimension_mismatch" class="vec-err">
          {{
            t('viewsMobileCore.mobileComponents.vectorStatusBar.dimensionMismatch', {
              collectionDim: vectorStatus.collection_dim ?? '?',
              expectedDim: vectorStatus.expected_dim ?? '?',
            })
          }}
        </span>
        <span v-if="vectorStatus.privacy_blocked" class="vec-err">
          {{ t('viewsMobileCore.mobileComponents.vectorStatusBar.privacyBlocked') }}
        </span>
      </template>
      <span v-else>{{ t('viewsMobileCore.mobileComponents.vectorStatusBar.disabledHint') }}</span>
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
        {{ t('viewsMobileCore.mobileComponents.vectorStatusBar.retryFailedBtn') }}
      </el-button>
      <el-button
        v-if="isAdmin && vectorStatus.dimension_mismatch"
        size="small"
        type="danger"
        plain
        :loading="resettingCollection"
        @click="emit('reset-collection')"
      >
        {{ t('viewsMobileCore.mobileComponents.vectorStatusBar.resetCollectionBtn') }}
      </el-button>
      <el-button size="small" :loading="reindexing" @click="emit('reindex')">{{
        t('viewsMobileCore.mobileComponents.vectorStatusBar.reindexBtn')
      }}</el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { Icon } from '@iconify/vue'
import { useI18n } from '@/composables/useI18n'
import type { AiMemoryVectorStatus } from '@/api/ai-memory'
import { useAuthStore } from '@/stores/auth'

const { t } = useI18n()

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
  background: var(--mf-surface-muted);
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
