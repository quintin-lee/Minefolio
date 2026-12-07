<template>
  <div class="scheduler-page">
    <!-- Header Banner -->
    <PageHeader :subtitle="t('viewsPortfolio.scheduler.subtitle')">
      <template #actions>
        <el-button plain @click="openChannelDialog">
          <Icon icon="ph:wechat-logo-duotone" class="btn-icon wechat-btn-icon" />
          {{ t('viewsPortfolio.scheduler.wechatChannelBtn') }}
        </el-button>

        <el-button plain :loading="refreshing" @click="refreshAll">
          <Icon icon="ph:arrows-clockwise" class="btn-icon" />
          {{ t('viewsPortfolio.scheduler.refreshBtn') }}
        </el-button>

        <el-button type="primary" @click="openCreateJob">
          <Icon icon="ph:plus-bold" class="btn-icon" />
          {{ t('viewsPortfolio.scheduler.createJobBtn') }}
        </el-button>
      </template>
    </PageHeader>

    <!-- Dashboard Metric Cards -->
    <SchedulerStatusCards
      :dashboard="dashboard"
      :push-channel-tag-type="pushChannelTagType"
      :push-channel-tag-label="pushChannelTagLabel"
      @open-channel="openChannelDialog"
    />

    <!-- Filter Toolbar -->
    <SchedulerFilterToolbar
      v-model:search-query="searchQuery"
      v-model:selected-type="selectedType"
      v-model:enabled-only="enabledOnly"
      :jobs-total="jobsTotal"
      :builtin-jobs-count="builtinJobsCount"
      :custom-jobs-count="customJobsCount"
      :enabled-jobs-count="enabledJobsCount"
    />

    <!-- Tasks Table -->
    <div v-loading="loading && filteredJobs.length > 0" class="table-container">
      <TableSkeleton v-if="loading && filteredJobs.length === 0" :columns="6" />
      <div v-else-if="filteredJobs.length > 0" class="table-scroll-x">
        <el-table
          :data="filteredJobs"
          class="premium-table jobs-table"
          row-class-name="premium-row"
          header-cell-class-name="premium-header"
        >
          <el-table-column
            :label="t('viewsPortfolio.scheduler.colJobName')"
            :min-width="isNarrowTable ? 200 : 230"
          >
            <template #default="{ row }">
              <div class="job-name-cell">
                <div
                  class="job-icon-wrap"
                  :class="row.is_builtin ? 'system_builtin' : row.job_type"
                >
                  <Icon
                    :icon="
                      row.is_builtin
                        ? 'ph:gear-duotone'
                        : row.job_type === 'ai_prompt'
                          ? 'ph:sparkle-bold'
                          : 'ph:chart-line-up-bold'
                    "
                    class="job-type-icon"
                  />
                </div>
                <div class="job-name-info">
                  <div class="job-title-row">
                    <span class="job-name" :title="row.name">{{ row.name }}</span>
                    <el-tag
                      v-if="row.is_builtin"
                      size="small"
                      type="info"
                      effect="plain"
                      class="job-type-tag builtin-badge"
                    >
                      <Icon icon="ph:shield-check-bold" class="badge-icon" />
                      {{ t('viewsPortfolio.scheduler.builtinBadge') }}
                    </el-tag>
                    <el-tag
                      v-else
                      size="small"
                      :type="row.job_type === 'ai_prompt' ? 'primary' : 'warning'"
                      effect="plain"
                      class="job-type-tag"
                    >
                      {{
                        row.job_type === 'ai_prompt'
                          ? t('viewsPortfolio.scheduler.typeAiReport')
                          : t('viewsPortfolio.scheduler.typeStructuredReport')
                      }}
                    </el-tag>
                  </div>
                  <div v-if="row.description" class="job-desc" :title="row.description">
                    {{ row.description }}
                  </div>
                </div>
              </div>
            </template>
          </el-table-column>

          <el-table-column :label="t('viewsPortfolio.scheduler.colTrigger')" min-width="135">
            <template #default="{ row }">
              <div class="trigger-cell">
                <div class="trigger-main">
                  <Icon
                    :icon="row.trigger_type === 'cron' ? 'ph:clock-bold' : 'ph:lightning-bold'"
                    class="trigger-icon"
                  />
                  <span class="trigger-text">{{ formatTriggerConfig(asJob(row)) }}</span>
                </div>
                <div v-if="row.trigger_type === 'cron'" class="cron-sub tabular-nums">
                  {{ parseCronExpr(row.trigger_config) }}
                </div>
              </div>
            </template>
          </el-table-column>

          <el-table-column
            v-if="!isCompactTable"
            :label="t('viewsPortfolio.scheduler.colChannel')"
            width="110"
          >
            <template #default="{ row }">
              <el-tag size="small" :type="getDeliveryTagType(row.delivery_channel)" effect="light">
                {{ formatDeliveryChannel(row.delivery_channel) }}
              </el-tag>
            </template>
          </el-table-column>

          <el-table-column
            v-if="!isNarrowTable"
            :label="t('viewsPortfolio.scheduler.colLastRun')"
            width="136"
          >
            <template #default="{ row }">
              <div v-if="row.last_run_at" class="last-run-cell">
                <div class="last-run-status-row">
                  <el-tag
                    v-if="row.last_run_status === 'running'"
                    size="small"
                    type="primary"
                    effect="light"
                    class="running-tag"
                  >
                    <Icon icon="ph:spinner-gap-bold" class="spin-icon" />
                    {{ t('viewsPortfolio.scheduler.statusRunning') }}
                  </el-tag>
                  <el-tag
                    v-else-if="row.last_run_status === 'success'"
                    size="small"
                    type="success"
                    effect="plain"
                  >
                    {{ t('viewsPortfolio.scheduler.statusSuccess') }}
                  </el-tag>
                  <el-tag
                    v-else-if="row.last_run_status === 'failed'"
                    size="small"
                    type="danger"
                    effect="plain"
                  >
                    {{ t('viewsPortfolio.scheduler.statusFailed') }}
                  </el-tag>
                  <el-tag v-else size="small" type="info" effect="plain">
                    {{ row.last_run_status }}
                  </el-tag>
                  <span v-if="row.last_run_duration_ms" class="duration-hint tabular-nums">
                    {{ row.last_run_duration_ms }}ms
                  </span>
                </div>
                <div class="last-run-time tabular-nums">{{ row.last_run_at }}</div>
              </div>
              <span v-else class="text-placeholder">{{
                t('viewsPortfolio.scheduler.statusNeverRun')
              }}</span>
            </template>
          </el-table-column>

          <el-table-column
            v-if="!isCompactTable"
            :label="t('viewsPortfolio.scheduler.colNextRun')"
            min-width="145"
          >
            <template #default="{ row }">
              <span v-if="row.enabled && row.next_run_at" class="next-run-time tabular-nums">
                {{ row.next_run_at }}
              </span>
              <span v-else-if="!row.enabled" class="text-placeholder">{{
                t('viewsPortfolio.scheduler.statusPaused')
              }}</span>
              <span v-else class="text-placeholder">{{
                t('viewsPortfolio.scheduler.statusPending')
              }}</span>
            </template>
          </el-table-column>

          <el-table-column
            :label="t('viewsPortfolio.scheduler.colStatus')"
            width="68"
            align="center"
          >
            <template #default="{ row }">
              <el-tooltip
                :content="t('viewsPortfolio.scheduler.builtinToggleTooltip')"
                :disabled="canOperateJob(asJob(row))"
                placement="top"
              >
                <span style="display: inline-flex">
                  <el-switch
                    :model-value="Boolean(row.enabled)"
                    :loading="togglingIds.has(row.id)"
                    :disabled="!canOperateJob(asJob(row))"
                    @change="
                      (val: string | number | boolean) => handleToggle(asJob(row), Boolean(val))
                    "
                  />
                </span>
              </el-tooltip>
            </template>
          </el-table-column>

          <el-table-column
            :label="t('viewsPortfolio.scheduler.colActions')"
            width="200"
            fixed="right"
          >
            <template #default="{ row }">
              <div class="row-actions">
                <el-tooltip
                  :content="t('viewsPortfolio.scheduler.builtinRunTooltip')"
                  :disabled="canOperateJob(asJob(row))"
                  placement="top"
                >
                  <span class="action-trigger">
                    <el-button
                      type="primary"
                      link
                      size="small"
                      :loading="runningIds.has(row.id)"
                      :disabled="!canOperateJob(asJob(row))"
                      @click="handleRunNow(asJob(row))"
                    >
                      {{ t('viewsPortfolio.scheduler.runNowBtn') }}
                    </el-button>
                  </span>
                </el-tooltip>
                <el-button type="info" link size="small" @click="openLogs(asJob(row))">
                  {{ t('viewsPortfolio.scheduler.logsBtn') }}
                </el-button>
                <el-tooltip
                  :content="t('viewsPortfolio.scheduler.builtinEditTooltip')"
                  :disabled="canOperateJob(asJob(row))"
                  placement="top"
                >
                  <span class="action-trigger">
                    <el-button
                      type="primary"
                      link
                      size="small"
                      :disabled="!canOperateJob(asJob(row))"
                      @click="openEditJob(asJob(row))"
                    >
                      {{ t('viewsPortfolio.scheduler.editBtn') }}
                    </el-button>
                  </span>
                </el-tooltip>
                <el-button
                  v-if="canDeleteJob(asJob(row))"
                  type="danger"
                  link
                  size="small"
                  :loading="deletingIds.has(row.id)"
                  @click="handleDelete(asJob(row))"
                >
                  {{ t('viewsPortfolio.scheduler.deleteBtn') }}
                </el-button>
              </div>
            </template>
          </el-table-column>
        </el-table>
      </div>

      <EmptyState
        v-else-if="!loading"
        icon="ph:clock-duotone"
        :title="t('viewsPortfolio.scheduler.emptyTitle')"
        :description="t('viewsPortfolio.scheduler.emptyDesc')"
      >
        <el-button type="primary" plain @click="openCreateJob">{{
          t('viewsPortfolio.scheduler.createFirstBtn')
        }}</el-button>
      </EmptyState>

      <!-- Pagination -->
      <div v-if="jobsTotal > 0" class="table-pagination">
        <el-pagination
          v-model:current-page="currentPage"
          v-model:page-size="pageSize"
          :total="jobsTotal"
          :page-sizes="[10, 20, 50]"
          layout="total, sizes, prev, pager, next"
          background
          size="small"
          @current-change="fetchJobs"
          @size-change="handlePageSizeChange"
        />
      </div>
    </div>

    <!-- Sub Dialogs and Drawer -->
    <ChannelConfigDialog ref="channelDialogRef" @saved="fetchDashboard" />
    <JobDialog ref="jobDialogRef" @saved="refreshAll" />
    <JobLogDrawer ref="logDrawerRef" />
  </div>
</template>

<script setup lang="ts">
import { ref, onMounted, onBeforeUnmount } from 'vue'
import { Icon } from '@iconify/vue'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import TableSkeleton from '@/components/TableSkeleton.vue'
import SchedulerStatusCards from '@/components/scheduler/SchedulerStatusCards.vue'
import SchedulerFilterToolbar from '@/components/scheduler/SchedulerFilterToolbar.vue'
import ChannelConfigDialog from '@/components/scheduler/ChannelConfigDialog.vue'
import JobDialog from '@/components/scheduler/JobDialog.vue'
import JobLogDrawer from '@/components/scheduler/JobLogDrawer.vue'
import {
  useSchedulerPage,
  formatTriggerConfig,
  parseCronExpr,
  formatDeliveryChannel,
  getDeliveryTagType,
} from '@/composables/useSchedulerPage'
import { useI18n } from '@/composables/useI18n'
import type { ScheduledJob } from '@/types'

const { t } = useI18n()
const asJob = (row: unknown): ScheduledJob => row as ScheduledJob

const COMPACT_TABLE_QUERY = '(max-width: 1360px)'
const NARROW_TABLE_QUERY = '(max-width: 900px)'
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

onMounted(() => {
  if (typeof window !== 'undefined' && typeof window.matchMedia === 'function') {
    compactMediaQuery = window.matchMedia(COMPACT_TABLE_QUERY)
    isCompactTable.value = compactMediaQuery.matches
    compactMediaQuery.addEventListener?.('change', handleCompactTableChange)

    narrowMediaQuery = window.matchMedia(NARROW_TABLE_QUERY)
    isNarrowTable.value = narrowMediaQuery.matches
    narrowMediaQuery.addEventListener?.('change', handleNarrowTableChange)
  }
})

onBeforeUnmount(() => {
  compactMediaQuery?.removeEventListener?.('change', handleCompactTableChange)
  compactMediaQuery = null
  narrowMediaQuery?.removeEventListener?.('change', handleNarrowTableChange)
  narrowMediaQuery = null
})

const {
  loading,
  refreshing,
  canOperateJob,
  canDeleteJob,
  dashboard,
  searchQuery,
  selectedType,
  enabledOnly,
  currentPage,
  pageSize,
  jobsTotal,
  togglingIds,
  runningIds,
  deletingIds,
  channelDialogRef,
  jobDialogRef,
  logDrawerRef,
  pushChannelTagType,
  pushChannelTagLabel,
  filteredJobs,
  enabledJobsCount,
  builtinJobsCount,
  customJobsCount,
  fetchDashboard,
  fetchJobs,
  handlePageSizeChange,
  refreshAll,
  openChannelDialog,
  openCreateJob,
  openEditJob,
  openLogs,
  handleToggle,
  handleRunNow,
  handleDelete,
} = useSchedulerPage()

defineExpose({ fetchDashboard })
</script>

<style scoped>
.scheduler-page {
  min-height: 100%;
  min-width: 0;
  max-width: 100%;
  padding: 0;
  display: flex;
  flex-direction: column;
  gap: 14px;
}

.btn-icon {
  margin-right: 4px;
}

.wechat-btn-icon {
  color: var(--mf-success);
}

/* Table */
.table-container {
  display: flex;
  flex-direction: column;
  min-width: 0;
  max-width: 100%;
  overflow: visible;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  padding: 14px;
}

.table-scroll-x {
  overflow-x: auto;
  width: 100%;
}

.table-container .empty-state {
  flex: 1;
  display: flex;
  flex-direction: column;
  justify-content: center;
}

.premium-table {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-primary-light);
}

:deep(.premium-header th) {
  background-color: var(--mf-primary-light) !important;
  color: var(--mf-text-muted) !important;
  font-weight: 600;
  font-size: 12px;
  letter-spacing: 0.5px;
  padding: 12px 0;
  border-bottom: 1px solid var(--mf-border) !important;
}

:deep(.premium-row td) {
  border-bottom: 1px solid var(--mf-border);
  padding: 14px 0;
}

.jobs-table {
  width: 100%;
}

.job-name-cell {
  display: flex;
  align-items: center;
  gap: 12px;
  min-width: 0;
}

.job-icon-wrap {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 36px;
  height: 36px;
  border-radius: 8px;
  flex-shrink: 0;
}

.job-icon-wrap.ai_prompt {
  background: var(--mf-violet-light);
  color: var(--mf-violet);
}

.job-icon-wrap.structured_report {
  background: rgba(var(--mf-primary-rgb), 0.16);
  color: var(--mf-primary);
}

.job-icon-wrap.system_builtin {
  background: var(--mf-info-light);
  color: var(--mf-info);
}

.job-type-tag.builtin-badge {
  background: var(--mf-surface-muted);
  color: var(--mf-text-muted);
  border-color: var(--mf-border);
  font-weight: 500;
  display: inline-flex;
  align-items: center;
  gap: 3px;
}

.badge-icon {
  font-size: 12px;
}

.job-type-icon {
  font-size: 20px;
}

.job-name-info {
  display: flex;
  flex: 1;
  flex-direction: column;
  overflow: hidden;
  min-width: 0;
}

.job-title-row {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
  min-width: 0;
}

.job-name {
  font-size: 14px;
  font-weight: 600;
  color: var(--el-text-color-primary);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.job-desc {
  font-size: 12px;
  color: var(--el-text-color-secondary);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  margin-top: 2px;
}

.trigger-cell {
  display: flex;
  flex-direction: column;
}

.trigger-main {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 13px;
  color: var(--el-text-color-primary);
}

.trigger-icon {
  font-size: 15px;
  color: var(--el-color-primary);
}

.cron-sub {
  font-family: var(--font-mono, monospace);
  font-size: 11px;
  color: var(--el-text-color-placeholder);
  margin-top: 2px;
}

.last-run-cell {
  display: flex;
  flex-direction: column;
}

.last-run-status-row {
  display: flex;
  align-items: center;
  gap: 6px;
}

.running-tag {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.spin-icon {
  animation: spin 1s linear infinite;
}

@keyframes spin {
  from {
    transform: rotate(0deg);
  }
  to {
    transform: rotate(360deg);
  }
}

.duration-hint {
  font-family: var(--font-mono, monospace);
  font-size: 11px;
  color: var(--el-text-color-placeholder);
}

.last-run-time {
  font-family: var(--font-mono, monospace);
  font-size: 11px;
  color: var(--el-text-color-placeholder);
  margin-top: 2px;
}

.next-run-time {
  font-family: var(--font-mono, monospace);
  font-size: 12px;
  color: var(--el-text-color-regular);
}

.tabular-nums {
  font-variant-numeric: tabular-nums;
}

.text-placeholder {
  font-size: 12px;
  color: var(--el-text-color-placeholder);
}

.row-actions {
  display: flex;
  align-items: center;
  gap: 4px;
  flex-wrap: nowrap;
}

.row-actions > .action-trigger {
  display: inline-flex;
  flex-shrink: 0;
}

.row-actions :deep(.el-button) {
  margin-left: 0;
  flex-shrink: 0;
}

.empty-state {
  padding: 40px 0;
}

.table-pagination {
  position: sticky;
  bottom: 0;
  z-index: 10;
  background: var(--mf-table-sticky-bg);
  margin-top: 12px;
  padding: 12px 0;
  border-top: 1px solid var(--mf-border);
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
}

@media (max-width: 768px) {
  .scheduler-page {
    height: auto;
    min-height: 100%;
    overflow: visible;
    padding: 0 0 16px 0;
  }
  .table-container {
    flex: none;
    overflow: visible;
  }
  .table-pagination {
    position: static;
  }
}
</style>
