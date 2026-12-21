<template>
  <div class="plans-mobile">
    <div class="page-header">
      <div class="header-left">
        <button
          type="button"
          class="back-btn"
          :aria-label="t('viewsMobileFinance.plans.backAriaLabel')"
          @click="router.back()"
        >
          <Icon icon="ph:arrow-left-bold" />
        </button>
        <div>
          <h2>{{ t('viewsMobileFinance.plans.title') }}</h2>
          <span v-if="cacheAt" class="cache-pill">{{
            t('viewsMobileFinance.plans.cachedAtPill', { time: cacheAt })
          }}</span>
        </div>
      </div>
      <el-button
        type="primary"
        :disabled="!isOnline"
        @click="
          activeTab === 'dca'
            ? openDcaModal()
            : activeTab === 'recurring'
              ? recurringMobileRef?.openCreate()
              : openScheduleModal()
        "
      >
        {{
          activeTab === 'dca'
            ? t('viewsMobileFinance.plans.addDcaBtn')
            : activeTab === 'recurring'
              ? t('recurring.addBtn')
              : t('viewsMobileFinance.plans.addCashflowBtn')
        }}
      </el-button>
    </div>

    <!-- 顶部 Tab 切换 -->
    <div class="tab-switch">
      <button :class="{ active: activeTab === 'dca' }" @click="activeTab = 'dca'">
        <Icon icon="ph:target-duotone" class="tab-icon" />
        <span>{{ t('viewsMobileFinance.plans.tabDca', { count: dcaPlans.length }) }}</span>
      </button>
      <button :class="{ active: activeTab === 'recurring' }" @click="activeTab = 'recurring'">
        <Icon icon="ph:receipt-duotone" class="tab-icon" />
        <span>{{ t('recurring.tabLabel') }}</span>
      </button>
      <button :class="{ active: activeTab === 'cashflow' }" @click="activeTab = 'cashflow'">
        <Icon icon="ph:calendar-dots-duotone" class="tab-icon" />
        <span>{{
          t('viewsMobileFinance.plans.tabCashflow', { count: calendarEvents.length })
        }}</span>
      </button>
    </div>

    <!-- DCA 待办执行横幅 -->
    <div v-if="activeTab === 'dca' && pendingExecutions.length > 0" class="pending-banner">
      <div class="banner-hdr">
        <span>{{
          t('viewsMobileFinance.plans.pendingBannerTitle', { count: pendingExecutions.length })
        }}</span>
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
            {{ t('viewsMobileFinance.plans.executeBtn') }}
          </el-button>
          <el-button text :disabled="!isOnline" @click="handleSkipDca(exec)">
            {{ t('viewsMobileFinance.plans.skipBtn') }}
          </el-button>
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
        :title="t('viewsMobileFinance.plans.emptyDcaTitle')"
        :description="t('viewsMobileFinance.plans.emptyDcaDesc')"
      />

      <div v-for="plan in dcaPlans" :key="plan.id" class="plan-card">
        <div class="card-top">
          <div class="plan-name-wrap">
            <span class="plan-name">{{ plan.name }}</span>
            <el-tag size="small" :type="plan.status === 'active' ? 'success' : 'info'">
              {{
                plan.status === 'active'
                  ? t('viewsMobileFinance.plans.statusActive')
                  : t('viewsMobileFinance.plans.statusPaused')
              }}
            </el-tag>
          </div>
          <div class="plan-amount">
            <span class="mf-amount-mask">¥{{ Number(plan.amount).toFixed(2) }}</span>
            <span class="freq">/ {{ formatFreq(plan.frequency) }}</span>
          </div>
        </div>

        <div class="card-meta">
          <div class="meta-row">
            <span class="lbl">{{ t('viewsMobileFinance.plans.targetLabel') }}</span>
            <span class="val">{{ plan.target_asset_name }}</span>
            <span class="lbl ml">{{ t('viewsMobileFinance.plans.debitLabel') }}</span>
            <span class="val">{{ plan.funding_asset_name }}</span>
          </div>
          <div class="meta-row">
            <span class="lbl">{{ t('viewsMobileFinance.plans.investedPeriodsLabel') }}</span>
            <span class="val">{{
              t('viewsMobileFinance.plans.periodsUnit', { count: plan.executed_periods || 0 })
            }}</span>
            <span class="lbl ml">{{ t('viewsMobileFinance.plans.totalInvestedLabel') }}</span>
            <span class="val highlight mf-amount-mask"
              >¥{{ Number(plan.total_invested_amount || 0).toFixed(2) }}</span
            >
          </div>
        </div>

        <div class="card-actions">
          <el-button text type="primary" :disabled="!isOnline" @click="toggleDcaStatus(plan)">
            {{
              plan.status === 'active'
                ? t('viewsMobileFinance.plans.pauseBtn')
                : t('viewsMobileFinance.plans.resumeBtn')
            }}
          </el-button>
          <el-button text type="danger" :disabled="!isOnline" @click="handleDeleteDca(plan)">
            {{ t('viewsMobileFinance.plans.deleteBtn') }}
          </el-button>
        </div>
      </div>
    </div>

    <RecurringBillsMobileTab
      v-else-if="activeTab === 'recurring'"
      ref="recurringMobileRef"
      :assets="assets"
      :is-online="isOnline"
      @changed="loadData"
    />

    <!-- 现金流日历卡片列表 -->
    <div v-else v-loading="loading && calendarEvents.length > 0" class="card-list">
      <!-- 月度预测汇总 -->
      <div v-if="cashflowSummary" class="cashflow-summary-card">
        <div class="s-title">
          {{
            t('viewsMobileFinance.plans.cashflowForecastTitle', { ym: cashflowSummary.year_month })
          }}
        </div>
        <div class="s-grid">
          <div class="s-item">
            <span class="s-lbl">{{ t('viewsMobileFinance.plans.actualIncomeLabel') }}</span>
            <span class="s-val income mf-amount-mask"
              >¥{{ Number(cashflowSummary.actual_total || 0).toFixed(2) }}</span
            >
          </div>
          <div class="s-item">
            <span class="s-lbl">{{ t('viewsMobileFinance.plans.projectedIncomeLabel') }}</span>
            <span class="s-val highlight mf-amount-mask"
              >¥{{ Number(cashflowSummary.projected_total || 0).toFixed(2) }}</span
            >
          </div>
          <div v-if="cashflowSummary.outflow_projected_total" class="s-item">
            <span class="s-lbl">{{ t('recurring.calendar.projectedOutflow') }}</span>
            <span class="s-val expense mf-amount-mask"
              >-¥{{ Number(cashflowSummary.outflow_projected_total || 0).toFixed(2) }}</span
            >
          </div>
          <div v-if="cashflowSummary.net_projected_total" class="s-item">
            <span class="s-lbl">{{ t('recurring.calendar.netProjected') }}</span>
            <span class="s-val mf-amount-mask"
              >¥{{ Number(cashflowSummary.net_projected_total || 0).toFixed(2) }}</span
            >
          </div>
        </div>
      </div>

      <CardGridSkeleton v-if="loading && calendarEvents.length === 0" variant="list" :count="3" />
      <EmptyState
        v-else-if="calendarEvents.length === 0"
        compact
        icon="ph:repeat-duotone"
        :title="t('viewsMobileFinance.plans.emptyCashflowTitle')"
      />

      <div v-for="evt in calendarEvents" :key="`${evt.schedule_id}-${evt.date}`" class="plan-card">
        <div class="card-top">
          <div class="plan-name-wrap">
            <span class="plan-name">{{ evt.name }}</span>
            <el-tag size="small" :type="evt.is_actual ? 'success' : 'warning'">
              {{
                evt.is_actual
                  ? t('viewsMobileFinance.plans.statusActual')
                  : t('viewsMobileFinance.plans.statusProjected')
              }}
            </el-tag>
          </div>
          <div class="plan-amount mf-amount-mask" :class="evt.amount >= 0 ? 'income' : 'expense'">
            {{ evt.amount >= 0 ? '+' : '' }}¥{{ Number(evt.amount).toFixed(2) }}
          </div>
        </div>

        <div class="card-meta">
          <div class="meta-row">
            <span class="lbl">{{ t('viewsMobileFinance.plans.dateLabel') }}</span>
            <span class="val">{{ evt.date }}</span>
            <span class="lbl ml">{{ t('viewsMobileFinance.plans.typeLabel') }}</span>
            <span class="val">{{ formatFlowType(evt.flow_type) }}</span>
          </div>
          <div class="meta-row">
            <span class="lbl">{{ t('viewsMobileFinance.plans.sourceLabel') }}</span>
            <span class="val">{{ evt.source_asset_name || '-' }}</span>
            <span class="lbl ml">{{ t('viewsMobileFinance.plans.recipientLabel') }}</span>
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
            {{ t('viewsMobileFinance.plans.confirmCashflowBtn') }}
          </el-button>
        </div>
      </div>
    </div>

    <!-- DCA 创建抽屉 -->
    <el-dialog
      v-model="dcaModalOpen"
      :title="t('viewsMobileFinance.plans.dialogTitle')"
      width="90%"
      :append-to-body="true"
    >
      <el-form label-position="top">
        <el-form-item :label="t('viewsMobileFinance.plans.planNameLabel')">
          <el-input
            v-model="dcaForm.name"
            :placeholder="t('viewsMobileFinance.plans.planNamePlaceholder')"
          />
        </el-form-item>
        <el-form-item :label="t('viewsMobileFinance.plans.targetAssetLabel')">
          <el-select
            v-model="dcaForm.target_asset_id"
            :placeholder="t('viewsMobileFinance.plans.selectAssetPlaceholder')"
            style="width: 100%"
          >
            <el-option v-for="a in assets" :key="a.id" :label="assetLabel(a)" :value="a.id" />
          </el-select>
        </el-form-item>
        <el-form-item :label="t('viewsMobileFinance.plans.fundingAssetLabel')">
          <el-select
            v-model="dcaForm.funding_asset_id"
            :placeholder="t('viewsMobileFinance.plans.selectFundingPlaceholder')"
            style="width: 100%"
          >
            <el-option v-for="a in assets" :key="a.id" :label="assetLabel(a)" :value="a.id" />
          </el-select>
        </el-form-item>
        <el-form-item :label="t('viewsMobileFinance.plans.amountLabel')">
          <el-input-number v-model="dcaForm.amount" :min="1" :step="100" style="width: 100%" />
        </el-form-item>
        <el-form-item :label="t('viewsMobileFinance.plans.frequencyLabel')">
          <el-select v-model="dcaForm.frequency" style="width: 100%">
            <el-option :label="t('viewsMobileFinance.plans.freqWeekly')" value="weekly" />
            <el-option :label="t('viewsMobileFinance.plans.freqBiweekly')" value="biweekly" />
            <el-option :label="t('viewsMobileFinance.plans.freqMonthly')" value="monthly" />
          </el-select>
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="dcaModalOpen = false">{{
          t('viewsMobileFinance.plans.cancelBtn')
        }}</el-button>
        <el-button type="primary" :loading="saving" @click="submitDca">{{
          t('viewsMobileFinance.plans.createBtn')
        }}</el-button>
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
import RecurringBillsMobileTab from '@/components/mobile/RecurringBillsMobileTab.vue'
import { dcaApi } from '@/api/dca'
import { cashflowApi } from '@/api/cashflow'
import { assetsApi } from '@/api/assets'
import { assetLabel } from '@/utils/format'
import { query, rowsFrom } from '@/db/local'
import { loadViewCache, saveViewCache } from '@/composables/mobile/useViewCache'
import { useI18n } from '@/composables/useI18n'
import { extractErrorMessage } from '@/utils/error-i18n'
import type {
  DcaPlan,
  DcaExecution,
  CashflowCalendarEvent,
  MonthlyCashflowSummary,
  Asset,
  PageResult,
} from '@/types'

const { t } = useI18n()

const router = useRouter()
const activeTab = ref<'dca' | 'recurring' | 'cashflow'>('dca')
const recurringMobileRef = ref<{ openCreate: () => void; reload: () => void } | null>(null)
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
  ElMessage.info(t('viewsMobileFinance.plans.offlineNotice'))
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
  const keyMap: Record<string, string> = {
    daily: 'viewsMobileFinance.plans.freqDaily',
    weekly: 'viewsMobileFinance.plans.freqWeekly',
    biweekly: 'viewsMobileFinance.plans.freqBiweekly',
    monthly: 'viewsMobileFinance.plans.freqMonthly',
  }
  const key = keyMap[f]
  return key ? t(key) : f
}

function formatFlowType(flowType: string) {
  const keyMap: Record<string, string> = {
    dividend: 'viewsMobileFinance.plans.flowDividend',
    interest: 'viewsMobileFinance.plans.flowInterest',
    rental: 'viewsMobileFinance.plans.flowRental',
    salary: 'viewsMobileFinance.plans.flowSalary',
    other_income: 'viewsMobileFinance.plans.flowOtherIncome',
  }
  const key = keyMap[flowType]
  return key ? t(key) : flowType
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
      cashflowApi.getCalendar(undefined, undefined, { include_outflows: true, horizon_days: 30 }),
      assetsApi.list({ page: 1, page_size: 500 }),
    ])

    if (plansRes.status === 'fulfilled') {
      const pVal: PageResult<DcaPlan> | DcaPlan[] = plansRes.value
      dcaPlans.value = Array.isArray(pVal) ? pVal : pVal?.list || []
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
      const aVal: PageResult<Asset> | Asset[] = astRes.value
      assets.value = Array.isArray(aVal) ? aVal : aVal?.list || []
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
  } catch (err: unknown) {
    // 有缓存时保留缓存数据，不弹阻塞错误
    if (!plansCache.data && !cfCache.data)
      ElMessage.error(extractErrorMessage(err, t('viewsMobileFinance.plans.loadFailed')))
  } finally {
    loading.value = false
  }
}

async function handleConfirmDca(exec: DcaExecution) {
  if (!requireOnline()) return
  confirmingId.value = exec.id
  try {
    await dcaApi.confirmExecution(exec.id)
    ElMessage.success(t('viewsMobileFinance.plans.confirmBuySuccess'))
    await loadData()
  } catch (e: unknown) {
    ElMessage.error(extractErrorMessage(e, t('viewsMobileFinance.plans.executeFailed')))
  } finally {
    confirmingId.value = null
  }
}

async function handleSkipDca(exec: DcaExecution) {
  if (!requireOnline()) return
  try {
    await ElMessageBox.confirm(
      t('viewsMobileFinance.plans.skipConfirmMessage', { name: exec.plan_name }),
      t('viewsMobileFinance.plans.skipConfirmTitle'),
      {
        type: 'warning',
        confirmButtonText: t('viewsMobileFinance.plans.skipConfirmBtn'),
        cancelButtonText: t('viewsMobileFinance.plans.cancelBtn'),
      },
    )
    await dcaApi.skipExecution(exec.id)
    ElMessage.info(t('viewsMobileFinance.plans.skipSuccess'))
    await loadData()
  } catch (e: unknown) {
    if (e !== 'cancel') {
      ElMessage.error(extractErrorMessage(e, t('viewsMobileFinance.plans.opFailed')))
    }
  }
}

async function toggleDcaStatus(plan: DcaPlan) {
  if (!requireOnline()) return
  const newStatus = plan.status === 'active' ? 'paused' : 'active'
  try {
    await dcaApi.setPlanStatus(plan.id, newStatus)
    ElMessage.success(
      newStatus === 'active'
        ? t('viewsMobileFinance.plans.planResumed')
        : t('viewsMobileFinance.plans.planPaused'),
    )
    await loadData()
  } catch (e: unknown) {
    ElMessage.error(extractErrorMessage(e, t('viewsMobileFinance.plans.updateFailed')))
  }
}

async function handleDeleteDca(plan: DcaPlan) {
  if (!requireOnline()) return
  try {
    await ElMessageBox.confirm(
      t('viewsMobileFinance.plans.deleteDcaConfirmMessage', { name: plan.name }),
      t('viewsMobileFinance.plans.deleteDcaConfirmTitle'),
      { type: 'warning' },
    )
    await dcaApi.deletePlan(plan.id)
    ElMessage.success(t('viewsMobileFinance.plans.deleteDcaSuccess'))
    await loadData()
  } catch (e: unknown) {
    if (e !== 'cancel') {
      ElMessage.error(extractErrorMessage(e, t('viewsMobileFinance.plans.deleteFailed')))
    }
  }
}

async function handleConfirmCashflow(evt: CashflowCalendarEvent) {
  if (!requireOnline()) return
  const key = `${evt.schedule_id}-${evt.date}`
  if (confirmingCashflowKey.value === key) return
  if (!evt.target_asset_id) {
    ElMessage.warning(t('viewsMobileFinance.plans.missingCashflowTargetWarning'))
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
    ElMessage.success(t('viewsMobileFinance.plans.cashflowConfirmedSuccess'))
    await loadData()
  } catch (e: unknown) {
    ElMessage.error(extractErrorMessage(e, t('viewsMobileFinance.plans.cashflowRecordFailed')))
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
  ElMessage.info(t('viewsMobileFinance.plans.desktopScheduleHint'))
}

async function submitDca() {
  if (!requireOnline()) return
  if (saving.value) return
  if (!dcaForm.value.name || !dcaForm.value.target_asset_id || !dcaForm.value.funding_asset_id) {
    ElMessage.warning(t('viewsMobileFinance.plans.missingPlanFieldsWarning'))
    return
  }
  if (!Number.isFinite(Number(dcaForm.value.amount)) || Number(dcaForm.value.amount) <= 0) {
    ElMessage.warning(t('viewsMobileFinance.plans.invalidAmountWarning'))
    return
  }
  if (dcaForm.value.target_asset_id === dcaForm.value.funding_asset_id) {
    ElMessage.warning(t('viewsMobileFinance.plans.sameAccountWarning'))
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
    ElMessage.success(t('viewsMobileFinance.plans.createSuccess'))
    dcaModalOpen.value = false
    await loadData()
  } catch (e: unknown) {
    ElMessage.error(extractErrorMessage(e, t('viewsMobileFinance.plans.createFailed')))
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

<style scoped src="@/styles/plans-mobile.css"></style>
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
</style>
