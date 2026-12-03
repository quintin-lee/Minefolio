<template>
  <div class="ai-memory-manager">
    <div class="manager-tabs">
      <el-segmented v-model="activeSection" :options="sectionOptions" />
    </div>

    <!-- Section 1: Long-Term Financial Memory -->
    <div v-if="activeSection === 'memories'" class="section-body">
      <div v-if="vectorStatus && vectorStatus.enabled" class="vector-status-bar">
        <div class="vector-status-info">
          <Icon
            :icon="vectorStatus.healthy ? 'ph:check-circle-bold' : 'ph:warning-circle-bold'"
            :class="vectorStatus.healthy ? 'vec-ok' : 'vec-err'"
          />
          <span>
            Qdrant 混合检索{{ vectorStatus.healthy ? '在线' : '异常' }} · 已索引
            {{ vectorStatus.indexed_memories }}/{{ vectorStatus.active_memories }} 条
            <template v-if="vectorStatus.pending_outbox > 0">
              （待同步 {{ vectorStatus.pending_outbox }}）
            </template>
          </span>
        </div>
        <el-button size="small" :loading="reindexing" @click="handleReindex">重建索引</el-button>
      </div>

      <div class="toolbar-row">
        <div class="filter-group">
          <el-select v-model="kindFilter" size="small" style="width: 118px" @change="loadMemories">
            <el-option label="全部类型" value="" />
            <el-option label="财务画像" value="profile" />
            <el-option label="记账偏好" value="preference" />
            <el-option label="风控规则" value="rule" />
            <el-option label="长期事实" value="fact" />
          </el-select>
          <el-select
            v-model="sourceFilter"
            size="small"
            style="width: 110px"
            @change="loadMemories"
          >
            <el-option label="全部来源" value="" />
            <el-option label="AI 记忆" value="ai" />
            <el-option label="手动维护" value="user" />
          </el-select>
          <el-select v-model="scopeFilter" size="small" style="width: 110px">
            <el-option label="全部范围" value="all" />
            <el-option label="仅全局" value="global" />
            <el-option label="当前账本" value="ledger" />
          </el-select>
          <el-input
            v-model="keyword"
            size="small"
            clearable
            placeholder="搜索标题/内容/键..."
            style="width: 180px"
          />
        </div>
        <div class="toolbar-right">
          <span class="quota-pill">{{ memories.length }} / 100</span>
          <el-button type="primary" size="small" @click="openCreateMemory">
            <Icon icon="ph:plus-bold" class="btn-ic" />
            新增记忆
          </el-button>
        </div>
      </div>

      <div v-loading="loadingMemories" class="list-wrap">
        <div v-if="filteredMemories.length === 0" class="empty-tip">
          暂无长期财务记忆。可在右上方点击「新增记忆」，或在对话中告诉 AI
          你的偏好（如“餐饮支出默认记在招商卡”）。
        </div>
        <div
          v-for="m in filteredMemories"
          :key="m.id"
          class="memory-card"
          :class="{
            'is-disabled': !isBool(m.enabled) || isExpired(m.expires_at),
            'is-pinned': isBool(m.pinned),
          }"
        >
          <div class="memory-main">
            <div class="memory-meta">
              <el-tag size="small" effect="plain">{{ kindLabel(m.kind) }}</el-tag>
              <span v-if="m.title" class="memory-title">{{ m.title }}</span>
              <span class="memory-key">{{ m.memory_key }}</span>
              <el-tag v-if="m.ledger_id > 0" size="small" type="info">{{
                ledgerName(m.ledger_id)
              }}</el-tag>
              <el-tag v-else size="small" type="success" effect="light">全局</el-tag>
              <span class="memory-source">{{ m.source === 'ai' ? 'AI 记忆' : '手动维护' }}</span>
              <button
                type="button"
                class="lock-chip-btn"
                :class="{ 'is-locked': isBool(m.locked) }"
                :title="isBool(m.locked) ? '已锁定（点击解锁）' : '点击锁定（禁止 AI 自动覆盖）'"
                @click="toggleMemoryLock(m)"
              >
                <Icon :icon="isBool(m.locked) ? 'ph:lock-simple-fill' : 'ph:lock-simple-open'" />
                <span>{{ isBool(m.locked) ? '已锁定' : '未锁' }}</span>
              </button>
              <el-tag
                v-if="m.expires_at"
                size="small"
                :type="isExpired(m.expires_at) ? 'danger' : 'warning'"
                effect="plain"
              >
                {{
                  isExpired(m.expires_at) ? `已过期 ${m.expires_at}` : `有效期至 ${m.expires_at}`
                }}
              </el-tag>
              <span v-if="Number(m.hit_count) > 0" class="memory-source"
                >命中 {{ Number(m.hit_count) }} 次</span
              >
            </div>
            <div class="memory-content">{{ m.content }}</div>
          </div>
          <div class="memory-actions">
            <el-tooltip :content="isBool(m.pinned) ? '取消置顶' : '置顶优先注入'" placement="top">
              <el-button
                text
                size="small"
                :type="isBool(m.pinned) ? 'warning' : 'info'"
                @click="toggleMemoryPin(m)"
              >
                <Icon :icon="isBool(m.pinned) ? 'ph:push-pin-fill' : 'ph:push-pin'" />
              </el-button>
            </el-tooltip>
            <el-switch
              :model-value="isBool(m.enabled)"
              size="small"
              @change="(val: string | number | boolean) => toggleMemoryEnabled(m, Boolean(val))"
            />
            <el-button text size="small" @click="openEditMemory(m)">
              <Icon icon="ph:pencil-simple" />
            </el-button>
            <el-button text size="small" type="danger" @click="handleDeleteMemory(m)">
              <Icon icon="ph:trash" />
            </el-button>
          </div>
        </div>
      </div>
    </div>

    <!-- Section 2: Persisted Monthly Budgets -->
    <div v-else class="section-body">
      <div class="toolbar-row">
        <span class="budget-hint">设置后将直接用于 AI 预算监控与主动财务预警</span>
        <el-button type="primary" size="small" @click="openBudgetDialog()">
          <Icon icon="ph:plus-bold" class="btn-ic" />
          设置预算上限
        </el-button>
      </div>

      <div v-loading="loadingBudgets" class="list-wrap">
        <div v-if="budgets.length === 0" class="empty-tip">
          当前账本尚未设置月度预算上限（默认回退近 3 月均值基线）。
        </div>
        <div v-for="b in budgets" :key="b.id" class="memory-card">
          <div class="memory-main">
            <div class="memory-meta">
              <el-tag size="small" :type="b.category_id === 0 ? 'primary' : 'info'">
                {{ b.category_id === 0 ? '总预算' : '分类预算' }}
              </el-tag>
              <span class="memory-title">{{
                b.category_name || (b.category_id === 0 ? '月度总预算' : `分类 #${b.category_id}`)
              }}</span>
              <span class="budget-limit mf-amount-mask"
                >¥{{ Number(b.monthly_limit).toFixed(2) }}/月</span
              >
              <span class="memory-source"
                >预警阈值 {{ Number(b.alert_threshold_pct || 80).toFixed(0) }}%</span
              >
            </div>
            <div v-if="b.note" class="memory-content">{{ b.note }}</div>
          </div>
          <div class="memory-actions">
            <el-button text size="small" @click="openBudgetDialog(b)">
              <Icon icon="ph:pencil-simple" />
            </el-button>
            <el-button text size="small" type="danger" @click="handleDeleteBudget(b)">
              <Icon icon="ph:trash" />
            </el-button>
          </div>
        </div>
      </div>
    </div>

    <!-- Memory Create/Edit Dialog -->
    <AiMemoryFormDialog
      v-model="memDialogVisible"
      :saving="savingMem"
      :editing-memory="editingMemory"
      :current-ledger-id="ledgerStore.currentLedgerId ?? null"
      @submit="submitMemory"
    />

    <!-- Budget Upsert Dialog -->
    <el-dialog v-model="budgetDialogVisible" title="设置月度预算上限" width="420px" append-to-body>
      <el-form label-position="top" size="small">
        <el-form-item label="预算范围">
          <el-select v-model="budgetForm.category_id" filterable style="width: 100%">
            <el-option label="月度总预算" :value="0" />
            <el-option
              v-for="cat in expenseCategories"
              :key="cat.id"
              :label="cat.name"
              :value="cat.id"
            />
          </el-select>
        </el-form-item>
        <el-form-item label="月度上限金额 (CNY)">
          <el-input-number
            v-model="budgetForm.monthly_limit"
            :min="1"
            :step="100"
            :precision="2"
            style="width: 100%"
          />
        </el-form-item>
        <el-form-item label="预警阈值 (%)">
          <el-input-number
            v-model="budgetForm.alert_threshold_pct"
            :min="10"
            :max="150"
            :step="5"
            style="width: 100%"
          />
        </el-form-item>
        <el-form-item label="备注">
          <el-input v-model="budgetForm.note" placeholder="可选说明" maxlength="100" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="budgetDialogVisible = false">取消</el-button>
        <el-button type="primary" size="small" :loading="savingBudget" @click="submitBudget"
          >保存</el-button
        >
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, onUnmounted, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import {
  aiMemoryApi,
  type AiMemoryKind,
  type AiMemoryVectorStatus,
  type AiUserMemory,
  type MonthlyBudget,
} from '@/api/ai-memory'
import AiMemoryFormDialog from '@/components/settings/AiMemoryFormDialog.vue'
import { useCategoryStore } from '@/stores/category'
import { useLedgerStore } from '@/stores/ledger'
import { DATA_UPDATED_EVENT, emitDataUpdated, type DataUpdatedDetail } from '@/utils/data-events'
import { localToday } from '@/utils/format'

const categoryStore = useCategoryStore()
const ledgerStore = useLedgerStore()

const activeSection = ref<'memories' | 'budgets'>('memories')
const sectionOptions = [
  { label: '长期财务记忆', value: 'memories' },
  { label: '月度预算上限', value: 'budgets' },
]

const memories = ref<AiUserMemory[]>([])
const loadingMemories = ref(false)
const kindFilter = ref<'' | AiMemoryKind>('')
const sourceFilter = ref<'' | 'ai' | 'user'>('')
const scopeFilter = ref<'all' | 'global' | 'ledger'>('all')
const keyword = ref('')

const vectorStatus = ref<AiMemoryVectorStatus | null>(null)
const reindexing = ref(false)

const budgets = ref<MonthlyBudget[]>([])
const loadingBudgets = ref(false)

const expenseCategories = computed(() => categoryStore.expenseCategories)

function isBool(v: number | boolean | undefined): boolean {
  return v === true || Number(v) === 1
}

function isExpired(expiresAt?: string | null): boolean {
  if (!expiresAt) return false
  return expiresAt.slice(0, 10) < localToday()
}

function ledgerName(ledgerId: number): string {
  const found = ledgerStore.ledgers.find((l) => l.id === ledgerId)
  return found ? found.name : `账本 #${ledgerId}`
}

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

const filteredMemories = computed(() => {
  const kw = keyword.value.trim().toLowerCase()
  return memories.value.filter((m) => {
    if (scopeFilter.value === 'global' && m.ledger_id > 0) return false
    if (scopeFilter.value === 'ledger' && m.ledger_id <= 0) return false
    if (!kw) return true
    return (
      (m.title || '').toLowerCase().includes(kw) ||
      (m.content || '').toLowerCase().includes(kw) ||
      (m.memory_key || '').toLowerCase().includes(kw)
    )
  })
})

let memReqSeq = 0
let budgetReqSeq = 0
let isUnmounted = false

function onDataUpdated(ev: Event) {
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

async function loadVectorStatus() {
  if (typeof aiMemoryApi.getVectorStatus !== 'function') return
  try {
    const st = await aiMemoryApi.getVectorStatus()
    if (!isUnmounted) {
      vectorStatus.value = st
    }
  } catch {
    // 向量状态非关键路径，失败静默忽略
  }
}

async function handleReindex() {
  reindexing.value = true
  try {
    const res = await aiMemoryApi.triggerVectorReindex()
    ElMessage.success(`已入队重建 ${res?.queued ?? 0} 条记忆向量索引`)
    await loadVectorStatus()
  } catch {
    ElMessage.error('触发重建索引失败')
  } finally {
    reindexing.value = false
  }
}

async function loadMemories() {
  const seq = ++memReqSeq
  loadingMemories.value = true
  try {
    const res = await aiMemoryApi.listMemories({
      ledger_id: ledgerStore.currentLedgerId ?? undefined,
      kind: kindFilter.value || undefined,
      source: sourceFilter.value || undefined,
      include_disabled: true,
      include_expired: true,
    })
    if (isUnmounted || seq !== memReqSeq) return
    memories.value = Array.isArray(res?.memories) ? res.memories : []
  } catch {
    if (!isUnmounted && seq === memReqSeq) {
      ElMessage.error('加载 AI 记忆失败')
    }
  } finally {
    if (!isUnmounted && seq === memReqSeq) {
      loadingMemories.value = false
    }
  }
}

async function loadBudgets() {
  const seq = ++budgetReqSeq
  loadingBudgets.value = true
  try {
    const res = await aiMemoryApi.listBudgets(ledgerStore.currentLedgerId ?? undefined)
    if (isUnmounted || seq !== budgetReqSeq) return
    budgets.value = Array.isArray(res?.budgets) ? res.budgets : []
  } catch {
    if (!isUnmounted && seq === budgetReqSeq) {
      ElMessage.error('加载月度预算失败')
    }
  } finally {
    if (!isUnmounted && seq === budgetReqSeq) {
      loadingBudgets.value = false
    }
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
      })
      ElMessage.success('记忆已更新')
    } else {
      await aiMemoryApi.createMemory({
        kind: payload.kind,
        title: payload.title,
        content: payload.content,
        ledger_id: targetLid,
        pinned: payload.pinned,
        locked: payload.locked,
        expires_at: payload.expires_at ? payload.expires_at : undefined,
      })
      ElMessage.success('记忆已保存')
    }
    memDialogVisible.value = false
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('保存记忆失败')
  } finally {
    savingMem.value = false
  }
}

async function toggleMemoryPin(m: AiUserMemory) {
  try {
    await aiMemoryApi.updateMemory(m.id, { pinned: !isBool(m.pinned) })
    await loadMemories()
  } catch {
    ElMessage.error('更新置顶状态失败')
  }
}

async function toggleMemoryLock(m: AiUserMemory) {
  try {
    const nextLocked = !isBool(m.locked)
    await aiMemoryApi.updateMemory(m.id, { locked: nextLocked })
    m.locked = nextLocked
    ElMessage.success(nextLocked ? '已锁定，AI 将不会自动修改此条记忆' : '已解锁')
  } catch {
    ElMessage.error('更新锁定状态失败')
  }
}

async function toggleMemoryEnabled(m: AiUserMemory, val: boolean) {
  try {
    await aiMemoryApi.updateMemory(m.id, { enabled: val })
    m.enabled = val
  } catch {
    ElMessage.error('更新启用状态失败')
  }
}

async function handleDeleteMemory(m: AiUserMemory) {
  try {
    await ElMessageBox.confirm(`确定删除记忆「${m.title || m.content}」？`, '删除记忆', {
      type: 'warning',
      confirmButtonText: '删除',
      cancelButtonText: '取消',
    })
  } catch {
    return
  }
  try {
    await aiMemoryApi.deleteMemory(m.id)
    ElMessage.success('已删除')
    await Promise.allSettled([loadMemories(), loadVectorStatus()])
  } catch {
    ElMessage.error('删除记忆失败')
  }
}

const budgetDialogVisible = ref(false)
const savingBudget = ref(false)
const budgetForm = reactive({
  category_id: 0,
  monthly_limit: 3000,
  alert_threshold_pct: 80,
  note: '',
})

function openBudgetDialog(b?: MonthlyBudget) {
  budgetForm.category_id = b ? b.category_id : 0
  budgetForm.monthly_limit = b ? Number(b.monthly_limit) : 3000
  budgetForm.alert_threshold_pct = b ? Number(b.alert_threshold_pct || 80) : 80
  budgetForm.note = b ? b.note || '' : ''
  budgetDialogVisible.value = true
}

async function submitBudget() {
  if (!budgetForm.monthly_limit || budgetForm.monthly_limit <= 0) {
    ElMessage.warning('预算金额必须大于 0')
    return
  }
  savingBudget.value = true
  try {
    await aiMemoryApi.upsertBudget({
      ledger_id: ledgerStore.currentLedgerId ?? undefined,
      category_id: budgetForm.category_id,
      monthly_limit: budgetForm.monthly_limit,
      alert_threshold_pct: budgetForm.alert_threshold_pct,
      note: budgetForm.note.trim(),
    })
    ElMessage.success('预算已保存')
    budgetDialogVisible.value = false
    await loadBudgets()
    emitDataUpdated(['expenses', 'reports'], 'system')
  } catch {
    ElMessage.error('保存预算失败')
  } finally {
    savingBudget.value = false
  }
}

async function handleDeleteBudget(b: MonthlyBudget) {
  try {
    await ElMessageBox.confirm(`确定删除「${b.category_name || '该月度预算'}」？`, '删除预算', {
      type: 'warning',
      confirmButtonText: '删除',
      cancelButtonText: '取消',
    })
  } catch {
    return
  }
  try {
    await aiMemoryApi.deleteBudget(b.id)
    ElMessage.success('预算已删除')
    await loadBudgets()
    emitDataUpdated(['expenses', 'reports'], 'system')
  } catch {
    ElMessage.error('删除预算失败')
  }
}

onMounted(async () => {
  if (typeof window !== 'undefined') {
    window.addEventListener(DATA_UPDATED_EVENT, onDataUpdated)
  }
  if (!categoryStore.loaded && categoryStore.allNodes.length === 0) {
    categoryStore.loadCategories().catch(() => {})
  }
  await Promise.allSettled([loadMemories(), loadBudgets(), loadVectorStatus()])
})
</script>

<style scoped>
.ai-memory-manager {
  display: flex;
  flex-direction: column;
  gap: 14px;
}

.vector-status-bar {
  display: flex;
  justify-content: space-between;
  align-items: center;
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
  gap: 6px;
}

.vec-ok {
  color: var(--el-color-success);
}

.vec-err {
  color: var(--el-color-danger);
}

.toolbar-row {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
  margin-bottom: 12px;
}

.filter-group {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
}

.toolbar-right {
  display: flex;
  align-items: center;
  gap: 10px;
}

.quota-pill {
  font-size: 12px;
  color: var(--mf-text-muted);
  font-variant-numeric: tabular-nums;
}

.budget-hint {
  font-size: 12.5px;
  color: var(--mf-text-muted);
}

.list-wrap {
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.empty-tip {
  padding: 24px 16px;
  text-align: center;
  font-size: 13px;
  color: var(--mf-text-muted);
  border: 1px dashed var(--mf-border);
  border-radius: 10px;
}

.memory-card {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
  gap: 12px;
  padding: 12px 14px;
  border-radius: 10px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card, var(--el-bg-color));
}

.memory-card.is-pinned {
  border-color: var(--el-color-warning-light-5);
}

.memory-card.is-disabled {
  opacity: 0.55;
}

.memory-main {
  min-width: 0;
  flex: 1;
}

.memory-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 6px;
}

.memory-title {
  font-size: 13.5px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.memory-key {
  font-size: 11.5px;
  font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
  color: var(--mf-text-muted);
}

.memory-source {
  font-size: 11.5px;
  color: var(--mf-text-muted);
}

.lock-chip-btn {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  padding: 1px 6px;
  border-radius: 4px;
  border: 1px solid var(--mf-border);
  background: transparent;
  color: var(--mf-text-muted);
  font-size: 11px;
  cursor: pointer;
}

.lock-chip-btn.is-locked {
  border-color: var(--el-color-warning-light-5);
  color: var(--el-color-warning);
  background: var(--el-color-warning-light-9);
}

.memory-content {
  font-size: 13px;
  line-height: 1.5;
  color: var(--mf-text-main);
  word-break: break-word;
}

.budget-limit {
  font-size: 13.5px;
  font-weight: 600;
  color: var(--el-color-primary);
}

.memory-actions {
  display: flex;
  align-items: center;
  gap: 4px;
  flex-shrink: 0;
}

.btn-ic {
  margin-right: 4px;
}
</style>
