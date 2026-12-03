<template>
  <el-drawer
    :model-value="modelValue"
    direction="rtl"
    size="88%"
    :with-header="false"
    @update:model-value="emit('update:modelValue', $event)"
  >
    <div class="m-mem-head">
      <strong>AI 长期记忆</strong>
      <div class="m-mem-head-actions">
        <el-button size="small" :loading="checkingStale" @click="handleCheckStale">
          健康检查
        </el-button>
        <el-button
          v-if="sessionId && sessionId > 0"
          size="small"
          type="primary"
          plain
          :loading="distilling"
          @click="handleDistill"
        >
          提炼当前会话
        </el-button>
        <el-button text @click="emit('update:modelValue', false)">关闭</el-button>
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
        <strong>健康检查：</strong>
        <span>失效关联 {{ staleResult.stale_count }} 条</span>
        <span>· 冷事实 {{ staleResult.cold_count }} 条</span>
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
          一键归档冷事实
        </el-button>
        <el-button link size="small" @click="staleResult = null">关闭</el-button>
      </div>
    </div>

    <div class="m-mem-tabs">
      <el-radio-group v-model="statusTab" size="small" @change="loadMemories">
        <el-radio-button value="active">生效中 ({{ counts.active }})</el-radio-button>
        <el-radio-button value="candidate">待审核 ({{ counts.candidate }})</el-radio-button>
        <el-radio-button value="archived">已归档 ({{ counts.archived }})</el-radio-button>
      </el-radio-group>
    </div>

    <div class="m-mem-quick-add">
      <el-select v-model="newKind" size="small" style="width: 92px">
        <el-option label="偏好" value="preference" />
        <el-option label="画像" value="profile" />
        <el-option label="规则" value="rule" />
        <el-option label="事实" value="fact" />
      </el-select>
      <el-input
        v-model="newContent"
        size="small"
        placeholder="输入一条长期记忆..."
        maxlength="200"
        @keyup.enter="handleQuickAdd"
      />
      <el-button size="small" type="primary" :loading="saving" @click="handleQuickAdd"
        >添加</el-button
      >
    </div>

    <div v-loading="loading" class="m-mem-list">
      <div v-if="memories.length === 0" class="m-mem-empty">当前列表暂无记忆条目</div>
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
            采纳
          </el-button>
          <el-button
            v-if="m.status === 'archived'"
            size="small"
            type="primary"
            plain
            @click="handleRestore(m.id)"
          >
            恢复
          </el-button>
          <el-switch
            v-if="m.status !== 'archived'"
            :model-value="Boolean(m.enabled === true || Number(m.enabled) === 1)"
            size="small"
            @change="(val: string | number | boolean) => handleToggle(m, Boolean(val))"
          />
          <el-button link type="danger" size="small" @click="handleDelete(m.id)">删除</el-button>
        </div>
      </div>
    </div>
  </el-drawer>
</template>

<script setup lang="ts">
import { reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import {
  aiMemoryApi,
  type AiMemoryKind,
  type AiMemoryStaleResult,
  type AiMemoryVectorStatus,
  type AiUserMemory,
} from '@/api/ai-memory'
import AiMemoryVectorStatusBar from '@/components/settings/AiMemoryVectorStatusBar.vue'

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
      return '画像'
    case 'preference':
      return '偏好'
    case 'rule':
      return '规则'
    default:
      return '事实'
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
    ElMessage.error('加载记忆失败')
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
    ElMessage.success(`已入队 ${res?.queued ?? 0} 条向量重建任务`)
    await loadVectorStatus()
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '触发重建索引失败')
  } finally {
    reindexing.value = false
  }
}

async function handleRetryFailed() {
  if (retryingFailed.value) return
  retryingFailed.value = true
  try {
    const res = await aiMemoryApi.retryFailedVectorOutbox()
    ElMessage.success(`已重新入队 ${res?.retried ?? 0} 条失败任务`)
    await loadVectorStatus()
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '重试失败队列出错')
  } finally {
    retryingFailed.value = false
  }
}

async function handleResetCollection() {
  if (resettingCollection.value) return
  try {
    await ElMessageBox.confirm(
      '重建集合将删除现有 Qdrant 集合并重新为所有记忆建立向量索引，确认继续？',
      '重建向量集合',
      {
        type: 'warning',
        confirmButtonText: '确认重建',
        cancelButtonText: '取消',
      },
    )
  } catch {
    return
  }
  resettingCollection.value = true
  try {
    const res = await aiMemoryApi.resetVectorCollection()
    ElMessage.success(`已重建集合并入队 ${res?.queued ?? 0} 条记忆`)
    await loadVectorStatus()
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '重建向量集合失败')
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
    ElMessage.error('记忆健康检查失败')
  } finally {
    checkingStale.value = false
  }
}

async function handleArchiveCold() {
  if (
    archivingCold.value ||
    !staleResult.value ||
    staleResult.value.cold_memory_ids.length === 0
  ) {
    return
  }
  archivingCold.value = true
  try {
    await aiMemoryApi.batchMemories(staleResult.value.cold_memory_ids, 'archive')
    ElMessage.success('已归档冷事实记忆')
    staleResult.value = null
    await Promise.all([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('归档冷事实失败')
  } finally {
    archivingCold.value = false
  }
}

async function handleDistill() {
  if (!props.sessionId || distilling.value) return
  distilling.value = true
  try {
    await aiMemoryApi.distillSession(props.sessionId)
    ElMessage.success('已加入后台提炼队列，稍后在待审核中查看')
    statusTab.value = 'candidate'
    await loadMemories()
  } catch {
    ElMessage.error('触发记忆提炼失败')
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
    ElMessage.success('已添加长期记忆')
    await loadMemories()
  } catch {
    ElMessage.error('添加失败')
  } finally {
    saving.value = false
  }
}

async function handleApprove(id: number) {
  try {
    await aiMemoryApi.approveMemory(id)
    ElMessage.success('已采纳')
    await Promise.all([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('采纳失败')
  }
}

async function handleRestore(id: number) {
  try {
    await aiMemoryApi.restoreMemory(id)
    ElMessage.success('已恢复生效')
    await Promise.all([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('恢复失败')
  }
}

async function handleToggle(m: AiUserMemory, enabled: boolean) {
  try {
    await aiMemoryApi.updateMemory(m.id, { enabled })
    m.enabled = enabled ? 1 : 0
  } catch {
    ElMessage.error('更新失败')
  }
}

async function handleDelete(id: number) {
  try {
    await aiMemoryApi.deleteMemory(id)
    ElMessage.success('已删除')
    await loadMemories()
  } catch {
    ElMessage.error('删除失败')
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
  background: var(--mf-bg-card);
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
