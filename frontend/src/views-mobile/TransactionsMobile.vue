<template>
  <div v-loading="loading && list.length > 0" class="tx-mobile">
    <div class="page-header">
      <div class="mobile-segmented">
        <button class="segmented-item" @click="$router.push('/m/expenses')">
          {{ t('nav.dailyExpenses') }}
        </button>
        <button class="segmented-item active">{{ t('nav.transactions') }}</button>
      </div>
    </div>

    <!-- 本月交易概览 -->
    <div v-if="monthSummary" class="summary-strip-card">
      <div class="strip-col">
        <span class="strip-lbl">{{ t('viewsMobileFinance.transactions.monthCountLabel') }}</span>
        <span class="strip-val">{{
          t('viewsMobileFinance.transactions.monthCountVal', { count: monthSummary.count })
        }}</span>
      </div>
      <div class="strip-col">
        <span class="strip-lbl">{{ t('viewsMobileFinance.transactions.inflowsLabel') }}</span>
        <span class="strip-val income mf-amount-mask">{{
          formatCurrency(monthSummary.inflows)
        }}</span>
      </div>
      <div class="strip-col">
        <span class="strip-lbl">{{ t('viewsMobileFinance.transactions.outflowsLabel') }}</span>
        <span class="strip-val expense mf-amount-mask">{{
          formatCurrency(monthSummary.outflows)
        }}</span>
      </div>
    </div>

    <div class="fab-row">
      <el-button type="primary" @click="openTransaction()">{{
        t('viewsMobileFinance.transactions.addTxBtn')
      }}</el-button>
      <el-button plain @click="openTransfer()">{{
        t('viewsMobileFinance.transactions.addTransferBtn')
      }}</el-button>
    </div>

    <!-- 紧凑筛选栏 -->
    <div class="filter-bar">
      <div class="chip-scroll">
        <button
          v-for="opt in quickTypeOptions"
          :key="opt.value"
          type="button"
          class="filter-chip"
          :class="{ active: filters.type === opt.value }"
          @click="selectQuickType(opt.value)"
        >
          {{ opt.label }}
        </button>
      </div>
      <el-button plain class="filter-trigger-btn" @click="openFilterDrawer">
        <Icon icon="ph:funnel-simple" style="margin-right: 4px" />
        {{ t('viewsMobileFinance.transactions.filterBtn')
        }}<span v-if="activeFilterCount > 0" class="filter-count">{{ activeFilterCount }}</span>
      </el-button>
    </div>

    <CardGridSkeleton v-if="loading && list.length === 0" variant="list" :count="4" />
    <EmptyState
      v-else-if="list.length === 0"
      compact
      icon="ph:arrows-left-right-duotone"
      :title="t('viewsMobileFinance.transactions.emptyTitle')"
      :description="t('viewsMobileFinance.transactions.emptyDesc')"
    >
      <el-button type="primary" @click="openTransaction()">{{
        t('viewsMobileFinance.transactions.recordTxBtn')
      }}</el-button>
    </EmptyState>
    <div v-for="item in list" :key="item.id" class="tx-card">
      <div class="top">
        <span>{{ item.category_name || typeLabel(item.transaction_type) }}</span>
        <span :class="[isIncome(item) ? 'income' : 'expense', 'mf-amount-mask']">
          {{ isIncome(item) ? '+' : '-' }}{{ formatCurrency(item.amount, item.currency) }}
        </span>
      </div>
      <div v-if="item.note" class="tx-note">{{ item.note }}</div>
      <div class="bottom">
        <span class="tx-date">{{ item.transaction_date }}</span>
        <span class="tx-route">{{ formatAccountRoute(item) }}</span>
        <span class="row-actions">
          <el-button
            v-if="!isTransferTransactionType(item.transaction_type)"
            text
            type="primary"
            @click="openTransaction(item)"
            >{{ t('viewsMobileFinance.transactions.editBtn') }}</el-button
          >
          <el-button text type="danger" @click="removeTransaction(item)">{{
            t('viewsMobileFinance.transactions.deleteBtn')
          }}</el-button>
        </span>
      </div>
    </div>
    <div v-if="list.length > 0 && hasMore" class="load-more-wrap">
      <el-button plain class="load-more-btn" :loading="loading" @click="loadMore">
        {{ t('viewsMobileFinance.transactions.loadMoreBtn') }}
      </el-button>
    </div>
    <TransactionSheet
      v-model="sheetVisible"
      :record="editing"
      :assets="assets"
      :categories="categories"
      @saved="refresh"
    />
    <ExpenseQuickSheet v-model="transferSheetVisible" initial-type="transfer" @saved="refresh" />

    <el-drawer
      v-model="filterDrawer"
      direction="btt"
      size="auto"
      :title="t('viewsMobileFinance.transactions.filterDrawerTitle')"
      class="mobile-filter-drawer"
    >
      <div class="drawer-form">
        <div class="drawer-field">
          <label>{{ t('viewsMobileFinance.transactions.txTypeLabel') }}</label>
          <el-select
            v-model="filters.type"
            :placeholder="t('viewsMobileFinance.transactions.allTypesPlaceholder')"
            clearable
            style="width: 100%"
          >
            <el-option
              v-for="opt in allTransactionTypes"
              :key="opt.value"
              :label="opt.label"
              :value="opt.value"
            />
          </el-select>
        </div>
        <div class="drawer-field">
          <label>{{ t('viewsMobileFinance.transactions.assetAccountLabel') }}</label>
          <el-select
            v-model="filters.asset_id"
            :placeholder="t('viewsMobileFinance.transactions.allAssetsPlaceholder')"
            clearable
            style="width: 100%"
          >
            <el-option
              v-for="a in assets"
              :key="a.id"
              :label="assetLabel(a)"
              :value="String(a.id)"
            />
          </el-select>
        </div>
        <div class="drawer-date-row">
          <div class="drawer-field">
            <label>{{ t('viewsMobileFinance.transactions.startDateLabel') }}</label>
            <el-date-picker
              v-model="filters.start_date"
              type="date"
              value-format="YYYY-MM-DD"
              :placeholder="t('viewsMobileFinance.transactions.startDatePlaceholder')"
              clearable
              :editable="false"
              style="width: 100%"
            />
          </div>
          <div class="drawer-field">
            <label>{{ t('viewsMobileFinance.transactions.endDateLabel') }}</label>
            <el-date-picker
              v-model="filters.end_date"
              type="date"
              value-format="YYYY-MM-DD"
              :placeholder="t('viewsMobileFinance.transactions.endDatePlaceholder')"
              clearable
              :editable="false"
              style="width: 100%"
            />
          </div>
        </div>
        <div class="drawer-actions">
          <el-button @click="resetFilters">{{
            t('viewsMobileFinance.transactions.resetBtn')
          }}</el-button>
          <el-button type="primary" @click="applyFilters">{{
            t('viewsMobileFinance.transactions.applyBtn')
          }}</el-button>
        </div>
      </div>
    </el-drawer>
  </div>
</template>

<script setup lang="ts">
import { ref, reactive, computed, onMounted, onBeforeUnmount } from 'vue'
import { Icon } from '@iconify/vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { transactionsApi } from '@/api/transactions'
import { assetsApi } from '@/api/assets'
import { useLedgerStore } from '@/stores/ledger'
import { useCategoryStore } from '@/stores/category'
import {
  formatCurrency,
  isIncomeTransaction,
  localThisMonth,
  assetLabel,
  endOfDayBound,
} from '@/utils/format'
import { TRANSACTION_TYPES, getTransactionTypeLabel } from '@/utils/transaction-types'
import { query, rowsFrom } from '@/db/local'
import { offlineApi } from '@/utils/offline-http'
import { extractErrorMessage } from '@/utils/error-i18n'
import { isTransferTransactionType } from '@/utils/mobile-transfer'
import { useI18n } from '@/composables/useI18n'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import TransactionSheet from '@/components/mobile/TransactionSheet.vue'
import ExpenseQuickSheet from './ExpenseQuickSheet.vue'
import type { Transaction, TransactionMonthly, Asset, Category } from '@/types'

const { t } = useI18n()

const PAGE_SIZE = 30
const list = ref<Transaction[]>([])
const monthSummary = ref<TransactionMonthly | null>(null)
const loading = ref(false)
const page = ref(1)
const hasMore = ref(true)
const ledgerStore = useLedgerStore()
const categoryStore = useCategoryStore()
const assets = ref<Asset[]>([])
const categories = ref<Category[]>([])
const sheetVisible = ref(false)
const transferSheetVisible = ref(false)
const filterDrawer = ref(false)
const editing = ref<Transaction | null>(null)

const filters = reactive({
  type: '',
  asset_id: '',
  start_date: '',
  end_date: '',
})

const quickTypeOptions = computed(() => [
  { label: t('viewsMobileFinance.transactions.quickAll'), value: '' },
  { label: t('viewsMobileFinance.transactions.quickBuy'), value: 'buy' },
  { label: t('viewsMobileFinance.transactions.quickSell'), value: 'sell' },
  { label: t('viewsMobileFinance.transactions.quickTransferOut'), value: 'transfer_out' },
  { label: t('viewsMobileFinance.transactions.quickTransferIn'), value: 'transfer_in' },
  { label: t('viewsMobileFinance.transactions.quickIncome'), value: 'income' },
])

const allTransactionTypes = computed(() =>
  TRANSACTION_TYPES.map(({ value }) => ({ value, label: typeLabel(value) })),
)

function typeLabel(tp: string): string {
  return getTransactionTypeLabel(tp, t)
}

function formatAccountRoute(item: Transaction): string {
  if (item.transaction_type === 'transfer_out' && item.linked_asset_name) {
    return `${item.asset_name || ''} → ${item.linked_asset_name}`
  }
  if (item.transaction_type === 'transfer_in' && item.linked_asset_name) {
    return `${item.linked_asset_name} → ${item.asset_name || ''}`
  }
  return item.asset_name || ''
}

const activeFilterCount = computed(() => {
  let count = 0
  if (filters.type) count++
  if (filters.asset_id) count++
  if (filters.start_date || filters.end_date) count++
  return count
})

function isIncome(item: Transaction) {
  return isIncomeTransaction(item)
}

let isUnmounted = false
let optionsReqSeq = 0
let loadReqSeq = 0

function loadOptions() {
  const reqId = ++optionsReqSeq
  try {
    assets.value = rowsFrom(
      query(
        `SELECT a.*, ac.name AS account_name, ac.institution AS institution,
                c.name AS category_name, c.asset_type AS asset_type
         FROM assets a
         LEFT JOIN accounts ac ON ac.id = a.account_id AND ac.__deleted = 0
         LEFT JOIN categories c ON c.id = a.category_id AND c.__deleted = 0
         WHERE a.__deleted = 0 AND (a.ledger_id = ? OR a.ledger_id = 0)
         ORDER BY a.id`,
        [ledgerStore.currentLedgerId || 0],
      ),
    ) as unknown as Asset[]
    categories.value = rowsFrom(
      query(
        'SELECT * FROM categories WHERE __deleted = 0 AND (ledger_id = ? OR ledger_id = 0 OR ledger_id IS NULL) ORDER BY sort_order, id',
        [ledgerStore.currentLedgerId || 0],
      ),
    ) as unknown as Category[]
  } catch {
    assets.value = []
    categories.value = []
  }
  if (assets.value.length === 0 && typeof assetsApi.list === 'function') {
    assetsApi
      .list({ page_size: 200 })
      .then((res) => {
        if (!isUnmounted && reqId === optionsReqSeq && res?.list?.length) {
          assets.value = res.list
        }
      })
      .catch(() => {})
  }
  if (categories.value.length === 0 && typeof categoryStore.loadCategories === 'function') {
    categoryStore
      .loadCategories()
      .then((list) => {
        if (!isUnmounted && reqId === optionsReqSeq && list?.length) {
          categories.value = list
        }
      })
      .catch(() => {})
  }
}

function openTransaction(record: Transaction | null = null) {
  loadOptions()
  editing.value = record
  sheetVisible.value = true
}

function openTransfer() {
  transferSheetVisible.value = true
}

function openFilterDrawer() {
  loadOptions()
  filterDrawer.value = true
}

function selectQuickType(val: string) {
  filters.type = val
  loadData(true)
}

function resetFilters() {
  filters.type = ''
  filters.asset_id = ''
  filters.start_date = ''
  filters.end_date = ''
  filterDrawer.value = false
  loadData(true)
}

function applyFilters() {
  filterDrawer.value = false
  loadData(true)
}

async function removeTransaction(record: Transaction) {
  try {
    const confirmMsg = isTransferTransactionType(record.transaction_type)
      ? t('viewsMobileFinance.transactions.deleteTransferConfirmMessage')
      : t('viewsMobileFinance.transactions.deleteConfirmMessage')
    await ElMessageBox.confirm(
      confirmMsg,
      t('viewsMobileFinance.transactions.deleteConfirmTitle'),
      { type: 'warning' },
    )
    await offlineApi.delete(`/transactions/${record.id}`)
    await refresh()
  } catch (err: unknown) {
    if (err !== 'cancel' && err !== 'close')
      ElMessage.error(extractErrorMessage(err, t('viewsMobileFinance.transactions.deleteFailed')))
  }
}

function refresh() {
  page.value = 1
  return loadData(true)
}

function loadLocalList(reset: boolean) {
  const currentLedgerId = ledgerStore.currentLedgerId || 0
  const offset = (page.value - 1) * PAGE_SIZE
  const where: string[] = ['t.__deleted = 0', '(t.ledger_id = ? OR t.ledger_id = 0)']
  const params: (string | number | null)[] = [currentLedgerId]

  if (filters.type) {
    where.push('t.transaction_type = ?')
    params.push(filters.type)
  }
  if (filters.asset_id) {
    where.push('t.asset_id = ?')
    params.push(Number(filters.asset_id))
  }
  if (filters.start_date) {
    where.push('t.transaction_date >= ?')
    params.push(filters.start_date)
  }
  if (filters.end_date) {
    where.push('t.transaction_date <= ?')
    params.push(endOfDayBound(filters.end_date))
  }
  params.push(PAGE_SIZE, offset)

  const res = query(
    `
    SELECT t.*, c.name AS category_name, a.name AS asset_name, la.name AS linked_asset_name
    FROM transactions t
    LEFT JOIN categories c ON c.id = t.category_id
    LEFT JOIN assets a ON a.id = t.asset_id
    LEFT JOIN assets la ON la.id = t.linked_asset_id
    WHERE ${where.join(' AND ')}
    ORDER BY t.transaction_date DESC, t.id DESC
    LIMIT ? OFFSET ?
  `,
    params,
  )
  const rows = rowsFrom(res) as unknown as Transaction[]
  list.value = reset ? rows : [...list.value, ...rows]
  hasMore.value = rows.length >= PAGE_SIZE
}

async function loadData(reset = false) {
  if (reset) page.value = 1
  const reqId = ++loadReqSeq
  loading.value = true
  try {
    const params: NonNullable<Parameters<typeof transactionsApi.list>[0]> = {
      page: page.value,
      page_size: PAGE_SIZE,
    }
    if (filters.type) params.type = filters.type
    if (filters.asset_id) params.asset_id = filters.asset_id
    if (filters.start_date) params.start_date = filters.start_date
    if (filters.end_date) params.end_date = filters.end_date

    const listPromise = transactionsApi.list(params)
    const monthlyPromise =
      reset && typeof transactionsApi.monthly === 'function'
        ? transactionsApi.monthly(localThisMonth())
        : Promise.resolve(null)

    const [listRes, monthlyRes] = await Promise.allSettled([listPromise, monthlyPromise])
    if (isUnmounted || reqId !== loadReqSeq) return
    if (listRes.status === 'fulfilled') {
      list.value = reset ? listRes.value.list : [...list.value, ...listRes.value.list]
      const total = Number(listRes.value.total || 0)
      hasMore.value = total > 0 ? list.value.length < total : listRes.value.list.length >= PAGE_SIZE
    } else {
      try {
        loadLocalList(reset)
      } catch (e) {
        console.error('[TransactionsMobile] load failed:', e)
        hasMore.value = false
      }
    }
    if (monthlyRes.status === 'fulfilled' && monthlyRes.value) {
      monthSummary.value = monthlyRes.value
    }
  } catch {
    if (isUnmounted || reqId !== loadReqSeq) return
    try {
      loadLocalList(reset)
    } catch (e) {
      console.error('[TransactionsMobile] load failed:', e)
      hasMore.value = false
    }
  } finally {
    if (!isUnmounted && reqId === loadReqSeq) {
      loading.value = false
    }
  }
}

function loadMore() {
  if (loading.value || !hasMore.value) return
  page.value++
  loadData()
}

onMounted(() => {
  loadOptions()
  loadData(true)
})

onBeforeUnmount(() => {
  isUnmounted = true
  optionsReqSeq++
  loadReqSeq++
})
</script>

<style scoped>
.tx-mobile {
  padding-bottom: 8px;
}
.summary-strip-card {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 8px;
  margin-bottom: 12px;
  padding: 12px;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
}
.strip-col {
  display: flex;
  flex-direction: column;
  gap: 4px;
  min-width: 0;
}
.strip-lbl {
  font-size: 11px;
  color: var(--mf-text-muted);
}
.strip-val {
  font-family: var(--mf-font-mono);
  font-variant-numeric: tabular-nums;
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-main);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.fab-row {
  display: flex;
  gap: 8px;
  margin-bottom: 10px;
}
.fab-row .el-button {
  flex: 1;
}
.filter-bar {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-bottom: 12px;
}
.chip-scroll {
  display: flex;
  align-items: center;
  gap: 6px;
  flex: 1;
  min-width: 0;
  overflow-x: auto;
}
.filter-chip {
  flex-shrink: 0;
  padding: 5px 10px;
  border-radius: 999px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface);
  color: var(--mf-text-muted);
  font-size: 12px;
  cursor: pointer;
}
.filter-chip.active {
  color: var(--mf-primary);
  border-color: var(--mf-primary-border);
  background: var(--mf-primary-light);
  font-weight: 600;
}
.filter-trigger-btn {
  flex-shrink: 0;
}
.filter-count {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 16px;
  height: 16px;
  padding: 0 4px;
  margin-left: 4px;
  border-radius: 999px;
  background: var(--mf-primary);
  color: var(--mf-on-primary);
  font-weight: 600;
  font-size: 10px;
}
.row-actions {
  display: flex;
  flex-shrink: 0;
  margin-left: auto;
}
.page-header {
  margin-bottom: 12px;
}
.tx-card {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 14px;
  margin-bottom: 10px;
}
.tx-card .top {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
  font-size: 16px;
}
.tx-card .top span:first-child {
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.tx-note {
  margin-top: 4px;
  font-size: 12px;
  color: var(--mf-text-muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.tx-card .bottom {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
  color: var(--mf-text-muted);
  font-size: 12px;
  margin-top: 6px;
}
.tx-date {
  flex-shrink: 0;
}
.tx-route {
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.income {
  color: var(--mf-income);
  flex-shrink: 0;
  white-space: nowrap;
}
.expense {
  color: var(--mf-expense);
  flex-shrink: 0;
  white-space: nowrap;
}
.load-more-wrap {
  display: flex;
  justify-content: center;
  margin: 16px 0 24px;
}
.load-more-btn {
  width: 100%;
  border-radius: var(--mf-radius-md);
  color: var(--mf-text-muted);
}
.drawer-form {
  display: flex;
  flex-direction: column;
  gap: 12px;
  padding-bottom: 12px;
}
.drawer-date-row {
  display: grid;
  grid-template-columns: 1fr 1fr;
  gap: 8px;
}
.drawer-field {
  display: flex;
  flex-direction: column;
  gap: 6px;
}
.drawer-field label {
  font-size: 12px;
  color: var(--mf-text-muted);
}
.drawer-actions {
  display: flex;
  gap: 10px;
  margin-top: 6px;
}
.drawer-actions .el-button {
  flex: 1;
}
</style>
