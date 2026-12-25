import { computed, nextTick, onMounted, onUnmounted, reactive, ref, watch } from 'vue'
import { useRoute } from 'vue-router'
import { ElMessage, ElMessageBox, type FormInstance } from 'element-plus'
import { assetsApi } from '@/api/assets'
import { accountsApi } from '@/api/accounts'
import { summaryApi } from '@/api/summary'
import { marketApi } from '@/api/market'
import { useCategoryStore } from '@/stores/category'
import { useAsyncTaskProgress } from '@/composables/useAsyncTaskProgress'
import { findCategoryPath, prepareCategoryTree } from '@/utils/category-tree'
import { extractErrorMessage } from '@/utils/error-i18n'
import { resolveTotalCostBasis, type CostInputMode } from '@/utils/investment-cost'
import { fetchAllPages } from '@/utils/pagination'
import type { Account, Asset, Category, MarketSearchItem, PageResult, Summary } from '@/types'
import type { OaAssetInput } from '@/types/openapi.generated'

export const ASSET_TYPE_ICONS: Record<string, string> = {
  bank: 'ph:bank',
  cash: 'ph:cash',
  alipay: 'ph:device-mobile',
  wechat: 'ph:chat-circle',
  credit_card: 'ph:credit-card',
  stock: 'ph:trend-up',
  fund: 'ph:trend-up',
  bond: 'ph:trend-up',
  crypto: 'ph:currency-btc',
  loan: 'ph:arrow-down-left',
  real_estate: 'ph:house',
}

export interface AssetFormState {
  name: string
  category_id: number | null
  account_no: string
  symbol: string
  quote_source: string
  current_value: number
  currency: string
  note: string
  quantity: number
  net_value: number
  cost_basis: number | undefined
  account_id: number | null
  _catPath: number[]
  _isInvestment: boolean
  _costInputMode: CostInputMode
}

export function isInvestmentAssetType(type?: string) {
  return ['stock', 'fund', 'bond', 'crypto'].includes(type ?? '')
}

export function useAssetsPage() {
  const route = useRoute()
  const categoryStore = useCategoryStore()
  const syncAllTask = useAsyncTaskProgress()

  const assets = ref<Asset[]>([])
  const categoryTree = ref<Category[]>([])
  const assetCategoryOptions = computed(() => prepareCategoryTree(categoryTree.value, 'all'))
  const dialogVisible = ref(false)
  const historyDialogVisible = ref(false)
  const selectedHistoryAsset = ref<Asset | null>(null)
  const editingId = ref<number | null>(null)
  const loading = ref(true)
  const hasLoaded = ref(false)
  const saving = ref(false)
  const syncingAll = ref(false)
  const syncingId = ref<number | null>(null)
  const summary = ref<Summary>({
    total_assets: 0,
    total_liabilities: 0,
    net_worth: 0,
    category_breakdown: [],
    trend: [],
  })

  const accounts = ref<Account[]>([])
  const allActiveAccounts = ref<Account[]>([])
  const accountPage = ref(1)
  const accountPageSize = ref(20)
  const accountTotal = ref(0)
  const accountDialogVisible = ref(false)
  const editingAccount = ref<Account | null>(null)
  const expandedGroups = ref<Set<string>>(new Set())
  const exchangeRates = ref<Record<string, number>>({})
  const highlightedTarget = ref<string | null>(null)

  const form = reactive<AssetFormState>({
    name: '',
    category_id: null,
    account_no: '',
    symbol: '',
    quote_source: '',
    current_value: 0,
    currency: 'CNY',
    note: '',
    quantity: 0,
    net_value: 0,
    cost_basis: undefined,
    account_id: null,
    _catPath: [],
    _isInvestment: false,
    _costInputMode: 'total',
  })

  const rules = {
    name: [{ required: true, message: '请输入资产名称' }],
    category_id: [{ required: true, message: '请选择分类' }],
  }

  let isUnmounted = false
  let symbolReqSeq = 0
  let assetsReqSeq = 0
  let accountsReqSeq = 0
  const deepLinkTimers: ReturnType<typeof setTimeout>[] = []

  const totalAssets = computed(() => summary.value.total_assets)
  const totalLiabilities = computed(() => Math.abs(summary.value.total_liabilities))
  const netWorth = computed(() => summary.value.net_worth)
  const hasInvestmentAssets = computed(() =>
    assets.value.some((a) => isInvestmentAssetType(a.asset_type)),
  )

  async function loadRates() {
    try {
      const res = await marketApi.getExchangeRates()
      if (res) exchangeRates.value = res
    } catch (err) {
      console.error('[Assets] loadRates failed:', err)
    }
  }

  async function loadSummary() {
    try {
      summary.value = await summaryApi.get()
    } catch (err) {
      console.error('[Assets] loadSummary failed:', err)
    }
  }

  async function loadAssets() {
    const reqId = ++assetsReqSeq
    loading.value = true
    try {
      const pageSize = 500
      const first = await assetsApi.list({ page: 1, page_size: pageSize })
      if (isUnmounted || reqId !== assetsReqSeq) return
      const collected = [...first.list]
      let page = 2
      while (collected.length < first.total && first.list.length > 0 && page <= 20) {
        const next = await assetsApi.list({ page, page_size: pageSize })
        if (isUnmounted || reqId !== assetsReqSeq) return
        if (!next.list.length) break
        collected.push(...next.list)
        page++
      }
      assets.value = collected
    } catch (err) {
      if (isUnmounted || reqId !== assetsReqSeq) return
      console.error('[Assets] loadAssets failed:', err)
    } finally {
      if (!isUnmounted && reqId === assetsReqSeq) {
        loading.value = false
        hasLoaded.value = true
      }
    }
  }

  async function loadAccounts() {
    const reqId = ++accountsReqSeq
    try {
      const res: PageResult<Account> | Account[] = await accountsApi.list({
        include_archived: 1,
        page: accountPage.value,
        page_size: accountPageSize.value,
      })
      if (isUnmounted || reqId !== accountsReqSeq) return
      const list: Account[] = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
      const total = Array.isArray(res)
        ? res.length
        : typeof res?.total === 'number'
          ? res.total
          : list.length
      accounts.value = list
      accountTotal.value = total
      if (total <= list.length && accountPage.value === 1) {
        allActiveAccounts.value = list
      } else if (allActiveAccounts.value.length === 0) {
        fetchAllPages((p, ps) => accountsApi.list({ include_archived: 1, page: p, page_size: ps }))
          .then((all) => {
            if (!isUnmounted && reqId === accountsReqSeq) allActiveAccounts.value = all
          })
          .catch(() => {})
      }
    } catch (err) {
      if (isUnmounted || reqId !== accountsReqSeq) return
      console.error('[Assets] loadAccounts failed:', err)
    }
  }

  function handleAccountSizeChange() {
    accountPage.value = 1
    loadAccounts()
  }

  const groupedAccounts = computed(() => {
    const institutionLabels: Record<string, string> = {
      bank_card: '银行卡',
      platform: '平台账户',
      broker: '券商',
      fund_platform: '基金平台',
      cash_wallet: '现金钱包',
      other: '其他',
    }
    type Group = {
      key: string
      label: string
      icon: string
      institution: string
      archived: boolean
      account: Account | null
      assets: Asset[]
      subtotalCny: number
      editable: boolean
    }
    const byKey = new Map<string, Group>()
    for (const acc of accounts.value) {
      byKey.set(`acct-${acc.id}`, {
        key: `acct-${acc.id}`,
        label: acc.name,
        icon: acc.icon || 'ph:wallet',
        institution: institutionLabels[acc.institution] || acc.institution,
        archived: Number(acc.archived) === 1,
        account: acc,
        assets: [],
        subtotalCny: 0,
        editable: true,
      })
    }
    for (const a of assets.value) {
      const hasAccountId = Boolean(a.account_id && a.account_id > 0)
      const known = hasAccountId ? byKey.get(`acct-${a.account_id}`) : undefined
      if (hasAccountId && !known) continue
      const key = known ? known.key : 'ungrouped'
      if (key === 'ungrouped' && accountPage.value > 1) continue
      let g = byKey.get(key)
      if (!g) {
        g = {
          key: 'ungrouped',
          label: '未分组',
          icon: 'ph:wallet',
          institution: '',
          archived: false,
          account: null,
          assets: [],
          subtotalCny: 0,
          editable: false,
        }
        byKey.set(key, g)
      }
      g.assets.push(a)
      const rate = a.currency && a.currency !== 'CNY' ? exchangeRates.value[a.currency] || 1 : 1
      g.subtotalCny += Number(a.current_value ?? 0) * rate
    }
    const groups = Array.from(byKey.values())
    groups.sort((x, y) => {
      if (x.key === 'ungrouped') return 1
      if (y.key === 'ungrouped') return -1
      const xa = x.account
      const ya = y.account
      if (!xa && !ya) return 0
      if (!xa) return 1
      if (!ya) return -1
      return xa.sort_order - ya.sort_order || xa.id - ya.id
    })
    return groups
  })

  function toggleGroup(key: string) {
    if (expandedGroups.value.has(key)) expandedGroups.value.delete(key)
    else expandedGroups.value.add(key)
  }

  function openAccountDialog(acc?: Account | null) {
    editingAccount.value = acc ?? null
    accountDialogVisible.value = true
  }

  async function handleAccountSaved() {
    allActiveAccounts.value = []
    await loadAccounts()
    await loadAssets()
    await loadSummary()
  }

  async function loadCategories() {
    try {
      await categoryStore.loadCategories()
      categoryTree.value = categoryStore.assetCategories
    } catch (err) {
      console.error('[Assets] loadCategories failed:', err)
    }
  }

  function openHistoryChart(asset: Asset) {
    selectedHistoryAsset.value = asset
    historyDialogVisible.value = true
  }

  async function handleSyncAll() {
    syncingAll.value = true
    try {
      const res = await syncAllTask.run(
        (opts) => marketApi.syncAll(opts),
        '正在提交行情同步任务...',
      )
      ElMessage.success(`行情同步完成：成功 ${res.synced_count} 个，失败 ${res.failed_count} 个`)
      await Promise.all([loadAssets(), loadSummary()])
    } catch (err: unknown) {
      if (syncAllTask.isCancelledError(err)) return
      ElMessage.error(extractErrorMessage(err, '同步行情失败'))
    } finally {
      syncingAll.value = false
    }
  }

  async function handleSyncSingle(asset: Asset) {
    syncingId.value = asset.id
    try {
      const res = await marketApi.syncSingle(asset.id)
      const latestPrice =
        res.current_price || Number((res as { net_value?: number }).net_value ?? 0)
      ElMessage.success(`标的 ${res.name || asset.name} 最新净值：${latestPrice.toFixed(4)}`)
      await Promise.all([loadAssets(), loadSummary()])
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '同步行情失败'))
    } finally {
      syncingId.value = null
    }
  }

  function handleSymbolSelect(item: MarketSearchItem) {
    const reqId = ++symbolReqSeq
    form.symbol = item.symbol
    form.quote_source = item.source
    if (!form.name || form.name.trim() === '') form.name = item.name
    if (item.currency) form.currency = item.currency
    marketApi
      .getQuote(item.symbol, item.source)
      .then((q) => {
        if (reqId !== symbolReqSeq) return
        if (q && q.current_price > 0) form.net_value = q.current_price
      })
      .catch(() => {})
  }

  function openDialog(asset?: Asset) {
    editingId.value = asset?.id ?? null
    const isInv = isInvestmentAssetType(asset?.asset_type)
    const catPath = asset?.category_id
      ? findCategoryPath(categoryTree.value, Number(asset.category_id))
      : []
    Object.assign(
      form,
      asset
        ? {
            name: asset.name,
            category_id: asset.category_id,
            account_no: asset.account_no,
            symbol: asset.symbol ?? '',
            quote_source: asset.quote_source ?? '',
            current_value: asset.current_value,
            currency: asset.currency,
            note: asset.note,
            quantity: asset.quantity ?? 0,
            net_value: asset.net_value ?? 0,
            cost_basis: asset.cost_basis ?? undefined,
            account_id: asset.account_id ?? null,
            _catPath: catPath.length
              ? catPath
              : asset.category_id
                ? [Number(asset.category_id)]
                : [],
            _isInvestment: isInv,
            _costInputMode: 'total' as CostInputMode,
          }
        : {
            name: '',
            category_id: null,
            account_no: '',
            symbol: '',
            quote_source: '',
            current_value: 0,
            currency: 'CNY',
            note: '',
            quantity: 0,
            net_value: 0,
            cost_basis: undefined,
            account_id: null,
            _catPath: [],
            _isInvestment: false,
            _costInputMode: 'total' as CostInputMode,
          },
    )
    dialogVisible.value = true
  }

  function updateFormField(field: keyof AssetFormState, value: unknown) {
    ;(form as Record<string, unknown>)[field] = value
  }

  function findCategory(nodes: Category[], id: number): Category | null {
    for (const node of nodes) {
      if (node.id === id) return node
      if (node.children?.length) {
        const found = findCategory(node.children, id)
        if (found) return found
      }
    }
    return null
  }

  function onCatChange(val: number[] | null | undefined) {
    const arr = val ?? []
    const catId = arr[arr.length - 1] ?? null
    form.category_id = catId
    const cat = catId != null ? findCategory(categoryTree.value, catId) : null
    form._isInvestment = isInvestmentAssetType(cat?.asset_type)
  }

  async function submitAssetForm(formEl: FormInstance | undefined | null) {
    if (!formEl || saving.value) return
    await formEl.validate(async (valid: boolean) => {
      if (!valid || saving.value || form.category_id == null) return
      saving.value = true
      try {
        const data: OaAssetInput = {
          name: form.name,
          category_id: form.category_id,
          account_no: form.account_no,
          account_id: form.account_id ?? 0,
          currency: form.currency,
          note: form.note,
          symbol: form.symbol,
          quote_source: form.quote_source,
        }
        if (form._isInvestment) {
          data.quantity = form.quantity
          data.net_value = form.net_value
          data.cost_basis = resolveTotalCostBasis({
            mode: form._costInputMode,
            quantity: form.quantity,
            netValue: form.net_value,
            inputValue: form.cost_basis,
          })
        } else {
          data.current_value = form.current_value
        }
        if (editingId.value) {
          await assetsApi.update(editingId.value, data)
          ElMessage.success('更新成功')
        } else {
          await assetsApi.create(data)
          ElMessage.success('创建成功')
        }
        dialogVisible.value = false
        loadAssets()
        loadSummary()
      } finally {
        saving.value = false
      }
    })
  }

  async function handleDelete(asset: Asset) {
    try {
      await ElMessageBox.confirm(`确定删除资产「${asset.name}」吗？`, '提示', { type: 'warning' })
    } catch {
      return
    }
    try {
      await assetsApi.delete(asset.id)
      ElMessage.success('删除成功')
      loadAssets()
      loadSummary()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '删除失败'))
    }
  }

  function clearDeepLinkTimers() {
    while (deepLinkTimers.length) {
      const id = deepLinkTimers.pop()
      if (id !== undefined) clearTimeout(id)
    }
  }

  async function handleDeepLinkTarget() {
    const assetId = route.query.asset_id ? Number(route.query.asset_id) : null
    const accountId = route.query.account_id ? Number(route.query.account_id) : null
    if (!assetId && !accountId) return
    clearDeepLinkTimers()

    const targetAccountId =
      accountId ?? assets.value.find((a) => a.id === assetId)?.account_id ?? null
    if (
      targetAccountId &&
      !accounts.value.some((acc) => acc.id === targetAccountId) &&
      accountTotal.value > accounts.value.length
    ) {
      if (allActiveAccounts.value.length === 0) {
        try {
          allActiveAccounts.value = await fetchAllPages((p, ps) =>
            accountsApi.list({ include_archived: 1, page: p, page_size: ps }),
          )
        } catch {
          // ignore
        }
      }
      const idx = allActiveAccounts.value.findIndex((acc) => acc.id === targetAccountId)
      if (idx >= 0) {
        accountPage.value = Math.floor(idx / accountPageSize.value) + 1
        await loadAccounts()
      }
    }
    if (isUnmounted) return

    if (assetId) {
      for (const g of groupedAccounts.value) {
        if (g.assets.some((a) => a.id === assetId)) {
          expandedGroups.value.add(g.key)
          break
        }
      }
      highlightedTarget.value = `asset-${assetId}`
      await nextTick()
      if (isUnmounted) return
      deepLinkTimers.push(
        setTimeout(() => {
          if (isUnmounted) return
          document.getElementById(`asset-row-${assetId}`)?.scrollIntoView({
            behavior: 'smooth',
            block: 'center',
          })
        }, 100),
      )
      deepLinkTimers.push(
        setTimeout(() => {
          if (isUnmounted) return
          if (highlightedTarget.value === `asset-${assetId}`) highlightedTarget.value = null
        }, 2400),
      )
      return
    }

    if (accountId) {
      const key = `acct-${accountId}`
      expandedGroups.value.add(key)
      highlightedTarget.value = key
      await nextTick()
      if (isUnmounted) return
      deepLinkTimers.push(
        setTimeout(() => {
          if (isUnmounted) return
          document.getElementById(`account-group-${key}`)?.scrollIntoView({
            behavior: 'smooth',
            block: 'center',
          })
        }, 100),
      )
      deepLinkTimers.push(
        setTimeout(() => {
          if (isUnmounted) return
          if (highlightedTarget.value === key) highlightedTarget.value = null
        }, 2400),
      )
    }
  }

  watch(
    () => [route.query.asset_id, route.query.account_id],
    () => {
      handleDeepLinkTarget()
    },
  )

  onMounted(async () => {
    try {
      await loadAccounts()
      if (isUnmounted) return
      await Promise.allSettled([loadAssets(), loadSummary(), loadCategories(), loadRates()])
      if (isUnmounted) return
      handleDeepLinkTarget()
    } catch (err) {
      console.error('[Assets] onMounted failed:', err)
    }
  })

  onUnmounted(() => {
    isUnmounted = true
    clearDeepLinkTimers()
  })

  return {
    syncAllTask,
    assets,
    assetCategoryOptions,
    dialogVisible,
    historyDialogVisible,
    selectedHistoryAsset,
    editingId,
    loading,
    hasLoaded,
    saving,
    syncingAll,
    syncingId,
    accounts,
    allActiveAccounts,
    accountPage,
    accountPageSize,
    accountTotal,
    accountDialogVisible,
    editingAccount,
    expandedGroups,
    exchangeRates,
    highlightedTarget,
    form,
    rules,
    totalAssets,
    totalLiabilities,
    netWorth,
    hasInvestmentAssets,
    groupedAccounts,
    isInvestmentType: isInvestmentAssetType,
    loadAccounts,
    handleAccountSizeChange,
    toggleGroup,
    openAccountDialog,
    handleAccountSaved,
    openHistoryChart,
    handleSyncAll,
    handleSyncSingle,
    handleSymbolSelect,
    openDialog,
    updateFormField,
    onCatChange,
    submitAssetForm,
    handleDelete,
  }
}
