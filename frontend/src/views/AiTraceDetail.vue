<template>
  <el-drawer
    v-model="visible"
    direction="rtl"
    :size="drawerSize"
    :with-header="false"
    destroy-on-close
    class="ai-trace-drawer"
  >
    <div v-loading="loading" class="trace-workspace">
      <template v-if="detail">
        <!-- 顶部 Header: 状态与操作 -->
        <header class="drawer-header">
          <div class="header-left">
            <span
              class="trace-id-badge"
              :title="t('viewsAi.aiTraceDetail.clickCopyIdTitle')"
              @click="copyText(String(detail.id), 'Trace ID')"
            >
              <Icon icon="ph:hash-bold" class="hash-icon" />
              <span>{{ detail.id }}</span>
              <Icon icon="ph:copy" class="mini-copy-icon" />
            </span>
            <span class="model-pill">
              <Icon icon="ph:cpu-bold" class="pill-icon" />
              <span>{{ detail.model || 'Unknown' }}</span>
              <span v-if="detail.provider" class="provider-tag">({{ detail.provider }})</span>
            </span>
            <el-tag
              :type="detail.status === 'ok' ? 'success' : 'danger'"
              effect="light"
              round
              size="small"
              class="status-tag"
            >
              {{ detail.status === 'ok' ? '200 OK' : 'FAILED' }}
            </el-tag>
            <span class="created-time">{{ formatDateTime(detail.created_at) }}</span>
          </div>

          <div class="header-right">
            <button
              class="header-btn"
              :title="
                isMaximized
                  ? t('viewsAi.aiTraceDetail.restoreWindowTitle')
                  : t('viewsAi.aiTraceDetail.fullscreenWindowTitle')
              "
              :aria-label="t('viewsAi.aiTraceDetail.toggleFullscreenAria')"
              @click="isMaximized = !isMaximized"
            >
              <Icon :icon="isMaximized ? 'ph:corners-in-bold' : 'ph:corners-out-bold'" />
              <span>{{
                isMaximized
                  ? t('viewsAi.aiTraceDetail.restoreBtn')
                  : t('viewsAi.aiTraceDetail.fullscreenBtn')
              }}</span>
            </button>
            <button
              class="header-btn"
              :title="t('viewsAi.aiTraceDetail.copyRawJsonTitle')"
              :aria-label="t('viewsAi.aiTraceDetail.copyRawJsonAria')"
              @click="copyText(formattedJson, t('viewsAi.aiTraceDetail.rawPayloadLabel'))"
            >
              <Icon icon="ph:brackets-curly-bold" />
              <span>{{ t('viewsAi.aiTraceDetail.copyJsonBtn') }}</span>
            </button>
            <button
              class="header-btn close-btn"
              :title="t('viewsAi.aiTraceDetail.closeDetailTitle')"
              :aria-label="t('viewsAi.aiTraceDetail.closeAria')"
              @click="visible = false"
            >
              <Icon icon="ph:x-bold" />
            </button>
          </div>
        </header>

        <!-- 顶部 Bento 性能与成本指标带 -->
        <div class="trace-metrics-bar">
          <div class="metric-card">
            <div class="metric-header">
              <Icon icon="ph:timer-bold" class="metric-icon latency" />
              <span class="metric-label">{{ t('viewsAi.aiTraceDetail.metricLatencyLabel') }}</span>
            </div>
            <div class="metric-value-row">
              <span class="metric-value">{{ detail.latency_ms ?? 0 }}<small>ms</small></span>
              <span v-if="detail.first_token_ms" class="metric-sub"
                >TTFT {{ detail.first_token_ms }}ms</span
              >
            </div>
          </div>

          <div class="metric-card">
            <div class="metric-header">
              <Icon icon="ph:coins-bold" class="metric-icon tokens" />
              <span class="metric-label">{{ t('viewsAi.aiTraceDetail.metricTokensLabel') }}</span>
            </div>
            <div class="metric-value-row">
              <span class="metric-value">{{ detail.total_tokens?.toLocaleString() ?? 0 }}</span>
              <span class="metric-sub"
                >P:{{ detail.prompt_tokens ?? 0 }} / C:{{ detail.completion_tokens ?? 0 }}</span
              >
            </div>
          </div>

          <div class="metric-card">
            <div class="metric-header">
              <Icon icon="ph:lightning-bold" class="metric-icon speed" />
              <span class="metric-label">{{ t('viewsAi.aiTraceDetail.metricSpeedLabel') }}</span>
            </div>
            <div class="metric-value-row">
              <span class="metric-value"
                >{{ Number(detail.tokens_per_sec || 0).toFixed(1) }}<small>tok/s</small></span
              >
              <span class="metric-sub">{{
                t('viewsAi.aiTraceDetail.metricRatio', { ratio: tokenRatio })
              }}</span>
            </div>
          </div>

          <div class="metric-card">
            <div class="metric-header">
              <Icon icon="ph:currency-circle-dollar-bold" class="metric-icon cost" />
              <span class="metric-label">{{ t('viewsAi.aiTraceDetail.metricCostLabel') }}</span>
            </div>
            <div class="metric-value-row">
              <span class="metric-value">{{ formattedCost(detail.cost_usd) }}</span>
              <span class="metric-sub">USD</span>
            </div>
          </div>

          <div class="metric-card">
            <div class="metric-header">
              <Icon icon="ph:sliders-horizontal-bold" class="metric-icon params" />
              <span class="metric-label">{{ t('viewsAi.aiTraceDetail.metricParamsLabel') }}</span>
            </div>
            <div class="metric-value-row">
              <span class="metric-value">T: {{ detail.temperature ?? '1.0' }}</span>
              <span class="metric-sub">Top_P: {{ detail.top_p ?? '1.0' }}</span>
            </div>
          </div>
        </div>

        <!-- 错误横幅 (若调用失败) -->
        <div v-if="detail.error_message" class="trace-error-banner">
          <Icon icon="ph:warning-circle-bold" class="error-banner-icon" />
          <div class="error-banner-content">
            <div class="error-banner-title">{{ t('viewsAi.aiTraceDetail.errorBannerTitle') }}</div>
            <div class="error-banner-text">{{ detail.error_message }}</div>
          </div>
          <button
            class="error-copy-btn"
            @click="copyText(detail.error_message, t('viewsAi.aiTraceDetail.errorInfoLabel'))"
          >
            <Icon icon="ph:copy" />
            <span>{{ t('viewsAi.aiTraceDetail.copyBtn') }}</span>
          </button>
        </div>

        <!-- 标签页导航 -->
        <div class="trace-tabs-bar">
          <el-tabs v-model="activeTab" class="modern-trace-tabs">
            <el-tab-pane :label="t('viewsAi.aiTraceDetail.tabMessages')" name="messages" />
            <el-tab-pane :label="t('viewsAi.aiTraceDetail.tabRawJson')" name="raw" />
            <el-tab-pane :label="t('viewsAi.aiTraceDetail.tabParams')" name="params" />
          </el-tabs>
        </div>

        <!-- 工作区内容 -->
        <main class="drawer-main-content">
          <TracePromptViewer v-if="activeTab === 'messages'" :detail="detail" @copy="copyText" />
          <TraceParamsPane
            v-else
            :active-tab="activeTab"
            :detail="detail"
            :formatted-json="formattedJson"
            :format-date-time="formatDateTime"
            :formatted-cost="formattedCost"
            @copy="copyText"
          />
        </main>
      </template>
    </div>
  </el-drawer>
</template>

<script setup lang="ts">
import { ref, watch, computed, onMounted, onUnmounted } from 'vue'
import { Icon } from '@iconify/vue'
import { ElMessage } from 'element-plus'
import { copyTextToClipboard } from '@/utils/clipboard'
import { getTrace } from '@/api/ai-trace'
import type { AiTraceDetail } from '@/api/ai-trace'
import TracePromptViewer from '@/components/ai/TracePromptViewer.vue'
import TraceParamsPane from '@/components/ai/TraceParamsPane.vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

const props = defineProps<{ modelValue: boolean; traceId: number }>()
const emit = defineEmits<{ 'update:modelValue': [v: boolean] }>()

const visible = computed({
  get: () => props.modelValue,
  set: (v) => emit('update:modelValue', v),
})

const loading = ref(false)
const detail = ref<AiTraceDetail | null>(null)
const isMaximized = ref(false)
const isMobile = ref(false)
const activeTab = ref('messages')

function checkMobile() {
  if (typeof window !== 'undefined') {
    isMobile.value = window.innerWidth < 768
  }
}

onMounted(() => {
  checkMobile()
  window.addEventListener('resize', checkMobile)
})

onUnmounted(() => {
  traceReqSeq++
  window.removeEventListener('resize', checkMobile)
})

const drawerSize = computed(() => {
  if (isMobile.value || isMaximized.value) return '100%'
  return '75%'
})

const formattedJson = computed(() => {
  if (!detail.value) return ''
  return JSON.stringify(detail.value, null, 2)
})

const tokenRatio = computed(() => {
  if (!detail.value) return '—'
  const p = detail.value.prompt_tokens || 0
  const c = detail.value.completion_tokens || 0
  if (p === 0 && c === 0) return '—'
  return `${p}:${c}`
})

function formatDateTime(s?: string) {
  return s ? s.replace('T', ' ').slice(0, 19) : '—'
}

function formattedCost(val?: number) {
  if (val === undefined || val === null || isNaN(val) || val === 0) return '$0.0000'
  if (val < 0.0001) return '< $0.0001'
  return `$${val.toFixed(4)}`
}

async function copyText(text: string, label?: string) {
  if (!text) return
  const resolvedLabel = label ?? t('viewsAi.aiTraceDetail.defaultCopyLabel')
  const copied = await copyTextToClipboard(text)
  if (copied) {
    ElMessage.success(t('viewsAi.aiTraceDetail.copiedPrefix', { label: resolvedLabel }))
  } else {
    ElMessage.error(t('viewsAi.aiTraceDetail.copyFailed'))
  }
}

let traceReqSeq = 0

watch(
  () => props.traceId,
  async (id) => {
    if (!id || id <= 0) {
      detail.value = null
      loading.value = false
      return
    }
    const reqId = ++traceReqSeq
    loading.value = true
    detail.value = null
    try {
      const raw = (await getTrace(id)) as unknown
      if (reqId !== traceReqSeq) return
      const res = (
        raw && typeof raw === 'object' && 'data' in raw
          ? (raw as { data: AiTraceDetail }).data
          : raw
      ) as AiTraceDetail
      detail.value = res || null
    } catch (e) {
      if (reqId === traceReqSeq) {
        console.error('[AiTraceDetail] load failed:', e)
      }
    } finally {
      if (reqId === traceReqSeq) {
        loading.value = false
      }
    }
  },
  { immediate: true },
)
</script>

<style scoped>
/* 抽屉样式与容器 */
:deep(.el-drawer__body) {
  padding: 0 !important;
  display: flex;
  flex-direction: column;
  height: 100%;
  overflow: hidden;
  background: var(--mf-background);
}

.trace-workspace {
  display: flex;
  flex-direction: column;
  height: 100%;
  min-height: 0;
  color: var(--mf-text-main);
  background: var(--mf-background);
}

/* 顶部 Header */
.drawer-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 14px 20px;
  background: var(--mf-surface);
  border-bottom: 1px solid var(--mf-border);
  flex-shrink: 0;
  gap: 12px;
}

.header-left {
  display: flex;
  align-items: center;
  gap: 10px;
  flex-wrap: wrap;
}

.trace-id-badge {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 3px 8px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: 6px;
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-size: 13px;
  font-weight: 600;
  cursor: pointer;
  transition: all 0.15s ease;
}
.trace-id-badge:hover {
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}
.hash-icon {
  font-size: 12px;
  color: var(--mf-text-muted);
}
.mini-copy-icon {
  font-size: 12px;
  opacity: 0.6;
}

.model-pill {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 3px 10px;
  background: var(--mf-surface-muted);
  border-radius: 6px;
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-size: 12px;
  color: var(--mf-text-main);
}
.pill-icon {
  font-size: 13px;
  color: var(--mf-primary);
}
.provider-tag {
  color: var(--mf-text-muted);
  font-size: 11px;
}

.status-tag {
  font-weight: 600;
  font-size: 11px;
}

.created-time {
  font-size: 12px;
  color: var(--mf-text-muted);
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
}

.header-right {
  display: flex;
  align-items: center;
  gap: 8px;
}

.header-btn {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 6px 10px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: 6px;
  font-size: 12px;
  color: var(--mf-text-main);
  cursor: pointer;
  transition: all 0.15s ease;
}
.header-btn:hover {
  background: var(--mf-surface);
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}
.header-btn.close-btn {
  padding: 6px 8px;
}
.header-btn.close-btn:hover {
  border-color: var(--mf-danger);
  color: var(--mf-danger);
}

/* 顶部 Bento 性能指标横带 */
.trace-metrics-bar {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(140px, 1fr));
  gap: 10px;
  padding: 12px 20px;
  background: var(--mf-surface);
  border-bottom: 1px solid var(--mf-border);
  flex-shrink: 0;
}

.metric-card {
  display: flex;
  flex-direction: column;
  gap: 4px;
  padding: 10px 12px;
  background: var(--mf-background);
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  transition: border-color 0.15s;
}
.metric-card:hover {
  border-color: rgba(var(--mf-primary-rgb), 0.4);
}

.metric-header {
  display: flex;
  align-items: center;
  gap: 6px;
}
.metric-icon {
  font-size: 14px;
}
.metric-icon.latency {
  color: var(--mf-warning);
}
.metric-icon.tokens {
  color: var(--mf-primary);
}
.metric-icon.speed {
  color: var(--mf-success);
}
.metric-icon.cost {
  color: var(--mf-chart-5);
}
.metric-icon.params {
  color: var(--mf-violet);
}

.metric-label {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-weight: 500;
}

.metric-value-row {
  display: flex;
  align-items: baseline;
  justify-content: space-between;
  gap: 6px;
}

.metric-value {
  font-size: 15px;
  font-weight: 700;
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  color: var(--mf-text-main);
}
.metric-value small {
  font-size: 11px;
  font-weight: 500;
  color: var(--mf-text-muted);
  margin-left: 2px;
}

.metric-sub {
  font-size: 11px;
  color: var(--mf-text-muted);
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
}

/* 错误横幅 */
.trace-error-banner {
  display: flex;
  align-items: center;
  gap: 12px;
  margin: 12px 20px 0;
  padding: 10px 14px;
  background: rgba(var(--mf-danger-rgb), 0.08);
  border: 1px solid rgba(var(--mf-danger-rgb), 0.3);
  border-radius: 8px;
  color: var(--mf-danger);
  flex-shrink: 0;
}
.error-banner-icon {
  font-size: 20px;
  flex-shrink: 0;
}
.error-banner-content {
  flex: 1;
  min-width: 0;
}
.error-banner-title {
  font-size: 12px;
  font-weight: 700;
}
.error-banner-text {
  font-size: 12px;
  white-space: pre-wrap;
  word-break: break-all;
  margin-top: 2px;
}
.error-copy-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 4px 8px;
  background: transparent;
  border: 1px solid rgba(var(--mf-danger-rgb), 0.4);
  border-radius: 6px;
  color: var(--mf-danger);
  font-size: 11px;
  cursor: pointer;
}
.error-copy-btn:hover {
  background: rgba(var(--mf-danger-rgb), 0.15);
}

/* 标签页栏 */
.trace-tabs-bar {
  padding: 0 20px;
  background: var(--mf-surface);
  border-bottom: 1px solid var(--mf-border);
  flex-shrink: 0;
}
.modern-trace-tabs :deep(.el-tabs__header) {
  margin: 0;
}
.modern-trace-tabs :deep(.el-tabs__nav-wrap::after) {
  display: none;
}
.modern-trace-tabs :deep(.el-tabs__item) {
  font-size: 13px;
  font-weight: 500;
  padding: 0 16px;
  height: 42px;
  line-height: 42px;
}

/* 核心工作区 */
.drawer-main-content {
  flex: 1;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  padding: 16px 20px;
}
</style>
