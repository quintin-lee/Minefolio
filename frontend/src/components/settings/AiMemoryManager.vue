<template>
  <div class="ai-memory-manager">
    <div class="section-switch">
      <el-segmented v-model="activeSection" :options="sectionOptions" size="small" />
    </div>

    <div v-if="activeSection === 'memories'" class="section-body">
      <div class="status-tabs-row">
        <el-radio-group v-model="statusTab" size="small" @change="onStatusTabChange">
          <el-radio-button value="active">生效中 ({{ statusCounts.active }})</el-radio-button>
          <el-radio-button value="candidate">待审核 ({{ statusCounts.candidate }})</el-radio-button>
          <el-radio-button value="archived">已归档 ({{ statusCounts.archived }})</el-radio-button>
        </el-radio-group>
        <div class="io-actions">
          <el-button size="small" :loading="checkingStale" @click="handleCheckStale">
            <Icon icon="ph:heartbeat" class="btn-ic" />
            健康检查
          </el-button>
          <el-button
            size="small"
            :loading="consolidating"
            title="自动衰减长期未命中条目、清理超时候选、合并相似记忆"
            @click="handleConsolidate"
          >
            <Icon icon="ph:broom" class="btn-ic" />
            记忆整理
          </el-button>
          <el-button size="small" @click="handleExportJson">导出 JSON</el-button>
          <el-button size="small" @click="handleExportMarkdown">导出 MD</el-button>
          <el-button size="small" :loading="importing" @click="triggerImport">导入 JSON</el-button>
          <input
            ref="importFileRef"
            type="file"
            accept=".json,application/json"
            style="display: none"
            @change="handleImportFile"
          />
        </div>
      </div>

      <!-- Vector status & health warnings -->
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

      <!-- Stale & Consolidation Result Banners -->
      <AiMemoryHealthBanners
        :stale-result="staleResult"
        :consolidate-result="consolidateResult"
        :batch-running="batchRunning"
        @archive-cold="archiveColdFacts"
        @close-stale="staleResult = null"
        @close-consolidate="consolidateResult = null"
      />

      <div class="toolbar-row">
        <div class="filter-group">
          <el-input
            v-model="keyword"
            placeholder="搜索标题/内容/键..."
            clearable
            size="small"
            style="width: 170px"
          />
          <el-select
            v-model="kindFilter"
            placeholder="全部分类"
            clearable
            size="small"
            style="width: 110px"
          >
            <el-option label="用户画像" value="profile" />
            <el-option label="表达偏好" value="preference" />
            <el-option label="财务规则" value="rule" />
            <el-option label="重要事实" value="fact" />
          </el-select>
          <el-select
            v-model="sourceFilter"
            placeholder="全部来源"
            clearable
            size="small"
            style="width: 100px"
          >
            <el-option label="AI 提取" value="ai" />
            <el-option label="手动" value="user" />
          </el-select>
          <el-select v-model="sortBy" size="small" style="width: 120px">
            <el-option label="默认置顶序" value="default" />
            <el-option label="命中最多" value="hits" />
            <el-option label="最近更新" value="updated" />
          </el-select>
        </div>
        <div class="toolbar-right">
          <el-radio-group v-model="scopeFilter" size="small">
            <el-radio-button value="all">全部</el-radio-button>
            <el-radio-button value="global">全局</el-radio-button>
            <el-radio-button value="ledger">当前账本</el-radio-button>
          </el-radio-group>
          <el-button type="primary" size="small" @click="openCreateMemory">
            <Icon icon="ph:plus-bold" class="btn-ic" />
            新增记忆
          </el-button>
        </div>
      </div>

      <div v-if="selectedIds.length > 0" class="batch-bar">
        <span>已选 {{ selectedIds.length }} 项</span>
        <div class="batch-btns">
          <el-button
            v-if="statusTab === 'candidate'"
            size="small"
            type="success"
            :loading="batchRunning"
            @click="runBatch('approve')"
            >批量采纳</el-button
          >
          <el-button
            v-if="statusTab === 'archived'"
            size="small"
            type="primary"
            :loading="batchRunning"
            @click="runBatch('restore')"
            >批量恢复</el-button
          >
          <el-button
            v-if="statusTab === 'active'"
            size="small"
            :loading="batchRunning"
            @click="runBatch('archive')"
            >批量归档</el-button
          >
          <el-button size="small" :loading="batchRunning" @click="runBatch('enable')"
            >批量启用</el-button
          >
          <el-button size="small" :loading="batchRunning" @click="runBatch('disable')"
            >批量停用</el-button
          >
          <el-button size="small" type="danger" :loading="batchRunning" @click="runBatch('delete')"
            >批量删除</el-button
          >
          <el-button link size="small" @click="selectedIds = []">取消选择</el-button>
        </div>
      </div>

      <div v-loading="loadingMemories" class="list-wrap">
        <div v-if="displayedMemories.length === 0" class="empty-tip">
          当前标签页暂无长期记忆。可在对话中告诉 AI 你的偏好或从历史会话提炼。
        </div>
        <AiMemoryCard
          v-for="m in displayedMemories"
          :key="m.id"
          :memory="m"
          :selected="selectedIds.includes(m.id)"
          :ledger-label="ledgerName(m.ledger_id)"
          @toggle-select="toggleSelect"
          @toggle-pin="togglePin"
          @toggle-enabled="toggleEnabled"
          @toggle-lock="toggleLock"
          @approve="handleApprove"
          @restore="handleRestore"
          @edit="openEditMemory"
          @delete="handleDeleteMemory"
          @open-session="goSession"
        />
      </div>
    </div>

    <AiBudgetManagerSection
      v-else
      :budgets="budgets"
      :loading="loadingBudgets"
      @refresh="loadBudgets"
    />

    <AiMemoryFormDialog
      v-model="memDialogVisible"
      :saving="savingMem"
      :editing-memory="editingMemory"
      :current-ledger-id="ledgerStore.currentLedgerId ?? null"
      @submit="submitMemory"
    />
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, onUnmounted, reactive, ref, watch } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import {
  aiMemoryApi,
  type AiMemoryConsolidateResult,
  type AiMemoryKind,
  type AiMemoryStaleResult,
  type AiMemoryVectorStatus,
  type AiUserMemory,
  type MonthlyBudget,
} from '@/api/ai-memory'
import AiBudgetManagerSection from '@/components/settings/AiBudgetManagerSection.vue'
import AiMemoryCard from '@/components/settings/AiMemoryCard.vue'
import AiMemoryFormDialog from '@/components/settings/AiMemoryFormDialog.vue'
import AiMemoryHealthBanners from '@/components/settings/AiMemoryHealthBanners.vue'
import AiMemoryVectorStatusBar from '@/components/settings/AiMemoryVectorStatusBar.vue'
import { useLedgerStore } from '@/stores/ledger'
import { DATA_UPDATED_EVENT, emitDataUpdated, type DataUpdatedDetail } from '@/utils/data-events'
import { localToday } from '@/utils/format'

let router: ReturnType<typeof useRouter> | null = null
try {
  router = useRouter()
} catch {
  router = null
}

const ledgerStore = useLedgerStore()
const activeSection = ref<'memories' | 'budgets'>('memories')
const sectionOptions = [
  { label: '长期财务记忆', value: 'memories' },
  { label: '月度预算上限', value: 'budgets' },
]

const statusTab = ref<'active' | 'candidate' | 'archived'>('active')
const statusCounts = reactive({ active: 0, candidate: 0, archived: 0 })
const memories = ref<AiUserMemory[]>([])
const loadingMemories = ref(false)
const kindFilter = ref<'' | AiMemoryKind>('')
const sourceFilter = ref<'' | 'ai' | 'user'>('')
const scopeFilter = ref<'all' | 'global' | 'ledger'>('all')
const sortBy = ref<'default' | 'hits' | 'updated'>('default')
const keyword = ref('')
const selectedIds = ref<number[]>([])

const vectorStatus = ref<AiMemoryVectorStatus | null>(null)
const reindexing = ref(false)
const retryingFailed = ref(false)
const resettingCollection = ref(false)
const budgets = ref<MonthlyBudget[]>([])
const loadingBudgets = ref(false)
const checkingStale = ref(false)
const staleResult = ref<AiMemoryStaleResult | null>(null)
const consolidating = ref(false)
const consolidateResult = ref<AiMemoryConsolidateResult | null>(null)
const batchRunning = ref(false)
const importing = ref(false)
const importFileRef = ref<HTMLInputElement | null>(null)

function isBool(v: number | boolean | undefined): boolean {
  return v === true || Number(v) === 1
}

function ledgerName(ledgerId: number): string {
  const found = ledgerStore.ledgers.find((l) => l.id === ledgerId)
  return found ? found.name : `账本 #${ledgerId}`
}

const displayedMemories = computed(() => {
  const kw = keyword.value.trim().toLowerCase()
  const filtered = memories.value.filter((m) => {
    if (scopeFilter.value === 'global' && m.ledger_id > 0) return false
    if (scopeFilter.value === 'ledger' && m.ledger_id <= 0) return false
    if (kindFilter.value && m.kind !== kindFilter.value) return false
    if (sourceFilter.value && m.source !== sourceFilter.value) return false
    if (!kw) return true
    return (
      (m.title || '').toLowerCase().includes(kw) ||
      (m.content || '').toLowerCase().includes(kw) ||
      (m.memory_key || '').toLowerCase().includes(kw)
    )
  })
  if (sortBy.value === 'hits') {
    return [...filtered].sort((a, b) => Number(b.hit_count || 0) - Number(a.hit_count || 0))
  }
  if (sortBy.value === 'updated') {
    return [...filtered].sort((a, b) =>
      String(b.updated_at || '').localeCompare(String(a.updated_at || '')),
    )
  }
  return filtered
})

let memReqSeq = 0
let budgetReqSeq = 0
let isUnmounted = false
let suppressSelfDataEvent = false

function onDataUpdated(ev: Event) {
  if (suppressSelfDataEvent) return
  const detail = (ev as CustomEvent<DataUpdatedDetail>).detail
  if (detail?.domains?.includes('ai_memory')) {
    void loadMemories()
    void loadVectorStatus()
  }
}

onUnmounted(() => {
  isUnmounted = true
  memReqSeq++
  budgetReqSeq++
  if (typeof window !== 'undefined') {
    window.removeEventListener(DATA_UPDATED_EVENT, onDataUpdated)
  }
})

watch(
  () => ledgerStore.currentLedgerId,
  (nextId, prevId) => {
    if (nextId !== prevId) {
      void loadMemories()
      void loadBudgets()
    }
  },
)

function onStatusTabChange() {
  selectedIds.value = []
  void loadMemories()
}

async function loadVectorStatus() {
  if (typeof aiMemoryApi.getVectorStatus !== 'function') return
  try {
    const st = await aiMemoryApi.getVectorStatus()
    if (!isUnmounted) vectorStatus.value = st
  } catch {
    // ignore optional status error
  }
}

async function loadBudgets() {
  if (typeof aiMemoryApi.listBudgets !== 'function') return
  const seq = ++budgetReqSeq
  loadingBudgets.value = true
  try {
    const res = await aiMemoryApi.listBudgets(ledgerStore.currentLedgerId ?? undefined)
    if (isUnmounted || seq !== budgetReqSeq) return
    budgets.value = Array.isArray(res?.budgets) ? res.budgets : []
  } catch {
    if (!isUnmounted && seq === budgetReqSeq) ElMessage.error('加载月度预算失败')
  } finally {
    if (!isUnmounted && seq === budgetReqSeq) loadingBudgets.value = false
  }
}

async function loadMemories() {
  if (typeof aiMemoryApi.listMemories !== 'function') return
  const seq = ++memReqSeq
  loadingMemories.value = true
  try {
    const res = await aiMemoryApi.listMemories({
      ledger_id: ledgerStore.currentLedgerId ?? undefined,
      status: statusTab.value,
      include_disabled: true,
      include_expired: true,
    })
    if (isUnmounted || seq !== memReqSeq) return
    memories.value = Array.isArray(res?.memories) ? res.memories : []
    if (res?.counts) {
      statusCounts.active = Number(res.counts.active || 0)
      statusCounts.candidate = Number(res.counts.candidate || 0)
      statusCounts.archived = Number(res.counts.archived || 0)
    } else {
      statusCounts[statusTab.value] = memories.value.length
    }
  } catch {
    if (!isUnmounted && seq === memReqSeq) ElMessage.error('加载长期记忆失败')
  } finally {
    if (!isUnmounted && seq === memReqSeq) loadingMemories.value = false
  }
}

function toggleSelect(id: number) {
  selectedIds.value = selectedIds.value.includes(id)
    ? selectedIds.value.filter((x) => x !== id)
    : [...selectedIds.value, id]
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

async function handleConsolidate() {
  if (consolidating.value || typeof aiMemoryApi.consolidateMemories !== 'function') return
  consolidating.value = true
  try {
    const res = await aiMemoryApi.consolidateMemories(false)
    if (isUnmounted) return
    consolidateResult.value = res
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
    suppressSelfDataEvent = true
    try {
      emitDataUpdated(['ai_memory'], 'system')
    } finally {
      suppressSelfDataEvent = false
    }
  } catch {
    ElMessage.error('记忆整理失败')
  } finally {
    consolidating.value = false
  }
}

async function archiveColdFacts() {
  if (!staleResult.value?.cold_memory_ids.length) return
  batchRunning.value = true
  try {
    await aiMemoryApi.batchMemories(staleResult.value.cold_memory_ids, 'archive')
    ElMessage.success('已归档长期未命中冷事实')
    staleResult.value = null
    await loadMemories()
  } catch {
    ElMessage.error('归档失败')
  } finally {
    batchRunning.value = false
  }
}

async function runBatch(
  action: 'approve' | 'restore' | 'archive' | 'delete' | 'enable' | 'disable',
) {
  if (!selectedIds.value.length || typeof aiMemoryApi.batchMemories !== 'function') return
  if (action === 'delete') {
    try {
      await ElMessageBox.confirm(
        `确定永久删除选中的 ${selectedIds.value.length} 条记忆？`,
        '批量删除',
        {
          type: 'warning',
        },
      )
    } catch {
      return
    }
  }
  batchRunning.value = true
  try {
    const res = await aiMemoryApi.batchMemories(selectedIds.value, action)
    ElMessage.success(
      `批量操作完成：成功 ${res.succeeded} 条${res.failed ? `，失败 ${res.failed} 条` : ''}`,
    )
    selectedIds.value = []
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
    emitDataUpdated(['ai_memory'], 'system')
  } catch {
    ElMessage.error('批量操作失败')
  } finally {
    batchRunning.value = false
  }
}

function downloadBlob(blob: Blob, filename: string) {
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = filename
  a.click()
  URL.revokeObjectURL(url)
}

async function handleExportJson() {
  try {
    const data = await aiMemoryApi.exportMemoriesJson()
    downloadBlob(
      new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' }),
      `minefolio-memories-${localToday()}.json`,
    )
    ElMessage.success('已导出 JSON')
  } catch {
    ElMessage.error('导出失败')
  }
}

async function handleExportMarkdown() {
  try {
    const blob = await aiMemoryApi.exportMemoriesMarkdown()
    downloadBlob(blob, `minefolio-memories-${localToday()}.md`)
    ElMessage.success('已导出 Markdown')
  } catch {
    ElMessage.error('导出 Markdown 失败')
  }
}

function triggerImport() {
  importFileRef.value?.click()
}

async function handleImportFile(ev: Event) {
  const file = (ev.target as HTMLInputElement).files?.[0]
  if (!file) return
  importing.value = true
  try {
    const parsed = JSON.parse(await file.text())
    const arr = Array.isArray(parsed)
      ? parsed
      : Array.isArray(parsed?.memories)
        ? parsed.memories
        : []
    if (!arr.length) {
      ElMessage.warning('未识别到有效记忆条目')
      return
    }
    const res = await aiMemoryApi.importMemories(arr, 'overwrite')
    ElMessage.success(`导入完成：新增 ${res.created}，更新 ${res.updated}，跳过 ${res.skipped}`)
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('导入 JSON 失败，请检查文件格式')
  } finally {
    importing.value = false
    if (importFileRef.value) importFileRef.value.value = ''
  }
}

const memDialogVisible = ref(false)
const savingMem = ref(false)
const editingMemory = ref<AiUserMemory | null>(null)

function openCreateMemory() {
  editingMemory.value = null
  memDialogVisible.value = true
}

function openEditMemory(m: AiUserMemory) {
  editingMemory.value = m
  memDialogVisible.value = true
}

async function submitMemory(payload: {
  kind: AiMemoryKind
  title: string
  content: string
  scope: 'global' | 'ledger'
  pinned: boolean
  locked: boolean
  expires_at: string
  linked_entity_type: string
  linked_entity_id: number
}) {
  savingMem.value = true
  try {
    const targetLid = payload.scope === 'ledger' ? (ledgerStore.currentLedgerId ?? 0) : 0
    if (editingMemory.value) {
      await aiMemoryApi.updateMemory(editingMemory.value.id, {
        ledger_id: targetLid,
        kind: payload.kind,
        title: payload.title,
        content: payload.content,
        pinned: payload.pinned,
        locked: payload.locked,
        expires_at: payload.expires_at ? payload.expires_at : null,
        linked_entity_type: payload.linked_entity_type || null,
        linked_entity_id: payload.linked_entity_type ? payload.linked_entity_id : null,
      })
      ElMessage.success('记忆已更新')
    } else {
      await aiMemoryApi.createMemory({
        ledger_id: targetLid,
        kind: payload.kind,
        title: payload.title,
        content: payload.content,
        pinned: payload.pinned,
        locked: payload.locked,
        expires_at: payload.expires_at ? payload.expires_at : null,
        linked_entity_type: payload.linked_entity_type || null,
        linked_entity_id: payload.linked_entity_type ? payload.linked_entity_id : null,
      })
      ElMessage.success('长期记忆已添加')
    }
    memDialogVisible.value = false
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
    emitDataUpdated(['ai_memory'], 'system')
  } catch {
    ElMessage.error('保存记忆失败')
  } finally {
    savingMem.value = false
  }
}

async function handleApprove(m: AiUserMemory) {
  try {
    await aiMemoryApi.approveMemory(m.id)
    ElMessage.success('已采纳为正式记忆')
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('采纳失败')
  }
}

async function handleRestore(m: AiUserMemory) {
  try {
    await aiMemoryApi.restoreMemory(m.id)
    ElMessage.success('已恢复为生效中记忆')
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('恢复失败')
  }
}

async function togglePin(m: AiUserMemory) {
  const nextPinned = !isBool(m.pinned)
  try {
    await aiMemoryApi.updateMemory(m.id, { pinned: nextPinned })
    m.pinned = nextPinned ? 1 : 0
    emitDataUpdated(['ai_memory'], 'system')
  } catch {
    ElMessage.error('切换置顶失败')
  }
}

async function toggleEnabled(m: AiUserMemory, enabled: boolean) {
  try {
    await aiMemoryApi.updateMemory(m.id, { enabled })
    m.enabled = enabled ? 1 : 0
    emitDataUpdated(['ai_memory'], 'system')
    void loadVectorStatus()
  } catch {
    ElMessage.error('更新状态失败')
    await loadMemories()
  }
}

async function toggleLock(m: AiUserMemory) {
  const nextLocked = !isBool(m.locked)
  try {
    await aiMemoryApi.updateMemory(m.id, { locked: nextLocked })
    m.locked = nextLocked ? 1 : 0
    emitDataUpdated(['ai_memory'], 'system')
    ElMessage.success(nextLocked ? '已锁定，AI 无法自动覆写' : '已解锁')
  } catch {
    ElMessage.error('切换锁定状态失败')
  }
}

async function handleDeleteMemory(m: AiUserMemory) {
  try {
    await ElMessageBox.confirm(
      `确定删除长期记忆「${m.title || m.content.slice(0, 20)}」？`,
      '删除确认',
      {
        type: 'warning',
        confirmButtonText: '删除',
        cancelButtonText: '取消',
      },
    )
  } catch {
    return
  }
  try {
    await aiMemoryApi.deleteMemory(m.id)
    ElMessage.success('已删除')
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
    emitDataUpdated(['ai_memory'], 'system')
  } catch {
    ElMessage.error('删除记忆失败')
  }
}

function goSession(sessionId: number) {
  router?.push({ path: '/chat', query: { session: String(sessionId) } })
}

onMounted(async () => {
  try {
    if (typeof window !== 'undefined') window.addEventListener(DATA_UPDATED_EVENT, onDataUpdated)
    await Promise.allSettled([loadMemories(), loadBudgets(), loadVectorStatus()])
  } catch {
    // ignore init error
  }
})
</script>

<style scoped>
.ai-memory-manager {
  display: flex;
  flex-direction: column;
  gap: 14px;
}
.status-tabs-row,
.toolbar-row,
.batch-bar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
}
.status-tabs-row,
.toolbar-row {
  margin-bottom: 10px;
}
.io-actions,
.filter-group,
.toolbar-right,
.batch-btns {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}
.batch-bar {
  padding: 6px 12px;
  margin-bottom: 10px;
  border-radius: 8px;
  background: var(--el-color-primary-light-9);
  border: 1px solid var(--el-color-primary-light-7);
  font-size: 12.5px;
}
.list-wrap {
  display: flex;
  flex-direction: column;
  gap: 8px;
  min-height: 80px;
}
.empty-tip {
  padding: 28px 16px;
  text-align: center;
  color: var(--mf-text-muted);
  font-size: 13px;
  border: 1px dashed var(--mf-border);
  border-radius: 10px;
}
.btn-ic {
  margin-right: 4px;
}
</style>
