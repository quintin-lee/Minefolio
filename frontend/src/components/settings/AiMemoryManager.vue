<template>
  <div class="ai-memory-manager">
    <div class="section-switch">
      <el-segmented v-model="activeSection" :options="sectionOptions" size="small" />
    </div>

    <div v-if="activeSection === 'memories'" class="section-body">
      <div class="status-tabs-row">
        <el-radio-group v-model="statusTab" size="small" @change="onStatusTabChange">
          <el-radio-button value="active">{{
            t('settingsAi.manager.tabActive', { count: statusCounts.active })
          }}</el-radio-button>
          <el-radio-button value="candidate">{{
            t('settingsAi.manager.tabCandidate', { count: statusCounts.candidate })
          }}</el-radio-button>
          <el-radio-button value="archived">{{
            t('settingsAi.manager.tabArchived', { count: statusCounts.archived })
          }}</el-radio-button>
        </el-radio-group>
        <div class="io-actions">
          <el-button size="small" :loading="checkingStale" @click="handleCheckStale">
            <Icon icon="ph:heartbeat" class="btn-ic" />
            {{ t('settingsAi.manager.healthCheck') }}
          </el-button>
          <el-button
            size="small"
            :loading="consolidating"
            :title="t('settingsAi.manager.consolidateTooltip')"
            @click="handleConsolidate"
          >
            <Icon icon="ph:broom" class="btn-ic" />
            {{ t('settingsAi.manager.consolidate') }}
          </el-button>
          <el-button size="small" @click="handleExportJson">{{
            t('settingsAi.manager.exportJson')
          }}</el-button>
          <el-button size="small" @click="handleExportMarkdown">{{
            t('settingsAi.manager.exportMd')
          }}</el-button>
          <el-button size="small" :loading="importing" @click="triggerImport">{{
            t('settingsAi.manager.importJson')
          }}</el-button>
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
            :placeholder="t('settingsAi.manager.searchPlaceholder')"
            clearable
            size="small"
            style="width: 170px"
          />
          <el-select
            v-model="kindFilter"
            :placeholder="t('settingsAi.manager.allKinds')"
            clearable
            size="small"
            style="width: 110px"
          >
            <el-option :label="t('settingsAi.manager.kindProfile')" value="profile" />
            <el-option :label="t('settingsAi.manager.kindPreference')" value="preference" />
            <el-option :label="t('settingsAi.manager.kindRule')" value="rule" />
            <el-option :label="t('settingsAi.manager.kindFact')" value="fact" />
          </el-select>
          <el-select
            v-model="sourceFilter"
            :placeholder="t('settingsAi.manager.allSources')"
            clearable
            size="small"
            style="width: 100px"
          >
            <el-option :label="t('settingsAi.manager.sourceAi')" value="ai" />
            <el-option :label="t('settingsAi.manager.sourceUser')" value="user" />
          </el-select>
          <el-select v-model="sortBy" size="small" style="width: 120px">
            <el-option :label="t('settingsAi.manager.sortDefault')" value="default" />
            <el-option :label="t('settingsAi.manager.sortHits')" value="hits" />
            <el-option :label="t('settingsAi.manager.sortUpdated')" value="updated" />
          </el-select>
        </div>
        <div class="toolbar-right">
          <el-radio-group v-model="scopeFilter" size="small">
            <el-radio-button value="all">{{ t('settingsAi.manager.scopeAll') }}</el-radio-button>
            <el-radio-button value="global">{{
              t('settingsAi.manager.scopeGlobal')
            }}</el-radio-button>
            <el-radio-button value="ledger">{{
              t('settingsAi.manager.scopeLedger')
            }}</el-radio-button>
          </el-radio-group>
          <el-button type="primary" size="small" @click="openCreateMemory">
            <Icon icon="ph:plus-bold" class="btn-ic" />
            {{ t('settingsAi.manager.addMemory') }}
          </el-button>
        </div>
      </div>

      <div v-if="selectedIds.length > 0" class="batch-bar">
        <span>{{ t('settingsAi.manager.selectedCount', { count: selectedIds.length }) }}</span>
        <div class="batch-btns">
          <el-button
            v-if="statusTab === 'candidate'"
            size="small"
            type="success"
            :loading="batchRunning"
            @click="runBatch('approve')"
            >{{ t('settingsAi.manager.batchApprove') }}</el-button
          >
          <el-button
            v-if="statusTab === 'archived'"
            size="small"
            type="primary"
            :loading="batchRunning"
            @click="runBatch('restore')"
            >{{ t('settingsAi.manager.batchRestore') }}</el-button
          >
          <el-button
            v-if="statusTab === 'active'"
            size="small"
            :loading="batchRunning"
            @click="runBatch('archive')"
            >{{ t('settingsAi.manager.batchArchive') }}</el-button
          >
          <el-button size="small" :loading="batchRunning" @click="runBatch('enable')">{{
            t('settingsAi.manager.batchEnable')
          }}</el-button>
          <el-button size="small" :loading="batchRunning" @click="runBatch('disable')">{{
            t('settingsAi.manager.batchDisable')
          }}</el-button>
          <el-button
            size="small"
            type="danger"
            :loading="batchRunning"
            @click="runBatch('delete')"
            >{{ t('settingsAi.manager.batchDelete') }}</el-button
          >
          <el-button link size="small" @click="selectedIds = []">{{
            t('settingsAi.manager.clearSelection')
          }}</el-button>
        </div>
      </div>

      <div v-loading="loadingMemories" class="list-wrap">
        <div v-if="displayedMemories.length === 0" class="empty-tip">
          {{ t('settingsAi.manager.emptyMemories') }}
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
  type AiMemoryKind,
  type AiMemoryVectorStatus,
  type AiUserMemory,
  type MonthlyBudget,
} from '@/api/ai-memory'
import AiBudgetManagerSection from '@/components/settings/AiBudgetManagerSection.vue'
import AiMemoryCard from '@/components/settings/AiMemoryCard.vue'
import AiMemoryFormDialog from '@/components/settings/AiMemoryFormDialog.vue'
import AiMemoryHealthBanners from '@/components/settings/AiMemoryHealthBanners.vue'
import AiMemoryVectorStatusBar from '@/components/settings/AiMemoryVectorStatusBar.vue'
import { useAiMemoryIo } from '@/composables/useAiMemoryIo'
import { useI18n } from '@/composables/useI18n'
import { useLedgerStore } from '@/stores/ledger'
import { DATA_UPDATED_EVENT, emitDataUpdated, type DataUpdatedDetail } from '@/utils/data-events'

const { t } = useI18n()

let router: ReturnType<typeof useRouter> | null = null
try {
  router = useRouter()
} catch {
  router = null
}

const ledgerStore = useLedgerStore()
const activeSection = ref<'memories' | 'budgets'>('memories')
const sectionOptions = computed(() => [
  { label: t('settingsAi.manager.sectionMemories'), value: 'memories' },
  { label: t('settingsAi.manager.sectionBudgets'), value: 'budgets' },
])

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
const budgets = ref<MonthlyBudget[]>([])
const loadingBudgets = ref(false)

function isBool(v: number | boolean | undefined): boolean {
  return v === true || Number(v) === 1
}

function ledgerName(ledgerId: number): string {
  const found = ledgerStore.ledgers.find((l) => l.id === ledgerId)
  return found ? found.name : t('settingsAi.manager.ledgerFallback', { id: ledgerId })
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
    if (!isUnmounted && seq === budgetReqSeq) {
      ElMessage.error(t('settingsAi.manager.loadBudgetsFailed'))
    }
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
    if (!isUnmounted && seq === memReqSeq) {
      ElMessage.error(t('settingsAi.manager.loadMemoriesFailed'))
    }
  } finally {
    if (!isUnmounted && seq === memReqSeq) loadingMemories.value = false
  }
}

function toggleSelect(id: number) {
  selectedIds.value = selectedIds.value.includes(id)
    ? selectedIds.value.filter((x) => x !== id)
    : [...selectedIds.value, id]
}

const {
  reindexing,
  retryingFailed,
  resettingCollection,
  checkingStale,
  staleResult,
  consolidating,
  consolidateResult,
  batchRunning,
  importing,
  importFileRef,
  handleReindex,
  handleRetryFailed,
  handleResetCollection,
  handleCheckStale,
  handleConsolidate,
  archiveColdFacts,
  runBatch,
  handleExportJson,
  handleExportMarkdown,
  triggerImport,
  handleImportFile,
} = useAiMemoryIo({
  selectedIds,
  loadMemories,
  loadVectorStatus,
  isUnmounted: () => isUnmounted,
  onSelfDataEventGuard: (fn) => {
    suppressSelfDataEvent = true
    try {
      fn()
    } finally {
      suppressSelfDataEvent = false
    }
  },
})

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
      ElMessage.success(t('settingsAi.manager.updateSuccess'))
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
      ElMessage.success(t('settingsAi.manager.createSuccess'))
    }
    memDialogVisible.value = false
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
    emitDataUpdated(['ai_memory'], 'system')
  } catch {
    ElMessage.error(t('settingsAi.manager.saveFailed'))
  } finally {
    savingMem.value = false
  }
}

async function handleApprove(m: AiUserMemory) {
  try {
    await aiMemoryApi.approveMemory(m.id)
    ElMessage.success(t('settingsAi.manager.approveSuccess'))
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error(t('settingsAi.manager.approveFailed'))
  }
}

async function handleRestore(m: AiUserMemory) {
  try {
    await aiMemoryApi.restoreMemory(m.id)
    ElMessage.success(t('settingsAi.manager.restoreSuccess'))
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error(t('settingsAi.manager.restoreFailed'))
  }
}

async function togglePin(m: AiUserMemory) {
  const nextPinned = !isBool(m.pinned)
  try {
    await aiMemoryApi.updateMemory(m.id, { pinned: nextPinned })
    m.pinned = nextPinned ? 1 : 0
    emitDataUpdated(['ai_memory'], 'system')
  } catch {
    ElMessage.error(t('settingsAi.manager.togglePinFailed'))
  }
}

async function toggleEnabled(m: AiUserMemory, enabled: boolean) {
  try {
    await aiMemoryApi.updateMemory(m.id, { enabled })
    m.enabled = enabled ? 1 : 0
    emitDataUpdated(['ai_memory'], 'system')
    void loadVectorStatus()
  } catch {
    ElMessage.error(t('settingsAi.manager.toggleEnabledFailed'))
    await loadMemories()
  }
}

async function toggleLock(m: AiUserMemory) {
  const nextLocked = !isBool(m.locked)
  try {
    await aiMemoryApi.updateMemory(m.id, { locked: nextLocked })
    m.locked = nextLocked ? 1 : 0
    emitDataUpdated(['ai_memory'], 'system')
    ElMessage.success(
      nextLocked ? t('settingsAi.manager.lockedSuccess') : t('settingsAi.manager.unlockedSuccess'),
    )
  } catch {
    ElMessage.error(t('settingsAi.manager.toggleLockFailed'))
  }
}

async function handleDeleteMemory(m: AiUserMemory) {
  try {
    await ElMessageBox.confirm(
      t('settingsAi.manager.deleteConfirmMessage', { name: m.title || m.content.slice(0, 20) }),
      t('settingsAi.manager.deleteConfirmTitle'),
      {
        type: 'warning',
        confirmButtonText: t('common.delete'),
        cancelButtonText: t('common.cancel'),
      },
    )
  } catch {
    return
  }
  try {
    await aiMemoryApi.deleteMemory(m.id)
    ElMessage.success(t('settingsAi.manager.deleteSuccess'))
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
    emitDataUpdated(['ai_memory'], 'system')
  } catch {
    ElMessage.error(t('settingsAi.manager.deleteFailed'))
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
