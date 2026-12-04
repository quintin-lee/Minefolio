<template>
  <div class="reconcile-table-wrap">
    <div class="reconcile-toolbar">
      <div class="filter-pills">
        <button
          type="button"
          class="filter-pill"
          data-testid="filter-all"
          :class="{ active: filterMode === 'all' }"
          @click="filterMode = 'all'"
        >
          全部 ({{ items.length }})
        </button>
        <button
          type="button"
          class="filter-pill"
          data-testid="filter-changed"
          :class="{ active: filterMode === 'changed' }"
          @click="filterMode = 'changed'"
        >
          有变动 ({{ changedCount }})
        </button>
        <button
          type="button"
          class="filter-pill"
          data-testid="filter-review"
          :class="{ active: filterMode === 'review' }"
          @click="filterMode = 'review'"
        >
          需核对 ({{ reviewCount }})
        </button>
      </div>
      <div class="selection-summary">
        已勾选 <b>{{ selectedCount }}</b> / {{ items.length }} 项
      </div>
    </div>

    <div v-if="filteredItems.length === 0" class="empty-filter">
      <el-empty description="当前筛选条件下无持仓条目" :image-size="64" />
    </div>

    <!-- 桌面端表格视图 -->
    <el-table
      v-else-if="!isMobile"
      :data="filteredItems"
      size="small"
      max-height="420"
      class="reconcile-table"
      row-key="index"
    >
      <el-table-column width="46" align="center">
        <template #default="{ row }">
          <input
            type="checkbox"
            class="row-checkbox"
            :data-testid="`select-row-${row.index}`"
            :checked="row.selected"
            :disabled="row.action === 'unchanged'"
            @change="
              updateField(row.index, 'selected', ($event.target as HTMLInputElement).checked)
            "
          />
        </template>
      </el-table-column>

      <el-table-column label="标的 / 代码" min-width="210">
        <template #default="{ row }">
          <div class="asset-cell">
            <input
              type="text"
              class="inline-input name-input"
              :value="row.raw_name"
              @input="updateField(row.index, 'raw_name', ($event.target as HTMLInputElement).value)"
            />
            <div v-if="isInvestment(row.asset_type)" class="symbol-row">
              <select
                v-if="row.candidates.length > 0"
                class="inline-select symbol-select"
                :data-testid="`candidate-select-${row.index}`"
                :value="row.symbol"
                @change="onSelectCandidate(row.index, ($event.target as HTMLSelectElement).value)"
              >
                <option v-if="!hasCandidate(asItem(row), row.symbol)" :value="row.symbol">
                  {{ row.symbol || '选择代码' }}
                </option>
                <option v-for="c in row.candidates" :key="c.symbol" :value="c.symbol">
                  {{ c.symbol }} · {{ c.name }}
                </option>
              </select>
              <input
                v-else
                type="text"
                class="inline-input symbol-input"
                placeholder="代码"
                :value="row.symbol"
                @input="updateField(row.index, 'symbol', ($event.target as HTMLInputElement).value)"
              />
              <button
                type="button"
                class="search-btn"
                title="搜索标准行情代码"
                @click="openSearch(asItem(row))"
              >
                搜索
              </button>
            </div>
          </div>
        </template>
      </el-table-column>

      <el-table-column label="状态 / 动作" width="145">
        <template #default="{ row }">
          <div class="badge-stack">
            <span :class="['status-badge', `status-${row.verify_status}`]">
              {{ verifyLabel(row.verify_status) }}
            </span>
            <span class="action-tag">{{ actionLabel(row.action) }}</span>
            <span
              v-if="row.derived_fields.length > 0"
              class="warn-chip"
              title="由最新净值或收益反推"
            >
              反推
            </span>
            <span
              v-if="row.cost_fallback_warn"
              class="warn-chip"
              title="增量成本<=0（如红利再投），校准单价已回落为净值"
            >
              单价回落
            </span>
            <span
              v-if="row.cost_drift_readonly_warn"
              class="warn-chip"
              title="已有历史交易记录，为保证账本重建一致，仅更新净值不覆写成本"
            >
              成本只读
            </span>
          </div>
        </template>
      </el-table-column>

      <el-table-column label="分类" width="135">
        <template #default="{ row }">
          <select
            class="inline-select"
            :value="row.category_id"
            @change="
              updateField(
                row.index,
                'category_id',
                Number(($event.target as HTMLSelectElement).value),
              )
            "
          >
            <option :value="0">未分类</option>
            <option v-for="cat in categories" :key="cat.id" :value="cat.id">
              {{ cat.name }}
            </option>
          </select>
        </template>
      </el-table-column>

      <el-table-column label="目标份额" width="120" align="right">
        <template #default="{ row }">
          <div v-if="isInvestment(row.asset_type)" class="num-col">
            <input
              type="text"
              class="inline-input num-input"
              :data-testid="`qty-input-${row.index}`"
              :value="row.target_quantity"
              @input="
                updateField(row.index, 'target_quantity', ($event.target as HTMLInputElement).value)
              "
            />
            <span v-if="row.matched_asset_id > 0" class="diff-hint">
              原 {{ row.current_quantity }} (Δ{{ row.delta_quantity }})
            </span>
          </div>
          <span v-else class="muted">—</span>
        </template>
      </el-table-column>

      <el-table-column label="目标成本" width="120" align="right">
        <template #default="{ row }">
          <div v-if="isInvestment(row.asset_type)" class="num-col">
            <input
              type="text"
              class="inline-input num-input"
              :value="row.target_cost_basis"
              @input="
                updateField(
                  row.index,
                  'target_cost_basis',
                  ($event.target as HTMLInputElement).value,
                )
              "
            />
            <span v-if="row.matched_asset_id > 0" class="diff-hint">
              原 {{ row.current_cost_basis }}
            </span>
          </div>
          <span v-else class="muted">—</span>
        </template>
      </el-table-column>

      <el-table-column label="市值 / 净值" width="130" align="right">
        <template #default="{ row }">
          <div class="num-col">
            <input
              type="text"
              class="inline-input num-input"
              :value="row.target_market_value"
              @input="
                updateField(
                  row.index,
                  'target_market_value',
                  ($event.target as HTMLInputElement).value,
                )
              "
            />
            <span
              v-if="isInvestment(row.asset_type) && Number(row.latest_nav) > 0"
              class="diff-hint"
            >
              净值 {{ row.latest_nav }}
            </span>
          </div>
        </template>
      </el-table-column>
    </el-table>

    <!-- 移动端卡片视图 -->
    <div v-else class="mobile-cards">
      <div v-for="row in filteredItems" :key="row.index" class="mobile-item-card">
        <div class="card-head">
          <label class="card-check">
            <input
              type="checkbox"
              :checked="row.selected"
              :disabled="row.action === 'unchanged'"
              @change="
                updateField(row.index, 'selected', ($event.target as HTMLInputElement).checked)
              "
            />
            <span class="card-title">{{ row.raw_name }}</span>
          </label>
          <span :class="['status-badge', `status-${row.verify_status}`]">
            {{ verifyLabel(row.verify_status) }}
          </span>
        </div>
        <div class="card-meta">
          <span class="action-tag">{{ actionLabel(row.action) }}</span>
          <span v-if="row.symbol" class="muted">{{ row.symbol }}</span>
          <button
            v-if="isInvestment(row.asset_type)"
            type="button"
            class="search-btn"
            @click="openSearch(row)"
          >
            改代码
          </button>
        </div>
        <div class="card-fields">
          <label v-if="isInvestment(row.asset_type)" class="field-box">
            <span>份额</span>
            <input
              type="text"
              class="inline-input"
              :value="row.target_quantity"
              @input="
                updateField(row.index, 'target_quantity', ($event.target as HTMLInputElement).value)
              "
            />
          </label>
          <label v-if="isInvestment(row.asset_type)" class="field-box">
            <span>成本</span>
            <input
              type="text"
              class="inline-input"
              :value="row.target_cost_basis"
              @input="
                updateField(
                  row.index,
                  'target_cost_basis',
                  ($event.target as HTMLInputElement).value,
                )
              "
            />
          </label>
          <label class="field-box">
            <span>市值</span>
            <input
              type="text"
              class="inline-input"
              :value="row.target_market_value"
              @input="
                updateField(
                  row.index,
                  'target_market_value',
                  ($event.target as HTMLInputElement).value,
                )
              "
            />
          </label>
        </div>
      </div>
    </div>

    <!-- 在线行情代码补选弹窗 -->
    <el-dialog
      v-model="searchDialogOpen"
      title="搜索并绑定标准行情代码"
      width="440px"
      append-to-body
    >
      <div class="search-box">
        <el-input
          v-model="searchKeyword"
          placeholder="输入基金代码、股票代码或名称"
          clearable
          @keyup.enter="runMarketSearch"
        >
          <template #append>
            <el-button :loading="searching" @click="runMarketSearch">搜索</el-button>
          </template>
        </el-input>
      </div>
      <div class="search-results">
        <div
          v-for="cand in searchResults"
          :key="`${cand.source}-${cand.symbol}`"
          class="search-result-row"
          @click="applySearchResult(cand)"
        >
          <div>
            <b>{{ cand.symbol }}</b> · {{ cand.name }}
          </div>
          <span class="muted">{{ cand.market_desc || cand.source }}</span>
        </div>
        <div v-if="!searching && searchResults.length === 0" class="muted" style="padding: 12px 0">
          暂无匹配结果
        </div>
      </div>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { marketApi } from '@/api/market'
import type { HoldingImportAction, HoldingScanItem, HoldingVerifyStatus } from '@/api/holdingImport'
import type { Category, MarketSearchItem } from '@/types'

const props = withDefaults(
  defineProps<{
    items: HoldingScanItem[]
    categories: Category[]
    isMobile?: boolean
  }>(),
  { isMobile: false },
)

const emit = defineEmits<{
  'update:items': [items: HoldingScanItem[]]
}>()

const filterMode = ref<'all' | 'changed' | 'review'>('all')
const searchDialogOpen = ref(false)
const searchTargetIdx = ref<number | null>(null)
const searchKeyword = ref('')
const searching = ref(false)
const searchResults = ref<MarketSearchItem[]>([])

const isInvestment = (t: string) => t === 'fund' || t === 'stock' || t === 'bond' || t === 'crypto'

const changedCount = computed(() => props.items.filter((x) => x.action !== 'unchanged').length)
const reviewCount = computed(
  () =>
    props.items.filter(
      (x) => x.verify_status === 'mismatch' || x.verify_status === 'warn' || x.needs_symbol_confirm,
    ).length,
)
const selectedCount = computed(() => props.items.filter((x) => x.selected).length)

const filteredItems = computed(() => {
  if (filterMode.value === 'changed') {
    return props.items.filter((x) => x.action !== 'unchanged')
  }
  if (filterMode.value === 'review') {
    return props.items.filter(
      (x) => x.verify_status === 'mismatch' || x.verify_status === 'warn' || x.needs_symbol_confirm,
    )
  }
  return props.items
})

function asItem(row: unknown): HoldingScanItem {
  return row as HoldingScanItem
}

function hasCandidate(row: HoldingScanItem, sym: string) {
  return row.candidates.some((c) => c.symbol === sym)
}

function updateField<K extends keyof HoldingScanItem>(
  index: number,
  key: K,
  value: HoldingScanItem[K],
) {
  const next = props.items.map((it) => (it.index === index ? { ...it, [key]: value } : it))
  emit('update:items', next)
}

function onSelectCandidate(index: number, sym: string) {
  const item = props.items.find((x) => x.index === index)
  if (!item) return
  const cand = item.candidates.find((c) => c.symbol === sym)
  const next = props.items.map((it) =>
    it.index === index
      ? {
          ...it,
          symbol: sym,
          quote_source: cand?.source ?? it.quote_source,
          needs_symbol_confirm: false,
        }
      : it,
  )
  emit('update:items', next)
}

function openSearch(row: HoldingScanItem) {
  searchTargetIdx.value = row.index
  searchKeyword.value = row.symbol || row.raw_name
  searchResults.value = []
  searchDialogOpen.value = true
  void runMarketSearch()
}

async function runMarketSearch() {
  const kw = searchKeyword.value.trim()
  if (!kw) return
  searching.value = true
  try {
    const res = await marketApi.search(kw)
    searchResults.value = Array.isArray(res) ? res : []
  } catch {
    searchResults.value = []
  } finally {
    searching.value = false
  }
}

async function applySearchResult(cand: MarketSearchItem) {
  const idx = searchTargetIdx.value
  if (idx == null) return
  let navStr: string | null = null
  try {
    const q = await marketApi.getQuote(cand.symbol, cand.source)
    if (q && q.current_price > 0) {
      navStr = q.current_price.toFixed(4)
    }
  } catch {
    // ignore quote fallback
  }
  const next = props.items.map((it) =>
    it.index === idx
      ? {
          ...it,
          symbol: cand.symbol,
          quote_source: cand.source,
          latest_nav: navStr ?? it.latest_nav,
          needs_symbol_confirm: false,
        }
      : it,
  )
  emit('update:items', next)
  searchDialogOpen.value = false
}

function verifyLabel(st: HoldingVerifyStatus) {
  const m: Record<HoldingVerifyStatus, string> = {
    ok: '验算通过',
    warn: '估算偏差',
    mismatch: '偏差>5%',
    unverified: '未验算',
  }
  return m[st] ?? st
}

function actionLabel(act: HoldingImportAction) {
  const m: Record<HoldingImportAction, string> = {
    create_investment: '新建持仓',
    reconcile_buy: '加仓校准',
    reconcile_sell: '减仓校准',
    update_cost_or_nav_only: '更新净值/成本',
    create_cash: '新建现金/理财',
    update_value: '更新余额',
    unchanged: '无变化',
    skip: '跳过',
  }
  return m[act] ?? act
}
</script>

<style scoped>
.reconcile-toolbar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 10px;
  gap: 8px;
  flex-wrap: wrap;
}
.filter-pills {
  display: flex;
  gap: 6px;
}
.filter-pill {
  border: 1px solid var(--el-border-color);
  background: var(--el-bg-color);
  border-radius: 999px;
  padding: 4px 12px;
  font-size: 12px;
  cursor: pointer;
}
.filter-pill.active {
  background: var(--el-color-primary-light-9);
  border-color: var(--el-color-primary);
  color: var(--el-color-primary);
  font-weight: 600;
}
.selection-summary {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}
.asset-cell {
  display: flex;
  flex-direction: column;
  gap: 4px;
}
.symbol-row {
  display: flex;
  gap: 4px;
  align-items: center;
}
.inline-input,
.inline-select {
  border: 1px solid var(--el-border-color);
  border-radius: 4px;
  padding: 3px 6px;
  font-size: 12px;
  background: var(--el-bg-color);
  color: var(--el-text-color-primary);
  width: 100%;
}
.num-input {
  text-align: right;
  font-variant-numeric: tabular-nums;
}
.search-btn {
  border: 1px solid var(--el-border-color);
  background: transparent;
  border-radius: 4px;
  padding: 2px 6px;
  font-size: 11px;
  cursor: pointer;
  white-space: nowrap;
}
.badge-stack {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
}
.status-badge,
.action-tag,
.warn-chip {
  font-size: 11px;
  padding: 1px 6px;
  border-radius: 4px;
}
.status-ok {
  background: var(--mf-success-light);
  color: var(--mf-success);
}
.status-warn {
  background: var(--mf-warning-light);
  color: var(--mf-warning);
}
.status-mismatch {
  background: var(--mf-danger-light);
  color: var(--mf-danger);
  font-weight: 600;
}
.status-unverified {
  background: var(--el-fill-color);
  color: var(--el-text-color-secondary);
}
.action-tag {
  background: var(--el-color-primary-light-9);
  color: var(--el-color-primary);
}
.warn-chip {
  background: var(--mf-warning-light);
  color: var(--mf-warning);
}
.num-col {
  display: flex;
  flex-direction: column;
  align-items: flex-end;
  gap: 2px;
}
.diff-hint,
.muted {
  font-size: 11px;
  color: var(--el-text-color-secondary);
}
.mobile-cards {
  display: flex;
  flex-direction: column;
  gap: 10px;
  max-height: 55vh;
  overflow-y: auto;
}
.mobile-item-card {
  border: 1px solid var(--el-border-color);
  border-radius: 8px;
  padding: 10px;
  display: flex;
  flex-direction: column;
  gap: 8px;
}
.card-head {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
}
.card-check {
  display: flex;
  align-items: center;
  gap: 6px;
  font-weight: 600;
}
.card-meta {
  display: flex;
  gap: 6px;
  align-items: center;
}
.card-fields {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 6px;
}
.field-box {
  display: flex;
  flex-direction: column;
  gap: 2px;
  font-size: 11px;
}
.search-results {
  margin-top: 10px;
  max-height: 260px;
  overflow-y: auto;
}
.search-result-row {
  display: flex;
  justify-content: space-between;
  padding: 8px;
  border-bottom: 1px solid var(--el-border-color-lighter);
  cursor: pointer;
}
.search-result-row:hover {
  background: var(--el-fill-color-light);
}
</style>
