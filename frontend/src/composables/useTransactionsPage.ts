import { computed, nextTick, onMounted, onUnmounted, reactive, ref, watch, type Ref } from 'vue'
import { useRoute } from 'vue-router'
import { ElMessage, ElMessageBox, type FormInstance } from 'element-plus'
import { transactionsApi } from '@/api/transactions'
import { assetsApi } from '@/api/assets'
import { useCategoryStore } from '@/stores/category'
import { useMarketStore } from '@/stores/market'
import { useI18n } from '@/composables/useI18n'
import { extractErrorMessage } from '@/utils/error-i18n'
import {
  assetLabel,
  formatCurrency,
  localThisMonth,
  localToday,
  localNow,
  normalizeDateTime,
} from '@/utils/format'
import { maskAmountText } from '@/stores/display-settings'
import { findCategoryPath, prepareCategoryTree } from '@/utils/category-tree'
import { exportChartCsv } from '@/utils/chart-export'
import {
  TRANSACTION_TYPES,
  allowsZeroAmountType,
  getTransactionTypeLabel,
  getTransactionTypeOption,
  getTransactionTypeTagType,
  isCorporateActionType,
  isInvestmentPositionType,
  isTradingType,
  type TransactionTypeOption,
} from '@/utils/transaction-types'
import { buildTransactionRequestPayload } from '@/utils/transaction-payload'
import { computeBuyOverdraftPreview } from '@/utils/transaction-overdraft'
import type { Asset, Category, Transaction, TransactionMonthly } from '@/types'

export const CURRENCY_OPTIONS = [
  'CNY',
  'USD',
  'EUR',
  'GBP',
  'JPY',
  'HKD',
  'KRW',
  'TWD',
  'SGD',
  'AUD',
  'CAD',
] as const

export { TRANSACTION_TYPES, type TransactionTypeOption }

export interface TransactionFormState {
  asset_id: number | null
  linked_asset_id: number | null
  transaction_type: Transaction['transaction_type']
  amount: number
  quantity: number
  price_per_unit: number
  fee: number
  transaction_date: string
  note: string
  category_id: number | null
  currency: string
  is_opening: boolean
  _catPath: number[]
}

const INVESTMENT_ASSET_TYPES = new Set(['stock', 'fund', 'bond', 'crypto'])
const COMPACT_TABLE_QUERY = '(max-width: 1440px)'
const NARROW_TABLE_BREAKPOINT = 900

export function useTransactionsPage(options: {
  tableRef: Ref<{ clearSelection?: () => void } | null>
}) {
  const { tableRef } = options
  const route = useRoute()
  const categoryStore = useCategoryStore()

  const loading = ref(true)
  const hasLoaded = ref(false)
  const saving = ref(false)
  const dialogVisible = ref(false)
  const importDialogVisible = ref(false)
  const editingId = ref<number | null>(null)
  const editingTransaction = ref<Transaction | null>(null)
  const step = ref(0)
  const selectedTransactions = ref<Transaction[]>([])
  const isBatchDeleting = ref(false)
  let isHydratingForm = false

  const transactions = ref<Transaction[]>([])
  const assets = ref<Asset[]>([])
  const allCategories = ref<Category[]>([])

  const page = ref(1)
  const pageSize = ref(20)
  const total = ref(0)
  const monthlyStats = ref<TransactionMonthly>({
    total_volume: 0,
    inflows: 0,
    outflows: 0,
    count: 0,
  })

  const transactionTypes = TRANSACTION_TYPES.map(({ value, label }) => ({ value, label }))
  const currencyOptions = [...CURRENCY_OPTIONS]

  const filters = reactive({
    asset_id: '',
    category_id: '' as string | number,
    type: '',
    dateRange: null as string[] | null,
  })

  const form = reactive<TransactionFormState>({
    asset_id: null,
    linked_asset_id: null,
    transaction_type: 'buy',
    amount: 0,
    quantity: 0,
    price_per_unit: 0,
    fee: 0,
    transaction_date: localNow(),
    note: '',
    category_id: null,
    currency: 'CNY',
    is_opening: false,
    _catPath: [],
  })

  const rules = {
    asset_id: [{ required: true, message: '请选择资产账户' }],
    transaction_type: [{ required: true, message: '请选择交易类型' }],
    amount: [
      {
        validator: (_rule: unknown, value: unknown, callback: (err?: Error) => void) => {
          if (allowsZeroAmountType(form.transaction_type)) {
            callback()
            return
          }
          const n = Number(value)
          if (!Number.isFinite(n) || n <= 0) {
            callback(new Error('交易金额必须大于零'))
            return
          }
          callback()
        },
      },
    ],
    transaction_date: [{ required: true, message: '请选择交易日期' }],
  }

  const categoryTree = computed(() => prepareCategoryTree(allCategories.value, 'all'))
  const assetCategories = computed(() => categoryStore.assetCategories)
  const currentMonthPrefix = computed(() => localThisMonth())
  const monthlyTotalVolume = computed(() => monthlyStats.value.total_volume)
  const monthlyInflows = computed(() => monthlyStats.value.inflows)
  const monthlyOutflows = computed(() => monthlyStats.value.outflows)
  const monthlyCount = computed(() => monthlyStats.value.count)

  const { t } = useI18n()
  const typeOption = (tp: string) => getTransactionTypeOption(tp)
  const isIncomeType = (tp: string) => typeOption(tp)?.direction === 'in'
  const typeLabel = (tp: string) => getTransactionTypeLabel(tp, t)
  const typeTag = (tp: string) => getTransactionTypeTagType(tp)

  function calculateAmount() {
    if (isTradingType(form.transaction_type) || form.transaction_type === 'drip') {
      const q = Number(form.quantity) || 0
      const p = Number(form.price_per_unit) || 0
      form.amount = q > 0 && p > 0 ? Number((q * p).toFixed(2)) : 0
    } else if (allowsZeroAmountType(form.transaction_type)) {
      form.amount = 0
    }
  }

  watch([() => form.quantity, () => form.price_per_unit, () => form.transaction_type], () => {
    if (isHydratingForm) return
    calculateAmount()
  })

  const quantityUnit = computed(() => {
    const asset = assets.value.find((a) => a.id === form.asset_id)
    if (!asset) return ''
    const map: Record<string, string> = { stock: '股', fund: '份', bond: '张', crypto: '币' }
    return map[asset.asset_type ?? ''] || ''
  })

  const showFeeCol = computed(() => {
    if (filters.type) {
      return ['buy', 'sell', 'fee'].includes(filters.type)
    }
    return transactions.value.some(
      (t) =>
        (t.fee !== undefined && t.fee !== null && t.fee > 0) ||
        ['buy', 'sell', 'fee'].includes(t.transaction_type),
    )
  })

  const isCompactTable = ref(
    typeof window !== 'undefined' && typeof window.matchMedia === 'function'
      ? window.matchMedia(COMPACT_TABLE_QUERY).matches
      : false,
  )
  const isNarrowTable = ref(
    typeof window !== 'undefined' ? window.innerWidth <= NARROW_TABLE_BREAKPOINT : false,
  )
  let compactMediaQuery: MediaQueryList | null = null
  const handleCompactTableChange = (e: MediaQueryListEvent) => {
    isCompactTable.value = e.matches
  }
  const handleNarrowViewportResize = () => {
    if (typeof window !== 'undefined') {
      isNarrowTable.value = window.innerWidth <= NARROW_TABLE_BREAKPOINT
    }
  }

  function isInvestmentAsset(a?: Asset | null): boolean {
    return Boolean(a?.asset_type && INVESTMENT_ASSET_TYPES.has(a.asset_type))
  }

  const selectableTargetAssets = computed(() => {
    if (isInvestmentPositionType(form.transaction_type)) {
      return assets.value.filter(isInvestmentAsset)
    }
    return assets.value
  })

  const selectableLinkedAssets = computed(() => {
    if (isTradingType(form.transaction_type)) {
      return assets.value.filter((a) => !isInvestmentAsset(a))
    }
    return assets.value
  })

  const linkedAccountLabel = computed(() => {
    if (form.transaction_type === 'buy') return '资金扣款账户 (可选)'
    if (form.transaction_type === 'sell') return '资金回流账户 (可选)'
    return '资金账户 (扣款/回流账户)'
  })

  function targetAssetOptionLabel(a: Asset): string {
    const valText = maskAmountText(formatCurrency(a.current_value, a.currency))
    if (isInvestmentPositionType(form.transaction_type)) {
      const qty = Number(a.quantity || 0)
      const suffix =
        form.transaction_type === 'sell' && !editingId.value && qty <= 0
          ? '无持仓'
          : `持仓 ${maskAmountText(String(qty))}`
      return `${assetLabel(a)} (${suffix}, ${valText})`
    }
    return `${assetLabel(a)} (${valText})`
  }

  function updateFormField(field: keyof TransactionFormState, value: unknown) {
    ;(form as Record<string, unknown>)[field] = value
  }

  function onAssetChange(assetId: number | null) {
    const asset = assets.value.find((a) => a.id === assetId)
    if (asset && asset.currency) {
      form.currency = asset.currency
    }
  }

  function onTransactionTypeChange(type: string) {
    if (!isInvestmentPositionType(type)) {
      form.quantity = 0
      form.price_per_unit = 0
      form.fee = 0
      form.is_opening = false
      return
    }
    if (type !== 'buy') {
      form.is_opening = false
    }
    if (isCorporateActionType(type)) {
      form.linked_asset_id = null
      if (allowsZeroAmountType(type)) {
        form.amount = 0
        form.price_per_unit = 0
        form.fee = 0
      }
    }
    if (form.asset_id !== null) {
      const selectedTarget = assets.value.find((a) => a.id === form.asset_id)
      if (selectedTarget && !isInvestmentAsset(selectedTarget)) {
        form.asset_id = null
      }
    }
    if (!isCorporateActionType(type) && form.linked_asset_id !== null) {
      const selectedLinked = assets.value.find((a) => a.id === form.linked_asset_id)
      if (selectedLinked && isInvestmentAsset(selectedLinked)) {
        form.linked_asset_id = null
      }
    }
  }

  function onCatChange(val: number[] | number | null | undefined) {
    if (Array.isArray(val) && val.length > 0) {
      form.category_id = val[val.length - 1] ?? null
    } else if (typeof val === 'number') {
      form.category_id = val
    } else {
      form.category_id = null
    }
  }

  function validateStepZeroFields(): string | null {
    const t = form.transaction_type
    if (!t) return '请选择交易类型'
    if (t === 'split' || t === 'reverse_split') {
      if (!form.quantity || form.quantity <= 1) {
        return t === 'split' ? '拆股比例必须大于 1' : '合股比例必须大于 1'
      }
      return null
    }
    if (t === 'stock_dividend') {
      if (!form.quantity || form.quantity <= 0) {
        return '请输入大于 0 的获配新增股数'
      }
      return null
    }
    if (isTradingType(t) || t === 'drip') {
      if (
        !form.quantity ||
        form.quantity <= 0 ||
        !form.price_per_unit ||
        form.price_per_unit <= 0
      ) {
        return '请填写完整的单价和数量'
      }
      return null
    }
    if (!form.amount || form.amount <= 0) {
      return '请填写交易金额'
    }
    return null
  }

  function nextStep() {
    const err = validateStepZeroFields()
    if (err) {
      ElMessage.warning(err)
      return
    }
    step.value = 1
  }

  function resetFilters() {
    filters.asset_id = ''
    filters.category_id = ''
    filters.type = ''
    filters.dateRange = null
    page.value = 1
    loadData()
  }

  function handleSearch() {
    page.value = 1
    loadData()
  }

  function handleSizeChange() {
    page.value = 1
    loadData()
  }

  async function loadAssets() {
    try {
      const res = await assetsApi.list({ page_size: 500 })
      assets.value = res.list
    } catch {
      ElMessage.error('加载资产列表失败')
    }
  }

  async function loadCategories() {
    try {
      await categoryStore.loadCategories()
      allCategories.value = categoryStore.transactionCategories
    } catch {
      ElMessage.error('加载交易分类失败')
    }
  }

  let loadReqSeq = 0

  async function loadData() {
    const reqId = ++loadReqSeq
    loading.value = true
    try {
      const params: NonNullable<Parameters<typeof transactionsApi.list>[0]> = {
        page: page.value,
        page_size: pageSize.value,
      }
      if (filters.asset_id) params.asset_id = filters.asset_id
      if (filters.category_id) params.category_id = String(filters.category_id)
      if (filters.type) params.type = filters.type
      if (filters.dateRange?.[0]) params.start_date = filters.dateRange[0]
      if (filters.dateRange?.[1]) params.end_date = filters.dateRange[1]
      const res = await transactionsApi.list(params)
      if (reqId !== loadReqSeq) return
      transactions.value = res.list
      total.value = res.total
      await loadMonthly()
    } catch {
      if (reqId === loadReqSeq) {
        ElMessage.error('加载交易记录失败')
      }
    } finally {
      if (reqId === loadReqSeq) {
        loading.value = false
        hasLoaded.value = true
      }
    }
  }

  async function loadMonthly() {
    try {
      monthlyStats.value = await transactionsApi.monthly(currentMonthPrefix.value)
    } catch {
      monthlyStats.value = { total_volume: 0, inflows: 0, outflows: 0, count: 0 }
    }
  }

  function openDialog(txn?: Transaction) {
    isHydratingForm = true
    editingId.value = txn?.id ?? null
    editingTransaction.value = txn ?? null
    step.value = txn?.id ? 1 : 0
    const cur = txn?.currency ? String(txn.currency) : 'CNY'
    const parsedAssetId = txn?.asset_id ? Number(txn.asset_id) : null
    const parsedLinkedId = txn?.linked_asset_id ? Number(txn.linked_asset_id) : null
    const parsedCatId =
      txn?.category_id && Number(txn.category_id) !== 0 ? Number(txn.category_id) : null
    const catPath = parsedCatId ? findCategoryPath(allCategories.value, parsedCatId) : []
    Object.assign(
      form,
      txn
        ? {
            asset_id: parsedAssetId,
            linked_asset_id: parsedLinkedId,
            transaction_type: txn.transaction_type,
            amount: Number(txn.amount),
            quantity: Number(txn.quantity) || 0,
            price_per_unit: Number(txn.price_per_unit) || 0,
            fee: Number(txn.fee) || 0,
            transaction_date: normalizeDateTime(txn.transaction_date, localNow()),
            note: txn.note || '',
            category_id: parsedCatId,
            currency: cur,
            is_opening: Boolean(txn.is_opening),
            _catPath: catPath.length ? catPath : parsedCatId ? [parsedCatId] : [],
          }
        : {
            asset_id: null,
            linked_asset_id: null,
            transaction_type: 'buy',
            amount: 0,
            quantity: 0,
            price_per_unit: 0,
            fee: 0,
            transaction_date: localNow(),
            note: '',
            category_id: null,
            currency: 'CNY',
            is_opening: false,
            _catPath: [],
          },
    )
    nextTick(() => {
      isHydratingForm = false
    })
    if (txn && isInvestmentPositionType(form.transaction_type) && form.asset_id !== null) {
      const selectedTarget = assets.value.find((a) => a.id === form.asset_id)
      if (selectedTarget && !isInvestmentAsset(selectedTarget)) {
        form.asset_id = null
        ElMessage.warning('该交易原关联资产非投资标的，请重新选择正确的投资资产')
      }
    }
    dialogVisible.value = true
  }

  async function submitTransactionForm(formEl: FormInstance | undefined | null) {
    if (!formEl || saving.value) return
    const stepErr = validateStepZeroFields()
    if (!form.asset_id || !form.transaction_date || stepErr) {
      ElMessage.error(stepErr || '请填写完整的交易信息')
      return
    }
    if (isInvestmentPositionType(form.transaction_type)) {
      const targetAsset = assets.value.find((a) => a.id === Number(form.asset_id))
      if (targetAsset && !isInvestmentAsset(targetAsset)) {
        ElMessage.warning(
          '投资交易与公司行动的标的资产必须为股票、基金、债券或加密货币，不可选择资金账户',
        )
        return
      }
      if (!isCorporateActionType(form.transaction_type) && form.linked_asset_id) {
        const linkedAsset = assets.value.find((a) => a.id === Number(form.linked_asset_id))
        if (linkedAsset && isInvestmentAsset(linkedAsset)) {
          ElMessage.warning('资金扣款/回流账户不能选择投资标的资产')
          return
        }
      }
    }
    try {
      await formEl.validate()
    } catch {
      return
    }
    let allowOverdraft = false
    const linkedAsset = form.linked_asset_id
      ? assets.value.find((a) => a.id === Number(form.linked_asset_id))
      : null
    const overdraft = computeBuyOverdraftPreview({
      transactionType: form.transaction_type,
      linkedAsset,
      amount: form.amount,
      fee: form.fee,
      currency: form.currency,
      rates: useMarketStore().rates,
      editingRecord: editingTransaction.value,
    })
    if (overdraft?.willOverdraft) {
      try {
        await ElMessageBox.confirm(
          `账户「${overdraft.assetName}」当前可用 ${formatCurrency(overdraft.currentBalance, overdraft.currency)}，本次买入含手续费需扣款 ${formatCurrency(overdraft.requiredDebit, overdraft.currency)}，扣款后余额将变为 ${formatCurrency(overdraft.projectedBalance, overdraft.currency)}。是否确认透支买入？`,
          '余额不足确认',
          { confirmButtonText: '确认透支买入', cancelButtonText: '取消', type: 'warning' },
        )
        allowOverdraft = true
      } catch {
        return
      }
    }
    saving.value = true
    try {
      const payload = buildTransactionRequestPayload(form, Boolean(editingId.value), allowOverdraft)
      if (editingId.value) {
        await transactionsApi.update(editingId.value, payload)
      } else {
        await transactionsApi.create(payload)
      }
      ElMessage.success('保存成功')
      dialogVisible.value = false
      loadData()
      loadAssets()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '保存交易失败'))
    } finally {
      saving.value = false
    }
  }

  async function handleDelete(txn: Transaction) {
    try {
      await ElMessageBox.confirm(`确定删除该交易记录吗？`, '提示', { type: 'warning' })
    } catch {
      return
    }
    try {
      await transactionsApi.delete(txn.id)
      ElMessage.success('删除成功')
      if (transactions.value.length === 1 && page.value > 1) {
        page.value -= 1
      }
      loadData()
      loadAssets()
    } catch {
      ElMessage.error('删除失败')
    }
  }

  function handleSelectionChange(rows: Transaction[]) {
    selectedTransactions.value = rows
  }

  function clearSelection() {
    tableRef.value?.clearSelection?.()
  }

  async function handleBatchDelete() {
    if (selectedTransactions.value.length === 0) return
    try {
      await ElMessageBox.confirm(
        `确定要删除选中的 ${selectedTransactions.value.length} 条交易记录吗？关联的资金账户余额将同步联动调整，此操作无法撤销。`,
        '批量删除确认',
        {
          confirmButtonText: '确定删除',
          cancelButtonText: '取消',
          type: 'warning',
        },
      )
      isBatchDeleting.value = true
      let successCount = 0
      let failCount = 0
      for (const item of selectedTransactions.value) {
        try {
          await transactionsApi.delete(item.id)
          successCount++
        } catch {
          failCount++
        }
      }
      if (failCount === 0) {
        ElMessage.success(`成功删除 ${successCount} 条交易记录`)
      } else {
        ElMessage.warning(`删除完成：成功 ${successCount} 条，失败 ${failCount} 条`)
      }
      clearSelection()
      loadData()
      loadAssets()
    } catch (err: unknown) {
      if (err !== 'cancel') {
        ElMessage.error(extractErrorMessage(err, '批量删除失败'))
      }
    } finally {
      isBatchDeleting.value = false
    }
  }

  function handleBatchExport() {
    if (selectedTransactions.value.length === 0) return
    const headers = [
      '日期',
      '账户资产',
      '扣款/回流账户',
      '交易类型',
      '分类',
      '金额',
      '单价',
      '数量',
      '手续费',
      '币种',
      '备注',
    ]
    const rows = selectedTransactions.value.map((item) => [
      item.transaction_date,
      item.asset_name || '',
      item.linked_asset_name || '',
      typeLabel(item.transaction_type),
      item.category_name || '',
      item.amount,
      item.price_per_unit || '',
      item.quantity || '',
      item.fee || '',
      item.currency || 'CNY',
      item.note || '',
    ])
    exportChartCsv(`transactions_selected_${localToday()}.csv`, headers, rows)
    ElMessage.success(`已导出 ${selectedTransactions.value.length} 条记录`)
  }

  function exportCsv() {
    transactionsApi
      .exportCsv()
      .then((blob) => {
        const url = URL.createObjectURL(blob)
        const a = document.createElement('a')
        a.href = url
        a.download = `transactions_${localToday()}.csv`
        document.body.appendChild(a)
        a.click()
        document.body.removeChild(a)
        URL.revokeObjectURL(url)
      })
      .catch(() => ElMessage.error('导出失败'))
  }

  function applyRouteAssetQuery(val: unknown): boolean {
    if (typeof val === 'string' && /^[1-9]\d{0,15}$/.test(val)) {
      filters.asset_id = Number(val) as unknown as string
      return true
    }
    return false
  }

  watch(
    () => route?.query?.asset_id,
    (val) => {
      if (applyRouteAssetQuery(val)) {
        page.value = 1
        loadData()
      }
    },
  )

  onMounted(async () => {
    if (typeof window !== 'undefined') {
      if (typeof window.matchMedia === 'function') {
        compactMediaQuery = window.matchMedia(COMPACT_TABLE_QUERY)
        isCompactTable.value = compactMediaQuery.matches
        compactMediaQuery.addEventListener?.('change', handleCompactTableChange)
      }
      handleNarrowViewportResize()
      window.addEventListener('resize', handleNarrowViewportResize)
    }
    try {
      applyRouteAssetQuery(route?.query?.asset_id)
      await Promise.all([loadAssets(), loadCategories()])
      loadData()
    } catch (err) {
      console.error('[Transactions] onMounted failed:', err)
    }
  })

  onUnmounted(() => {
    compactMediaQuery?.removeEventListener?.('change', handleCompactTableChange)
    compactMediaQuery = null
    if (typeof window !== 'undefined') {
      window.removeEventListener('resize', handleNarrowViewportResize)
    }
  })

  return {
    loading,
    hasLoaded,
    saving,
    dialogVisible,
    importDialogVisible,
    editingId,
    editingTransaction,
    step,
    selectedTransactions,
    isBatchDeleting,
    transactions,
    assets,
    page,
    pageSize,
    total,
    filters,
    form,
    rules,
    categoryTree,
    assetCategories,
    monthlyTotalVolume,
    monthlyInflows,
    monthlyOutflows,
    monthlyCount,
    transactionTypes,
    currencyOptions,
    quantityUnit,
    showFeeCol,
    isCompactTable,
    isNarrowTable,
    selectableTargetAssets,
    selectableLinkedAssets,
    linkedAccountLabel,
    isIncomeType,
    isTradingType,
    typeLabel,
    typeTag,
    calculateAmount,
    targetAssetOptionLabel,
    updateFormField,
    onAssetChange,
    onTransactionTypeChange,
    onCatChange,
    nextStep,
    resetFilters,
    handleSearch,
    handleSizeChange,
    loadAssets,
    loadData,
    openDialog,
    submitTransactionForm,
    handleDelete,
    handleSelectionChange,
    clearSelection,
    handleBatchDelete,
    handleBatchExport,
    exportCsv,
  }
}
