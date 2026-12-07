import {
  computed,
  nextTick,
  onActivated,
  onBeforeUnmount,
  onMounted,
  reactive,
  ref,
  watch,
  type Ref,
} from 'vue'
import { ElMessage, ElMessageBox, type FormInstance } from 'element-plus'
import { categoriesApi } from '@/api/categories'
import { useCategoryStore } from '@/stores/category'
import { findCategoryPath } from '@/utils/category-tree'
import { CATEGORY_ASSET_TYPES, CATEGORY_ICON_OPTIONS } from '@/utils/category-icons'
import { extractErrorStatus } from '@/utils/error-i18n'
import type { Category, CategoryType, PageResult } from '@/types'

export interface CategoryFormState {
  name: string
  type: CategoryType
  asset_type: string
  currency: string
  sort_order: number
  parent_id: number | null
  _parentPath: number[]
  _hasChildren: boolean
  icon: string
}

export function useCategoriesPage(options: {
  treeRef: Ref<{ filter?: (val: string) => void } | null>
}) {
  const { treeRef } = options
  const categoryStore = useCategoryStore()

  const section = ref<'categories' | 'tags'>('categories')
  const activeTab = ref<'all' | 'asset' | 'expense' | 'income' | 'transaction'>('all')
  const categories = computed(() => categoryStore.allNodes)
  const selectedId = ref<number | null>(null)
  const keyword = ref('')
  const debouncedKeyword = ref('')
  const currentPage = ref(1)
  const pageSize = ref(20)
  const pageRoots = ref<Category[]>([])
  const totalRoots = ref(0)
  let pageReqSeq = 0
  let searchTimer: ReturnType<typeof setTimeout> | null = null

  const dialogVisible = ref(false)
  const editingId = ref<number | null>(null)
  const saving = ref(false)

  const form = reactive<CategoryFormState>({
    name: '',
    type: 'asset',
    asset_type: 'cash',
    currency: 'CNY',
    sort_order: 0,
    parent_id: null,
    _parentPath: [],
    _hasChildren: false,
    icon: '',
  })

  const rules = {
    name: [{ required: true, message: '请输入分类名称' }],
    type: [{ required: true, message: '请选择分类大类' }],
    asset_type: [{ required: true, message: '请选择资产类型' }],
  }

  function filterTreeNode(value: string, data: Record<string, unknown>): boolean {
    if (!value) return true
    return String(data.name || '')
      .toLowerCase()
      .includes(value)
  }

  const fullTree = computed(() => {
    const list = categories.value
    if (!list.length) return []
    const hasNested = list.some((n) => Array.isArray(n.children) && n.children.length > 0)
    return hasNested ? list : categoryStore.buildTree(list)
  })

  const tabTreeData = computed(() => pageRoots.value)

  function flatten(list: Category[]): Category[] {
    const out: Category[] = []
    const walk = (nodes: Category[]) => {
      for (const node of nodes) {
        out.push(node)
        if (node.children?.length) walk(node.children)
      }
    }
    walk(list)
    return out
  }

  const filteredFlatCategories = computed(() => flatten(pageRoots.value))

  async function loadPageCategories() {
    const reqId = ++pageReqSeq
    try {
      const res: PageResult<Category> | Category[] = await categoriesApi.list({
        type: activeTab.value === 'all' ? undefined : activeTab.value,
        keyword: debouncedKeyword.value.trim() || undefined,
        page: currentPage.value,
        page_size: pageSize.value,
      })
      if (reqId !== pageReqSeq) return
      const list: Category[] = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
      const total = Array.isArray(res)
        ? res.length
        : typeof res?.total === 'number'
          ? res.total
          : list.length
      pageRoots.value = list
      totalRoots.value = total
    } catch (err) {
      if (reqId === pageReqSeq) {
        console.error('[Categories] loadPageCategories failed:', err)
      }
    }
  }

  function handlePageSizeChange() {
    currentPage.value = 1
    loadPageCategories()
  }

  watch(keyword, (val) => {
    if (searchTimer) clearTimeout(searchTimer)
    searchTimer = setTimeout(() => {
      debouncedKeyword.value = val
      treeRef.value?.filter?.(val.trim().toLowerCase())
    }, 150)
  })

  watch([activeTab, debouncedKeyword], () => {
    currentPage.value = 1
    loadPageCategories()
  })

  watch([activeTab, tabTreeData], () => {
    const kw = debouncedKeyword.value.trim().toLowerCase()
    if (kw) {
      nextTick(() => {
        treeRef.value?.filter?.(kw)
      })
    }
  })

  watch(
    () => totalRoots.value,
    (total) => {
      const maxPage = Math.max(1, Math.ceil(total / pageSize.value))
      if (currentPage.value > maxPage) {
        currentPage.value = maxPage
      }
    },
  )

  onBeforeUnmount(() => {
    if (searchTimer) clearTimeout(searchTimer)
  })

  function onNodeClick(data: Category) {
    selectedId.value = data?.id ?? null
  }

  function rowClassName({ row }: { row: Category }) {
    return row.id === selectedId.value ? 'premium-row row-selected' : 'premium-row'
  }

  function onRowClick(row: Category) {
    selectedId.value = row.id
  }

  const categoryNameMap = computed(() => {
    const map = new Map<number, string>()
    const walk = (nodes: Category[]) => {
      for (const c of nodes) {
        if (c.id) map.set(Number(c.id), c.name)
        if (c.children?.length) walk(c.children)
      }
    }
    walk(fullTree.value)
    return map
  })

  function getParentName(parentId: number | null | undefined): string {
    if (!parentId) return '—'
    return categoryNameMap.value.get(Number(parentId)) || '—'
  }

  const excludedParentIds = computed(() => {
    const excluded = new Set<number>()
    if (editingId.value == null) return excluded
    const targetId = Number(editingId.value)

    const collectSubtree = (node: Category) => {
      excluded.add(Number(node.id))
      if (node.children?.length) {
        for (const ch of node.children) collectSubtree(ch)
      }
    }

    const findAndCollect = (nodes: Category[]): boolean => {
      for (const node of nodes) {
        if (Number(node.id) === targetId) {
          collectSubtree(node)
          return true
        }
        if (node.children?.length && findAndCollect(node.children)) return true
      }
      return false
    }

    findAndCollect(fullTree.value)
    if (!excluded.has(targetId)) excluded.add(targetId)
    return excluded
  })

  const parentOptions = computed(() => {
    if (!dialogVisible.value) return []
    const prune = (nodes: Category[]): Category[] =>
      nodes
        .filter((n) => !excludedParentIds.value.has(n.id))
        .map((n) => ({ ...n, children: n.children?.length ? prune(n.children) : [] }))
    return prune(fullTree.value.filter((c) => c.type === form.type))
  })

  function onFormTypeChange() {
    form.parent_id = null
    form._parentPath = []
  }

  function updateFormField(field: keyof CategoryFormState, value: unknown) {
    ;(form as Record<string, unknown>)[field] = value
  }

  async function loadData(force = false) {
    try {
      await Promise.all([loadPageCategories(), categoryStore.loadCategories(undefined, force)])
    } catch (err) {
      console.error('[Categories] loadData failed:', err)
      ElMessage.error('加载分类失败')
    }
  }

  function openDialog(cat?: Category | null) {
    editingId.value = cat?.id ?? null
    const defaultType = activeTab.value === 'all' ? 'asset' : activeTab.value
    const parentPath = cat?.parent_id
      ? findCategoryPath(categories.value, Number(cat.parent_id))
      : []
    Object.assign(
      form,
      cat
        ? {
            name: cat.name,
            type: cat.type || 'asset',
            asset_type: cat.asset_type || 'cash',
            currency: cat.currency,
            sort_order: cat.sort_order,
            parent_id: cat.parent_id,
            _parentPath: parentPath.length
              ? parentPath
              : cat.parent_id
                ? [Number(cat.parent_id)]
                : [],
            _hasChildren: !!(cat.children && cat.children.length > 0),
            icon: cat.icon || '',
          }
        : {
            name: '',
            type: defaultType,
            asset_type: 'cash',
            currency: 'CNY',
            sort_order: 0,
            parent_id: null,
            _parentPath: [],
            _hasChildren: false,
            icon: '',
          },
    )
    dialogVisible.value = true
  }

  function onParentChange(val: number[] | null | undefined) {
    form.parent_id = val?.[val.length - 1] ?? null
  }

  async function submitCategoryForm(formEl: FormInstance | undefined | null) {
    if (!formEl || saving.value) return
    await formEl.validate(async (valid: boolean) => {
      if (!valid || saving.value) return
      saving.value = true
      try {
        const data = {
          name: form.name,
          type: form.type,
          asset_type: form.type === 'asset' ? form.asset_type : 'cash',
          currency: form.currency,
          sort_order: form.sort_order,
          parent_id: form.parent_id,
          icon: form.icon || null,
        }
        if (editingId.value) await categoriesApi.update(editingId.value, data)
        else await categoriesApi.create(data)
        ElMessage.success('保存成功')
        dialogVisible.value = false
        categoryStore.invalidate()
        await loadData(true)
      } finally {
        saving.value = false
      }
    })
  }

  async function handleDelete(cat: Category) {
    try {
      await ElMessageBox.confirm('确定删除该分类吗？', '提示', { type: 'warning' })
    } catch {
      return
    }
    try {
      await categoriesApi.delete(cat.id)
      ElMessage.success('删除成功')
      categoryStore.invalidate()
      await loadData(true)
    } catch (e: unknown) {
      if (extractErrorStatus(e).code === 2001) ElMessage.warning('分类下有子分类，请先删除子分类')
      else ElMessage.error('删除失败')
    }
  }

  onMounted(() => {
    loadData()
  })

  onActivated(() => {
    if (section.value === 'categories' && !categoryStore.loaded) {
      loadData(true)
    }
  })

  return {
    section,
    activeTab,
    keyword,
    debouncedKeyword,
    currentPage,
    pageSize,
    totalRoots,
    dialogVisible,
    editingId,
    saving,
    form,
    rules,
    assetTypes: CATEGORY_ASSET_TYPES,
    iconOptions: CATEGORY_ICON_OPTIONS,
    tabTreeData,
    filteredFlatCategories,
    parentOptions,
    filterTreeNode,
    loadPageCategories,
    handlePageSizeChange,
    onNodeClick,
    rowClassName,
    onRowClick,
    getParentName,
    onFormTypeChange,
    updateFormField,
    openDialog,
    onParentChange,
    submitCategoryForm,
    handleDelete,
  }
}
