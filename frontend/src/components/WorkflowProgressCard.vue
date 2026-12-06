<template>
  <div class="workflow-card-wrapper" :class="`status-${workflowData.status}`">
    <!-- Header -->
    <div
      class="workflow-header"
      role="button"
      :aria-expanded="expanded"
      aria-label="工作流详情"
      @click="expanded = !expanded"
    >
      <div class="header-left">
        <div class="wf-icon-badge" aria-hidden="true">
          <Icon icon="ph:git-merge" class="wf-icon" />
        </div>
        <div class="wf-title-group">
          <div class="wf-title">{{ workflowData.title }}</div>
          <div class="wf-subtitle">
            <span v-if="workflowData.status === 'running'" class="status-tag running">
              <span class="pulse-dot"></span>
              执行中 ({{ completedCount }}/{{ workflowData.total_steps }})
              <span v-if="workflowData.progress !== undefined" class="progress-text"
                >· {{ Math.round(workflowData.progress * 100) }}%</span
              >
              <span v-if="formattedElapsed" class="elapsed-text"
                >· 已耗时 {{ formattedElapsed }}</span
              >
              <span v-if="etaText" class="eta-text">· 预计剩余 {{ etaText }}</span>
            </span>
            <span v-else-if="workflowData.status === 'completed'" class="status-tag completed">
              <Icon icon="ph:check-bold" />
              已完成全部 {{ workflowData.total_steps }} 个流水线步骤
              <span v-if="formattedElapsed" class="elapsed-text"
                >· 总耗时 {{ formattedElapsed }}</span
              >
            </span>
            <span v-else-if="workflowData.status === 'cancelled'" class="status-tag cancelled">
              <Icon icon="ph:prohibit" />
              已取消
            </span>
            <span v-else class="status-tag error">
              <Icon icon="ph:warning-circle" />
              执行异常
            </span>
          </div>
        </div>
      </div>
      <div class="header-right">
        <button
          v-if="workflowData.status === 'error'"
          class="retry-btn"
          type="button"
          title="重试此工作流"
          aria-label="重试工作流"
          @click.stop="retryWorkflow"
        >
          <Icon icon="ph:arrow-counter-clockwise" />
          <span>重试</span>
        </button>
        <button
          v-if="workflowData.status === 'completed'"
          class="trace-btn"
          type="button"
          title="查看追踪日志"
          aria-label="查看AI追踪日志"
          @click.stop="viewTraces"
        >
          <Icon icon="ph:stack" />
          <span>追踪</span>
        </button>
        <button
          class="toggle-btn"
          type="button"
          :title="expanded ? '收起步骤明细' : '展开步骤明细'"
          aria-label="切换步骤明细"
        >
          <Icon :icon="expanded ? 'ph:caret-up-bold' : 'ph:caret-down-bold'" />
        </button>
      </div>
    </div>

    <!-- Steps Timeline (Collapsible) -->
    <div v-show="expanded" class="workflow-steps-timeline">
      <div
        v-for="(step, idx) in workflowData.steps"
        :key="step.step_id || idx"
        class="timeline-step-row"
        :class="`step-${step.status}`"
      >
        <div class="step-indicator">
          <div class="step-icon-box">
            <Icon
              v-if="step.status === 'completed'"
              icon="ph:check-circle-fill"
              class="icon-completed"
            />
            <span v-else-if="step.status === 'running'" class="step-spinner"></span>
            <span v-else-if="step.status === 'skipped'" class="icon-skipped" aria-label="步骤已跳过"
              >–</span
            >
            <span v-else-if="step.status === 'error'" class="icon-error" aria-label="步骤失败"
              >✕</span
            >
            <span v-else class="step-num">{{ idx + 1 }}</span>
          </div>
          <div v-if="idx < workflowData.steps.length - 1" class="step-line"></div>
        </div>

        <div class="step-content">
          <div class="step-header">
            <span class="step-title">{{ step.title }}</span>
            <span v-if="step.status === 'completed'" class="step-badge-done">已完成</span>
            <span v-else-if="step.status === 'running'" class="step-badge-running"
              >分析处理中...</span
            >
            <span v-else-if="step.status === 'skipped'" class="step-badge-skipped">已跳过</span>
            <span v-else-if="step.status === 'error'" class="step-badge-error">失败</span>
          </div>
          <div v-if="step.summary" class="step-summary">
            {{ step.summary }}
          </div>
        </div>
      </div>
    </div>

    <!-- Result Summary (when completed) -->
    <div
      v-if="workflowData.status === 'completed' && workflowResultSummary"
      class="workflow-result-summary"
    >
      <div class="result-header">
        <Icon icon="ph:check-circle" class="result-icon" />
        <span class="result-title">执行结果摘要</span>
      </div>
      <div class="result-content">
        <div v-for="(item, i) in workflowResultSummary" :key="i" class="result-item">
          <span class="result-item-label">{{ item.label }}:</span>
          <span class="result-item-value">{{ item.value }}</span>
        </div>
      </div>
    </div>

    <!-- Contextual Actions Bar & Follow-up Chips (when completed) -->
    <div v-if="workflowData.status === 'completed'" class="workflow-actions-wrapper">
      <div class="action-buttons-row">
        <!-- Workflow specific action buttons -->
        <button
          v-if="workflowData.workflow_id === 'wf_portfolio_rebalance'"
          class="action-pill-btn primary"
          @click="navigateToTransactions"
        >
          <Icon icon="ph:arrows-left-right-bold" />
          <span>跳转记账 / 调仓管理</span>
        </button>

        <button
          v-else-if="
            workflowData.workflow_id === 'wf_budget_guard' ||
            workflowData.workflow_id === 'wf_expense_decision'
          "
          class="action-pill-btn primary"
          @click="navigateToCategories"
        >
          <Icon icon="ph:sliders-horizontal-bold" />
          <span>调整分类预算上限</span>
        </button>

        <button
          v-else-if="workflowData.workflow_id === 'wf_subscription_audit'"
          class="action-pill-btn primary"
          @click="navigateToDailyExpenses"
        >
          <Icon icon="ph:receipt-bold" />
          <span>查看日常开支明细</span>
        </button>

        <!-- Common actions -->
        <button class="action-pill-btn" @click="copySummary">
          <Icon icon="ph:copy" />
          <span>复制精炼摘要</span>
        </button>

        <button class="action-pill-btn" @click="exportReport">
          <Icon icon="ph:download-simple" />
          <span>导出分析报告</span>
        </button>
      </div>

      <!-- Follow-up Prompt Chips -->
      <div v-if="followUpPrompts.length > 0" class="follow-up-prompts-row">
        <span class="follow-up-label">
          <Icon icon="ph:sparkle" />
          <span>智能追问：</span>
        </span>
        <button
          v-for="(prompt, idx) in followUpPrompts"
          :key="idx"
          class="follow-up-chip"
          :disabled="chatStore.isStreaming"
          @click="sendFollowUp(prompt)"
        >
          <span>{{ prompt }}</span>
          <Icon icon="ph:arrow-up-right-bold" class="chip-arrow" />
        </button>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, watch, onMounted, onUnmounted } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { ElMessage } from 'element-plus'
import type { WorkflowRunState } from '@/types'
import { useChatStore } from '@/stores/chat'
import { localToday } from '@/utils/format'
import { isMobileMode } from '@/utils/http'
import { copyTextToClipboard } from '@/utils/clipboard'

const props = defineProps<{
  workflowData: WorkflowRunState
}>()

const router = useRouter()
const chatStore = useChatStore()

const expanded = ref(true)
const stepStartTime = ref<number | null>(null)
const elapsedTimeMs = ref(0)
let timerId: ReturnType<typeof setInterval> | null = null
let collapseTimer: ReturnType<typeof setTimeout> | null = null

function findWorkflowMessage() {
  const msgs = chatStore.messages
  const exact = msgs.find((m) => m.workflowData === props.workflowData)
  if (exact) return exact
  for (let i = msgs.length - 1; i >= 0; i--) {
    if (msgs[i]?.workflowData?.workflow_id === props.workflowData.workflow_id) {
      return msgs[i]
    }
  }
  return undefined
}

const completedCount = computed(() => {
  return props.workflowData.steps.filter((s) => s.status === 'completed').length
})

const formattedElapsed = computed(() => {
  const s = Math.floor(elapsedTimeMs.value / 1000)
  if (s <= 0) return ''
  if (s < 60) return `${s}秒`
  const m = Math.floor(s / 60)
  const rem = s % 60
  return `${m}分${rem}秒`
})

// ETA estimation based on step progress
const etaText = computed(() => {
  if (props.workflowData.status !== 'running') return ''
  const total = props.workflowData.total_steps
  const done = completedCount.value
  if (total === 0 || done === 0) return ''
  const remainingSteps = total - done
  const etaSeconds = remainingSteps * 3
  if (etaSeconds < 60) return `${etaSeconds}秒`
  return `${Math.ceil(etaSeconds / 60)}分钟`
})

// Parse result summary from assistant message content
const workflowResultSummary = computed(() => {
  if (props.workflowData.status !== 'completed') return null
  const wfMsg = findWorkflowMessage()
  if (!wfMsg || !wfMsg.content) return null
  const summary: { label: string; value: string }[] = []
  const lines = wfMsg.content.split('\n').filter((l) => l.trim())
  for (const line of lines) {
    const match = line.match(/^[-*]\s*\*\*([^*]+)\*\*[:：]?\s*(.+)$/i)
    if (match) {
      summary.push({ label: match[1]!.trim(), value: match[2]!.trim() })
    }
  }
  return summary.length > 0 ? summary : null
})

// Contextual follow-up suggestions
const followUpPrompts = computed(() => {
  const id = props.workflowData.workflow_id
  if (id === 'wf_monthly_review') {
    return ['分析本月支出占比最高的三个品类及异常交易', '对比上月收支并给出下月刚性开支削减建议']
  } else if (id === 'wf_portfolio_rebalance') {
    return ['测算分批调仓执行对当前资金流的影响', '查看各类资产的历史年化收益与波动率']
  } else if (id === 'wf_budget_guard' || id === 'wf_expense_decision') {
    return ['如果进行这笔支出，未来3个月现金流安全吗？', '帮我测算若采用分期方式还款的总利息成本']
  } else if (id === 'wf_payday_split') {
    return [
      '按激进型（生活40/定投30/还贷20/应急10）重新测算',
      '查看我当前的应急金账户余额是否满足刚性需求',
    ]
  } else if (id === 'wf_cashflow_forecast') {
    return [
      '若发生一笔 10000 元的突发支出，现金流会在哪个月见底？',
      '推荐合理的流动资金收益增强理财配比',
    ]
  }
  return ['结合我的历史资产给出针对性的优化行动项', '将上述分析结论生成一份执行备忘录']
})

function retryWorkflow() {
  if (!props.workflowData.workflow_id) return
  chatStore.runWorkflow(props.workflowData.workflow_id)
  ElMessage.info('正在重新执行工作流...')
}

function viewTraces() {
  if (isMobileMode()) {
    ElMessage.info('请在桌面端查看 AI 审计追踪')
    return
  }
  router.push({ name: 'AiTraces', query: { workflow_id: props.workflowData.workflow_id } })
}

function navigateToTransactions() {
  router.push({ path: isMobileMode() ? '/m/transactions' : '/transactions' })
}

function navigateToCategories() {
  router.push({ path: isMobileMode() ? '/m/categories' : '/categories' })
}

function navigateToDailyExpenses() {
  router.push({ path: isMobileMode() ? '/m/expenses' : '/daily-expenses' })
}

async function copySummary() {
  if (workflowResultSummary.value && workflowResultSummary.value.length > 0) {
    const text = workflowResultSummary.value.map((i) => `${i.label}: ${i.value}`).join('\n')
    const ok = await copyTextToClipboard(text)
    if (ok) ElMessage.success('已复制执行结果摘要到剪贴板')
    else ElMessage.error('复制失败，请手动复制')
  } else {
    const wfMsg = findWorkflowMessage()
    if (wfMsg?.content) {
      const ok = await copyTextToClipboard(wfMsg.content)
      if (ok) ElMessage.success('已复制分析报告全文')
      else ElMessage.error('复制失败，请手动复制')
    }
  }
}

function exportReport() {
  const wfMsg = findWorkflowMessage()
  const content = wfMsg?.content || `${props.workflowData.title} 分析报告`
  const blob = new Blob([content], { type: 'text/markdown;charset=utf-8' })
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = `${props.workflowData.title}_${localToday()}.md`
  a.click()
  URL.revokeObjectURL(url)
  ElMessage.success('报告导出成功')
}

function sendFollowUp(prompt: string) {
  chatStore.sendMessage(prompt)
}

function startTimer() {
  stopTimer()
  stepStartTime.value = Date.now()
  timerId = setInterval(() => {
    if (stepStartTime.value !== null) {
      elapsedTimeMs.value = Date.now() - stepStartTime.value
    }
  }, 1000)
}

function stopTimer() {
  if (timerId !== null) {
    clearInterval(timerId)
    timerId = null
  }
}

watch(
  () => props.workflowData.status,
  (newStatus) => {
    if (collapseTimer !== null) {
      clearTimeout(collapseTimer)
      collapseTimer = null
    }
    if (newStatus === 'running') {
      startTimer()
      expanded.value = true
    } else if (newStatus === 'completed') {
      stopTimer()
      collapseTimer = setTimeout(() => {
        collapseTimer = null
        if (props.workflowData.status === 'completed') {
          expanded.value = false
        }
      }, 2000)
    } else if (newStatus === 'error' || newStatus === 'cancelled') {
      stopTimer()
      expanded.value = true
    }
  },
)

onMounted(() => {
  if (props.workflowData.status === 'running') {
    startTimer()
  }
})

onUnmounted(() => {
  stopTimer()
  if (collapseTimer !== null) {
    clearTimeout(collapseTimer)
    collapseTimer = null
  }
})
</script>

<style scoped src="@/styles/workflow-progress-card.css"></style>
