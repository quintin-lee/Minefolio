<template>
  <el-drawer
    :model-value="modelValue"
    direction="rtl"
    size="88%"
    :with-header="false"
    @update:model-value="emit('update:modelValue', $event)"
  >
    <div class="m-mem-head">
      <strong>{{ t('viewsMobileCore.mobileComponents.memoryDrawer.title') }}</strong>
      <div class="m-mem-head-actions">
        <el-button size="small" :loading="checkingStale" @click="handleCheckStale">
          {{ t('viewsMobileCore.mobileComponents.memoryDrawer.healthCheckBtn') }}
        </el-button>
        <el-button
          v-if="sessionId && sessionId > 0"
          size="small"
          type="primary"
          plain
          :loading="distilling"
          @click="handleDistill"
        >
          {{ t('viewsMobileCore.mobileComponents.memoryDrawer.distillBtn') }}
        </el-button>
        <el-button text @click="emit('update:modelValue', false)">{{
          t('viewsMobileCore.mobileComponents.common.close')
        }}</el-button>
      </div>
    </div>

    <AiMemoryVectorStatusBar
      v-if="vectorStatus"
      :vector-status="vectorStatus"
      :reindexing="reindexing"
      :retrying-failed="retryingFailed"
      :resetting-collection="resettingCollection"
      @reindex="handleReindex"
      @retry-failed="handleRetryFailed"
      @reset-collection="handleResetCollection"
    />

    <div v-if="staleResult" class="m-mem-stale-banner">
      <div class="m-mem-stale-text">
        <strong>{{ t('viewsMobileCore.mobileComponents.memoryDrawer.healthCheckPrefix') }}</strong>
        <span>{{
          t('viewsMobileCore.mobileComponents.memoryDrawer.staleCount', {
            count: staleResult.stale_count,
          })
        }}</span>
        <span>{{
          t('viewsMobileCore.mobileComponents.memoryDrawer.coldCount', {
            count: staleResult.cold_count,
          })
        }}</span>
      </div>
      <div class="m-mem-stale-actions">
        <el-button
          v-if="staleResult.cold_count > 0 && staleResult.cold_memory_ids.length > 0"
          size="small"
          type="warning"
          plain
          :loading="archivingCold"
          @click="handleArchiveCold"
        >
          {{ t('viewsMobileCore.mobileComponents.memoryDrawer.archiveColdBtn') }}
        </el-button>
        <el-button link size="small" @click="staleResult = null">{{
          t('viewsMobileCore.mobileComponents.common.close')
        }}</el-button>
      </div>
    </div>

    <div class="m-mem-tabs">
      <el-radio-group v-model="statusTab" size="small" @change="loadMemories">
        <el-radio-button value="active">{{
          t('viewsMobileCore.mobileComponents.memoryDrawer.tabActive', { count: counts.active })
        }}</el-radio-button>
        <el-radio-button value="candidate">{{
          t('viewsMobileCore.mobileComponents.memoryDrawer.tabCandidate', {
            count: counts.candidate,
          })
        }}</el-radio-button>
        <el-radio-button value="archived">{{
          t('viewsMobileCore.mobileComponents.memoryDrawer.tabArchived', {
            count: counts.archived,
          })
        }}</el-radio-button>
      </el-radio-group>
    </div>

    <div class="m-mem-quick-add">
      <el-select v-model="newKind" size="small" style="width: 92px">
        <el-option
          :label="t('viewsMobileCore.mobileComponents.memoryDrawer.kind.preference')"
          value="preference"
        />
        <el-option
          :label="t('viewsMobileCore.mobileComponents.memoryDrawer.kind.profile')"
          value="profile"
        />
        <el-option
          :label="t('viewsMobileCore.mobileComponents.memoryDrawer.kind.rule')"
          value="rule"
        />
        <el-option
          :label="t('viewsMobileCore.mobileComponents.memoryDrawer.kind.fact')"
          value="fact"
        />
      </el-select>
      <el-input
        v-model="newContent"
        size="small"
        :placeholder="t('viewsMobileCore.mobileComponents.memoryDrawer.inputPlaceholder')"
        maxlength="200"
        @keyup.enter="handleQuickAdd"
      />
      <el-button size="small" type="primary" :loading="saving" @click="handleQuickAdd">{{
        t('viewsMobileCore.mobileComponents.memoryDrawer.addBtn')
      }}</el-button>
    </div>

    <div v-loading="loading" class="m-mem-list">
      <div v-if="memories.length === 0" class="m-mem-empty">
        {{ t('viewsMobileCore.mobileComponents.memoryDrawer.empty') }}
      </div>
      <div v-for="m in memories" :key="m.id" class="m-mem-item">
        <div class="m-mem-meta">
          <el-tag size="small">{{ kindLabel(m.kind) }}</el-tag>
          <span class="m-mem-title">{{ m.title || m.memory_key }}</span>
          <el-tag v-if="m.stale_reason" size="small" type="danger">{{ m.stale_reason }}</el-tag>
        </div>
        <div class="m-mem-content">{{ m.content }}</div>
        <div class="m-mem-ops">
          <el-button
            v-if="m.status === 'candidate'"
            size="small"
            type="success"
            plain
            @click="handleApprove(m.id)"
          >
            {{ t('viewsMobileCore.mobileComponents.memoryDrawer.approveBtn') }}
          </el-button>
          <el-button
            v-if="m.status === 'archived'"
            size="small"
            type="primary"
            plain
            @click="handleRestore(m.id)"
          >
            {{ t('viewsMobileCore.mobileComponents.memoryDrawer.restoreBtn') }}
          </el-button>
          <el-switch
            v-if="m.status !== 'archived'"
            :model-value="Boolean(m.enabled === true || Number(m.enabled) === 1)"
            size="small"
            @change="(val: string | number | boolean) => handleToggle(m, Boolean(val))"
          />
          <el-button link type="danger" size="small" @click="handleDelete(m.id)">{{
            t('viewsMobileCore.mobileComponents.memoryDrawer.deleteBtn')
          }}</el-button>
        </div>
      </div>
    </div>
  </el-drawer>
</template>

<script setup lang="ts">
import { reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { useI18n } from '@/composables/useI18n'
import {
  aiMemoryApi,
  type AiMemoryKind,
  type AiMemoryStaleResult,
  type AiMemoryVectorStatus,
  type AiUserMemory,
} from '@/api/ai-memory'
import AiMemoryVectorStatusBar from '@/components/settings/AiMemoryVectorStatusBar.vue'

const { t } = useI18n()

const props = defineProps<{
  modelValue: boolean
  sessionId?: number | null
}>()

const emit = defineEmits<{
  'update:modelValue': [val: boolean]
}>()

const statusTab = ref<'active' | 'candidate' | 'archived'>('active')
const counts = reactive({ active: 0, candidate: 0, archived: 0 })
const memories = ref<AiUserMemory[]>([])
const loading = ref(false)
const distilling = ref(false)
const saving = ref(false)
const newKind = ref<AiMemoryKind>('preference')
const newContent = ref('')
const vectorStatus = ref<AiMemoryVectorStatus | null>(null)
const reindexing = ref(false)
const retryingFailed = ref(false)
const resettingCollection = ref(false)
const checkingStale = ref(false)
const archivingCold = ref(false)
const staleResult = ref<AiMemoryStaleResult | null>(null)

function kindLabel(kind: AiMemoryKind): string {
  switch (kind) {
    case 'profile':
      return t('viewsMobileCore.mobileComponents.memoryDrawer.kind.profile')
    case 'preference':
      return t('viewsMobileCore.mobileComponents.memoryDrawer.kind.preference')
    case 'rule':
      return t('viewsMobileCore.mobileComponents.memoryDrawer.kind.rule')
    default:
      return t('viewsMobileCore.mobileComponents.memoryDrawer.kind.fact')
  }
}

async function loadMemories() {
  loading.value = true
  try {
    const res = await aiMemoryApi.listMemories({
      status: statusTab.value,
      include_disabled: true,
      include_expired: true,
    })
    memories.value = Array.isArray(res?.memories) ? res.memories : []
    if (res?.counts) {
      counts.active = Number(res.counts.active || 0)
      counts.candidate = Number(res.counts.candidate || 0)
      counts.archived = Number(res.counts.archived || 0)
    }
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.loadFailed'))
  } finally {
    loading.value = false
  }
}

async function loadVectorStatus() {
  if (typeof aiMemoryApi.getVectorStatus !== 'function') return
  try {
    vectorStatus.value = await aiMemoryApi.getVectorStatus()
  } catch {
    vectorStatus.value = null
  }
}

async function handleReindex() {
  if (reindexing.value) return
  reindexing.value = true
  try {
    const res = await aiMemoryApi.triggerVectorReindex()
    ElMessage.success(
      t('viewsMobileCore.mobileComponents.memoryDrawer.reindexQueued', {
        count: res?.queued ?? 0,
      }),
    )
    await loadVectorStatus()
  } catch (err: unknown) {
    ElMessage.error(
      err instanceof Error
        ? err.message
        : t('viewsMobileCore.mobileComponents.memoryDrawer.reindexFailed'),
    )
  } finally {
    reindexing.value = false
  }
}

async function handleRetryFailed() {
  if (retryingFailed.value) return
  retryingFailed.value = true
  try {
    const res = await aiMemoryApi.retryFailedVectorOutbox()
    ElMessage.success(
      t('viewsMobileCore.mobileComponents.memoryDrawer.retryQueued', { count: res?.retried ?? 0 }),
    )
    await loadVectorStatus()
  } catch (err: unknown) {
    ElMessage.error(
      err instanceof Error
        ? err.message
        : t('viewsMobileCore.mobileComponents.memoryDrawer.retryFailed'),
    )
  } finally {
    retryingFailed.value = false
  }
}

async function handleResetCollection() {
  if (resettingCollection.value) return
  try {
    await ElMessageBox.confirm(
      t('viewsMobileCore.mobileComponents.memoryDrawer.resetConfirmMsg'),
      t('viewsMobileCore.mobileComponents.memoryDrawer.resetConfirmTitle'),
      {
        type: 'warning',
        confirmButtonText: t('viewsMobileCore.mobileComponents.memoryDrawer.resetConfirmBtn'),
        cancelButtonText: t('viewsMobileCore.settings.cancelBtn'),
      },
    )
  } catch {
    return
  }
  resettingCollection.value = true
  try {
    const res = await aiMemoryApi.resetVectorCollection()
    ElMessage.success(
      t('viewsMobileCore.mobileComponents.memoryDrawer.resetSuccess', { count: res?.queued ?? 0 }),
    )
    await loadVectorStatus()
  } catch (err: unknown) {
    ElMessage.error(
      err instanceof Error
        ? err.message
        : t('viewsMobileCore.mobileComponents.memoryDrawer.resetFailed'),
    )
  } finally {
    resettingCollection.value = false
  }
}

async function handleCheckStale() {
  if (checkingStale.value || typeof aiMemoryApi.checkStaleMemories !== 'function') return
  checkingStale.value = true
  try {
    staleResult.value = await aiMemoryApi.checkStaleMemories()
    await loadMemories()
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.healthCheckFailed'))
  } finally {
    checkingStale.value = false
  }
}

async function handleArchiveCold() {
  if (archivingCold.value || !staleResult.value || staleResult.value.cold_memory_ids.length === 0) {
    return
  }
  archivingCold.value = true
  try {
    await aiMemoryApi.batchMemories(staleResult.value.cold_memory_ids, 'archive')
    ElMessage.success(t('viewsMobileCore.mobileComponents.memoryDrawer.archiveColdSuccess'))
    staleResult.value = null
    await Promise.all([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.archiveColdFailed'))
  } finally {
    archivingCold.value = false
  }
}

async function handleDistill() {
  if (!props.sessionId || distilling.value) return
  distilling.value = true
  try {
    await aiMemoryApi.distillSession(props.sessionId)
    ElMessage.success(t('viewsMobileCore.mobileComponents.memoryDrawer.distillSuccess'))
    statusTab.value = 'candidate'
    await loadMemories()
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.distillFailed'))
  } finally {
    distilling.value = false
  }
}

async function handleQuickAdd() {
  const content = newContent.value.trim()
  if (!content || saving.value) return
  saving.value = true
  try {
    await aiMemoryApi.createMemory({ kind: newKind.value, content })
    newContent.value = ''
    ElMessage.success(t('viewsMobileCore.mobileComponents.memoryDrawer.addSuccess'))
    await loadMemories()
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.addFailed'))
  } finally {
    saving.value = false
  }
}

async function handleApprove(id: number) {
  try {
    await aiMemoryApi.approveMemory(id)
    ElMessage.success(t('viewsMobileCore.mobileComponents.memoryDrawer.approveSuccess'))
    await Promise.all([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.approveFailed'))
  }
}

async function handleRestore(id: number) {
  try {
    await aiMemoryApi.restoreMemory(id)
    ElMessage.success(t('viewsMobileCore.mobileComponents.memoryDrawer.restoreSuccess'))
    await Promise.all([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.restoreFailed'))
  }
}

async function handleToggle(m: AiUserMemory, enabled: boolean) {
  try {
    await aiMemoryApi.updateMemory(m.id, { enabled })
    m.enabled = enabled ? 1 : 0
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.updateFailed'))
  }
}

async function handleDelete(id: number) {
  try {
    await aiMemoryApi.deleteMemory(id)
    ElMessage.success(t('viewsMobileCore.mobileComponents.memoryDrawer.deleteSuccess'))
    await loadMemories()
  } catch {
    ElMessage.error(t('viewsMobileCore.mobileComponents.memoryDrawer.deleteFailed'))
  }
}

watch(
  () => props.modelValue,
  (open) => {
    if (open) {
      void loadMemories()
      void loadVectorStatus()
    }
  },
)
</script>

<style scoped>
.m-mem-head {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 10px;
}
.m-mem-head-actions {
  display: flex;
  align-items: center;
  gap: 6px;
}
.m-mem-tabs {
  margin-bottom: 10px;
}
.m-mem-stale-banner {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  padding: 8px 10px;
  margin-bottom: 10px;
  border-radius: 8px;
  background: var(--el-color-warning-light-9);
  border: 1px solid var(--el-color-warning-light-7);
  font-size: 12px;
}
.m-mem-stale-text,
.m-mem-stale-actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
}
.m-mem-quick-add {
  display: flex;
  gap: 6px;
  margin-bottom: 12px;
}
.m-mem-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
  min-height: 80px;
}
.m-mem-item {
  padding: 10px;
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  background: var(--mf-surface-card);
}
.m-mem-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 4px;
}
.m-mem-title {
  font-weight: 600;
  font-size: 13px;
}
.m-mem-content {
  font-size: 12.5px;
  color: var(--mf-text-secondary);
  margin-bottom: 6px;
}
.m-mem-ops {
  display: flex;
  align-items: center;
  gap: 10px;
}
.m-mem-empty {
  text-align: center;
  padding: 24px 0;
  color: var(--mf-text-muted);
  font-size: 13px;
}
</style>
