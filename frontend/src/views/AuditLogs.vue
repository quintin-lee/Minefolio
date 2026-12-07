<template>
  <div class="audit-logs-page">
    <!-- 筛选 -->
    <div class="filter-panel">
      <el-form :inline="true" :model="filters" class="premium-filters">
        <el-form-item :label="t('viewsCore.auditLogsAsset')">
          <el-select
            v-model="filters.asset_id"
            :placeholder="t('viewsCore.commonAll')"
            clearable
            class="filter-select"
          >
            <el-option v-for="a in assets" :key="a.id" :label="a.name" :value="String(a.id)" />
          </el-select>
        </el-form-item>
        <el-form-item class="filter-actions">
          <el-button type="primary" class="search-btn" @click="loadData">{{
            t('viewsCore.commonQuery')
          }}</el-button>
          <el-button class="reset-btn" @click="resetFilters">{{
            t('viewsCore.commonReset')
          }}</el-button>
        </el-form-item>
      </el-form>
    </div>

    <!-- 表格 -->
    <div class="table-container">
      <div class="table-scroll-area">
        <el-table
          v-loading="loading && logs.length > 0"
          :data="logs"
          height="100%"
          class="premium-table"
          row-class-name="premium-row"
          header-cell-class-name="premium-header"
        >
          <el-table-column prop="created_at" :label="t('viewsCore.auditLogsTime')" width="170">
            <template #default="{ row }">
              <span class="mono-text">{{ formatDateTime(row.created_at) }}</span>
            </template>
          </el-table-column>
          <el-table-column
            prop="asset_name"
            :label="t('viewsCore.auditLogsAsset')"
            min-width="120"
            show-overflow-tooltip
          >
            <template #default="{ row }">
              <span>{{ row.asset_name || '—' }}</span>
            </template>
          </el-table-column>
          <el-table-column
            prop="delta"
            :label="t('viewsCore.auditLogsDelta')"
            width="140"
            align="right"
          >
            <template #default="{ row }">
              <span
                :class="[
                  'mono-amount',
                  row.delta > 0 ? 'income-text' : row.delta < 0 ? 'expense-text' : 'zero-text',
                ]"
              >
                {{ row.delta > 0 ? '+' : '' }}{{ formatCurrency(row.delta) }}
              </span>
            </template>
          </el-table-column>
          <el-table-column
            prop="balance_after"
            :label="t('viewsCore.auditLogsBalanceAfter')"
            width="140"
            align="right"
          >
            <template #default="{ row }">
              <span class="mono-text mf-amount-mask">{{ formatCurrency(row.balance_after) }}</span>
            </template>
          </el-table-column>
          <el-table-column prop="source_type" :label="t('viewsCore.auditLogsSource')" width="120">
            <template #default="{ row }">
              <el-tag
                :type="sourceTypeTag(row.source_type)"
                effect="light"
                class="type-badge"
                round
              >
                {{ sourceTypeLabel(row.source_type) }}
              </el-tag>
            </template>
          </el-table-column>
          <el-table-column
            prop="source_id"
            :label="t('viewsCore.auditLogsSourceId')"
            width="100"
            align="center"
          >
            <template #default="{ row }">
              <span class="mono-text">{{ row.source_id }}</span>
            </template>
          </el-table-column>
          <el-table-column
            prop="note"
            :label="t('common.note')"
            min-width="150"
            show-overflow-tooltip
          >
            <template #default="{ row }">
              <span class="muted-text">{{ row.note || '—' }}</span>
            </template>
          </el-table-column>
          <template #empty>
            <TableSkeleton v-if="loading" :columns="6" />
            <EmptyState
              v-else
              compact
              icon="ph:clock-counter-clockwise-duotone"
              :title="t('viewsCore.auditLogsEmptyTitle')"
              :description="t('viewsCore.auditLogsEmptyDesc')"
            />
          </template>
        </el-table>
      </div>
      <div v-if="total > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="page"
          v-model:page-size="pageSize"
          :total="total"
          :page-sizes="[10, 20, 50, 100]"
          layout="total, sizes, prev, pager, next, jumper"
          background
          @current-change="loadData"
          @size-change="handleSizeChange"
        />
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted } from 'vue'
import { ElMessage } from 'element-plus'
import { assetLogsApi } from '@/api/asset_logs'
import { assetsApi } from '@/api/assets'
import { formatCurrency } from '@/utils/format'
import EmptyState from '@/components/EmptyState.vue'
import TableSkeleton from '@/components/TableSkeleton.vue'
import type { AssetBalanceLog, Asset } from '@/types'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

const logs = ref<AssetBalanceLog[]>([])
const assets = ref<Asset[]>([])
const filters = ref({ asset_id: '' as string })
const loading = ref(false)
const page = ref(1)
const pageSize = ref(20)
const total = ref(0)

const sourceTypeMap: Record<
  string,
  { labelKey: string; tag: 'success' | 'warning' | 'info' | 'danger' }
> = {
  daily_expense: { labelKey: 'viewsCore.auditLogsSources.daily_expense', tag: 'danger' },
  transaction: { labelKey: 'viewsCore.auditLogsSources.transaction', tag: 'info' },
  manual_adjust: { labelKey: 'viewsCore.auditLogsSources.manual_adjust', tag: 'warning' },
  transfer: { labelKey: 'viewsCore.auditLogsSources.transfer', tag: 'success' },
}

function sourceTypeLabel(srcType: string) {
  const entry = sourceTypeMap[srcType]
  return entry ? t(entry.labelKey) : srcType
}
function sourceTypeTag(srcType: string): 'success' | 'warning' | 'info' | 'danger' {
  return sourceTypeMap[srcType]?.tag || 'info'
}
function formatDateTime(s: string) {
  return s ? s.replace('T', ' ').slice(0, 16) : '—'
}

let loadReqSeq = 0

async function loadData() {
  const reqId = ++loadReqSeq
  loading.value = true
  try {
    const params: NonNullable<Parameters<typeof assetLogsApi.list>[0]> = {
      page: page.value,
      page_size: pageSize.value,
    }
    if (filters.value.asset_id) params.asset_id = filters.value.asset_id
    const res = await assetLogsApi.list(params)
    if (reqId !== loadReqSeq) return
    logs.value = res.list
    total.value = res.total
  } catch (e) {
    if (reqId === loadReqSeq) {
      console.error('[AuditLogs] loadData failed:', e)
      ElMessage.error(t('viewsCore.auditLogsLoadFailed'))
    }
  } finally {
    if (reqId === loadReqSeq) {
      loading.value = false
    }
  }
}

function handleSizeChange() {
  page.value = 1
  loadData()
}

function resetFilters() {
  filters.value = { asset_id: '' }
  page.value = 1
  loadData()
}

onMounted(async () => {
  try {
    const [assetRes] = await Promise.allSettled([assetsApi.list({ page_size: 500 }), loadData()])
    if (assetRes.status === 'fulfilled') {
      assets.value = assetRes.value.list
    }
  } catch (e) {
    console.error('[AuditLogs] onMounted failed:', e)
  }
})
</script>

<style scoped>
.audit-logs-page {
  background-color: var(--mf-background);
  height: 100%;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.filter-panel {
  flex-shrink: 0;
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 20px 24px;
  margin-bottom: 0;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
}

.premium-filters {
  display: flex;
  flex-wrap: wrap;
  gap: 16px;
  align-items: center;
}

.premium-filters :deep(.el-form-item) {
  margin-bottom: 0;
}

.filter-select {
  width: 170px;
}

.filter-actions {
  margin-left: auto;
}

.search-btn,
.reset-btn {
  border-radius: var(--mf-radius-md);
}

.table-container {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 16px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
  overflow: hidden;
  display: flex;
  flex-direction: column;
  flex: 1;
  min-height: 0;
}

.table-scroll-area {
  flex: 1;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
}

.table-container :deep(.el-table) {
  height: 100%;

  flex: 1;
  min-height: 0;
}

.table-container :deep(.el-table__body-wrapper) {
  overflow-y: auto;
}

.premium-table {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-primary-light);
}

.pagination-bar {
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
  padding-top: 12px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
}

:deep(.premium-header th) {
  background-color: var(--mf-primary-light) !important;
  color: var(--mf-text-muted) !important;
  font-weight: 600;
  text-transform: uppercase;
  font-size: 12px;
  letter-spacing: 0.5px;
  padding: 12px 0;
  border-bottom: 1px solid var(--mf-border) !important;
}

:deep(.premium-row) {
  transition: all 0.2s ease;
}

:deep(.premium-row td) {
  border-bottom: 1px solid var(--mf-border);
  padding: 16px 0;
  color: var(--mf-text-main);
}

:deep(.premium-row:hover > td) {
  background-color: var(--mf-primary-light) !important;
}

.mono-text {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  color: var(--mf-text-muted);
}

.mono-amount {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-weight: 600;
  font-size: 15px;
}

.type-badge {
  font-weight: 600;
  padding: 4px 12px;
  border-radius: 12px;
}

.muted-text {
  color: var(--mf-text-muted);
}

@media (max-width: 768px) {
  .audit-logs-page {
    height: auto;
    overflow: visible;
  }

  .filter-panel {
    position: sticky;
    top: 0;
    z-index: var(--mf-z-header, 20);
    background: var(--mf-surface);
    backdrop-filter: blur(12px);
  }

  .table-container {
    flex: none;
    overflow: visible;
  }

  .table-scroll-area {
    flex: none;
    overflow: visible;
  }

  .table-container :deep(.el-table),
  .table-container :deep(.el-table__inner-wrapper) {
    height: auto !important;
  }
}
</style>
