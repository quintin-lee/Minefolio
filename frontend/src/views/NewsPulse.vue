<template>
  <div class="news-page">
    <!-- Header -->
    <PageHeader
      :title="mobileMode ? t('nav.news') : undefined"
      :icon="mobileMode ? 'ph:newspaper-duotone' : undefined"
      :subtitle="t('viewsAi.newsPulse.subtitle')"
    >
      <template #actions>
        <el-button plain :loading="triggering" @click="handleTrigger">
          <Icon icon="ph:play-bold" class="btn-icon" />
          {{ t('viewsAi.newsPulse.triggerBtn') }}
        </el-button>
        <el-button plain @click="loadReports">
          <Icon icon="ph:arrows-clockwise" class="btn-icon" />
          {{ t('viewsAi.newsPulse.refreshBtn') }}
        </el-button>
      </template>
    </PageHeader>

    <el-alert
      v-if="!isOnline"
      type="warning"
      show-icon
      :title="t('viewsAi.newsPulse.offlineAlert')"
      :closable="false"
    />

    <!-- Reports Timeline -->
    <div v-loading="loading && reports.length > 0" class="reports-timeline">
      <div class="reports-scroll-area">
        <CardGridSkeleton v-if="loading && reports.length === 0" variant="list" :count="3" />
        <div v-else-if="reports.length > 0" class="reports-list">
          <div
            v-for="report in reports"
            :key="report.id"
            class="report-card"
            :class="{
              'is-pending': report.status === 'pending',
              'is-error': report.status === 'error',
            }"
            @click="expandReport(report)"
          >
            <div class="report-date-row">
              <span class="date-badge">{{ formatReportDate(report.report_date) }}</span>
              <el-tag
                :type="
                  report.status === 'done'
                    ? 'success'
                    : report.status === 'pending'
                      ? 'warning'
                      : 'danger'
                "
                size="small"
                effect="light"
              >
                {{
                  report.status === 'done'
                    ? t('viewsAi.newsPulse.statusDone')
                    : report.status === 'pending'
                      ? t('viewsAi.newsPulse.statusPending')
                      : t('viewsAi.newsPulse.statusError')
                }}
              </el-tag>
              <div class="report-meta-actions">
                <span v-if="report.status === 'done'" class="model-hint">
                  {{ report.model_used || 'AI' }} ·
                  {{ formatTokenCost(report.token_cost) }}
                </span>
                <el-button
                  text
                  type="danger"
                  class="delete-report-btn"
                  :aria-label="t('viewsAi.newsPulse.deleteReportAria')"
                  :loading="deletingId === report.id"
                  :disabled="!isOnline || deletingId === report.id"
                  @click.stop="handleDelete(report)"
                >
                  <Icon icon="ph:trash" class="btn-icon" />
                  {{ t('viewsAi.newsPulse.deleteBtn') }}
                </el-button>
              </div>
            </div>

            <div class="report-title">
              {{ report.title || t('viewsAi.newsPulse.defaultTitle') }}
            </div>

            <div v-if="report.summary" class="report-summary">{{ report.summary }}</div>

            <!-- 脱敏持仓概览 -->
            <div v-if="(holdingsMap.get(report.id)?.length ?? 0) > 0" class="report-holdings-row">
              <span class="holdings-label">{{ t('viewsAi.newsPulse.holdingsLabel') }}</span>
              <div class="holdings-pills">
                <span
                  v-for="(h, idx) in holdingsMap.get(report.id)"
                  :key="idx"
                  class="holding-pill"
                >
                  {{ h.name }} <small>{{ h.weight }}</small>
                </span>
              </div>
            </div>

            <!-- eslint-disable vue/no-v-html -- rendered via renderSafeMarkdown (DOMPurify) -->
            <div
              v-if="expandedId === report.id && report.status === 'done' && report.analysis"
              class="report-body"
              v-html="expandedAnalysisHtml"
            ></div>
            <!-- eslint-enable vue/no-v-html -->
            <div
              v-else-if="
                expandedId === report.id && report.status === 'done' && fetchingId === report.id
              "
              class="report-pending"
            >
              <el-skeleton :rows="3" animated />
            </div>
            <div v-else-if="report.status === 'pending'" class="report-pending">
              <el-skeleton :rows="3" animated />
            </div>
            <div v-else-if="report.status === 'error'" class="report-error">
              <span>{{ report.error_msg || t('viewsAi.newsPulse.errorFallback') }}</span>
              <el-button
                text
                type="primary"
                size="small"
                class="retry-report-btn"
                :loading="triggering"
                :disabled="!isOnline || triggering"
                @click.stop="handleTrigger"
                >{{ t('viewsAi.newsPulse.retryBtn') }}</el-button
              >
            </div>
            <div v-else class="report-expand-hint">{{ t('viewsAi.newsPulse.expandHint') }}</div>
          </div>
        </div>

        <EmptyState
          v-else-if="!loading"
          icon="ph:newspaper-clipping-duotone"
          :title="t('viewsAi.newsPulse.emptyTitle')"
          :description="t('viewsAi.newsPulse.emptyDesc')"
        >
          <el-button type="primary" plain @click="handleTrigger">{{
            t('viewsAi.newsPulse.generateTodayBtn')
          }}</el-button>
        </EmptyState>
      </div>

      <!-- 服务端分页 -->
      <div v-if="total > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="currentPage"
          v-model:page-size="pageSize"
          :total="total"
          :page-sizes="[7, 10, 20]"
          layout="total, sizes, prev, pager, next"
          background
          small
          @current-change="loadReports"
          @size-change="handlePageSizeChange"
        />
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, watch, onMounted, onUnmounted } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import { renderSafeMarkdown } from '@/utils/markdown'
import type { AiNewsReport } from '@/types'
import {
  listNewsReports,
  triggerNewsAnalysis,
  getNewsReportByDate,
  deleteNewsReport,
} from '@/api/ai-news'
import { useLedgerStore } from '@/stores/ledger'
import { isMobileMode } from '@/utils/http'
import { useI18n } from '@/composables/useI18n'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'

const { t } = useI18n()
const mobileMode = isMobileMode()

const isOnline = ref(typeof navigator !== 'undefined' ? navigator.onLine : true)
const loading = ref(false)
const triggering = ref(false)
const deletingId = ref<number>(-1)
const currentPage = ref(1)
const pageSize = ref(10)
const total = ref(0)
const reports = ref<AiNewsReport[]>([])
const expandedId = ref<number>(-1)

let ledgerStore: ReturnType<typeof useLedgerStore> | null = null
try {
  ledgerStore = useLedgerStore()
} catch {
  ledgerStore = null
}

function currentLedgerKey(): number {
  return ledgerStore?.currentLedgerId ?? 0
}

/** 展开时按需拉取的正文缓存 (`${ledgerId}:${report_date}` -> 完整 markdown), 避免串账本/重复请求 */
const analysisCache = ref<Map<string, string>>(new Map())
const fetchingId = ref<number>(-1)
let expandSeq = 0

let pollTimer: ReturnType<typeof setInterval> | null = null

const WEEKDAY_KEYS = ['sun', 'mon', 'tue', 'wed', 'thu', 'fri', 'sat'] as const

function formatReportDate(dateStr: string): string {
  if (!dateStr) return ''
  const d = new Date(dateStr + 'T00:00:00')
  const key = WEEKDAY_KEYS[d.getDay()] ?? 'sun'
  const weekday = t(`viewsAi.newsPulse.weekdays.${key}`)
  return t('viewsAi.newsPulse.reportDateFmt', {
    month: d.getMonth() + 1,
    day: d.getDate(),
    weekday,
  })
}

/**
 * 展开报告: 列表是轻量投影 (无 analysis), 此处按需拉取完整正文并缓存。
 * 若该条已带 analysis (如轮询/旧数据), 直接渲染不再请求。
 */
async function expandReport(report: AiNewsReport) {
  if (report.status !== 'done') {
    return
  }
  if (expandedId.value === report.id) {
    expandedId.value = -1
    expandSeq++
    fetchingId.value = -1
    return
  }
  expandedId.value = report.id
  const cacheKey = `${currentLedgerKey()}:${report.report_date}`
  const cached = analysisCache.value.get(cacheKey)
  if (cached !== undefined) {
    expandSeq++
    fetchingId.value = -1
    report.analysis = cached
    return
  }
  if (report.analysis && report.analysis.length > 0) {
    expandSeq++
    fetchingId.value = -1
    analysisCache.value.set(cacheKey, report.analysis)
    return
  }
  const reqLedgerKey = currentLedgerKey()
  const seq = ++expandSeq
  fetchingId.value = report.id
  try {
    const full = await getNewsReportByDate(report.report_date)
    const body = full.analysis || ''
    analysisCache.value.set(`${reqLedgerKey}:${report.report_date}`, body)
    if (
      !isUnmounted &&
      seq === expandSeq &&
      expandedId.value === report.id &&
      currentLedgerKey() === reqLedgerKey
    ) {
      report.analysis = body
    }
  } catch (err: unknown) {
    if (
      !isUnmounted &&
      seq === expandSeq &&
      expandedId.value === report.id &&
      currentLedgerKey() === reqLedgerKey
    ) {
      expandedId.value = -1
      report.analysis = ''
      const e = err as { response?: { data?: { message?: string } }; message?: string }
      ElMessage.error(
        e?.response?.data?.message || e?.message || t('viewsAi.newsPulse.detailLoadFailed'),
      )
    }
  } finally {
    if (!isUnmounted && seq === expandSeq) {
      fetchingId.value = -1
    }
  }
}

type HoldingSnapshotItem = { name: string; category: string; weight: string }

function formatTokenCost(cost: number | string | null | undefined): string {
  const n = Number(cost)
  return Number.isFinite(n) && n > 0 ? `$${n.toFixed(4)}` : t('viewsAi.newsPulse.freeCost')
}

function parseHoldings(snapshotStr?: string): HoldingSnapshotItem[] {
  if (!snapshotStr || snapshotStr === '[]') return []
  try {
    const arr = JSON.parse(snapshotStr)
    return Array.isArray(arr) ? arr : []
  } catch {
    return []
  }
}

let holdingsEntryCache = new Map<number, { raw: string; parsed: HoldingSnapshotItem[] }>()
const holdingsMap = computed(() => {
  const nextCache = new Map<number, { raw: string; parsed: HoldingSnapshotItem[] }>()
  const result = new Map<number, HoldingSnapshotItem[]>()
  for (const report of reports.value) {
    const raw = report.holdings_snapshot || ''
    const cached = holdingsEntryCache.get(report.id)
    const parsed = cached && cached.raw === raw ? cached.parsed : parseHoldings(raw)
    nextCache.set(report.id, { raw, parsed })
    result.set(report.id, parsed)
  }
  holdingsEntryCache = nextCache
  return result
})

const renderedMdCache = new Map<number, { raw: string; html: string }>()
const expandedAnalysisHtml = computed(() => {
  if (expandedId.value === -1) return ''
  const report = reports.value.find((r) => r.id === expandedId.value)
  if (!report || report.status !== 'done' || !report.analysis) return ''
  const cached = renderedMdCache.get(report.id)
  if (cached && cached.raw === report.analysis) {
    return cached.html
  }
  const html = renderSafeMarkdown(report.analysis)
  renderedMdCache.set(report.id, { raw: report.analysis, html })
  return html
})

let loadReqSeq = 0
let isUnmounted = false

/** 加载当前页报告列表 */
async function loadReports() {
  const reqId = ++loadReqSeq
  loading.value = true
  try {
    const res = await listNewsReports(currentPage.value, pageSize.value)
    if (isUnmounted || reqId !== loadReqSeq) return
    reports.value = res.list
    total.value = typeof res.total === 'number' ? res.total : res.list.length
    if (reports.value.some((r) => r.status === 'pending')) {
      startPolling()
    } else if (currentPage.value === 1) {
      stopPolling()
    }
  } catch (err: unknown) {
    if (isUnmounted || reqId !== loadReqSeq) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.newsPulse.loadFailed'))
  } finally {
    if (!isUnmounted && reqId === loadReqSeq) {
      loading.value = false
    }
  }
}

function handlePageSizeChange() {
  currentPage.value = 1
  loadReports()
}

async function handleTrigger() {
  if (triggering.value) return
  triggering.value = true
  try {
    await triggerNewsAnalysis()
    if (isUnmounted) return
    currentPage.value = 1
    ElMessage.success(t('viewsAi.newsPulse.triggeredSuccess'))
    startPolling()
    /* 刷新首屏 (最新一条 pending -> 完成后转为 done) */
    await loadReports()
  } catch (err: unknown) {
    if (isUnmounted) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(
      e?.response?.data?.message || e?.message || t('viewsAi.newsPulse.triggerFailed'),
    )
  } finally {
    if (!isUnmounted) {
      triggering.value = false
    }
  }
}

async function handleDelete(report: AiNewsReport) {
  if (deletingId.value === report.id) return
  const target = report.report_date
    ? t('viewsAi.newsPulse.deleteTargetDated', { date: report.report_date })
    : t('viewsAi.newsPulse.deleteTargetGeneric')
  try {
    await ElMessageBox.confirm(
      t('viewsAi.newsPulse.deleteConfirmMessage', { target }),
      t('viewsAi.newsPulse.deleteConfirmTitle'),
      {
        type: 'warning',
        confirmButtonText: t('viewsAi.newsPulse.deleteBtn'),
        cancelButtonText: t('viewsAi.newsPulse.cancelBtn'),
      },
    )
  } catch {
    return
  }

  deletingId.value = report.id
  try {
    await deleteNewsReport(report.id)
    if (isUnmounted) return

    analysisCache.value.delete(`${currentLedgerKey()}:${report.report_date}`)
    renderedMdCache.delete(report.id)

    if (expandedId.value === report.id) {
      expandedId.value = -1
      expandSeq++
      fetchingId.value = -1
    }

    if (
      report.status === 'pending' &&
      !reports.value.some((r) => r.id !== report.id && r.status === 'pending')
    ) {
      stopPolling()
    }

    if (reports.value.length <= 1 && currentPage.value > 1) {
      currentPage.value -= 1
    }

    ElMessage.success(t('viewsAi.newsPulse.deleteSuccess'))
    await loadReports()
  } catch (err: unknown) {
    if (isUnmounted) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.newsPulse.deleteFailed'))
  } finally {
    if (!isUnmounted) {
      deletingId.value = -1
    }
  }
}

function startPolling() {
  if (pollTimer) return
  let pollCount = 0
  let consecutiveErrors = 0
  let pollInFlight = false
  /* 绑定触发时的账本键: 轮询窗口内切账本后旧账本的生成结果不再提示 (防竞态) */
  const triggerLedgerKey = currentLedgerKey()
  pollTimer = setInterval(async () => {
    if (isUnmounted) {
      stopPolling()
      return
    }
    if (pollInFlight) return
    pollCount++
    if (pollCount > 60) {
      stopPolling()
      void loadReports()
      ElMessage.warning(t('viewsAi.newsPulse.pollTimeout'))
      return
    }
    pollInFlight = true
    try {
      /* 轻量轮询: page_size=1 只探顶部一条, 不拉全量正文 */
      const res = await listNewsReports(1, 1)
      consecutiveErrors = 0
      if (isUnmounted || currentLedgerKey() !== triggerLedgerKey) {
        stopPolling()
        return
      }
      if (res.list.length === 0) {
        stopPolling()
        return
      }
      const top = res.list[0]
      if (top && top.status !== 'pending') {
        stopPolling()
        await loadReports()
        if (!isUnmounted) {
          if (top.status === 'done') {
            ElMessage.success(t('viewsAi.newsPulse.generatedReady'))
          } else {
            ElMessage.error(top.error_msg || t('viewsAi.newsPulse.generatedFailed'))
          }
        }
      }
    } catch {
      consecutiveErrors++
      if (consecutiveErrors >= 5) {
        stopPolling()
        if (!isUnmounted) ElMessage.warning(t('viewsAi.newsPulse.pollTimeout'))
      }
    } finally {
      pollInFlight = false
    }
  }, 3000)
}

function stopPolling() {
  if (pollTimer) {
    clearInterval(pollTimer)
    pollTimer = null
  }
}

function handleOnline() {
  isOnline.value = true
}
function handleOffline() {
  isOnline.value = false
}

function handleLedgerChanged() {
  stopPolling()
  expandedId.value = -1
  expandSeq++
  fetchingId.value = -1
  currentPage.value = 1
  analysisCache.value.clear()
  renderedMdCache.clear()
  loadReports()
}

if (ledgerStore) {
  watch(
    () => ledgerStore.currentLedgerId,
    (nextId, prevId) => {
      if (nextId !== prevId) {
        handleLedgerChanged()
      }
    },
  )
}

onMounted(() => {
  isUnmounted = false
  window.addEventListener('online', handleOnline)
  window.addEventListener('offline', handleOffline)
  window.addEventListener('minefolio:ledger-changed', handleLedgerChanged)
  loadReports()
})

onUnmounted(() => {
  isUnmounted = true
  window.removeEventListener('online', handleOnline)
  window.removeEventListener('offline', handleOffline)
  window.removeEventListener('minefolio:ledger-changed', handleLedgerChanged)
  stopPolling()
})
</script>

<style scoped>
.news-page {
  height: 100%;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  gap: 16px;
  padding: 0;
}

.btn-icon {
  margin-right: 4px;
  font-size: 15px;
}

.reports-timeline {
  flex: 1;
  min-height: 0;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.reports-scroll-area {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  scrollbar-gutter: stable;
  padding-right: 4px;
}

.reports-list {
  display: flex;
  flex-direction: column;
  gap: 14px;
}

.report-card {
  background: var(--el-bg-color);
  border: 1px solid var(--el-border-color-lighter);
  border-radius: 12px;
  padding: 18px 20px;
  cursor: pointer;
  transition: all 0.2s;
  /* 数据量增大时: 视口外卡片跳过布局/渲染, 降低首帧与滚动成本 (零依赖优化) */
  content-visibility: auto;
  contain-intrinsic-size: auto 120px;
}

.report-card:hover {
  border-color: var(--el-color-primary-light-5);
  box-shadow: 0 4px 16px rgba(0, 0, 0, 0.06);
  transform: translateY(-1px);
}

.report-card.is-pending {
  opacity: 0.85;
}

.report-card.is-error {
  border-color: var(--el-color-danger-light-7);
}

.report-date-row {
  display: flex;
  align-items: center;
  gap: 10px;
  margin-bottom: 8px;
}

.date-badge {
  font-size: 13px;
  font-weight: 600;
  color: var(--el-text-color-primary);
  font-family: var(--font-mono, monospace);
}

.report-meta-actions {
  margin-left: auto;
  display: inline-flex;
  align-items: center;
  gap: 8px;
}

.model-hint {
  font-size: 12px;
  color: var(--el-text-color-placeholder);
}

.delete-report-btn {
  padding: 2px 6px;
  height: auto;
  font-size: 12px;
}

.report-title {
  font-size: 15px;
  font-weight: 500;
  color: var(--el-text-color-regular);
  margin-bottom: 10px;
}

.report-summary {
  font-size: 13px;
  color: var(--el-text-color-secondary);
  line-height: 1.6;
  margin-bottom: 8px;
}

.report-holdings-row {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  margin-top: 6px;
  margin-bottom: 8px;
  font-size: 12px;
}

.holdings-label {
  color: var(--el-text-color-placeholder);
  font-size: 12px;
}

.holdings-pills {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.holding-pill {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  background: var(--el-fill-color);
  color: var(--el-text-color-regular);
  padding: 2px 8px;
  border-radius: 4px;
  font-size: 12px;
}

.holding-pill small {
  color: var(--el-color-primary);
  font-family: var(--font-mono, monospace);
  font-weight: 500;
}

.report-body {
  margin-top: 12px;
  padding: 14px 16px;
  background: var(--el-fill-color-light);
  border-radius: 8px;
  font-size: 14px;
  line-height: 1.7;
  color: var(--el-text-color-regular);
  max-height: 480px;
  overflow-y: auto;
}

.report-pending {
  margin-top: 10px;
}

.pagination-bar {
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
  padding-top: 12px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
}

.report-error {
  margin-top: 8px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  font-size: 13px;
  color: var(--el-color-danger);
}

.report-expand-hint {
  font-size: 12px;
  color: var(--el-text-color-placeholder);
}

@media (max-width: 768px) {
  .news-page {
    height: auto;
    min-height: 100%;
    overflow: visible;
    padding: 0 0 16px 0;
  }
  .reports-timeline {
    flex: none;
    overflow: visible;
  }
  .reports-scroll-area {
    flex: none;
    overflow: visible;
    padding-right: 0;
  }
  .report-card {
    padding: 14px;
  }
  .report-date-row {
    flex-wrap: wrap;
    gap: 6px;
  }
  .report-meta-actions {
    margin-left: 0;
    width: 100%;
    justify-content: space-between;
  }
  .model-hint {
    margin-left: 0;
    width: auto;
  }
  .report-body {
    padding: 12px;
    overflow-x: auto;
    max-height: none;
  }
}
</style>
