<template>
  <div class="section-body">
    <div class="toolbar-row">
      <span class="budget-hint">{{ t('settingsAi.budget.hint') }}</span>
      <el-button type="primary" size="small" @click="openBudgetDialog()">
        <Icon icon="ph:plus-bold" class="btn-ic" />
        {{ t('settingsAi.budget.setLimitBtn') }}
      </el-button>
    </div>

    <div v-loading="Boolean(loading)" class="list-wrap">
      <div v-if="budgets.length === 0" class="empty-tip">
        {{ t('settingsAi.budget.empty') }}
      </div>
      <div v-for="b in budgets" :key="b.id" class="memory-card">
        <div class="memory-main">
          <div class="memory-meta">
            <el-tag size="small" :type="b.category_id === 0 ? 'primary' : 'info'">
              {{
                b.category_id === 0
                  ? t('settingsAi.budget.tagTotal')
                  : t('settingsAi.budget.tagCategory')
              }}
            </el-tag>
            <span class="memory-title">{{
              b.category_name ||
              (b.category_id === 0
                ? t('settingsAi.budget.monthlyTotalTitle')
                : t('settingsAi.budget.categoryFallback', { id: b.category_id }))
            }}</span>
            <span class="budget-limit mf-amount-mask">{{
              t('settingsAi.budget.perMonth', { amount: Number(b.monthly_limit).toFixed(2) })
            }}</span>
            <span class="memory-source">{{
              t('settingsAi.budget.alertThreshold', {
                pct: Number(b.alert_threshold_pct || 80).toFixed(0),
              })
            }}</span>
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

    <el-dialog
      v-model="budgetDialogVisible"
      :title="t('settingsAi.budget.dialogTitle')"
      width="420px"
      append-to-body
    >
      <el-form label-position="top" size="small">
        <el-form-item :label="t('settingsAi.budget.scopeLabel')">
          <el-select v-model="budgetForm.category_id" filterable style="width: 100%">
            <el-option :label="t('settingsAi.budget.monthlyTotalTitle')" :value="0" />
            <el-option
              v-for="cat in expenseCategories"
              :key="cat.id"
              :label="cat.name"
              :value="cat.id"
            />
          </el-select>
        </el-form-item>
        <el-form-item :label="t('settingsAi.budget.limitLabel')">
          <el-input-number
            v-model="budgetForm.monthly_limit"
            :min="1"
            :step="100"
            :precision="2"
            style="width: 100%"
          />
        </el-form-item>
        <el-form-item :label="t('settingsAi.budget.thresholdLabel')">
          <el-input-number
            v-model="budgetForm.alert_threshold_pct"
            :min="10"
            :max="150"
            :step="5"
            style="width: 100%"
          />
        </el-form-item>
        <el-form-item :label="t('settingsAi.budget.noteLabel')">
          <el-input
            v-model="budgetForm.note"
            :placeholder="t('settingsAi.budget.notePlaceholder')"
            maxlength="100"
          />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="budgetDialogVisible = false">{{
          t('common.cancel')
        }}</el-button>
        <el-button type="primary" size="small" :loading="savingBudget" @click="submitBudget">{{
          t('common.save')
        }}</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import { aiMemoryApi, type MonthlyBudget } from '@/api/ai-memory'
import { useI18n } from '@/composables/useI18n'
import { useCategoryStore } from '@/stores/category'
import { useLedgerStore } from '@/stores/ledger'
import { emitDataUpdated } from '@/utils/data-events'

const { t } = useI18n()

defineProps<{
  budgets: MonthlyBudget[]
  loading?: boolean
}>()

const emit = defineEmits<{
  refresh: []
}>()

const categoryStore = useCategoryStore()
const ledgerStore = useLedgerStore()

const budgetDialogVisible = ref(false)
const savingBudget = ref(false)
const expenseCategories = computed(() => categoryStore.expenseCategories)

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
    ElMessage.warning(t('settingsAi.budget.limitRequired'))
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
    ElMessage.success(t('settingsAi.budget.saveSuccess'))
    budgetDialogVisible.value = false
    emit('refresh')
    emitDataUpdated(['expenses', 'reports'], 'system')
  } catch {
    ElMessage.error(t('settingsAi.budget.saveFailed'))
  } finally {
    savingBudget.value = false
  }
}

async function handleDeleteBudget(b: MonthlyBudget) {
  try {
    await ElMessageBox.confirm(
      t('settingsAi.budget.deleteConfirm', {
        name: b.category_name || t('settingsAi.budget.deleteFallbackName'),
      }),
      t('settingsAi.budget.deleteTitle'),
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
    await aiMemoryApi.deleteBudget(b.id)
    ElMessage.success(t('settingsAi.budget.deleteSuccess'))
    emit('refresh')
    emitDataUpdated(['expenses', 'reports'], 'system')
  } catch {
    ElMessage.error(t('settingsAi.budget.deleteFailed'))
  }
}

onMounted(() => {
  if (!categoryStore.loaded && categoryStore.allNodes.length === 0) {
    categoryStore.loadCategories().catch(() => {})
  }
})
</script>

<style scoped>
.toolbar-row {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
  margin-bottom: 12px;
}

.budget-hint {
  font-size: 13px;
  color: var(--mf-text-secondary);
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

.memory-card {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
  gap: 12px;
  padding: 12px 14px;
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  background: var(--mf-surface-card);
}

.memory-main {
  flex: 1;
  min-width: 0;
}

.memory-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 6px;
}

.memory-title {
  font-weight: 600;
  font-size: 13.5px;
  color: var(--mf-text-main);
}

.budget-limit {
  font-weight: 600;
  font-size: 13px;
  color: var(--mf-primary);
}

.memory-source {
  font-size: 11px;
  color: var(--mf-text-muted);
}

.memory-content {
  font-size: 13px;
  line-height: 1.5;
  color: var(--mf-text-secondary);
  white-space: pre-wrap;
  word-break: break-word;
}

.memory-actions {
  display: flex;
  align-items: center;
  gap: 2px;
  flex-shrink: 0;
}

.btn-ic {
  margin-right: 4px;
}
</style>
