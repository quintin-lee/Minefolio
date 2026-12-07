<template>
  <el-dialog
    :model-value="visible"
    title="账户余额对账"
    width="760px"
    class="premium-dialog"
    :show-close="false"
    @update:model-value="emit('update:visible', $event)"
  >
    <div v-loading="loading" class="reconcile-body">
      <div class="reconcile-toolbar">
        <div class="toolbar-item">
          <span class="toolbar-label">对账账户</span>
          <el-select
            v-model="selectedAccountId"
            placeholder="选择要对账的账户"
            size="small"
            style="width: 210px"
            @change="loadInitialSnapshot"
          >
            <el-option v-for="a in selectableAccounts" :key="a.id" :label="a.name" :value="a.id" />
          </el-select>
        </div>
        <div class="toolbar-item">
          <span class="toolbar-label">对账日期</span>
          <el-date-picker
            v-model="reconcileDate"
            type="date"
            value-format="YYYY-MM-DD"
            size="small"
            style="width: 145px"
          />
        </div>
        <div class="toolbar-item toolbar-note">
          <el-input v-model="note" placeholder="对账备注（可选，如 11月银行对账单）" size="small" />
        </div>
      </div>

      <el-alert
        v-if="loadError"
        :title="loadError"
        type="warning"
        :closable="false"
        show-icon
        style="margin-bottom: 12px"
      />

      <el-table :data="rows" size="small" border max-height="340" style="width: 100%">
        <el-table-column prop="asset_name" label="资产名称" min-width="140" show-overflow-tooltip />
        <el-table-column label="账面余额" width="125" align="right">
          <template #default="{ row }">
            <span class="mono-num">{{ row.book_balance }} {{ row.currency }}</span>
          </template>
        </el-table-column>
        <el-table-column label="实际余额（对账单）" width="180">
          <template #default="{ row }">
            <el-input
              v-if="row.reconcilable"
              v-model="row.statement_input"
              size="small"
              placeholder="输入实际余额"
            />
            <span v-else class="muted-hint">投资标的请用持仓校准</span>
          </template>
        </el-table-column>
        <el-table-column label="差额与校准动作" min-width="170">
          <template #default="{ row }">
            <template v-if="!row.reconcilable">
              <el-tag size="small" type="info">不适用</el-tag>
            </template>
            <template v-else-if="computeDiffBadge(row).matched">
              <el-tag size="small" type="success">已平账</el-tag>
            </template>
            <template v-else-if="computeDiffBadge(row).invalid">
              <el-tag size="small" type="danger">金额无效</el-tag>
            </template>
            <template v-else>
              <el-tag size="small" type="warning">
                {{ computeDiffBadge(row).label }}
              </el-tag>
            </template>
          </template>
        </el-table-column>
      </el-table>
    </div>

    <template #footer>
      <div class="dialog-footer">
        <el-button class="cancel-btn" @click="closeDialog">取消</el-button>
        <el-button :disabled="rows.length === 0 || loading" @click="handleServerPreview">
          校验差异
        </el-button>
        <el-button
          type="primary"
          class="save-btn"
          :loading="committing"
          :disabled="!canCommit"
          @click="handleCommit"
        >
          确认生成校准分录 ({{ adjustmentCount }} 项)
        </el-button>
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { accountsApi, type ReconcileAssetItem } from '@/api/accounts'
import type { Account } from '@/types'
import { extractErrorMessage } from '@/utils/error-i18n'
import { localToday } from '@/utils/format'

interface EditableReconcileRow extends ReconcileAssetItem {
  statement_input: string
}

const props = defineProps<{
  visible: boolean
  account: Account | null
  accounts: Account[]
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  reconciled: []
}>()

const selectedAccountId = ref<number | undefined>(undefined)
const reconcileDate = ref(localToday())
const note = ref('')
const loading = ref(false)
const committing = ref(false)
const loadError = ref('')
const rows = ref<EditableReconcileRow[]>([])

const selectableAccounts = computed(() => props.accounts.filter((a) => !a.archived))

const reconcilableRows = computed(() => rows.value.filter((r) => r.reconcilable))

function computeDiffBadge(rawRow: unknown): {
  matched: boolean
  invalid: boolean
  label: string
} {
  const row = rawRow as EditableReconcileRow
  const s = row.statement_input.trim()
  if (!/^-?\d+(\.\d+)?$/.test(s)) {
    return { matched: false, invalid: true, label: '金额无效' }
  }
  const diff = Number(s) - Number(row.book_balance)
  if (Math.abs(diff) < 1e-8) {
    return { matched: true, invalid: false, label: '已平账' }
  }
  const absStr = Math.abs(diff).toFixed(2)
  if (row.is_liability) {
    return {
      matched: false,
      invalid: false,
      label: diff > 0 ? `负债调增 +${absStr}` : `负债调减 -${absStr}`,
    }
  }
  return {
    matched: false,
    invalid: false,
    label: diff > 0 ? `存入校准 +${absStr}` : `取出校准 -${absStr}`,
  }
}

const adjustmentCount = computed(() => {
  return reconcilableRows.value.filter((r) => {
    const b = computeDiffBadge(r)
    return !b.matched && !b.invalid
  }).length
})

const hasInvalidInput = computed(() =>
  reconcilableRows.value.some((r) => computeDiffBadge(r).invalid),
)

const canCommit = computed(
  () =>
    !loading.value &&
    !loadError.value &&
    !hasInvalidInput.value &&
    adjustmentCount.value > 0 &&
    Boolean(selectedAccountId.value),
)

async function loadInitialSnapshot() {
  const aid = selectedAccountId.value
  if (!aid) {
    rows.value = []
    return
  }
  loading.value = true
  loadError.value = ''
  try {
    const res = await accountsApi.previewReconcile(aid, { reconcile_date: reconcileDate.value })
    rows.value = res.items.map((it) => ({
      ...it,
      statement_input: it.statement_balance || it.book_balance,
    }))
  } catch (err: unknown) {
    rows.value = []
    loadError.value = extractErrorMessage(err, '无法加载账户对账快照')
  } finally {
    loading.value = false
  }
}

watch(
  () => [props.visible, props.account?.id] as const,
  ([vis, acctId]) => {
    if (!vis) return
    reconcileDate.value = localToday()
    note.value = ''
    loadError.value = ''
    selectedAccountId.value = acctId ?? selectableAccounts.value[0]?.id
    void loadInitialSnapshot()
  },
)

function buildSubmitItems() {
  return reconcilableRows.value.map((r) => ({
    asset_id: r.asset_id,
    statement_balance: r.statement_input.trim(),
  }))
}

async function handleServerPreview() {
  if (!selectedAccountId.value || reconcilableRows.value.length === 0) return
  loading.value = true
  loadError.value = ''
  try {
    const res = await accountsApi.previewReconcile(selectedAccountId.value, {
      reconcile_date: reconcileDate.value,
      items: buildSubmitItems(),
    })
    rows.value = res.items.map((it) => ({
      ...it,
      statement_input: it.statement_balance || it.book_balance,
    }))
    ElMessage.success(
      `校验完成：${res.needs_adjustment_count} 项需校准，${res.matched_count} 项已平账`,
    )
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, '校验差异失败'))
  } finally {
    loading.value = false
  }
}

async function handleCommit() {
  if (!selectedAccountId.value || !canCommit.value) return
  committing.value = true
  try {
    const batchId = `rec_${Date.now()}_${Math.random().toString(36).slice(2, 8)}`
    const res = await accountsApi.commitReconcile(selectedAccountId.value, {
      reconcile_date: reconcileDate.value,
      note: note.value.trim() || undefined,
      batch_id: batchId,
      items: buildSubmitItems(),
    })
    ElMessage.success(`对账完成：已生成 ${res.reconciled_count} 笔校准分录`)
    emit('reconciled')
    emit('update:visible', false)
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, '生成校准分录失败'))
  } finally {
    committing.value = false
  }
}

function closeDialog() {
  emit('update:visible', false)
}
</script>

<style scoped>
.reconcile-toolbar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 10px;
  margin-bottom: 12px;
}

.toolbar-item {
  display: flex;
  align-items: center;
  gap: 6px;
}

.toolbar-note {
  flex: 1;
  min-width: 180px;
}

.toolbar-label {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.mono-num {
  font-variant-numeric: tabular-nums;
}

.muted-hint {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 10px;
}
</style>
