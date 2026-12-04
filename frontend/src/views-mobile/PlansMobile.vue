<template>
  <div class="plans-mobile">
    <div class="page-header">
      <div class="header-left">
        <button type="button" class="back-btn" aria-label="返回" @click="router.back()">
          <Icon icon="ph:arrow-left-bold" />
        </button>
        <div>
          <h2>计划与日历</h2>
          <span v-if="cacheAt" class="cache-pill">缓存于 {{ cacheAt }}</span>
        </div>
      </div>
      <el-button
        type="primary"
        :disabled="!isOnline"
        @click="activeTab === 'dca' ? openDcaModal() : openScheduleModal()"
      >
        + 新增{{ activeTab === 'dca' ? '定投' : '现金流' }}
      </el-button>
    </div>

    <!-- 顶部 Tab 切换 -->
    <div class="tab-switch">
      <button :class="{ active: activeTab === 'dca' }" @click="activeTab = 'dca'">
        <Icon icon="ph:target-duotone" class="tab-icon" />
        <span>定投计划 ({{ dcaPlans.length }})</span>
      </button>
      <button :class="{ active: activeTab === 'cashflow' }" @click="activeTab = 'cashflow'">
        <Icon icon="ph:calendar-dots-duotone" class="tab-icon" />
        <span>现金流日历 ({{ calendarEvents.length }})</span>
      </button>
    </div>

    <!-- DCA 待办执行横幅 -->
    <div v-if="activeTab === 'dca' && pendingExecutions.length > 0" class="pending-banner">
      <div class="banner-hdr">
        <span>⚡ 今日待执行定投 ({{ pendingExecutions.length }})</span>
      </div>
      <div v-for="exec in pendingExecutions" :key="exec.id" class="pending-card">
        <div class="p-info">
          <div class="p-title">{{ exec.plan_name }}</div>
          <div class="p-sub">
            {{ exec.target_asset_name }} ·
            <span class="mf-amount-mask">¥{{ Number(exec.planned_amount).toFixed(2) }}</span>
          </div>
        </div>
        <div class="p-actions">
          <el-button
            type="success"
            :disabled="!isOnline"
            :loading="confirmingId === exec.id"
            @click="handleConfirmDca(exec)"
          >
            执行
          </el-button>
          <el-button text :disabled="!isOnline" @click="handleSkipDca(exec)"> 跳过 </el-button>
        </div>
      </div>
    </div>

    <!-- DCA 定投卡片列表 -->
    <div v-if="activeTab === 'dca'" v-loading="loading && dcaPlans.length > 0" class="card-list">
      <CardGridSkeleton v-if="loading && dcaPlans.length === 0" variant="list" :count="3" />
      <EmptyState
        v-else-if="dcaPlans.length === 0"
        compact
        icon="ph:calendar-check-duotone"
        title="暂无定投计划"
        description="点击右上角新增周期定投计划"
      />

      <div v-for="plan in dcaPlans" :key="plan.id" class="plan-card">
        <div class="card-top">
          <div class="plan-name-wrap">
            <span class="plan-name">{{ plan.name }}</span>
            <el-tag size="small" :type="plan.status === 'active' ? 'success' : 'info'">
              {{ plan.status === 'active' ? '运行中' : '已暂停' }}
            </el-tag>
          </div>
          <div class="plan-amount">
            ¥{{ Number(plan.amount).toFixed(2) }}
            <span class="freq">/ {{ formatFreq(plan.frequency) }}</span>
          </div>
        </div>

        <div class="card-meta">
          <div class="meta-row">
            <span class="lbl">标的:</span> <span class="val">{{ plan.target_asset_name }}</span>
            <span class="lbl ml">扣款:</span> <span class="val">{{ plan.funding_asset_name }}</span>
          </div>
          <div class="meta-row">
            <span class="lbl">已投期数:</span>
            <span class="val">{{ plan.executed_periods || 0 }} 期</span>
            <span class="lbl ml">累计投入:</span>
            <span class="val highlight mf-amount-mask"
              >¥{{ Number(plan.total_invested_amount || 0).toFixed(2) }}</span
            >
          </div>
        </div>

        <div class="card-actions">
          <el-button text type="primary" :disabled="!isOnline" @click="toggleDcaStatus(plan)">
            {{ plan.status === 'active' ? '暂停' : '恢复' }}
          </el-button>
          <el-button text type="danger" :disabled="!isOnline" @click="handleDeleteDca(plan)">
            删除
          </el-button>
        </div>
      </div>
    </div>

    <!-- 现金流日历卡片列表 -->
    <div v-else v-loading="loading && calendarEvents.length > 0" class="card-list">
      <!-- 月度预测汇总 -->
      <div v-if="cashflowSummary" class="cashflow-summary-card">
        <div class="s-title">{{ cashflowSummary.year_month }} 现金流预测</div>
        <div class="s-grid">
          <div class="s-item">
            <span class="s-lbl">已确认入账</span>
            <span class="s-val income"
              >¥{{ Number(cashflowSummary.actual_total || 0).toFixed(2) }}</span
            >
          </div>
          <div class="s-item">
            <span class="s-lbl">预计待入账</span>
            <span class="s-val highlight mf-amount-mask"
              >¥{{ Number(cashflowSummary.projected_total || 0).toFixed(2) }}</span
            >
          </div>
        </div>
      </div>

      <CardGridSkeleton v-if="loading && calendarEvents.length === 0" variant="list" :count="3" />
      <EmptyState
        v-else-if="calendarEvents.length === 0"
        compact
        icon="ph:repeat-duotone"
        title="本月暂无现金流计划"
      />

      <div v-for="evt in calendarEvents" :key="`${evt.schedule_id}-${evt.date}`" class="plan-card">
        <div class="card-top">
          <div class="plan-name-wrap">
            <span class="plan-name">{{ evt.name }}</span>
            <el-tag size="small" :type="evt.is_actual ? 'success' : 'warning'">
              {{ evt.is_actual ? '已入账' : '预测中' }}
            </el-tag>
          </div>
          <div class="plan-amount" :class="evt.amount >= 0 ? 'income' : 'expense'">
            {{ evt.amount >= 0 ? '+' : '' }}¥{{ Number(evt.amount).toFixed(2) }}
          </div>
        </div>

        <div class="card-meta">
          <div class="meta-row">
            <span class="lbl">日期:</span> <span class="val">{{ evt.date }}</span>
            <span class="lbl ml">类型:</span>
            <span class="val">{{ formatFlowType(evt.flow_type) }}</span>
          </div>
          <div class="meta-row">
            <span class="lbl">来源:</span>
            <span class="val">{{ evt.source_asset_name || '-' }}</span>
            <span class="lbl ml">收款:</span>
            <span class="val">{{ evt.target_asset_name || '-' }}</span>
          </div>
        </div>

        <div v-if="!evt.is_actual" class="card-actions">
          <el-button
            type="primary"
            text
            :disabled="!isOnline"
            :loading="confirmingCashflowKey === `${evt.schedule_id}-${evt.date}`"
            @click="handleConfirmCashflow(evt)"
          >
            一键入账确认
          </el-button>
        </div>
      </div>
    </div>

    <!-- DCA 创建抽屉 -->
    <el-dialog v-model="dcaModalOpen" title="新建定投计划" width="90%" :append-to-body="true">
      <el-form label-position="top">
        <el-form-item label="计划名称">
          <el-input v-model="dcaForm.name" placeholder="如: 沪深300指数定投" />
        </el-form-item>
        <el-form-item label="标的资产 (购买)">
          <el-select v-model="dcaForm.target_asset_id" placeholder="选择资产" style="width: 100%">
            <el-option v-for="a in assets" :key="a.id" :label="assetLabel(a)" :value="a.id" />
          </el-select>
        </el-form-item>
        <el-form-item label="扣款账户 (出资)">
          <el-select
            v-model="dcaForm.funding_asset_id"
            placeholder="选择出资账户"
            style="width: 100%"
          >
            <el-option v-for="a in assets" :key="a.id" :label="assetLabel(a)" :value="a.id" />
          </el-select>
        </el-form-item>
        <el-form-item label="定投金额 (元)">
          <el-input-number v-model="dcaForm.amount" :min="1" :step="100" style="width: 100%" />
        </el-form-item>
        <el-form-item label="执行周期">
          <el-select v-model="dcaForm.frequency" style="width: 100%">
            <el-option label="每周" value="weekly" />
            <el-option label="每双周" value="biweekly" />
            <el-option label="每月" value="monthly" />
          </el-select>
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="dcaModalOpen = false">取消</el-button>
        <el-button type="primary" :loading="saving" @click="submitDca">创建</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted, onBeforeUnmount } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import { dcaApi } from '@/api/dca'
import { cashflowApi } from '@/api/cashflow'
import { assetsApi } from '@/api/assets'
import { assetLabel } from '@/utils/format'
import { query, rowsFrom } from '@/db/local'
import { loadViewCache, saveViewCache } from '@/composables/mobile/useViewCache'
import type {
  DcaPlan,
  DcaExecution,
  CashflowCalendarEvent,
  MonthlyCashflowSummary,
  Asset,
} from '@/types'

const router = useRouter()
const activeTab = ref<'dca' | 'cashflow'>('dca')
const loading = ref(false)
const saving = ref(false)
const confirmingId = ref<number | null>(null)
const confirmingCashflowKey = ref<string | null>(null)

const dcaPlans = ref<DcaPlan[]>([])
const pendingExecutions = ref<DcaExecution[]>([])
const calendarEvents = ref<CashflowCalendarEvent[]>([])
const cashflowSummary = ref<MonthlyCashflowSummary | null>(null)
const assets = ref<Asset[]>([])
const isOnline = ref(typeof navigator !== 'undefined' ? navigator.onLine : true)
const cacheAt = ref<string | null>(null)

function requireOnline(): boolean {
  if (navigator.onLine) return true
  ElMessage.info('定投/现金流操作需联网，当前离线')
  return false
}

function activeLedgerId(): number {
  return Number(localStorage.getItem('minefolio_active_ledger_id') || 0)
}

function loadLocalAssets() {
  try {
    const ledgerId = activeLedgerId()
    assets.value = rowsFrom(
      query(
        'SELECT * FROM assets WHERE __deleted = 0 AND (ledger_id = ? OR ledger_id = 0) ORDER BY id',
        [ledgerId],
      ),
    ) as unknown as Asset[]
  } catch {
    assets.value = []
  }
}

const dcaModalOpen = ref(false)
const dcaForm = ref({
  name: '',
  target_asset_id: undefined as number | undefined,
  funding_asset_id: undefined as number | undefined,
  amount: 1000,
  frequency: 'monthly',
})

function formatFreq(f: string) {
  const map: Record<string, string> = {
    daily: '每天',
    weekly: '每周',
    biweekly: '双周',
    monthly: '每月',
  }
  return map[f] || f
}

function formatFlowType(t: string) {
  const map: Record<string, string> = {
    dividend: '分红股息',
    interest: '利息收益',
    rental: '房租收入',
    salary: '工资入账',
    other_income: '其他收入',
  }
  return map[t] || t
}

async function loadData() {
  loading.value = true
  const ledgerId = activeLedgerId()
  const plansKey = `dca_plans:${ledgerId}`
  const pendKey = `dca_executions:${ledgerId}`
  const cfKey = `cashflow_calendar:${ledgerId}`

  // 缓存优先：先用上次成功的在线响应填充 UI
  const plansCache = loadViewCache<DcaPlan[]>(plansKey)
  const pendCache = loadViewCache<DcaExecution[]>(pendKey)
  const cfCache = loadViewCache<MonthlyCashflowSummary>(cfKey)
  if (plansCache.data) dcaPlans.value = plansCache.data
  if (pendCache.data) pendingExecutions.value = pendCache.data
  if (cfCache.data) {
    cashflowSummary.value = cfCache.data
    calendarEvents.value = cfCache.data.events || []
  }
  loadLocalAssets()
  cacheAt.value = plansCache.updatedAt ? plansCache.updatedAt.slice(0, 16).replace('T', ' ') : null

  try {
    const [plansRes, pendRes, cfRes, astRes] = await Promise.allSettled([
      dcaApi.listPlans({ page: 1, page_size: 100 }),
      dcaApi.listPendingExecutions(),
      cashflowApi.getCalendar(),
      assetsApi.list({ page: 1, page_size: 500 }),
    ])

    if (plansRes.status === 'fulfilled') {
      const pVal = plansRes.value
      dcaPlans.value = Array.isArray(pVal) ? pVal : (pVal as any)?.list || []
      saveViewCache(plansKey, dcaPlans.value)
    }
    if (pendRes.status === 'fulfilled') {
      pendingExecutions.value = pendRes.value || []
      saveViewCache(pendKey, pendingExecutions.value)
    }
    if (cfRes.status === 'fulfilled') {
      cashflowSummary.value = cfRes.value
      calendarEvents.value = cfRes.value?.events || []
      saveViewCache(cfKey, cfRes.value)
    }
    if (astRes.status === 'fulfilled') {
      assets.value = Array.isArray(astRes.value) ? astRes.value : (astRes.value as any)?.list || []
    } else {
      loadLocalAssets()
    }
    if (
      plansRes.status === 'fulfilled' &&
      pendRes.status === 'fulfilled' &&
      cfRes.status === 'fulfilled' &&
      astRes.status === 'fulfilled'
    ) {
      cacheAt.value = null
    }
  } catch (err: any) {
    // 有缓存时保留缓存数据，不弹阻塞错误
    if (!plansCache.data && !cfCache.data) ElMessage.error(err.message || '加载计划数据失败')
  } finally {
    loading.value = false
  }
}

async function handleConfirmDca(exec: DcaExecution) {
  if (!requireOnline()) return
  confirmingId.value = exec.id
  try {
    await dcaApi.confirmExecution(exec.id)
    ElMessage.success('定投买入成功入账！')
    await loadData()
  } catch (e: any) {
    ElMessage.error(e.message || '执行失败')
  } finally {
    confirmingId.value = null
  }
}

async function handleSkipDca(exec: DcaExecution) {
  if (!requireOnline()) return
  try {
    await ElMessageBox.confirm(`确定跳过本期 "${exec.plan_name}" 定投吗？`, '跳过确认', {
      type: 'warning',
      confirmButtonText: '确定跳过',
      cancelButtonText: '取消',
    })
    await dcaApi.skipExecution(exec.id)
    ElMessage.info('已跳过本期定投')
    await loadData()
  } catch (e: any) {
    if (e !== 'cancel') {
      ElMessage.error(e.message || '操作失败')
    }
  }
}

async function toggleDcaStatus(plan: DcaPlan) {
  if (!requireOnline()) return
  const newStatus = plan.status === 'active' ? 'paused' : 'active'
  try {
    await dcaApi.setPlanStatus(plan.id, newStatus)
    ElMessage.success(newStatus === 'active' ? '计划已恢复' : '计划已暂停')
    await loadData()
  } catch (e: any) {
    ElMessage.error(e.message || '更新失败')
  }
}

async function handleDeleteDca(plan: DcaPlan) {
  if (!requireOnline()) return
  try {
    await ElMessageBox.confirm(`确定删除定投计划 "${plan.name}" 吗？`, '删除确认', {
      type: 'warning',
    })
    await dcaApi.deletePlan(plan.id)
    ElMessage.success('定投计划已删除')
    await loadData()
  } catch (e: any) {
    if (e !== 'cancel') {
      ElMessage.error(e?.message || '删除失败')
    }
  }
}

async function handleConfirmCashflow(evt: CashflowCalendarEvent) {
  if (!requireOnline()) return
  const key = `${evt.schedule_id}-${evt.date}`
  if (confirmingCashflowKey.value === key) return
  if (!evt.target_asset_id) {
    ElMessage.warning('现金流事件缺少收款账户')
    return
  }
  confirmingCashflowKey.value = key
  try {
    await cashflowApi.confirmIncome({
      target_asset_id: evt.target_asset_id,
      source_asset_id: evt.source_asset_id,
      amount: evt.amount,
      date: evt.date,
      name: evt.name,
    })
    ElMessage.success('现金流已确认入账！')
    await loadData()
  } catch (e: any) {
    ElMessage.error(e.message || '入账失败')
  } finally {
    confirmingCashflowKey.value = null
  }
}

function openDcaModal() {
  if (!requireOnline()) return
  dcaForm.value = {
    name: '',
    target_asset_id: assets.value[0]?.id,
    funding_asset_id: assets.value[1]?.id || assets.value[0]?.id,
    amount: 1000,
    frequency: 'monthly',
  }
  dcaModalOpen.value = true
}

function openScheduleModal() {
  ElMessage.info('可通过桌面端管理更复杂的现金流周期排程')
}

async function submitDca() {
  if (!requireOnline()) return
  if (saving.value) return
  if (!dcaForm.value.name || !dcaForm.value.target_asset_id || !dcaForm.value.funding_asset_id) {
    ElMessage.warning('请填写完整的计划名称与出入账户')
    return
  }
  if (!Number.isFinite(Number(dcaForm.value.amount)) || Number(dcaForm.value.amount) <= 0) {
    ElMessage.warning('定投金额必须大于 0')
    return
  }
  if (dcaForm.value.target_asset_id === dcaForm.value.funding_asset_id) {
    ElMessage.warning('标的资产与扣款账户不能相同')
    return
  }
  saving.value = true
  try {
    await dcaApi.createPlan({
      name: dcaForm.value.name,
      target_asset_id: dcaForm.value.target_asset_id,
      funding_asset_id: dcaForm.value.funding_asset_id,
      amount: dcaForm.value.amount,
      frequency: dcaForm.value.frequency as 'weekly' | 'biweekly' | 'monthly',
      status: 'active',
    })
    ElMessage.success('定投计划创建成功！')
    dcaModalOpen.value = false
    await loadData()
  } catch (e: any) {
    ElMessage.error(e.message || '创建失败')
  } finally {
    saving.value = false
  }
}

function handleOnline() {
  isOnline.value = true
}
function handleOffline() {
  isOnline.value = false
}

onMounted(() => {
  window.addEventListener('online', handleOnline)
  window.addEventListener('offline', handleOffline)
  loadData()
})

onBeforeUnmount(() => {
  window.removeEventListener('online', handleOnline)
  window.removeEventListener('offline', handleOffline)
})
</script>

<style scoped>
.plans-mobile {
  padding-bottom: 8px;
}
.page-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 10px;
  margin-bottom: 14px;
}
.header-left {
  display: flex;
  align-items: center;
  gap: 10px;
  min-width: 0;
}
.back-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 38px;
  height: 38px;
  border-radius: 10px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface);
  color: var(--mf-text-main);
  cursor: pointer;
  flex-shrink: 0;
}
.cache-pill {
  font-size: 11px;
  color: var(--mf-warning);
  border: 1px solid var(--mf-warning);
  border-radius: 999px;
  padding: 2px 8px;
  white-space: nowrap;
}
.page-header h2 {
  font-family: var(--mf-font-serif);
  font-size: 21px;
  font-weight: 600;
  color: var(--mf-text-main);
  margin: 0;
}
.tab-switch {
  display: flex;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  padding: 4px;
  margin-bottom: 14px;
}
.tab-switch button {
  flex: 1;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 6px;
  border: none;
  background: transparent;
  padding: 8px 12px;
  border-radius: 8px;
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-regular);
  cursor: pointer;
  transition: all 0.2s;
}
.tab-icon {
  font-size: 16px;
}
.tab-switch button.active {
  background: var(--mf-primary);
  color: var(--mf-on-primary);
}
.pending-banner {
  background: rgba(245, 158, 11, 0.1);
  border: 1px solid rgba(245, 158, 11, 0.3);
  border-radius: 12px;
  padding: 12px;
  margin-bottom: 14px;
}
.banner-hdr {
  font-size: 13px;
  font-weight: 700;
  color: var(--mf-warning);
  margin-bottom: 8px;
}
.pending-card {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
  background: var(--mf-surface-card);
  padding: 10px;
  border-radius: 8px;
  margin-top: 6px;
}
.p-info {
  min-width: 0;
  flex: 1;
}
.p-title {
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-main);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.p-sub {
  font-size: 12px;
  color: var(--mf-text-regular);
}
.p-actions {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-shrink: 0;
}
.p-actions :deep(.el-button) {
  min-height: 32px;
  padding: 6px 12px;
}
.card-list {
  display: flex;
  flex-direction: column;
  gap: 12px;
}
.cashflow-summary-card {
  background: linear-gradient(135deg, var(--mf-primary-light), var(--mf-income-light));
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 14px;
}
.s-title {
  font-size: 14px;
  font-weight: 700;
  color: var(--mf-text-main);
  margin-bottom: 10px;
}
.s-grid {
  display: grid;
  grid-template-columns: 1fr 1fr;
  gap: 12px;
}
.s-lbl {
  display: block;
  font-size: 11px;
  color: var(--mf-text-regular);
}
.s-val {
  font-size: 16px;
  font-weight: 700;
}
.income {
  color: var(--mf-income);
}
.expense {
  color: var(--mf-expense);
}
.highlight {
  color: var(--mf-primary);
}
.plan-card {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 14px;
}
.card-top {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
  gap: 8px;
  margin-bottom: 10px;
}
.plan-name-wrap {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
  flex: 1;
}
.plan-name {
  font-size: 15px;
  font-weight: 600;
  color: var(--mf-text-main);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.plan-amount {
  flex-shrink: 0;
  white-space: nowrap;
  font-size: 16px;
  font-weight: 700;
  color: var(--mf-text-main);
}
.freq {
  font-size: 12px;
  font-weight: normal;
  color: var(--mf-text-regular);
}
.card-meta {
  font-size: 12px;
  color: var(--mf-text-regular);
  border-top: 1px dashed var(--mf-border);
  padding-top: 8px;
  display: flex;
  flex-direction: column;
  gap: 4px;
}
.meta-row {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  row-gap: 4px;
}
.lbl {
  color: var(--mf-text-muted);
}
.val {
  color: var(--mf-text-regular);
  margin-left: 4px;
}
.ml {
  margin-left: 12px;
}
.card-actions {
  display: flex;
  justify-content: flex-end;
  gap: 8px;
  margin-top: 8px;
  padding-top: 6px;
  border-top: 1px solid var(--mf-border-subtle);
}
</style>
