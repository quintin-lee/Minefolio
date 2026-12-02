<template>
  <div class="ai-memory-manager">
    <div class="manager-tabs">
      <el-segmented v-model="activeSection" :options="sectionOptions" />
    </div>

    <!-- Section 1: Long-Term Financial Memory -->
    <div v-if="activeSection === 'memories'" class="section-body">
      <div class="toolbar-row">
        <div class="filter-group">
          <el-select v-model="kindFilter" size="small" style="width: 130px" @change="loadMemories">
            <el-option label="全部类型" value="" />
            <el-option label="财务画像" value="profile" />
            <el-option label="记账偏好" value="preference" />
            <el-option label="风控规则" value="rule" />
            <el-option label="长期事实" value="fact" />
          </el-select>
          <el-input
            v-model="keyword"
            size="small"
            clearable
            placeholder="搜索标题/内容/键..."
            style="width: 200px"
          />
        </div>
        <el-button type="primary" size="small" @click="openCreateMemory">
          <Icon icon="ph:plus-bold" class="btn-ic" />
          新增记忆
        </el-button>
      </div>

      <div v-loading="loadingMemories" class="list-wrap">
        <div v-if="filteredMemories.length === 0" class="empty-tip">
          暂无长期财务记忆。可在下方点击「新增记忆」，或在对话中告诉 AI
          你的偏好（如“餐饮支出默认记在招商卡”）。
        </div>
        <div
          v-for="m in filteredMemories"
          :key="m.id"
          class="memory-card"
          :class="{ 'is-disabled': !isBool(m.enabled), 'is-pinned': isBool(m.pinned) }"
        >
          <div class="memory-main">
            <div class="memory-meta">
              <el-tag size="small" effect="plain">{{ kindLabel(m.kind) }}</el-tag>
              <span v-if="m.title" class="memory-title">{{ m.title }}</span>
              <span class="memory-key">{{ m.memory_key }}</span>
              <el-tag v-if="m.ledger_id > 0" size="small" type="info"
                >账本 #{{ m.ledger_id }}</el-tag
              >
              <el-tag v-else size="small" type="success" effect="light">全局</el-tag>
              <span class="memory-source">{{ m.source === 'ai' ? 'AI 记忆' : '手动维护' }}</span>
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
    <el-dialog
      v-model="memDialogVisible"
      :title="editingMemId ? '编辑长期记忆' : '新增长期财务记忆'"
      width="460px"
      append-to-body
    >
      <el-form label-position="top" size="small">
        <el-form-item label="记忆类型">
          <el-select v-model="memForm.kind" style="width: 100%">
            <el-option label="财务画像 (profile)" value="profile" />
            <el-option label="记账偏好 (preference)" value="preference" />
            <el-option label="风控/预算规则 (rule)" value="rule" />
            <el-option label="长期事实 (fact)" value="fact" />
          </el-select>
        </el-form-item>
        <el-form-item label="标题">
          <el-input v-model="memForm.title" placeholder="例如：默认餐饮账户" maxlength="60" />
        </el-form-item>
        <el-form-item v-if="!editingMemId" label="作用域">
          <el-radio-group v-model="memForm.scope">
            <el-radio value="global">全局（跨账本生效）</el-radio>
            <el-radio value="ledger">仅当前账本</el-radio>
          </el-radio-group>
        </el-form-item>
        <el-form-item label="规则/内容">
          <el-input
            v-model="memForm.content"
            type="textarea"
            :rows="3"
            maxlength="300"
            show-word-limit
            placeholder="例如：日常餐饮支出默认使用招商银行储蓄卡"
          />
        </el-form-item>
        <el-form-item>
          <el-checkbox v-model="memForm.pinned">置顶优先注入 AI 上下文</el-checkbox>
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="memDialogVisible = false">取消</el-button>
        <el-button type="primary" size="small" :loading="savingMem" @click="submitMemory"
          >保存</el-button
        >
      </template>
    </el-dialog>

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
  type AiUserMemory,
  type MonthlyBudget,
} from '@/api/ai-memory'
import { useCategoryStore } from '@/stores/category'
import { useLedgerStore } from '@/stores/ledger'
import { emitDataUpdated } from '@/utils/data-events'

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
const keyword = ref('')

const budgets = ref<MonthlyBudget[]>([])
const loadingBudgets = ref(false)

const expenseCategories = computed(() => categoryStore.expenseCategories)

function isBool(v: number | boolean): boolean {
  return v === true || Number(v) === 1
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
  if (!kw) return memories.value
  return memories.value.filter(
    (m) =>
      (m.title || '').toLowerCase().includes(kw) ||
      (m.content || '').toLowerCase().includes(kw) ||
      (m.memory_key || '').toLowerCase().includes(kw),
  )
})

let memReqSeq = 0
let budgetReqSeq = 0
let isUnmounted = false

onUnmounted(() => {
  isUnmounted = true
  memReqSeq++
  budgetReqSeq++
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

async function loadMemories() {
  const seq = ++memReqSeq
  loadingMemories.value = true
  try {
    const res = await aiMemoryApi.listMemories({
      ledger_id: ledgerStore.currentLedgerId ?? undefined,
      kind: kindFilter.value || undefined,
      include_disabled: true,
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
const editingMemId = ref<number | null>(null)
const memForm = reactive<{
  kind: AiMemoryKind
  title: string
  content: string
  scope: 'global' | 'ledger'
  pinned: boolean
}>({
  kind: 'preference',
  title: '',
  content: '',
  scope: 'global',
  pinned: false,
})

function openCreateMemory() {
  editingMemId.value = null
  memForm.kind = 'preference'
  memForm.title = ''
  memForm.content = ''
  memForm.scope = 'global'
  memForm.pinned = false
  memDialogVisible.value = true
}

function openEditMemory(m: AiUserMemory) {
  editingMemId.value = m.id
  memForm.kind = m.kind
  memForm.title = m.title || ''
  memForm.content = m.content || ''
  memForm.scope = m.ledger_id > 0 ? 'ledger' : 'global'
  memForm.pinned = isBool(m.pinned)
  memDialogVisible.value = true
}

async function submitMemory() {
  if (!memForm.content.trim()) {
    ElMessage.warning('请填写记忆内容')
    return
  }
  savingMem.value = true
  try {
    if (editingMemId.value) {
      await aiMemoryApi.updateMemory(editingMemId.value, {
        kind: memForm.kind,
        title: memForm.title.trim(),
        content: memForm.content.trim(),
        pinned: memForm.pinned,
      })
      ElMessage.success('记忆已更新')
    } else {
      await aiMemoryApi.createMemory({
        kind: memForm.kind,
        title: memForm.title.trim(),
        content: memForm.content.trim(),
        ledger_id: memForm.scope === 'ledger' ? (ledgerStore.currentLedgerId ?? 0) : 0,
        pinned: memForm.pinned,
      })
      ElMessage.success('记忆已保存')
    }
    memDialogVisible.value = false
    await loadMemories()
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
    await loadMemories()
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
  if (!categoryStore.loaded && categoryStore.allNodes.length === 0) {
    categoryStore.loadCategories().catch(() => {})
  }
  await Promise.allSettled([loadMemories(), loadBudgets()])
})
</script>

<style scoped>
.ai-memory-manager {
  display: flex;
  flex-direction: column;
  gap: 14px;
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
