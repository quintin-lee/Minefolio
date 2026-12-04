<template>
  <section class="proactive-insights-wrap" aria-label="AI 主动财务洞察">
    <div v-if="loadFailed && items.length === 0" class="insights-degraded-strip">
      <div class="strip-left">
        <Icon icon="ph:warning-circle-duotone" class="strip-icon is-muted" />
        <span>主动洞察检测暂不可用</span>
      </div>
      <el-button link type="primary" size="small" :loading="loading" @click="loadInsights">
        重新检测
      </el-button>
    </div>

    <div v-else-if="!loading && items.length === 0" class="insights-healthy-strip">
      <div class="strip-left">
        <Icon icon="ph:check-circle-duotone" class="strip-icon is-ok" />
        <span>当前账本未发现预算、消费或持仓异常</span>
        <el-button v-if="dismissedCount > 0" link size="small" @click="handleRestoreAll">
          恢复已忽略 ({{ dismissedCount }})
        </el-button>
      </div>
      <div class="strip-actions">
        <el-button
          class="healthy-check-btn"
          size="small"
          plain
          @click="copilot.runContextualWorkflow('wf_health_score', undefined)"
        >
          <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> 财务健康体检
        </el-button>
      </div>
    </div>

    <div v-else-if="items.length > 0" class="insights-panel">
      <header class="insights-header">
        <div class="header-left">
          <Icon icon="ph:sparkle-duotone" class="panel-icon" />
          <span class="panel-title">AI 主动财务洞察</span>
          <span v-if="criticalCount > 0" class="sev-pill is-critical"
            >严重 {{ criticalCount }}</span
          >
          <span v-if="warningCount > 0" class="sev-pill is-warning">预警 {{ warningCount }}</span>
        </div>

        <div class="header-right">
          <el-button v-if="dismissedCount > 0" link size="small" @click="handleRestoreAll">
            恢复已忽略 ({{ dismissedCount }})
          </el-button>

          <el-popover placement="bottom-end" :width="270" trigger="click">
            <template #reference>
              <el-button link size="small" aria-label="IM 预警推送设置">
                <Icon :icon="pushPref.enabled ? 'ph:bell-ringing-duotone' : 'ph:bell-duotone'" />
              </el-button>
            </template>
            <div class="push-pref-popover">
              <div class="pref-row">
                <span>高优预警微信实时推送</span>
                <el-switch v-model="pushPref.enabled" size="small" @change="savePushPref" />
              </div>
              <div class="pref-row">
                <span>推送门槛</span>
                <el-radio-group v-model="pushPref.min_severity" size="small" @change="savePushPref">
                  <el-radio-button value="warning">预警+</el-radio-button>
                  <el-radio-button value="critical">仅严重</el-radio-button>
                </el-radio-group>
              </div>
              <div class="pref-hint">
                高优异常实时推送，每晚 20:00 兜底汇总。
                <el-button link type="primary" size="small" @click="router?.push('/scheduler')">
                  通道配置
                </el-button>
              </div>
            </div>
          </el-popover>

          <el-button
            link
            size="small"
            :loading="loading"
            aria-label="刷新洞察"
            @click="loadInsights"
          >
            <Icon icon="ph:arrows-clockwise-bold" />
          </el-button>
        </div>
      </header>

      <div class="insights-grid">
        <article
          v-for="item in visibleItems"
          :key="item.fingerprint"
          class="insight-item-card"
          :class="`sev-${item.severity}`"
        >
          <div class="card-top">
            <div class="card-title-row">
              <span class="sev-dot" :class="`sev-${item.severity}`" />
              <h4 class="card-title">{{ item.title }}</h4>
            </div>
            <el-dropdown
              trigger="click"
              @command="(days: number) => handleDismiss(item.fingerprint, days)"
            >
              <button type="button" class="card-more-btn" aria-label="忽略操作">
                <Icon icon="ph:dots-three-bold" />
              </button>
              <template #dropdown>
                <el-dropdown-menu>
                  <el-dropdown-item :command="7">7 天内不再提示</el-dropdown-item>
                  <el-dropdown-item :command="0">永久忽略此项</el-dropdown-item>
                </el-dropdown-menu>
              </template>
            </el-dropdown>
          </div>

          <p class="card-summary">{{ item.summary }}</p>

          <div class="card-metric-row">
            <span class="metric-lbl">{{ item.metric_label }}</span>
            <span
              class="metric-val tabular-nums"
              :class="{ 'mf-amount-mask': item.is_amount_sensitive }"
            >
              {{ item.metric_value }}
            </span>
          </div>

          <div class="card-actions">
            <el-button
              type="primary"
              size="small"
              plain
              class="copilot-cta-btn"
              @click="handleCopilotAction(item)"
            >
              <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" />
              {{ item.copilot_action.label }}
            </el-button>
            <el-button
              v-if="item.action_link"
              size="small"
              link
              @click="handleDeepLink(item.action_link)"
            >
              查看现场
            </el-button>
          </div>
        </article>
      </div>

      <div v-if="items.length > 3" class="insights-expand-row">
        <el-button link size="small" @click="expanded = !expanded">
          {{ expanded ? '收起洞察' : `展开其余 ${items.length - 3} 条洞察` }}
        </el-button>
      </div>
    </div>
  </section>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { insightsApi, type InsightItem } from '@/api/insights'
import { useCopilotStore } from '@/stores/copilot'
import { useDataRefresh } from '@/composables/useDataRefresh'
import { resolveInternalLink } from '@/utils/copilot-links'

const router = useRouter()
const copilot = useCopilotStore()

const loading = ref(false)
const loadFailed = ref(false)
const expanded = ref(false)
const items = ref<InsightItem[]>([])
const dismissedCount = ref(0)
const pushPref = reactive<{ enabled: boolean; min_severity: 'warning' | 'critical' }>({
  enabled: false,
  min_severity: 'warning',
})

const visibleItems = computed(() => (expanded.value ? items.value : items.value.slice(0, 3)))
const criticalCount = computed(() => items.value.filter((i) => i.severity === 'critical').length)
const warningCount = computed(() => items.value.filter((i) => i.severity === 'warning').length)

async function loadInsights() {
  loading.value = true
  try {
    const res = await insightsApi.getInsights()
    items.value = Array.isArray(res?.items) ? res.items : []
    dismissedCount.value = Number(res?.dismissed_count ?? 0)
    loadFailed.value = false
  } catch {
    loadFailed.value = true
  } finally {
    loading.value = false
  }
}

async function loadPushPref() {
  try {
    const pref = await insightsApi.getPushPref()
    if (pref) {
      pushPref.enabled = Boolean(pref.enabled)
      pushPref.min_severity = pref.min_severity === 'critical' ? 'critical' : 'warning'
    }
  } catch {
    /* ignore */
  }
}

async function savePushPref() {
  try {
    await insightsApi.updatePushPref({
      enabled: pushPref.enabled,
      min_severity: pushPref.min_severity,
    })
  } catch {
    /* ignore */
  }
}

async function handleDismiss(fingerprint: string, days: number) {
  items.value = items.value.filter((i) => i.fingerprint !== fingerprint)
  dismissedCount.value += 1
  try {
    await insightsApi.dismissInsight(fingerprint, days)
  } catch {
    void loadInsights()
  }
}

async function handleRestoreAll() {
  try {
    await insightsApi.restoreInsights()
    await loadInsights()
  } catch {
    /* ignore */
  }
}

function handleCopilotAction(item: InsightItem) {
  const act = item.copilot_action
  if (act.mode === 'workflow' && act.workflow_id) {
    void copilot.runContextualWorkflow(act.workflow_id, act.workflow_params)
    return
  }
  if (act.prompt) {
    void copilot.askWithContext(act.prompt, {
      overrideContext: act.page_context,
    })
  }
}

function handleDeepLink(href: string) {
  const target = resolveInternalLink(href)
  if (target && router) {
    void router.push(target)
  }
}

useDataRefresh(
  ['expenses', 'transactions', 'assets', 'accounts', 'plans', 'categories', 'tags', 'reports'],
  loadInsights,
)

onMounted(() => {
  void loadInsights()
  void loadPushPref()
})
</script>

<style scoped>
.proactive-insights-wrap {
  margin-bottom: 0;
}

.insights-healthy-strip,
.insights-degraded-strip {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 10px 16px;
  border-radius: var(--mf-radius-lg);
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  font-size: 13px;
}

.strip-left {
  display: flex;
  align-items: center;
  gap: 8px;
  color: var(--mf-text-main);
}

.strip-icon.is-ok {
  color: var(--el-color-success);
  font-size: 16px;
}

.strip-icon.is-muted {
  color: var(--mf-text-muted);
  font-size: 16px;
}

.insights-panel {
  border-radius: var(--mf-radius-lg);
  padding: 16px;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
}

.insights-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 12px;
  gap: 8px;
}

.header-left,
.header-right {
  display: flex;
  align-items: center;
  gap: 8px;
}

.panel-icon {
  color: var(--el-color-primary);
  font-size: 18px;
}

.panel-title {
  font-family: var(--mf-font-serif);
  font-size: 15px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.sev-pill {
  font-size: 11px;
  font-weight: 600;
  padding: 2px 8px;
  border-radius: 999px;
}

.sev-pill.is-critical {
  background: var(--mf-danger-light);
  color: var(--mf-danger);
  border: 1px solid var(--mf-danger-border);
}

.sev-pill.is-warning {
  background: var(--mf-warning-light);
  color: var(--mf-warning);
  border: 1px solid var(--mf-warning-border);
}

.insights-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
  gap: 12px;
}

.insight-item-card {
  position: relative;
  border-radius: var(--mf-radius-md);
  padding: 12px 14px;
  border: 1px solid var(--mf-border-subtle);
  border-left-width: 3px;
  background: var(--mf-surface-muted);
  display: flex;
  flex-direction: column;
  gap: 8px;
  transition: var(--mf-transition);
}
.insight-item-card:hover {
  border-color: var(--mf-border-hover);
  background: var(--mf-surface-hover);
}

.insight-item-card.sev-critical {
  border-left-color: var(--el-color-danger);
}

.insight-item-card.sev-warning {
  border-left-color: var(--el-color-warning);
}

.insight-item-card.sev-info {
  border-left-color: var(--el-color-primary);
}

.card-top {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.card-title-row {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
}

.sev-dot {
  width: 7px;
  height: 7px;
  border-radius: 50%;
  flex-shrink: 0;
}

.sev-dot.sev-critical {
  background: var(--el-color-danger);
}
.sev-dot.sev-warning {
  background: var(--el-color-warning);
}
.sev-dot.sev-info {
  background: var(--el-color-primary);
}

.card-title {
  margin: 0;
  font-size: 13.5px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.card-more-btn {
  border: none;
  background: transparent;
  color: var(--mf-text-muted);
  cursor: pointer;
  padding: 2px 4px;
  border-radius: 4px;
}

.card-more-btn:hover {
  background: var(--el-fill-color-light);
}

.card-summary {
  margin: 0;
  font-size: 12.5px;
  line-height: 1.5;
  color: var(--mf-text-muted);
}

.card-metric-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  font-size: 12px;
  padding: 4px 8px;
  border-radius: 6px;
  background: var(--mf-surface-card);
}

.metric-lbl {
  color: var(--mf-text-muted);
}

.metric-val {
  font-weight: 600;
  color: var(--mf-text-main);
}

.card-actions {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  margin-top: auto;
}

.insights-expand-row {
  margin-top: 10px;
  text-align: center;
}

.push-pref-popover {
  display: flex;
  flex-direction: column;
  gap: 10px;
  font-size: 12.5px;
}

.pref-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.pref-hint {
  font-size: 11.5px;
  color: var(--mf-text-muted);
  display: flex;
  align-items: center;
  justify-content: space-between;
}
</style>
