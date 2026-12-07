import { computed, onBeforeUnmount, onMounted, reactive, ref, watch, type Ref } from 'vue'
import { useRoute } from 'vue-router'
import { ElMessage, ElMessageBox, type FormInstance } from 'element-plus'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { assetsApi } from '@/api/assets'
import type { ExpenseMonthlyReport } from '@/api/reports'
import { useCategoryStore } from '@/stores/category'
import { localThisMonth, localToday, localNow, normalizeDateTime } from '@/utils/format'
import { findCategoryPath, isIdInTree, prepareCategoryTree } from '@/utils/category-tree'
import { extractErrorMessage } from '@/utils/error-i18n'
import { usePageCopilotContext } from '@/composables/usePageCopilotContext'
import { useDataRefresh } from '@/composables/useDataRefresh'
import { useCopilotStore } from '@/stores/copilot'
import { exportChartCsv } from '@/utils/chart-export'
import type { Asset, DailyExpense, Tag } from '@/types'

export interface ExpenseFormState {
  expense_type: 'income' | 'expense'
  category_id: number | null
  asset_id: number | null
  amount: number
  expense_date: string
  note: string
  tags: Tag[]
  _catPath: number[]
}

const COMPACT_TABLE_QUERY = '(max-width: 1500px)'
const NARROW_TABLE_QUERY = '(max-width: 900px)'
const MONTH_QUERY_RE = /^(19|20)\d{2}-(0[1-9]|1[0-2])$/

export function normalizeExpenseTags(raw: unknown): Tag[] {
  if (!raw) return []
  let list: unknown = raw
  if (typeof raw === 'string') {
    try {
      list = JSON.parse(raw)
    } catch {
      return []
    }
  }
  if (!Array.isArray(list)) return []
  return list.filter((t): t is Tag =>
    Boolean(t && typeof t === 'object' && 'name' in t && (t as { name?: unknown }).name),
  )
}

export function useDailyExpensesPage(options: {
  tableRef: Ref<{ clearSelection?: () => void } | null>
}) {
  const { tableRef } = options
  const route = useRoute()
  const categoryStore = useCategoryStore()
  const copilotStore = useCopilotStore()

  const expenses = ref<DailyExpense[]>([])
  const allAssets = ref<Asset[]>([])
  const allCategories = computed(() => categoryStore.incomeExpenseCategories)
  const page = ref(1)
  const pageSize = ref(20)
  const total = ref(0)
  const receiptScanVisible = ref(false)
  const dialogVisible = ref(false)
  const importDialogVisible = ref(false)
  const editingId = ref<number | null>(null)
  const loading = ref(false)
  const saving = ref(false)
  const selectedExpenses = ref<DailyExpense[]>([])
  const isBatchDeleting = ref(false)
  const monthSummary = ref<ExpenseMonthlyReport | null>(null)
  const filters = reactive({ type: '', month: '' })

  const isCompactTable = ref(
    typeof window !== 'undefined' && typeof window.matchMedia === 'function'
      ? window.matchMedia(COMPACT_TABLE_QUERY).matches
      : false,
  )
  const isNarrowTable = ref(
    typeof window !== 'undefined' && typeof window.matchMedia === 'function'
      ? window.matchMedia(NARROW_TABLE_QUERY).matches
      : false,
  )
  let compactMediaQuery: MediaQueryList | null = null
  let narrowMediaQuery: MediaQueryList | null = null
  const handleCompactTableChange = (e: MediaQueryListEvent) => {
    isCompactTable.value = e.matches
  }
  const handleNarrowTableChange = (e: MediaQueryListEvent) => {
    isNarrowTable.value = e.matches
  }

  const form = reactive<ExpenseFormState>({
    expense_type: 'expense',
    category_id: null,
    asset_id: null,
    amount: 0,
    expense_date: '',
    note: '',
    tags: [],
    _catPath: [],
  })

  const rules = {
    expense_type: [{ required: true }],
    category_id: [{ required: true }],
    asset_id: [{ required: true, message: '请选择关联资产', trigger: 'change' }],
    amount: [
      {
        required: true,
        type: 'number' as const,
        min: 0.01,
        message: '金额必须大于 0',
        trigger: 'change',
      },
    ],
    expense_date: [{ required: true }],
  }

  const categoryTree = computed(() => prepareCategoryTree(allCategories.value, form.expense_type))

  watch(
    () => form.expense_type,
    () => {
      if (form.category_id && !isIdInTree(categoryTree.value, form.category_id)) {
        form.category_id = null
        form._catPath = []
      }
    },
  )

  usePageCopilotContext(() => ({
    context: {
      page_key: 'daily_expenses',
      month: filters.month || undefined,
      filters: {
        tx_type: (filters.type as 'income' | 'expense' | '') || undefined,
      },
    },
    label: filters.month ? `日常收支 · ${filters.month}` : '日常收支',
    suggestions: [
      {
        id: 'de-struct',
        label: '分析本月开销构成与大额项',
        mode: 'send',
        prompt: '分析当前筛选月份的开销结构、大额支出与可优化项',
      },
      {
        id: 'de-anomaly',
        label: '异常/重复扣款检测',
        mode: 'workflow',
        workflowId: 'wf_anomaly_detect',
      },
      { id: 'de-record', label: '快捷自然语言记账', mode: 'prefill', prompt: '帮我记一笔：' },
    ],
  }))

  let loadReqSeq = 0

  async function loadData() {
    const reqId = ++loadReqSeq
    loading.value = true
    try {
      const params: NonNullable<Parameters<typeof dailyExpensesApi.list>[0]> = {
        page: page.value,
        page_size: pageSize.value,
      }
      if (filters.type) params.expense_type = filters.type
      const now = new Date()
      let y = now.getFullYear()
      let m = now.getMonth() + 1
      if (filters.month) {
        const [pYear, pMonth] = filters.month.split('-')
        if (pYear && pMonth) {
          y = parseInt(pYear)
          m = parseInt(pMonth)
          params.start_date = `${pYear}-${pMonth}-01`
          const lastDay = new Date(y, m, 0).getDate()
          params.end_date = `${pYear}-${pMonth}-${String(lastDay).padStart(2, '0')}`
        }
      }
      const [res, mr] = await Promise.allSettled([
        dailyExpensesApi.list(params),
        dailyExpensesApi.monthly(y, m),
      ])
      if (reqId !== loadReqSeq) return
      if (res.status === 'fulfilled') {
        expenses.value = res.value.list
        total.value = res.value.total
      }
      if (mr.status === 'fulfilled') {
        monthSummary.value = mr.value
      }
    } catch (err) {
      console.error('[DailyExpenses] loadData failed:', err)
    } finally {
      if (reqId === loadReqSeq) loading.value = false
    }
  }

  useDataRefresh(['expenses', 'categories', 'tags', 'assets'], loadData)

  watch(
    () => route?.query?.month,
    (val) => {
      if (typeof val === 'string' && MONTH_QUERY_RE.test(val) && val !== filters.month) {
        filters.month = val
        void loadData()
      }
    },
  )

  function handleSearch() {
    page.value = 1
    loadData()
  }

  function handleSizeChange() {
    page.value = 1
    loadData()
  }

  function updateFormField(field: keyof ExpenseFormState, value: unknown) {
    ;(form as Record<string, unknown>)[field] = value
  }

  function onCatChange(val: number[] | null | undefined) {
    const last = val?.[val.length - 1]
    form.category_id = last != null ? Number(last) : null
  }

  function openDialog(expense?: DailyExpense) {
    editingId.value = expense?.id ?? null
    const expenseType = expense?.expense_type || 'expense'
    const scopedCategories = allCategories.value.filter((c) => c.type === expenseType)
    const catId = expense?.category_id ? Number(expense.category_id) : null
    const catPath = catId ? findCategoryPath(scopedCategories, catId) : []
    Object.assign(
      form,
      expense
        ? {
            expense_type: expense.expense_type,
            category_id: catId,
            asset_id: Number(expense.asset_id),
            amount: Number(expense.amount),
            expense_date: normalizeDateTime(expense.expense_date, localNow()),
            note: expense.note,
            tags: normalizeExpenseTags(expense.tags),
            _catPath: catPath.length ? catPath : catId ? [catId] : [],
          }
        : {
            expense_type: 'expense',
            category_id: null,
            asset_id: null,
            amount: 0,
            expense_date: localNow(),
            note: '',
            tags: [],
            _catPath: [],
          },
    )
    dialogVisible.value = true
  }

  async function submitExpenseForm(formEl: FormInstance | undefined | null) {
    if (!formEl || saving.value) return
    await formEl.validate(async (valid: boolean) => {
      if (!valid || saving.value) return
      saving.value = true
      try {
        const data = {
          expense_type: form.expense_type,
          category_id: form.category_id,
          asset_id: form.asset_id,
          amount: form.amount,
          expense_date: form.expense_date,
          note: form.note,
          tags: form.tags.map((t) => ({
            id: t.id > 0 ? t.id : undefined,
            name: t.name,
            color: t.color,
          })),
        }
        if (editingId.value) await dailyExpensesApi.update(editingId.value, data)
        else await dailyExpensesApi.create(data)
        ElMessage.success('保存成功')
        dialogVisible.value = false
        loadData()
      } finally {
        saving.value = false
      }
    })
  }

  async function handleDelete(expense: DailyExpense) {
    try {
      await ElMessageBox.confirm('确定删除该记录吗？', '提示', { type: 'warning' })
    } catch {
      return
    }
    try {
      await dailyExpensesApi.delete(expense.id)
      ElMessage.success('删除成功')
      if (expenses.value.length === 1 && page.value > 1) page.value -= 1
      loadData()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '删除失败'))
    }
  }

  function handleSelectionChange(rows: DailyExpense[]) {
    selectedExpenses.value = rows
  }

  function clearSelection() {
    tableRef.value?.clearSelection?.()
  }

  async function handleBatchDelete() {
    if (selectedExpenses.value.length === 0) return
    try {
      await ElMessageBox.confirm(
        `确定要删除选中的 ${selectedExpenses.value.length} 条收支记录吗？此操作无法撤销。`,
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
      for (const item of selectedExpenses.value) {
        try {
          await dailyExpensesApi.delete(item.id)
          successCount++
        } catch {
          failCount++
        }
      }
      if (failCount === 0) ElMessage.success(`成功删除 ${successCount} 条记录`)
      else ElMessage.warning(`删除完成：成功 ${successCount} 条，失败 ${failCount} 条`)
      clearSelection()
      loadData()
    } catch (err: unknown) {
      if (err !== 'cancel') ElMessage.error(extractErrorMessage(err, '批量删除失败'))
    } finally {
      isBatchDeleting.value = false
    }
  }

  function handleBatchExport() {
    if (selectedExpenses.value.length === 0) return
    const headers = ['日期', '关联资产', '分类', '类型', '金额', '备注', '标签']
    const rows = selectedExpenses.value.map((item) => [
      item.expense_date,
      item.asset_name || '',
      item.category_name || '',
      item.expense_type === 'income' ? '收入' : '支出',
      item.amount,
      item.note || '',
      normalizeExpenseTags(item.tags)
        .map((t) => t.name)
        .join('; ') || '',
    ])
    exportChartCsv(`daily_expenses_selected_${localToday()}.csv`, headers, rows)
    ElMessage.success(`已导出 ${selectedExpenses.value.length} 条记录`)
  }

  function exportCsv() {
    dailyExpensesApi
      .exportCsv()
      .then((blob) => {
        const url = URL.createObjectURL(blob)
        const a = document.createElement('a')
        a.href = url
        a.download = `daily_expenses_${localToday()}.csv`
        document.body.appendChild(a)
        a.click()
        document.body.removeChild(a)
        URL.revokeObjectURL(url)
      })
      .catch(() => ElMessage.error('导出失败'))
  }

  onMounted(async () => {
    if (typeof window !== 'undefined' && typeof window.matchMedia === 'function') {
      compactMediaQuery = window.matchMedia(COMPACT_TABLE_QUERY)
      isCompactTable.value = compactMediaQuery.matches
      compactMediaQuery.addEventListener?.('change', handleCompactTableChange)

      narrowMediaQuery = window.matchMedia(NARROW_TABLE_QUERY)
      isNarrowTable.value = narrowMediaQuery.matches
      narrowMediaQuery.addEventListener?.('change', handleNarrowTableChange)
    }
    try {
      const [, assetRes] = await Promise.allSettled([
        categoryStore.loadCategories(),
        assetsApi.list({ page_size: 500 }),
      ])
      if (assetRes.status === 'fulfilled') allAssets.value = assetRes.value.list
      const qMonth = typeof route?.query?.month === 'string' ? route.query.month : ''
      filters.month = MONTH_QUERY_RE.test(qMonth) ? qMonth : localThisMonth()
      await loadData()
    } catch (err) {
      console.error('[DailyExpenses] onMounted failed:', err)
    }
  })

  onBeforeUnmount(() => {
    compactMediaQuery?.removeEventListener?.('change', handleCompactTableChange)
    compactMediaQuery = null
    narrowMediaQuery?.removeEventListener?.('change', handleNarrowTableChange)
    narrowMediaQuery = null
  })

  return {
    copilotStore,
    expenses,
    allAssets,
    page,
    pageSize,
    total,
    receiptScanVisible,
    dialogVisible,
    importDialogVisible,
    editingId,
    loading,
    saving,
    selectedExpenses,
    isBatchDeleting,
    monthSummary,
    filters,
    isCompactTable,
    isNarrowTable,
    form,
    rules,
    categoryTree,
    normalizeTags: normalizeExpenseTags,
    loadData,
    handleSearch,
    handleSizeChange,
    updateFormField,
    onCatChange,
    openDialog,
    submitExpenseForm,
    handleDelete,
    handleSelectionChange,
    clearSelection,
    handleBatchDelete,
    handleBatchExport,
    exportCsv,
  }
}
