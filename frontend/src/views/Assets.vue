<template>
  <div class="assets-page">
    <PageHeader :title="t('nav.assets')">
      <template #actions>
        <el-button plain class="action-btn" @click="openAccountDialog()">
          <el-icon><Wallet /></el-icon> 账户
        </el-button>
        <el-button
          type="success"
          plain
          class="action-btn"
          :loading="syncingAll"
          @click="handleSyncAll"
        >
          <el-icon><Refresh /></el-icon>
          {{ syncAllTask.running.value ? `同步行情 ${syncAllTask.progress.value}%` : '同步行情' }}
        </el-button>
        <el-button type="primary" class="action-btn" @click="openDialog()">
          <el-icon><Plus /></el-icon> 新增资产
        </el-button>
      </template>
    </PageHeader>

    <!-- 总资产概览 -->
    <div class="summary-grid-3 asset-summary">
      <SummaryCard
        label="总资产"
        :value="formatCurrency(totalAssets)"
        :type="totalAssets > 0 ? 'asset' : 'neutral'"
      />
      <SummaryCard
        label="总负债"
        :value="formatCurrency(totalLiabilities)"
        :type="Math.abs(totalLiabilities) > 0 ? 'liability' : 'neutral'"
      />
      <SummaryCard
        label="净资产"
        :value="formatCurrency(netWorth)"
        :type="netWorth > 0 ? 'asset' : netWorth < 0 ? 'expense' : 'neutral'"
      />
    </div>

    <!-- 资产列表（按账户分组） -->
    <div class="table-container">
      <div class="account-list-scroll">
        <div v-if="groupedAccounts.length === 0 && !loading" class="empty-state">
          <el-empty description="暂无资产数据">
            <el-button type="primary" :icon="Plus" @click="openDialog()">新增资产</el-button>
          </el-empty>
        </div>
        <div
          v-for="group in groupedAccounts"
          :id="'account-group-' + group.key"
          :key="group.key"
          class="account-group"
          :class="{ 'highlight-pulse': highlightedTarget === group.key }"
        >
          <div class="account-group-header" @click="toggleGroup(group.key)">
            <div class="group-title">
              <span class="account-avatar"><Icon :icon="group.icon || 'ph:wallet'" /></span>
              <div class="group-name-wrap">
                <span class="group-name">{{ group.label }}</span>
                <span v-if="group.institution" class="institution-tag">{{
                  group.institution
                }}</span>
                <el-tag v-if="group.archived" size="small" type="info">已归档</el-tag>
              </div>
            </div>
            <div class="group-meta">
              <span class="group-count">{{ group.assets.length }} 项资产</span>
              <span v-if="group.subtotalCny !== 0" class="group-subtotal mono-amount"
                >≈ ¥{{
                  group.subtotalCny.toLocaleString('zh-CN', {
                    minimumFractionDigits: 2,
                    maximumFractionDigits: 2,
                  })
                }}</span
              >
              <el-tooltip v-if="group.editable" content="编辑账户" placement="top">
                <el-button
                  class="group-edit"
                  type="primary"
                  link
                  :icon="Edit"
                  @click.stop="openAccountDialog(group.account)"
                />
              </el-tooltip>
              <el-icon class="group-chevron">
                <ArrowDown v-if="!expandedGroups.has(group.key)" />
                <ArrowUp v-else />
              </el-icon>
            </div>
          </div>
          <div v-if="expandedGroups.has(group.key)" class="account-group-body">
            <div
              v-for="a in group.assets"
              :id="'asset-row-' + a.id"
              :key="a.id"
              class="asset-row"
              :class="{ 'highlight-pulse': highlightedTarget === 'asset-' + a.id }"
            >
              <div class="asset-name-cell">
                <span class="asset-icon"
                  ><Icon :icon="ASSET_TYPE_ICONS[a.asset_type ?? ''] ?? 'ph:briefcase'"
                /></span>
                <div class="asset-name-group">
                  <span class="asset-name">{{ a.name }}</span>
                  <span v-if="a.symbol" class="asset-symbol-sub">
                    <el-tag size="small" effect="plain" class="symbol-tag">{{ a.symbol }}</el-tag>
                    <span v-if="a.last_sync_at" class="last-sync-time"
                      >同步于 {{ a.last_sync_at.slice(5, 16) }}</span
                    >
                  </span>
                  <span
                    v-if="hasInvestmentAssets && isInvestmentType(a.asset_type)"
                    class="asset-sub-meta mf-amount-mask"
                  >
                    {{ Number(a.quantity ?? 0).toFixed(2) }} 份 · 总成本
                    {{ formatCurrency(Number(a.cost_basis ?? 0), a.currency)
                    }}<template v-if="Number(a.quantity ?? 0) > 0"
                      >（单价
                      {{ (Number(a.cost_basis ?? 0) / Number(a.quantity)).toFixed(4) }}）</template
                    >
                    · 净值 {{ Number(a.net_value ?? 0).toFixed(4) }}
                  </span>
                </div>
              </div>
              <span class="asset-cat">{{ a.category_name }}</span>
              <div class="value-col">
                <span class="mono-amount">{{ formatCurrency(a.current_value, a.currency) }}</span>
                <span
                  v-if="a.currency && a.currency !== 'CNY' && exchangeRates[a.currency]"
                  class="cny-converted-hint mf-amount-mask"
                >
                  ≈ ¥{{
                    (Number(a.current_value) * (exchangeRates[a.currency] || 1)).toLocaleString(
                      'zh-CN',
                      { minimumFractionDigits: 2, maximumFractionDigits: 2 },
                    )
                  }}
                </span>
              </div>
              <div class="row-actions">
                <el-tooltip v-if="a.symbol" content="同步最新行情" placement="top">
                  <el-button
                    link
                    type="success"
                    size="small"
                    :loading="syncingId === a.id"
                    :icon="Refresh"
                    @click="handleSyncSingle(a)"
                  />
                </el-tooltip>
                <el-tooltip
                  v-if="a.symbol || isInvestmentType(a.asset_type)"
                  content="查看净值走势"
                  placement="top"
                >
                  <el-button
                    link
                    type="warning"
                    size="small"
                    :icon="TrendCharts"
                    @click="openHistoryChart(a)"
                  />
                </el-tooltip>
                <el-tooltip content="编辑" placement="top">
                  <el-button link type="primary" size="small" :icon="Edit" @click="openDialog(a)" />
                </el-tooltip>
                <el-tooltip content="删除" placement="top">
                  <el-button
                    link
                    type="danger"
                    size="small"
                    :icon="Delete"
                    @click="handleDelete(a)"
                  />
                </el-tooltip>
              </div>
            </div>
            <div v-if="group.assets.length === 0" class="group-empty">暂无资产</div>
          </div>
        </div>
        <el-button
          v-if="groupedAccounts.length > 0"
          class="add-account-cta"
          plain
          @click="openAccountDialog()"
        >
          <el-icon><Wallet /></el-icon> 新建账户
        </el-button>
      </div>
      <div v-if="accountTotal > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="accountPage"
          v-model:page-size="accountPageSize"
          :total="accountTotal"
          :page-sizes="[10, 20, 50]"
          layout="total, sizes, prev, pager, next"
          background
          size="small"
          @current-change="loadAccounts"
          @size-change="handleAccountSizeChange"
        />
      </div>
    </div>

    <!-- 新增/编辑对话框 -->
    <el-dialog
      v-model="dialogVisible"
      :title="editingId ? '编辑资产' : '新增资产'"
      width="520px"
      class="premium-dialog"
      :show-close="false"
    >
      <el-form ref="formRef" :model="form" :rules="rules" label-width="95px" class="premium-form">
        <el-form-item label="分类" prop="category_id">
          <el-cascader
            v-model="form._catPath"
            :options="assetCategoryOptions as any"
            :props="{ checkStrictly: true, value: 'id', label: 'name', children: 'children' }"
            placeholder="选择分类"
            style="width: 100%"
            @change="onCatChange"
          />
        </el-form-item>

        <el-form-item label="归属账户">
          <el-select v-model="form.account_id" style="width: 100%" clearable placeholder="默认账户">
            <el-option
              v-for="acc in allActiveAccounts.length ? allActiveAccounts : accounts"
              :key="acc.id"
              :label="`${acc.name}${acc.account_no ? '（' + acc.account_no + '）' : ''}`"
              :value="acc.id"
            />
          </el-select>
        </el-form-item>

        <template v-if="isInvestment">
          <el-form-item label="标的代码">
            <SymbolSelect v-model="form.symbol" @select="handleSymbolSelect" />
          </el-form-item>
        </template>

        <el-form-item label="资产名称" prop="name">
          <el-input v-model="form.name" placeholder="如：招商银行卡、贵州茅台、易方达精选" />
        </el-form-item>

        <el-form-item label="账户编号">
          <el-input v-model="form.account_no" placeholder="可选" />
        </el-form-item>

        <el-form-item v-if="!isInvestment" label="当前价值" prop="current_value">
          <el-input-number
            v-model="form.current_value"
            :precision="2"
            :min="0"
            style="width: 100%"
            :controls="false"
          />
        </el-form-item>

        <template v-if="isInvestment">
          <el-form-item label="持有份额">
            <el-input-number
              v-model="form.quantity"
              :precision="4"
              :min="0"
              style="width: 100%"
              :controls="false"
              :disabled="editingId !== null"
            />
          </el-form-item>
          <el-form-item label="单位净值">
            <el-input-number
              v-model="form.net_value"
              :precision="4"
              :min="0"
              style="width: 100%"
              :controls="false"
            />
          </el-form-item>
          <el-form-item label="成本录入方式">
            <el-radio-group
              v-model="form._costInputMode"
              size="small"
              @change="onCostInputModeChange"
            >
              <el-radio-button value="total">按持仓总成本</el-radio-button>
              <el-radio-button value="unit">按成本单价（自动 × 份额）</el-radio-button>
            </el-radio-group>
          </el-form-item>
          <el-form-item :label="form._costInputMode === 'unit' ? '成本单价' : '持仓总成本'">
            <el-input-number
              v-model="form.cost_basis"
              :precision="form._costInputMode === 'unit' ? 4 : 2"
              :min="0"
              style="width: 100%"
              :controls="false"
              :placeholder="
                form._costInputMode === 'unit'
                  ? '留空默认 = 当前单位净值'
                  : '留空默认 = 份额 × 净值（总成本）'
              "
            />
          </el-form-item>
          <div class="investment-hint">
            <span
              >预计市值 {{ formatCurrency(previewMarketValue, form.currency) }} · 总成本
              {{ formatCurrency(previewTotalCost, form.currency) }}</span
            >
            <template v-if="form.quantity > 0">
              <span>
                · 成本单价 {{ previewUnitCost.toFixed(4) }} · 预计浮盈
                {{ previewFloatingPnl >= 0 ? '+' : ''
                }}{{ formatCurrency(previewFloatingPnl, form.currency) }}</span
              >
            </template>
          </div>
          <el-alert
            v-if="suspiciousUnitCost.suspicious"
            type="warning"
            :closable="false"
            show-icon
            class="cost-warning-alert"
          >
            <template #title>
              当前填写的「持仓总成本」{{
                formatCurrency(Number(form.cost_basis || 0), form.currency)
              }}
              远低于市值
              {{
                formatCurrency(suspiciousUnitCost.marketValue, form.currency)
              }}，疑似误填了成本单价。
            </template>
            <el-button
              type="warning"
              size="small"
              plain
              style="margin-top: 6px"
              @click="convertUnitCostToTotal"
            >
              按单价 {{ Number(form.cost_basis || 0).toFixed(4) }} ×
              {{ form.quantity }} 份换算为总成本
              {{ formatCurrency(suspiciousUnitCost.suggestedTotalCost, form.currency) }}
            </el-button>
          </el-alert>
        </template>

        <el-form-item label="币种">
          <el-select v-model="form.currency" style="width: 100%">
            <el-option label="CNY" value="CNY" />
            <el-option label="USD" value="USD" />
            <el-option label="HKD" value="HKD" />
            <el-option label="EUR" value="EUR" />
          </el-select>
        </el-form-item>
        <el-form-item label="备注">
          <el-input v-model="form.note" type="textarea" :rows="3" placeholder="添加备注..." />
        </el-form-item>
      </el-form>
      <template #footer>
        <div class="dialog-footer">
          <el-button class="cancel-btn" @click="dialogVisible = false">取消</el-button>
          <el-button class="save-btn" type="primary" :loading="saving" @click="handleSubmit"
            >保存资产</el-button
          >
        </div>
      </template>
    </el-dialog>

    <!-- 净值走势图对话框 -->
    <el-dialog
      v-model="historyDialogVisible"
      title="净值/价格历史走势"
      width="680px"
      class="premium-dialog"
      destroy-on-close
    >
      <PriceHistoryChart
        v-if="selectedHistoryAsset"
        :asset-id="selectedHistoryAsset.id"
        :asset-name="selectedHistoryAsset.name"
        :currency="selectedHistoryAsset.currency"
      />
    </el-dialog>

    <!-- 账户管理对话框 -->
    <AccountDialog
      v-model:visible="accountDialogVisible"
      :account="editingAccount"
      @saved="handleAccountSaved"
    />
  </div>
</template>

<script setup lang="ts">
import { ref, reactive, onMounted, onUnmounted, computed, watch, nextTick } from 'vue'
import { useRoute } from 'vue-router'
import { useAsyncTaskProgress } from '@/composables/useAsyncTaskProgress'
import { ElMessage, ElMessageBox } from 'element-plus'
import {
  Edit,
  Delete,
  Plus,
  Refresh,
  TrendCharts,
  Wallet,
  ArrowDown,
  ArrowUp,
} from '@element-plus/icons-vue'
import { assetsApi } from '@/api/assets'
import { accountsApi } from '@/api/accounts'
import { summaryApi } from '@/api/summary'
import { marketApi } from '@/api/market'
import { useCategoryStore } from '@/stores/category'
import type { Asset, Category, Summary, MarketSearchItem, Account } from '@/types'
import { t } from '@/utils/locale'
import PageHeader from '@/components/PageHeader.vue'
import SummaryCard from '@/components/SummaryCard.vue'
import SymbolSelect from '@/components/SymbolSelect.vue'
import PriceHistoryChart from '@/components/PriceHistoryChart.vue'
import AccountDialog from '@/components/AccountDialog.vue'
import { formatCurrency } from '@/utils/format'
import { findCategoryPath, prepareCategoryTree } from '@/utils/category-tree'
import {
  detectSuspiciousUnitCostInput,
  resolveTotalCostBasis,
  type CostInputMode,
} from '@/utils/investment-cost'
import { Icon } from '@iconify/vue'
import { fetchAllPages } from '@/utils/pagination'

const ASSET_TYPE_ICONS: Record<string, string> = {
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

const assets = ref<Asset[]>([])
const categoryTree = ref<Category[]>([])
const assetCategoryOptions = computed(() => prepareCategoryTree(categoryTree.value, 'all'))
const categoryStore = useCategoryStore()
const dialogVisible = ref(false)
const historyDialogVisible = ref(false)
const selectedHistoryAsset = ref<Asset | null>(null)
const editingId = ref<number | null>(null)
const loading = ref(false)
const saving = ref(false)
const syncingAll = ref(false)
const syncingId = ref<number | null>(null)
const formRef = ref()
const summary = ref<Summary>({
  total_assets: 0,
  total_liabilities: 0,
  net_worth: 0,
  category_breakdown: [],
  trend: [],
})

/* 账户维度 */
const accounts = ref<Account[]>([])
const allActiveAccounts = ref<Account[]>([])
const accountPage = ref(1)
const accountPageSize = ref(20)
const accountTotal = ref(0)
const accountDialogVisible = ref(false)
const editingAccount = ref<Account | null>(null)
const expandedGroups = ref<Set<string>>(new Set())
const exchangeRates = ref<Record<string, number>>({})

const totalAssets = computed(() => summary.value.total_assets)
const totalLiabilities = computed(() => Math.abs(summary.value.total_liabilities))
const netWorth = computed(() => summary.value.net_worth)

const hasInvestmentAssets = computed(() => assets.value.some((a) => isInvestmentType(a.asset_type)))

function isInvestmentType(type?: string) {
  return ['stock', 'fund', 'bond', 'crypto'].includes(type ?? '')
}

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
  loading.value = true
  try {
    const pageSize = 500
    const first = await assetsApi.list({ page: 1, page_size: pageSize })
    const collected = [...first.list]
    let page = 2
    while (collected.length < first.total && first.list.length > 0 && page <= 20) {
      const next = await assetsApi.list({ page, page_size: pageSize })
      if (!next.list.length) break
      collected.push(...next.list)
      page++
    }
    assets.value = collected
  } catch (err) {
    console.error('[Assets] loadAssets failed:', err)
  } finally {
    loading.value = false
  }
}

async function loadAccounts() {
  try {
    const res: any = await accountsApi.list({
      include_archived: 1,
      page: accountPage.value,
      page_size: accountPageSize.value,
    })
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
          if (!isUnmounted) allActiveAccounts.value = all
        })
        .catch(() => {})
    }
  } catch (err) {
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
    if (hasAccountId && !known) {
      continue
    }
    const key = known ? known.key : 'ungrouped'
    if (key === 'ungrouped' && accountPage.value > 1) {
      continue
    }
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
  if (expandedGroups.value.has(key)) {
    expandedGroups.value.delete(key)
  } else {
    expandedGroups.value.add(key)
  }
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

function openHistoryChart(asset: any) {
  selectedHistoryAsset.value = asset
  historyDialogVisible.value = true
}

const syncAllTask = useAsyncTaskProgress()

async function handleSyncAll() {
  syncingAll.value = true
  try {
    const res = await syncAllTask.run((opts) => marketApi.syncAll(opts), '正在提交行情同步任务...')
    ElMessage.success(`行情同步完成：成功 ${res.synced_count} 个，失败 ${res.failed_count} 个`)
    await Promise.all([loadAssets(), loadSummary()])
  } catch (err: any) {
    if (syncAllTask.isCancelledError(err)) return
    ElMessage.error(err?.message || '同步行情失败')
  } finally {
    syncingAll.value = false
  }
}

async function handleSyncSingle(asset: any) {
  syncingId.value = asset.id
  try {
    const res = await marketApi.syncSingle(asset.id)
    ElMessage.success(
      `标的 ${res.name || asset.name} 最新净值：${(res.current_price || (res as any).net_value || 0).toFixed(4)}`,
    )
    await Promise.all([loadAssets(), loadSummary()])
  } catch (err: any) {
    ElMessage.error(err?.message || '同步行情失败')
  } finally {
    syncingId.value = null
  }
}

let symbolReqSeq = 0

function handleSymbolSelect(item: MarketSearchItem) {
  const reqId = ++symbolReqSeq
  form.symbol = item.symbol
  form.quote_source = item.source
  if (!form.name || form.name.trim() === '') {
    form.name = item.name
  }
  if (item.currency) {
    form.currency = item.currency
  }
  /* Fetch latest price */
  marketApi
    .getQuote(item.symbol, item.source)
    .then((q) => {
      if (reqId !== symbolReqSeq) return
      if (q && q.current_price > 0) {
        form.net_value = q.current_price
      }
    })
    .catch(() => {})
}

function openDialog(asset?: any) {
  editingId.value = asset?.id ?? null
  const isInv = isInvestmentType(asset?.asset_type)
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
          _catPath: catPath.length ? catPath : asset.category_id ? [Number(asset.category_id)] : [],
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

const form = reactive({
  name: '',
  category_id: null as number | null,
  account_no: '',
  symbol: '',
  quote_source: '',
  current_value: 0,
  currency: 'CNY',
  note: '',
  quantity: 0,
  net_value: 0,
  cost_basis: undefined as number | undefined,
  account_id: null as number | null,
  _catPath: [] as number[],
  _isInvestment: false as boolean,
  _costInputMode: 'total' as CostInputMode,
})

const isInvestment = computed(() => form._isInvestment)
const previewMarketValue = computed(() =>
  Number(((Number(form.quantity) || 0) * (Number(form.net_value) || 0)).toFixed(2)),
)
const previewTotalCost = computed(() =>
  resolveTotalCostBasis({
    mode: form._costInputMode,
    quantity: form.quantity,
    netValue: form.net_value,
    inputValue: form.cost_basis,
  }),
)
const previewUnitCost = computed(() =>
  form.quantity > 0 ? previewTotalCost.value / form.quantity : 0,
)
const previewFloatingPnl = computed(() =>
  Number((previewMarketValue.value - previewTotalCost.value).toFixed(2)),
)
const suspiciousUnitCost = computed(() =>
  detectSuspiciousUnitCostInput({
    mode: form._costInputMode,
    quantity: form.quantity,
    netValue: form.net_value,
    totalCost: form.cost_basis,
  }),
)

function onCostInputModeChange(nextMode: string | number | boolean | undefined) {
  if (nextMode !== 'unit' && nextMode !== 'total') return
  const qty = Number(form.quantity) || 0
  if (qty <= 0 || form.cost_basis == null) return
  if (nextMode === 'unit') {
    form.cost_basis = Number((form.cost_basis / qty).toFixed(4))
  } else {
    form.cost_basis = Number((form.cost_basis * qty).toFixed(2))
  }
}

function convertUnitCostToTotal() {
  if (!suspiciousUnitCost.value.suspicious) return
  form.cost_basis = suspiciousUnitCost.value.suggestedTotalCost
}
const rules = {
  name: [{ required: true, message: '请输入资产名称' }],
  category_id: [{ required: true, message: '请选择分类' }],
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

function onCatChange(val: any) {
  const arr = (val as number[]) ?? []
  const catId = arr[arr.length - 1] ?? null
  form.category_id = catId
  const cat = catId != null ? findCategory(categoryTree.value, catId) : null
  form._isInvestment = isInvestmentType(cat?.asset_type)
}

async function handleSubmit() {
  if (saving.value) return
  await formRef.value.validate(async (valid: boolean) => {
    if (!valid || saving.value) return
    saving.value = true
    try {
      const data: any = {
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

async function handleDelete(asset: any) {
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
  } catch (err: any) {
    ElMessage.error(err?.message || '删除失败')
  }
}

const route = useRoute()
const highlightedTarget = ref<string | null>(null)
let isUnmounted = false
const deepLinkTimers: ReturnType<typeof setTimeout>[] = []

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
        const el = document.getElementById(`asset-row-${assetId}`)
        if (el) {
          el.scrollIntoView({ behavior: 'smooth', block: 'center' })
        }
      }, 100),
    )
    deepLinkTimers.push(
      setTimeout(() => {
        if (isUnmounted) return
        if (highlightedTarget.value === `asset-${assetId}`) {
          highlightedTarget.value = null
        }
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
        const el = document.getElementById(`account-group-${key}`)
        if (el) {
          el.scrollIntoView({ behavior: 'smooth', block: 'center' })
        }
      }, 100),
    )
    deepLinkTimers.push(
      setTimeout(() => {
        if (isUnmounted) return
        if (highlightedTarget.value === key) {
          highlightedTarget.value = null
        }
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
</script>

<style scoped>
.assets-page {
  background-color: var(--mf-background);
  flex: 1;
  height: 100%;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.summary-grid-3 {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 16px;
  flex-shrink: 0;
}

@media (max-width: 640px) {
  .summary-grid-3 {
    grid-template-columns: 1fr;
    gap: 10px;
  }
}

.action-btn {
  border-radius: var(--mf-radius-md);
  font-weight: 500;
  padding: 10px 16px;
  transition: all 0.2s ease;
}

.asset-name-cell {
  display: flex;
  align-items: center;
  gap: 10px;
  min-width: 0;
}

.asset-icon {
  font-size: 20px;
  color: var(--el-color-primary);
  display: flex;
  align-items: center;
  flex-shrink: 0;
}

.asset-name-group {
  display: flex;
  flex-direction: column;
  gap: 2px;
  min-width: 0;
}

.asset-name {
  font-weight: 500;
  color: var(--el-text-color-primary);
}

.asset-symbol-sub {
  display: flex;
  align-items: center;
  gap: 6px;
}

.symbol-tag {
  font-family: monospace;
  font-size: 11px;
}

.last-sync-time {
  font-size: 11px;
  color: var(--el-text-color-secondary);
}

.mono-amount {
  font-family: monospace;
  font-weight: 500;
}

.cny-converted-hint {
  font-size: 11px;
  color: var(--mf-text-muted, #94a3b8);
  font-variant-numeric: tabular-nums;
  margin-top: 2px;
}

.action-buttons {
  display: flex;
  justify-content: center;
  gap: 4px;
}

.investment-hint {
  font-size: 12px;
  color: var(--el-text-color-secondary);
  margin-top: -8px;
  margin-bottom: 14px;
  margin-left: 95px;
}

.cost-warning-alert {
  margin-bottom: 14px;
  margin-left: 95px;
  width: calc(100% - 95px);
}

.asset-summary {
  flex-shrink: 0;
}

.table-container {
  overflow: hidden;
  display: flex;
  flex-direction: column;
  flex: 1;
  min-height: 0;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
  border-radius: var(--mf-radius-lg);
  padding: 16px;
}

.account-list-scroll {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  scrollbar-gutter: stable;
  display: flex;
  flex-direction: column;
}

.pagination-bar {
  display: flex;
  justify-content: flex-end;
  padding-top: 12px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
  flex-shrink: 0;
}
.account-group {
  flex-shrink: 0;
  background: var(--el-bg-color);
  border: 1px solid var(--el-border-color-lighter);
  border-radius: var(--mf-radius-md, 8px);
  overflow: hidden;
  margin-bottom: 12px;
}

.account-group-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 12px 16px;
  cursor: pointer;
  user-select: none;
  background: var(--el-fill-color-lighter);
}

.group-title {
  display: flex;
  align-items: center;
  gap: 10px;
}

.account-avatar {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 36px;
  height: 36px;
  border-radius: 8px;
  background: var(--el-color-primary-light-8);
  color: var(--el-color-primary);
  font-size: 18px;
}

.group-name-wrap {
  display: flex;
  align-items: center;
  gap: 8px;
}

.group-name {
  font-weight: 600;
  font-size: 14px;
  color: var(--el-text-color-primary);
  white-space: nowrap;
  word-break: keep-all;
}

.institution-tag {
  font-size: 11px;
  padding: 1px 8px;
  border-radius: 999px;
  background: var(--mf-primary-light);
  color: var(--el-text-color-secondary);
  border: 1px solid var(--mf-primary-border);
}

.group-meta {
  display: flex;
  align-items: center;
  gap: 14px;
}

.group-count {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}

.group-subtotal {
  font-size: 14px;
  color: var(--el-color-primary);
}

.group-chevron {
  color: var(--el-text-color-secondary);
}

.account-group-body {
  padding: 8px 12px;
  max-height: 420px;
  overflow-y: auto;
  scrollbar-gutter: stable;
}

.asset-row {
  display: grid;
  grid-template-columns: minmax(220px, 1.4fr) 100px minmax(160px, 1fr) 150px;
  align-items: center;
  gap: 12px;
  padding: 10px 8px;
  border-bottom: 1px solid var(--el-border-color-lighter);
}

.asset-row:last-child {
  border-bottom: none;
}

.asset-cat {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}

.asset-sub-meta {
  font-size: 11px;
  color: var(--el-text-color-secondary);
}

.row-actions {
  display: flex;
  gap: 4px;
  justify-content: flex-end;
}

.value-col {
  display: flex;
  flex-direction: column;
  align-items: flex-end;
}

.group-empty {
  padding: 20px;
  text-align: center;
  color: var(--el-text-color-secondary);
  font-size: 13px;
}

.add-account-cta {
  flex-shrink: 0;
  width: 100%;
  margin-top: 4px;
  border-style: dashed;
}

.empty-state {
  flex-shrink: 0;
  text-align: center;
  color: var(--el-text-color-secondary);
  padding: 48px 0;
}

@keyframes entityPulse {
  0% {
    box-shadow: 0 0 0 0 rgba(var(--mf-primary-rgb, 99, 102, 241), 0.6);
  }
  50% {
    box-shadow: 0 0 0 8px rgba(var(--mf-primary-rgb, 99, 102, 241), 0.25);
  }
  100% {
    box-shadow: 0 0 0 0 transparent;
  }
}

.highlight-pulse {
  animation: entityPulse 2s ease-out;
  border-color: var(--mf-primary) !important;
  background: var(--mf-primary-light) !important;
  border-radius: var(--mf-radius-md, 8px);
}

@media (max-width: 768px) {
  .assets-page {
    flex: none;
    height: auto;
    min-height: 100%;
    overflow: visible;
  }
  .table-container {
    flex: none;
    overflow: visible;
  }
  .account-list-scroll {
    flex: none;
    overflow: visible;
  }
  .account-group-body {
    overflow-x: hidden;
  }
  .asset-row {
    grid-template-columns: minmax(0, 1fr) auto;
    grid-template-areas:
      'name value'
      'cat actions';
    gap: 6px 12px;
    align-items: start;
  }
  .asset-name-cell {
    grid-area: name;
    min-width: 0;
  }
  .value-col {
    grid-area: value;
  }
  .asset-cat {
    grid-area: cat;
    align-self: center;
  }
  .row-actions {
    grid-area: actions;
    justify-content: flex-end;
  }
  .header-actions {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
  }
  .header-actions .action-btn {
    padding: 6px 10px;
    font-size: 12px;
  }
  .account-group-header {
    flex-direction: column;
    align-items: flex-start;
    gap: 10px;
  }
  .group-meta {
    width: 100%;
    justify-content: space-between;
  }
}
</style>
