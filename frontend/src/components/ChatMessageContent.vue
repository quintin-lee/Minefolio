<template>
  <div
    class="chat-message-content"
    :class="{ 'is-compact': compact }"
    @mouseover="handleMouseOver"
    @mouseout="handleMouseOut"
    @click="handleClick"
    @keydown.enter="handleKeydown"
  >
    <!-- Inline Workflow Config Card (if staged) -->
    <template v-if="workflowConfig">
      <div
        v-if="isExtracted('wf-config')"
        class="panel-ref-pill"
        @click="$emit('open-panel-item', `msg-${messageId}-wf-config`)"
      >
        <div class="ref-pill-left">
          <Icon icon="ph:sliders-horizontal-bold" class="ref-pill-icon" />
          <span class="ref-pill-label">工作流参数配置</span>
        </div>
        <div class="ref-pill-right">
          <span class="ref-pill-hint">查看分析详情</span>
          <Icon icon="ph:arrow-right-bold" class="ref-pill-arrow" />
        </div>
      </div>
      <WorkflowConfigCard v-else :message-id="messageId" :config="workflowConfig" />
    </template>

    <!-- Workflow Pipeline Progress Card (if present) -->
    <template v-else-if="workflowData">
      <div
        v-if="isExtracted('wf-progress')"
        class="panel-ref-pill"
        @click="$emit('open-panel-item', `msg-${messageId}-wf-progress`)"
      >
        <div class="ref-pill-left">
          <Icon icon="ph:git-fork-bold" class="ref-pill-icon" />
          <span class="ref-pill-label">工作流执行进度</span>
        </div>
        <div class="ref-pill-right">
          <span class="ref-pill-hint">查看分析详情</span>
          <Icon icon="ph:arrow-right-bold" class="ref-pill-arrow" />
        </div>
      </div>
      <WorkflowProgressCard v-else :workflow-data="workflowData" />
    </template>

    <!-- Thinking Mode Collapsible Card -->
    <div
      v-if="thinkingContent && thinkingContent.trim()"
      class="thinking-card"
      :class="{ 'is-streaming': isThinkingStreaming, 'is-collapsed': !isThinkingExpanded }"
    >
      <div class="thinking-header" @click="toggleThinking">
        <div class="thinking-header-left">
          <Icon
            :icon="isThinkingStreaming ? 'ph:sparkle-fill' : 'ph:brain-bold'"
            class="thinking-icon"
            :class="{ 'spinning-sparkle': isThinkingStreaming }"
          />
          <span class="thinking-status">
            {{ isThinkingStreaming ? '深度思考中...' : '已深度思考' }}
          </span>
          <span v-if="thinkingDuration > 0" class="thinking-duration">
            ({{ thinkingDuration }}s)
          </span>
        </div>
        <div class="thinking-header-right">
          <button
            type="button"
            class="thinking-action-btn"
            :title="thinkingCopied ? '已复制' : '复制思考过程'"
            aria-label="复制思考过程"
            @click.stop="copyThinkingText"
          >
            <Icon :icon="thinkingCopied ? 'ph:check-bold' : 'ph:copy-bold'" />
          </button>
          <Icon
            :icon="isThinkingExpanded ? 'ph:caret-down-bold' : 'ph:caret-right-bold'"
            class="thinking-caret"
          />
        </div>
      </div>
      <div v-if="isThinkingExpanded" ref="thinkingBodyRef" class="thinking-content-body">
        <div class="thinking-text-inner">{{ thinkingContent }}</div>
      </div>
    </div>

    <!-- Tool Calls Collapsible Card -->
    <div v-if="toolCalls && toolCalls.length" class="tool-card">
      <div class="tool-card-header" @click="toggleTools">
        <div class="tool-card-left">
          <Icon
            :icon="isToolsStreaming ? 'ph:spinner-gap' : 'ph:wrench-bold'"
            class="tool-card-icon"
            :class="{ 'spinning-sparkle': isToolsStreaming }"
          />
          <span class="tool-card-status">
            {{ isToolsStreaming ? '正在调用工具...' : `已调用 ${toolCalls.length} 个工具` }}
          </span>
          <div class="tool-steps-preview">
            <span
              v-for="(tc, i) in toolCalls"
              :key="i"
              class="tool-step-pill"
              :class="{
                'pill-pending': tc.args && !tc.result,
                'pill-done': !!tc.result,
              }"
            >
              <Icon :icon="getToolIcon(tc.name)" class="pill-icon" />
              <span class="pill-text">{{ getToolLabel(tc.name) }}</span>
            </span>
          </div>
        </div>
        <Icon
          :icon="isToolsExpanded ? 'ph:caret-down-bold' : 'ph:caret-right-bold'"
          class="tool-card-caret"
        />
      </div>
      <div v-if="isToolsExpanded" class="tool-card-body">
        <div
          v-for="(tc, i) in toolCalls"
          :key="i"
          class="tool-timeline-step tool-call-item"
          :class="{ 'step-expanded': isStepExpanded(i) }"
        >
          <div class="tool-step-header tool-call-item-header" @click="toggleStep(i)">
            <div class="step-badge">
              <span class="step-num">{{ i + 1 }}</span>
              <Icon :icon="getToolIcon(tc.name)" class="tool-item-icon" />
            </div>
            <div class="step-title-area">
              <span class="tool-step-label">{{ getToolSemanticSummary(tc.name, tc.args) }}</span>
              <span class="tool-call-name">{{ tc.name }}</span>
            </div>
            <div class="step-status-area">
              <span v-if="tc.args && !tc.result" class="tool-item-pending">
                <Icon icon="ph:spinner-gap" class="spinning-sparkle" />
                执行中...
              </span>
              <span
                v-else-if="tc.result"
                class="tool-item-done"
                :title="getResultSummary(tc.result)"
              >
                <Icon icon="ph:check-circle-bold" />
                <span>{{ getResultSummary(tc.result) }}</span>
              </span>
              <button
                type="button"
                class="tool-step-toggle"
                :title="isStepExpanded(i) ? '收起详情' : '展开参数与结果 (极客模式)'"
                :aria-expanded="isStepExpanded(i)"
                @click.stop="toggleStep(i)"
              >
                <span class="toggle-text">{{ isStepExpanded(i) ? '收起' : '详情' }}</span>
                <Icon
                  :icon="isStepExpanded(i) ? 'ph:caret-up-bold' : 'ph:caret-down-bold'"
                  class="toggle-caret"
                />
              </button>
            </div>
          </div>
          <div v-if="isStepExpanded(i)" class="tool-step-details">
            <div v-if="tc.args" class="tool-detail-section">
              <div class="tool-detail-label">
                <span>调用参数 (Arguments)</span>
              </div>
              <pre class="tool-call-args">{{ tc.args }}</pre>
            </div>
            <div v-if="tc.result" class="tool-detail-section">
              <div class="tool-detail-label">
                <span>执行结果 (Result)</span>
              </div>
              <pre class="tool-call-result">{{ tc.result }}</pre>
            </div>
          </div>
        </div>
      </div>
    </div>

    <!-- 长期财务记忆保存反馈胶囊 -->
    <div v-if="savedMemoryItems.length > 0" class="memory-saved-list">
      <div
        v-for="mem in savedMemoryItems"
        :key="mem.id"
        class="memory-saved-pill"
        :class="{ 'is-undone': undoneMemoryIds.has(mem.id) }"
      >
        <Icon icon="ph:brain-bold" class="memory-pill-icon" />
        <span class="memory-pill-text">
          {{
            undoneMemoryIds.has(mem.id) ? `已撤销记忆：${mem.summary}` : `已记住：${mem.summary}`
          }}
        </span>
        <el-button
          v-if="!undoneMemoryIds.has(mem.id)"
          link
          type="primary"
          size="small"
          :loading="undoingMemoryId === mem.id"
          @click="handleUndoMemory(mem.id)"
        >
          撤销
        </el-button>
      </div>
    </div>

    <template v-for="seg in segments" :key="seg.id">
      <!-- 若该段已被抽到面板中且非流式状态，呈现紧凑胶囊入口 -->
      <div
        v-if="isExtracted(seg.id)"
        class="panel-ref-pill"
        @click="$emit('open-panel-item', getPanelItemId(seg.id))"
      >
        <div class="ref-pill-left">
          <Icon :icon="getSegmentIcon(seg)" class="ref-pill-icon" />
          <span class="ref-pill-label">{{ getSegmentLabel(seg) }}</span>
        </div>
        <div class="ref-pill-right">
          <span class="ref-pill-hint">查看分析详情</span>
          <Icon icon="ph:arrow-right-bold" class="ref-pill-arrow" />
        </div>
      </div>

      <template v-else>
        <!-- Markdown Segment -->
        <!-- eslint-disable vue/no-v-html -- rendered via renderSafeMarkdown (DOMPurify) -->
        <div v-if="seg.type === 'markdown'" class="markdown-part" v-html="seg.renderedHtml"></div>
        <!-- eslint-enable vue/no-v-html -->

        <!-- Streaming plain-text segment: append-only, no markdown re-parse per frame -->
        <div v-else-if="seg.type === 'streaming-text'" class="markdown-part streaming-text">
          <!-- eslint-disable-next-line vue/no-v-html -- renderInlineMarkdown HTML-escapes text before formatting -->
          <span v-html="renderInlineMarkdown(seg.content)"></span>
        </div>

        <!-- Action Card Block -->
        <ActionCard
          v-else-if="seg.type === 'action' && seg.actionData"
          :action-data="seg.actionData"
          @executed="onActionExecuted(seg, $event)"
        />

        <!-- Batch Action Card Block -->
        <BatchActionCard
          v-else-if="seg.type === 'batch-action' && seg.batchActionData"
          :draft_token="seg.batchActionData.draft_token"
          :actions="seg.batchActionData.actions"
          :status="seg.batchActionData.status"
          @executed="onBatchActionExecuted(seg)"
        />

        <!-- Mermaid Diagram Block -->
        <MermaidBlock
          v-else-if="seg.type === 'mermaid'"
          :code="seg.content"
          :is-streaming="isStreaming"
        />

        <!-- Streaming Mermaid Code Block (in progress before closing ```) -->
        <div v-else-if="seg.type === 'streaming-mermaid'" class="streaming-mermaid-placeholder">
          <div class="placeholder-header">
            <div class="header-left">
              <Icon icon="ph:projector-screen-chart" class="placeholder-icon" />
              <span>Mermaid 图表生成中...</span>
            </div>
            <span class="streaming-pulse-dot"></span>
          </div>
          <pre class="streaming-code"><code>{{ seg.content }}</code></pre>
        </div>

        <!-- Generic Code Block with Syntax Highlighting & Copy -->
        <CodeBlock v-else-if="seg.type === 'code'" :code="seg.content" :lang="seg.lang" />
      </template>
    </template>
    <span v-if="showTrailingCursor" class="typing-cursor-inline"></span>
  </div>
</template>

<script lang="ts">
import { sharedMdCache, linkedMdCache } from '@/utils/chat-md-cache'
</script>

<script setup lang="ts">
import { computed, ref, watch, defineAsyncComponent, onUnmounted, nextTick } from 'vue'
import { useRouter } from 'vue-router'
import { renderSafeMarkdown } from '@/utils/markdown'
import { resolveInternalLink } from '@/utils/copilot-links'
import { copyTextToClipboard } from '@/utils/clipboard'
import { Icon } from '@iconify/vue'
import { useFinancialEntities } from '@/composables/useFinancialEntities'
import { maskAmountText } from '@/stores/display-settings'
import { ElMessage } from 'element-plus'
import ActionCard from '@/components/ActionCard.vue'
import {
  isSupportedActionType,
  normalizeActionCard,
  PROPOSE_TOOL_ACTION_MAP,
} from '@/utils/normalize-action'
import { aiMemoryApi } from '@/api/ai-memory'
import WorkflowProgressCard from '@/components/WorkflowProgressCard.vue'
import WorkflowConfigCard from '@/components/WorkflowConfigCard.vue'
import type { ProposedAction } from '@/components/ActionCard.vue'
import BatchActionCard from '@/components/BatchActionCard.vue'
import type { BatchProposedAction } from '@/components/BatchActionCard.vue'
import type { WorkflowRunState, WorkflowConfigState } from '@/types'

// Lazy-load MermaidBlock and CodeBlock to avoid bundling heavy renderers into main chat chunk
const MermaidBlock = defineAsyncComponent(() => import('@/components/MermaidBlock.vue'))
const CodeBlock = defineAsyncComponent(() => import('@/components/CodeBlock.vue'))

const { linkFinancialEntities, entitiesVersion } = useFinancialEntities()

const router = useRouter()

const props = defineProps<{
  messageId?: number
  content: string
  thinkingContent?: string
  isStreaming?: boolean
  toolCalls?: { id: string; name: string; args?: string; result?: string }[]
  workflowData?: WorkflowRunState
  workflowConfig?: WorkflowConfigState
  enableBuffer?: boolean
  extractedItemIds?: string[]
  compact?: boolean
}>()

const emit = defineEmits<{
  (e: 'open-panel-item', itemId: string): void
  (
    e: 'entity-hover',
    payload: {
      el: HTMLElement
      type: 'asset' | 'account'
      id: string
      name: string
      rect: DOMRect
    },
  ): void
  (e: 'entity-leave'): void
  (
    e: 'entity-click',
    payload: {
      el: HTMLElement
      type: 'asset' | 'account'
      id: string
      name: string
      rect: DOMRect
    },
  ): void
  (e: 'action-executed', payload: { draftToken: string }): void
}>()

interface SavedMemoryFeedback {
  id: number
  summary: string
}

const undoneMemoryIds = ref<Set<number>>(new Set())
const undoingMemoryId = ref<number | null>(null)

const savedMemoryItems = computed<SavedMemoryFeedback[]>(() => {
  if (!props.toolCalls || props.toolCalls.length === 0) return []
  const items: SavedMemoryFeedback[] = []
  const seenIds = new Set<number>()
  for (const tc of props.toolCalls) {
    if (tc.name !== 'save_user_memory' || !tc.result) continue
    try {
      const parsed = typeof tc.result === 'string' ? JSON.parse(tc.result) : tc.result
      if (parsed && parsed.memory_saved === true && Number(parsed.id) > 0) {
        const id = Number(parsed.id)
        if (seenIds.has(id)) continue
        seenIds.add(id)
        const rawSummary = String(
          parsed.title || parsed.content || parsed.memory_key || `记忆 #${id}`,
        ).trim()
        const summary = rawSummary.length > 48 ? `${rawSummary.slice(0, 48)}…` : rawSummary
        items.push({ id, summary })
      }
    } catch {
      // ignore non-JSON tool result
    }
  }
  return items
})

async function handleUndoMemory(id: number) {
  if (undoingMemoryId.value === id || undoneMemoryIds.value.has(id)) return
  undoingMemoryId.value = id
  try {
    await aiMemoryApi.deleteMemory(id)
    const next = new Set(undoneMemoryIds.value)
    next.add(id)
    undoneMemoryIds.value = next
    ElMessage.success('已撤销该条长期记忆')
  } catch (err: unknown) {
    const msg = err instanceof Error ? err.message : '撤销记忆失败'
    ElMessage.error(msg)
  } finally {
    undoingMemoryId.value = null
  }
}

function isExtracted(segId: string): boolean {
  if (
    props.compact ||
    props.isStreaming ||
    !props.extractedItemIds ||
    props.extractedItemIds.length === 0
  ) {
    return false
  }
  return (
    props.extractedItemIds.includes(segId) ||
    (props.messageId !== undefined &&
      props.extractedItemIds.includes(`msg-${props.messageId}-${segId}`))
  )
}

function getPanelItemId(segId: string): string {
  return props.messageId !== undefined ? `msg-${props.messageId}-${segId}` : segId
}

function getSegmentLabel(seg: Segment): string {
  if (seg.type === 'action') {
    switch (seg.actionData?.action_type) {
      case 'daily_expense':
        return '日常记账确认'
      case 'transfer':
        return '账户转账操作'
      case 'create_category':
        return '新建分类确认'
      case 'create_tag':
        return '新建标签确认'
      case 'savings_goal':
        return '储蓄目标确认'
      case 'transaction':
        return '资产交易确认'
      default:
        return '操作确认'
    }
  }
  if (seg.type === 'batch-action') {
    return '批量交易确认'
  }
  if (seg.type === 'mermaid') {
    return '财务分析图表'
  }
  if (seg.type === 'code') {
    return seg.lang ? `${seg.lang.toUpperCase()} 脚本` : '代码片段'
  }
  if (seg.type === 'markdown') {
    return '财务数据表格'
  }
  return '查看分析'
}

function getSegmentIcon(seg: Segment): string {
  if (seg.type === 'action') {
    switch (seg.actionData?.action_type) {
      case 'daily_expense':
        return 'ph:receipt-bold'
      case 'transfer':
        return 'ph:arrows-left-right-bold'
      case 'create_category':
        return 'ph:folder-plus-bold'
      case 'create_tag':
        return 'ph:tag-bold'
      case 'savings_goal':
        return 'ph:target-bold'
      case 'transaction':
        return 'ph:chart-line-up-bold'
      default:
        return 'ph:check-circle-bold'
    }
  }
  if (seg.type === 'batch-action') {
    return 'ph:stack-bold'
  }
  if (seg.type === 'mermaid') {
    return 'ph:chart-pie-slice-bold'
  }
  if (seg.type === 'code') {
    return 'ph:code-bold'
  }
  if (seg.type === 'markdown') {
    return 'ph:table-bold'
  }
  return 'ph:arrow-square-out-bold'
}

const debouncedContent = ref(props.content || '')
let debounceTimer: number | null = null
watch(
  () => props.content,
  (v) => {
    const val = v || ''
    if (props.isStreaming && props.enableBuffer !== false) {
      // 流式状态：SmoothStreamWriter 已经由 requestAnimationFrame 严格按帧平滑吐字。
      debouncedContent.value = val
    } else {
      // 非流式：启用短防抖，避免高频更新下的重复重排
      if (debounceTimer) clearTimeout(debounceTimer)
      debounceTimer = window.setTimeout(() => {
        debounceTimer = null
        debouncedContent.value = val
      }, 40)
    }
  },
  { immediate: true },
)
watch(
  () => props.isStreaming,
  (streaming) => {
    if (!streaming) {
      if (debounceTimer) {
        clearTimeout(debounceTimer)
        debounceTimer = null
      }
      debouncedContent.value = props.content || ''
    }
  },
)

// Thinking Mode State & Timing
const thinkingBodyRef = ref<HTMLElement | null>(null)
const manualExpanded = ref<boolean | null>(null)
const thinkingDuration = ref(0)
let thinkingTimer: number | null = null
const thinkingCopied = ref(false)
let copyThinkingTimer: number | null = null

const isThinkingStreaming = computed(() => {
  return !!props.isStreaming && !props.content && !!props.thinkingContent
})

const isThinkingExpanded = computed({
  get() {
    if (manualExpanded.value !== null) {
      return manualExpanded.value
    }
    // 若正文已开始输出或已有正文，自动平滑收拢为紧凑状态，释放垂直空间给正文阅读
    if (props.content && props.content.trim()) {
      return false
    }
    // 无正文时（思考流式阶段或纯思考阶段）：默认展开
    return true
  },
  set(val: boolean) {
    manualExpanded.value = val
  },
})

function toggleThinking() {
  isThinkingExpanded.value = !isThinkingExpanded.value
}
// Tool Calls Card State & Semantic Labels
const TOOL_META_MAP: Record<string, { label: string; icon: string }> = {
  get_daily_expenses: { label: '查询日常收支', icon: 'ph:receipt-bold' },
  get_expense_by_category: { label: '分类支出统计', icon: 'ph:chart-pie-slice-bold' },
  propose_daily_expense: { label: '拟录入收支记账', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_expense: { label: '确认记账入库', icon: 'ph:check-circle-bold' },
  propose_transfer: { label: '拟生成资金调拨', icon: 'ph:arrows-left-right-bold' },
  confirm_proposed_transfer: { label: '确认转账入库', icon: 'ph:check-circle-bold' },
  get_transactions: { label: '查询交易明细', icon: 'ph:list-dashes-bold' },
  get_expense_trend: { label: '分析支出趋势', icon: 'ph:chart-line-up-bold' },
  get_assets: { label: '获取资产持仓', icon: 'ph:vault-bold' },
  get_asset_detail: { label: '查询资产详情', icon: 'ph:info-bold' },
  get_asset_breakdown: { label: '分析资产结构', icon: 'ph:chart-polar-bold' },
  propose_batch_actions: { label: '批量拟录入交易', icon: 'ph:stack-bold' },
  get_summary: { label: '读取财务全景概况', icon: 'ph:presentation-chart-bold' },
  get_categories: { label: '读取分类字典', icon: 'ph:folder-bold' },
  get_tags: { label: '读取消费标签', icon: 'ph:tag-bold' },
  get_expense_by_tag: { label: '标签支出统计', icon: 'ph:tags-bold' },
  get_ledgers: { label: '读取账本列表', icon: 'ph:books-bold' },
  get_ledger_detail: { label: '查询账本详情', icon: 'ph:book-open-bold' },
  get_accounts: { label: '读取资金账户', icon: 'ph:bank-bold' },
  get_budget_status: { label: '核算预算执行', icon: 'ph:gauge-bold' },
  get_savings_goals: { label: '查询储蓄目标', icon: 'ph:target-bold' },
  get_dca_plans: { label: '查询定投计划', icon: 'ph:calendar-dots-bold' },
  get_cashflow_schedules: { label: '查询现金流计划', icon: 'ph:arrows-clockwise-bold' },
  propose_create_category: { label: '拟创建分类', icon: 'ph:folder-plus-bold' },
  confirm_proposed_category: { label: '确认创建分类', icon: 'ph:check-circle-bold' },
  propose_create_tag: { label: '拟创建标签', icon: 'ph:tag-bold' },
  confirm_proposed_tag: { label: '确认创建标签', icon: 'ph:check-circle-bold' },
  propose_savings_goal: { label: '拟保存储蓄目标', icon: 'ph:target-bold' },
  confirm_proposed_savings_goal: { label: '确认保存目标', icon: 'ph:check-circle-bold' },
  propose_delete_savings_goal: { label: '拟删除储蓄目标', icon: 'ph:trash-bold' },
  confirm_proposed_delete_savings_goal: { label: '确认删除目标', icon: 'ph:trash-bold' },
  propose_transaction: { label: '拟录入资产交易', icon: 'ph:chart-line-up-bold' },
  confirm_proposed_transaction: { label: '确认交易入库', icon: 'ph:check-circle-bold' },
  propose_update_daily_expense: { label: '拟修改收支记录', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_daily_expense: { label: '确认修改收支', icon: 'ph:check-circle-bold' },
  propose_delete_daily_expense: { label: '拟删除收支记录', icon: 'ph:trash-bold' },
  confirm_proposed_delete_daily_expense: { label: '确认删除收支', icon: 'ph:trash-bold' },
  propose_update_transaction: { label: '拟修改资产交易', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_transaction: { label: '确认修改交易', icon: 'ph:check-circle-bold' },
  propose_delete_transaction: { label: '拟删除资产交易', icon: 'ph:trash-bold' },
  confirm_proposed_delete_transaction: { label: '确认删除交易', icon: 'ph:trash-bold' },
  propose_create_asset: { label: '拟新建资产账户', icon: 'ph:wallet-bold' },
  confirm_proposed_create_asset: { label: '确认创建账户', icon: 'ph:check-circle-bold' },
  propose_update_asset: { label: '拟修改资产账户', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_asset: { label: '确认更新账户', icon: 'ph:check-circle-bold' },
  propose_delete_asset: { label: '拟删除资产账户', icon: 'ph:trash-bold' },
  confirm_proposed_delete_asset: { label: '确认删除账户', icon: 'ph:trash-bold' },
  propose_set_budget: { label: '拟设置月度预算', icon: 'ph:gauge-bold' },
  confirm_proposed_set_budget: { label: '确认设置预算', icon: 'ph:check-circle-bold' },
  propose_delete_budget: { label: '拟删除月度预算', icon: 'ph:trash-bold' },
  confirm_proposed_delete_budget: { label: '确认删除预算', icon: 'ph:trash-bold' },
  propose_create_dca_plan: { label: '拟创建定投计划', icon: 'ph:calendar-plus-bold' },
  confirm_proposed_create_dca_plan: { label: '确认创建定投', icon: 'ph:check-circle-bold' },
  propose_update_dca_plan: { label: '拟修改定投计划', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_dca_plan: { label: '确认更新定投', icon: 'ph:check-circle-bold' },
  propose_toggle_dca_plan: { label: '拟切换定投状态', icon: 'ph:toggle-right-bold' },
  confirm_proposed_toggle_dca_plan: { label: '确认切换定投', icon: 'ph:check-circle-bold' },
  propose_delete_dca_plan: { label: '拟删除定投计划', icon: 'ph:trash-bold' },
  confirm_proposed_delete_dca_plan: { label: '确认删除定投', icon: 'ph:trash-bold' },
  list_user_memories: { label: '读取长期财务记忆', icon: 'ph:brain-bold' },
  save_user_memory: { label: '记住个人财务偏好', icon: 'ph:brain-bold' },
  delete_user_memory: { label: '遗忘指定财务记忆', icon: 'ph:eraser-bold' },
  get_exchange_rate: { label: '查询外汇汇率', icon: 'ph:currency-circle-dollar-bold' },
  get_market_pulse: { label: '读取市场脉搏', icon: 'ph:newspaper-bold' },
  list_skills: { label: '列出可用技能', icon: 'ph:sparkle-bold' },
  use_skill: { label: '调用领域技能', icon: 'ph:magic-wand-bold' },
  web_search: { label: '全网实时检索', icon: 'ph:globe-bold' },
  fetch_webpage: { label: '读取网页正文', icon: 'ph:article-bold' },
  analyze_financial_health: { label: '财务健康度体检', icon: 'ph:heartbeat-bold' },
  calculate_compound_interest: { label: '计算复利回报', icon: 'ph:percent-bold' },
  calculate_loan_repayment: { label: '计算还款排期', icon: 'ph:calendar-check-bold' },
  get_current_time: { label: '获取当前时间', icon: 'ph:clock-bold' },
  calculate_date_range: { label: '核算时间周期', icon: 'ph:calendar-blank-bold' },
  execute_workflow_step: { label: '执行工作流步骤', icon: 'ph:git-merge-bold' },
  query_assets: { label: '查询持仓资产', icon: 'ph:vault-bold' },
  list_assets: { label: '获取资产列表', icon: 'ph:vault-bold' },
  sync_quotes: { label: '同步市场行情', icon: 'ph:trend-up-bold' },
  fetch_market_index: { label: '查询大盘指数', icon: 'ph:chart-line-bold' },
}

function formatFallbackToolName(name: string): string {
  if (!name) return '未知工具'
  return name
    .replace(/[_-]+/g, ' ')
    .trim()
    .replace(/\b\w/g, (c) => c.toUpperCase())
}

function getToolLabel(name: string): string {
  return TOOL_META_MAP[name]?.label || formatFallbackToolName(name)
}

function getToolSemanticSummary(name: string, argsStr?: string): string {
  const baseLabel = getToolLabel(name)
  if (!argsStr || !argsStr.trim()) return baseLabel

  try {
    const parsed = JSON.parse(argsStr)
    if (typeof parsed !== 'object' || !parsed) return baseLabel

    if (name === 'web_search' && parsed.query) {
      return `搜索: "${parsed.query}"`
    }
    if (name === 'fetch_webpage' && parsed.url) {
      const shortUrl = String(parsed.url)
        .replace(/^https?:\/\//, '')
        .split('/')[0]
      return `读取网页: ${shortUrl}`
    }
    if (name === 'get_daily_expenses') {
      if (parsed.start_date && parsed.end_date) {
        return `检索流水: ${parsed.start_date} ~ ${parsed.end_date}`
      }
      if (parsed.start_date) {
        return `检索 ${parsed.start_date} 起流水`
      }
    }
    if (name === 'get_expense_by_category' && parsed.category_name) {
      return `分类统计: 【${parsed.category_name}】开销`
    }
    if (name === 'get_asset_detail' && (parsed.asset_name || parsed.asset_id)) {
      return `查询资产: ${parsed.asset_name || `ID #${parsed.asset_id}`}`
    }
    if (name === 'propose_daily_expense') {
      const amt = parsed.amount ? maskAmountText(`¥${parsed.amount}`) : ''
      const note = parsed.note || parsed.category_name || ''
      return `拟记账: ${amt} ${note}`.trim()
    }
    if (name === 'propose_transfer') {
      const amt = parsed.amount ? maskAmountText(`¥${parsed.amount}`) : ''
      return `拟调拨资金: ${amt}`.trim()
    }
    if (name === 'propose_create_category' && parsed.name) {
      return `拟建分类: ${parsed.name}`
    }
    if (name === 'propose_create_tag' && parsed.name) {
      return `拟建标签: ${parsed.name}`
    }
    if (name === 'propose_savings_goal' && parsed.name) {
      return `拟设目标: ${parsed.name}`
    }
    if (name === 'propose_transaction' && parsed.transaction_type) {
      const amt = parsed.amount ? maskAmountText(`¥${parsed.amount}`) : ''
      return `拟录交易(${parsed.transaction_type}): ${amt}`.trim()
    }
    if (name === 'get_budget_status' && parsed.month) {
      return `预算执行: ${parsed.month}`
    }
    if (name === 'get_exchange_rate' && (parsed.from_currency || parsed.to_currency)) {
      return `汇率换算: ${parsed.from_currency || ''} ➔ ${parsed.to_currency || 'CNY'}`
    }
    if (name === 'calculate_compound_interest' && parsed.principal) {
      return `复利测算: 本金 ${maskAmountText(`¥${parsed.principal}`)}`
    }
    if (name === 'calculate_loan_repayment' && parsed.principal) {
      return `还款测算: 贷款 ${maskAmountText(`¥${parsed.principal}`)}`
    }
    if (name === 'execute_workflow_step' && parsed.step_title) {
      return `步骤: ${parsed.step_title}`
    }
  } catch {
    // fallback to base label
  }

  return baseLabel
}

function getResultSummary(resultStr?: string): string {
  if (!resultStr || !resultStr.trim()) return '完成'
  try {
    const res = JSON.parse(resultStr)
    if (Array.isArray(res)) {
      return `返回 ${res.length} 条数据`
    }
    if (res && typeof res === 'object') {
      if (Array.isArray(res.items)) return `返回 ${res.items.length} 条数据`
      if (Array.isArray(res.data)) return `返回 ${res.data.length} 条数据`
      if (res.total !== undefined) return `共 ${res.total} 笔`
      if (res.status === 'ok' || res.code === 0) return '执行成功'
    }
  } catch {
    if (resultStr.length < 24) return resultStr
  }
  return '完成'
}

function getToolIcon(name: string): string {
  return TOOL_META_MAP[name]?.icon || 'ph:cube-bold'
}

const toolsManualExpanded = ref<boolean | null>(null)
const expandedStepIndices = ref(new Set<number>())

function isStepExpanded(idx: number): boolean {
  return expandedStepIndices.value.has(idx)
}

function toggleStep(idx: number) {
  const next = new Set(expandedStepIndices.value)
  if (next.has(idx)) {
    next.delete(idx)
  } else {
    next.add(idx)
  }
  expandedStepIndices.value = next
}

const isToolsStreaming = computed(() => {
  return !!props.isStreaming && !!props.toolCalls?.some((tc) => !tc.result)
})
const isToolsExpanded = computed({
  get() {
    if (toolsManualExpanded.value !== null) {
      return toolsManualExpanded.value
    }
    return isToolsStreaming.value
  },
  set(val: boolean) {
    toolsManualExpanded.value = val
  },
})

function toggleTools() {
  isToolsExpanded.value = !isToolsExpanded.value
}

watch(
  () => props.messageId,
  () => {
    manualExpanded.value = null
    toolsManualExpanded.value = null
    thinkingDuration.value = 0
    expandedStepIndices.value = new Set()
  },
)

watch(
  isThinkingStreaming,
  (streaming) => {
    if (streaming) {
      if (!thinkingTimer) {
        thinkingDuration.value = 1
        thinkingTimer = window.setInterval(() => {
          thinkingDuration.value += 1
        }, 1000)
      }
    } else {
      if (thinkingTimer) {
        clearInterval(thinkingTimer)
        thinkingTimer = null
      }
    }
  },
  { immediate: true },
)

// 思考中微滚动跟随：流式吐字时若接近底部则平滑下滚
watch(
  () => props.thinkingContent,
  () => {
    if (isThinkingStreaming.value && thinkingBodyRef.value) {
      nextTick(() => {
        const el = thinkingBodyRef.value
        if (!el) return
        const isNearBottom = el.scrollHeight - el.scrollTop - el.clientHeight < 150
        if (isNearBottom) {
          el.scrollTo({
            top: el.scrollHeight,
            behavior: 'smooth',
          })
        }
      })
    }
  },
)

async function copyThinkingText() {
  if (!props.thinkingContent) return
  const ok = await copyTextToClipboard(props.thinkingContent)
  if (ok) {
    thinkingCopied.value = true
    if (copyThinkingTimer) clearTimeout(copyThinkingTimer)
    copyThinkingTimer = window.setTimeout(() => {
      thinkingCopied.value = false
    }, 2000)
  }
}

onUnmounted(() => {
  if (debounceTimer) clearTimeout(debounceTimer)
  if (thinkingTimer) clearInterval(thinkingTimer)
  if (copyThinkingTimer) clearTimeout(copyThinkingTimer)
})

// 记录本组件生命周期内已确认执行的 draft_token，以便 segments computed 重算时保持"已执行"状态
const executedTokens = ref(new Set<string>())

function onActionExecuted(seg: Segment, action: ProposedAction) {
  if (seg.actionData) {
    seg.actionData.status = 'executed'
  }
  const token = action.data?.draft_token
  if (token) {
    executedTokens.value = new Set([...executedTokens.value, token])
    emit('action-executed', { draftToken: token })
  }
}

function onBatchActionExecuted(seg: Segment) {
  const token = seg.batchActionData?.draft_token
  if (token) {
    executedTokens.value = new Set([...executedTokens.value, token])
    if (seg.batchActionData) {
      seg.batchActionData.status = 'executed'
    }
    emit('action-executed', { draftToken: token })
  }
}

interface Segment {
  id: string
  type:
    | 'markdown'
    | 'streaming-text'
    | 'mermaid'
    | 'streaming-mermaid'
    | 'action'
    | 'batch-action'
    | 'code'
  content: string
  lang?: string
  renderedHtml?: string
  actionData?: ProposedAction
  batchActionData?: {
    draft_token: string
    actions: BatchProposedAction[]
    status?: 'pending' | 'executing' | 'executed' | 'cancelled'
  }
}

const showTrailingCursor = computed(() => props.isStreaming && props.enableBuffer !== false)

const MD_CACHE_LIMIT = 120
// Module-level shared markdown cache is managed via sharedMdCache below

/**
 * 流式尾段轻量行内渲染：只处理粗体/斜体/行内代码/删除线，不跑完整 marked 解析。
 * 目的是消除流式期间 **粗体**、`代码` 等语法以原始符号裸露、段落结束才跳变的问题。
 * 输出已 HTML 转义，天然免疫注入，无需 DOMPurify 二次过滤。
 */
function renderInlineMarkdown(text: string): string {
  const formatPlain = (plain: string): string => {
    const esc = plain.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
    return esc
      .replace(/\*\*([^*\n]+)\*\*/g, '<strong>$1</strong>')
      .replace(/(^|[^*])\*([^*\n]+)\*/g, '$1<em>$2</em>')
      .replace(/~~([^~\n]+)~~/g, '<del>$1</del>')
  }

  return text
    .split(/(`[^`\n]+`)/g)
    .map((part) => {
      if (part.startsWith('`') && part.endsWith('`') && part.length >= 2) {
        const code = part
          .slice(1, -1)
          .replace(/&/g, '&amp;')
          .replace(/</g, '&lt;')
          .replace(/>/g, '&gt;')
        return `<code>${code}</code>`
      }
      return formatPlain(part)
    })
    .join('')
}

function renderMarkdown(text?: string): string {
  if (!text) return ''
  const linkedKey = `${entitiesVersion.value}::${text}`
  const cachedLinked = linkedMdCache.get(linkedKey)
  if (cachedLinked !== undefined) return cachedLinked

  let html = sharedMdCache.get(text)
  if (html === undefined) {
    html = renderSafeMarkdown(text)
    if (sharedMdCache.size >= MD_CACHE_LIMIT) {
      const firstKey = sharedMdCache.keys().next().value as string
      sharedMdCache.delete(firstKey)
    }
    sharedMdCache.set(text, html)
  }
  const linked = linkFinancialEntities(html)
  if (linkedMdCache.size >= MD_CACHE_LIMIT) {
    const firstKey = linkedMdCache.keys().next().value as string
    linkedMdCache.delete(firstKey)
  }
  linkedMdCache.set(linkedKey, linked)
  return linked
}

function handleMouseOver(e: MouseEvent) {
  const target = (e.target as HTMLElement)?.closest('.mf-entity-badge') as HTMLElement | null
  if (target) {
    const type = target.getAttribute('data-entity-type') as 'asset' | 'account'
    const id = target.getAttribute('data-entity-id')
    const name = target.getAttribute('data-entity-name') || target.textContent || ''
    if (type && id) {
      emit('entity-hover', {
        el: target,
        type,
        id,
        name,
        rect: target.getBoundingClientRect(),
      })
    }
  }
}

function handleMouseOut(e: MouseEvent) {
  const target = (e.target as HTMLElement)?.closest('.mf-entity-badge')
  if (target) {
    emit('entity-leave')
  }
}

function navigateInternalChip(el: HTMLElement | null) {
  const linkEl = el?.closest('.mf-copilot-link') as HTMLElement | null
  if (!linkEl) return false
  const href = linkEl.getAttribute('data-copilot-href') || ''
  const target = resolveInternalLink(href)
  if (target && router) {
    void router.push(target)
    return true
  }
  return false
}

function handleKeydown(e: KeyboardEvent) {
  if (e.key === 'Enter' && navigateInternalChip(e.target as HTMLElement | null)) {
    e.preventDefault()
  }
}

function handleClick(e: MouseEvent) {
  if (navigateInternalChip(e.target as HTMLElement | null)) {
    e.preventDefault()
    return
  }
  const target = (e.target as HTMLElement)?.closest('.mf-entity-badge') as HTMLElement | null
  if (target) {
    const type = target.getAttribute('data-entity-type') as 'asset' | 'account'
    const id = target.getAttribute('data-entity-id')
    const name = target.getAttribute('data-entity-name') || target.textContent || ''
    if (type && id) {
      emit('entity-click', {
        el: target,
        type,
        id,
        name,
        rect: target.getBoundingClientRect(),
      })
    }
  }
}

const segments = computed<Segment[]>(() => {
  const text = debouncedContent.value || ''
  if (!text) return []

  // 流式阶段：尾部活跃段落以 streaming-text 轻量渲染，仅对代码块/Action 做轻量切分，
  // 不对整个正文跑 marked.parse 与 DOMPurify.sanitize，避免高频 RAF 下 O(N) 全文重解析导致卡顿
  if (props.isStreaming && props.enableBuffer !== false) {
    const result: Segment[] = []
    let segIdx = 0
    const blockRegex = /```([\w\-+#.]+)?\s*\n([\s\S]*?)(?:```|$)/g
    let lastIndex = 0
    let match: RegExpExecArray | null

    while ((match = blockRegex.exec(text)) !== null) {
      const matchStart = match.index
      const fullMatch = match[0]
      const lang = (match[1] || '').trim().toLowerCase()
      const code = match[2] ?? ''
      const hasClosed = fullMatch.endsWith('```')

      let isAction = false
      let actionObj: ProposedAction | null = null
      if (lang === 'action') {
        try {
          actionObj = normalizeActionCard(JSON.parse(code))
          if (actionObj && isSupportedActionType(actionObj.action_type)) {
            isAction = true
          }
        } catch {
          /* ignore */
        }
      } else if (lang === 'json' && code.includes('"action_type"')) {
        try {
          const parsed = normalizeActionCard(JSON.parse(code))
          if (parsed && isSupportedActionType(parsed.action_type)) {
            actionObj = parsed
            isAction = true
          }
        } catch {
          /* ignore */
        }
      }

      const isMermaid = lang === 'mermaid'

      if (matchStart > lastIndex) {
        const markdownBefore = text.slice(lastIndex, matchStart)
        if (markdownBefore.trim()) {
          result.push({
            id: `md-${segIdx++}`,
            type: 'streaming-text',
            content: markdownBefore.trim(),
          })
        }
      }

      if (isAction && actionObj) {
        if (actionObj.data?.draft_token && executedTokens.value.has(actionObj.data.draft_token)) {
          actionObj.status = 'executed'
        }
        result.push({
          id: `act-${segIdx++}`,
          type: 'action',
          content: code.trim(),
          actionData: actionObj,
        })
      } else if (isMermaid) {
        if (hasClosed) {
          result.push({ id: `mmd-${segIdx++}`, type: 'mermaid', content: code.trim() })
        } else {
          result.push({ id: `mmd-stream-${segIdx++}`, type: 'streaming-mermaid', content: code })
        }
      } else {
        result.push({
          id: `code-${segIdx++}`,
          type: 'code',
          content: hasClosed ? code.trim() : code,
          lang: lang || undefined,
        })
      }
      lastIndex = matchStart + fullMatch.length
    }

    if (lastIndex < text.length) {
      const trailing = text.slice(lastIndex)
      if (trailing.length > 0) {
        result.push({ id: 'stream-tail', type: 'streaming-text', content: trailing })
      }
    }

    if (result.length === 0) {
      result.push({ id: 'stream-tail', type: 'streaming-text', content: text })
    }
    return result
  }

  // 非流式阶段：全文量做一次 Markdown 解析与渲染
  const result: Segment[] = []
  let lastIndex = 0
  const blockRegex = /```([\w\-+#.]+)?\s*\n([\s\S]*?)(?:```|$)/g
  let match: RegExpExecArray | null
  let segIdx = 0

  while ((match = blockRegex.exec(text)) !== null) {
    const matchStart = match.index
    const fullMatch = match[0]
    const lang = (match[1] || '').trim().toLowerCase()
    const code = match[2] ?? ''
    const hasClosed = fullMatch.endsWith('```')

    // Check if it's an action card JSON block
    let isAction = false
    let actionObj: ProposedAction | null = null

    if (lang === 'action') {
      try {
        actionObj = normalizeActionCard(JSON.parse(code))
        if (actionObj && isSupportedActionType(actionObj.action_type)) {
          isAction = true
        }
      } catch {
        // ignore
      }
    } else if (lang === 'json' && code.includes('"action_type"')) {
      try {
        const parsed = normalizeActionCard(JSON.parse(code))
        if (parsed && isSupportedActionType(parsed.action_type)) {
          actionObj = parsed
          isAction = true
        }
      } catch {
        // ignore
      }
    }

    const isMermaid = lang === 'mermaid'

    // Add markdown segment before this match
    if (matchStart > lastIndex) {
      const markdownBefore = text.slice(lastIndex, matchStart)
      if (markdownBefore.trim()) {
        result.push({
          id: `md-${segIdx++}`,
          type: 'markdown',
          content: markdownBefore.trim(),
          renderedHtml: renderMarkdown(markdownBefore.trim()),
        })
      }
    }

    if (isAction && actionObj) {
      if (actionObj.data?.draft_token && executedTokens.value.has(actionObj.data.draft_token)) {
        actionObj.status = 'executed'
      }
      result.push({
        id: `act-${segIdx++}`,
        type: 'action',
        content: code.trim(),
        actionData: actionObj,
      })
    } else if (isMermaid) {
      if (hasClosed) {
        result.push({
          id: `mmd-${segIdx++}`,
          type: 'mermaid',
          content: code.trim(),
        })
      } else {
        if (props.isStreaming) {
          result.push({
            id: `mmd-stream-${segIdx++}`,
            type: 'streaming-mermaid',
            content: code,
          })
        } else {
          result.push({
            id: `mmd-${segIdx++}`,
            type: 'mermaid',
            content: code.trim(),
          })
        }
      }
    } else {
      // Standard code block
      result.push({
        id: `code-${segIdx++}`,
        type: 'code',
        content: hasClosed ? code.trim() : code,
        lang: lang || undefined,
      })
    }

    lastIndex = matchStart + fullMatch.length
  }

  // Trailing text after the last match — the live tail that grows per RAF tick.
  if (lastIndex < text.length) {
    const trailing = text.slice(lastIndex)
    if (trailing.length > 0) {
      if (trailing.trim()) {
        result.push({
          id: `md-${segIdx++}`,
          type: 'markdown',
          content: trailing.trim(),
          renderedHtml: renderMarkdown(trailing.trim()),
        })
      }
    }
  }

  // 保证基本文本段已放入 result
  if (result.length === 0 && text) {
    result.push({
      id: `md-${segIdx++}`,
      type: 'markdown',
      content: text,
      renderedHtml: renderMarkdown(text),
    })
  }

  // 兜底回退：如果模型调用了 propose_daily_expense 或 propose_transfer 或 propose_batch_actions 并成功生成了草案（带 draft_token），
  // 但回复正文中未输出 ```action 代码块，则从 toolCalls 中自动回退挂载 ActionCard / BatchActionCard，
  // 确保用户 100% 能在界面上看到确认入库卡片，彻底避免因 LLM 输出格式不规范导致的流程断裂。
  const hasActionInResult = result.some((s) => s.type === 'action' || s.type === 'batch-action')
  if (!hasActionInResult && props.toolCalls && props.toolCalls.length > 0) {
    for (const tc of props.toolCalls) {
      const defaultActionType = PROPOSE_TOOL_ACTION_MAP[tc.name]
      if (defaultActionType && tc.result) {
        try {
          const resObj = typeof tc.result === 'string' ? JSON.parse(tc.result) : tc.result
          if (resObj && typeof resObj === 'object') {
            const hasDraft = !!(resObj as Record<string, unknown>).draft_token
            const isSuccess = !!(resObj as Record<string, unknown>).propose_success
            if (hasDraft || isSuccess) {
              const rawObj = {
                action_type: (resObj as Record<string, unknown>).action_type || defaultActionType,
                ...(resObj as Record<string, unknown>),
              }
              const normalized = normalizeActionCard(rawObj)
              if (
                normalized.data?.draft_token &&
                executedTokens.value.has(normalized.data.draft_token)
              ) {
                normalized.status = 'executed'
              }
              result.push({
                id: `act-tool-${segIdx++}`,
                type: 'action',
                content: typeof tc.result === 'string' ? tc.result : JSON.stringify(tc.result),
                actionData: normalized,
              })
            }
          }
        } catch {
          // ignore invalid tool result JSON
        }
      } else if (tc.name === 'propose_batch_actions' && tc.result) {
        try {
          const resObj = typeof tc.result === 'string' ? JSON.parse(tc.result) : tc.result
          if (resObj && typeof resObj === 'object') {
            const draftToken = ((resObj as Record<string, unknown>).draft_token as string) || ''
            const rawActions = (resObj as Record<string, unknown>).actions
            if (Array.isArray(rawActions) && rawActions.length > 0) {
              const batchActions: BatchProposedAction[] = rawActions.map((item: any) => {
                const actionType = item.action_type || 'daily_expense'
                const data = item.data ? item.data : item
                return {
                  action_type: actionType,
                  data: {
                    type: data.type,
                    amount: Number(data.amount) || 0,
                    category_id: data.category_id,
                    category_name: data.category_name,
                    asset_id: data.asset_id,
                    asset_name: data.asset_name,
                    date: data.date,
                    note: data.note,
                    from_asset_id: data.from_asset_id,
                    from_asset_name: data.from_asset_name,
                    to_asset_id: data.to_asset_id,
                    to_asset_name: data.to_asset_name,
                    fee: data.fee,
                  },
                }
              })
              const isExec = !!(draftToken && executedTokens.value.has(draftToken))
              result.push({
                id: `batch-act-tool-${segIdx++}`,
                type: 'batch-action',
                content: typeof tc.result === 'string' ? tc.result : JSON.stringify(tc.result),
                batchActionData: {
                  draft_token: draftToken,
                  actions: batchActions,
                  status: isExec ? 'executed' : 'pending',
                },
              })
            }
          }
        } catch {
          // ignore invalid tool result JSON
        }
      }
    }
  }

  return result.length > 0
    ? result
    : [
        {
          id: 'md-0',
          type: 'markdown',
          content: text,
          renderedHtml: renderMarkdown(text),
        },
      ]
})
</script>

<style scoped>
.chat-message-content {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

[data-theme='light'] .chat-message-content .workflow-config-card,
[data-theme='light'] .chat-message-content .workflow-card-wrapper {
  color: var(--mf-text-main);
  border: 1px solid #e5e7eb;
  background: #ffffff;
}
[data-theme='light'] .chat-message-content .wf-title,
[data-theme='light'] .chat-message-content .wf-subtitle,
[data-theme='light'] .chat-message-content .result-title,
[data-theme='light'] .chat-message-content .result-item,
[data-theme='light'] .chat-message-content .step-content,
[data-theme='light'] .chat-message-content .step-title,
[data-theme='light'] .chat-message-content .step-desc,
[data-theme='light'] .chat-message-content .param-label {
  color: var(--mf-text-main);
}
[data-theme='light'] .chat-message-content .status-tag.running,
[data-theme='light'] .chat-message-content .status-tag.completed,
[data-theme='light'] .chat-message-content .status-tag.error {
  color: var(--mf-text-main);
}
[data-theme='light'] .chat-message-content .el-slider__runway,
[data-theme='light'] .chat-message-content .el-input-number {
  color: var(--mf-text-main);
}
.markdown-part {
  width: 100%;
  line-height: 1.65;
  word-break: break-word;
}

.streaming-text {
  white-space: pre-wrap;
}

.typing-cursor-inline {
  display: inline-block;
  width: 5px;
  height: 1.1em;
  background: var(--mf-primary, #00d4ff);
  margin-left: 3px;
  vertical-align: -2px;
  border-radius: 2px;
  animation: cursor-blink 0.8s steps(1) infinite;
}

@keyframes cursor-blink {
  0%,
  49% {
    opacity: 1;
  }
  50%,
  100% {
    opacity: 0;
  }
}

.markdown-part :deep(p) {
  margin: 0 0 8px;
}
.markdown-part :deep(p:last-child) {
  margin-bottom: 0;
}
.markdown-part :deep(h1),
.markdown-part :deep(h2),
.markdown-part :deep(h3),
.markdown-part :deep(h4) {
  color: var(--mf-text-main);
  margin: 14px 0 8px;
  font-weight: 600;
  letter-spacing: -0.2px;
}
.markdown-part :deep(ul),
.markdown-part :deep(ol) {
  margin: 6px 0 10px;
  padding-left: 20px;
}
.markdown-part :deep(li) {
  margin-bottom: 4px;
}
.markdown-part :deep(code) {
  font-family: var(--mf-font-mono, monospace);
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  padding: 2px 6px;
  border-radius: 4px;
  font-size: 12px;
  border: 1px solid var(--mf-primary-border);
}
.markdown-part :deep(pre) {
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  padding: 12px 16px;
  overflow-x: auto;
  margin: 12px 0;
}
.markdown-part :deep(pre code) {
  background: transparent;
  padding: 0;
  border: none;
  color: var(--mf-text-main);
}
.markdown-part :deep(blockquote) {
  margin: 12px 0;
  padding: 10px 16px;
  border-left: 3px solid var(--mf-primary);
  background: var(--mf-primary-light);
  border-radius: 0 8px 8px 0;
  color: var(--mf-text-regular);
  font-size: 13.5px;
  line-height: 1.6;
}
.markdown-part :deep(table) {
  width: 100%;
  border-collapse: separate;
  border-spacing: 0;
  margin: 14px 0;
  font-size: 13px;
  border-radius: 10px;
  overflow: hidden;
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
}
.markdown-part :deep(th),
.markdown-part :deep(td) {
  border-right: 1px solid var(--mf-border);
  border-bottom: 1px solid var(--mf-border);
  padding: 9px 14px;
  text-align: left;
}
.markdown-part :deep(th:last-child),
.markdown-part :deep(td:last-child) {
  border-right: none;
}
.markdown-part :deep(tr:last-child td) {
  border-bottom: none;
}
.markdown-part :deep(th) {
  background: var(--mf-surface-muted);
  font-weight: 600;
  color: var(--mf-text-main);
  letter-spacing: 0.02em;
}
.markdown-part :deep(tbody tr:nth-child(even)) {
  background: rgba(125, 125, 125, 0.03);
}
.markdown-part :deep(tbody tr:hover) {
  background: var(--mf-surface-hover);
}

/* Streaming Mermaid Placeholder */
.streaming-mermaid-placeholder {
  margin: 10px 0;
  background: var(--mf-surface-muted);
  border: 1px dashed var(--mf-border-hover);
  border-radius: var(--mf-radius-md);
  overflow: hidden;
}

.placeholder-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 12px;
  background: var(--mf-primary-light);
  border-bottom: 1px solid var(--mf-primary-border);
  font-size: 12px;
  color: var(--mf-primary);
  font-weight: 500;
}

.header-left {
  display: flex;
  align-items: center;
  gap: 6px;
}

.placeholder-icon {
  font-size: 14px;
}

.streaming-pulse-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background: var(--mf-primary);
  box-shadow: 0 0 8px var(--mf-primary);
  animation: pulse-dot 1.2s infinite;
}

@keyframes pulse-dot {
  0%,
  100% {
    opacity: 1;
    transform: scale(1);
  }
  50% {
    opacity: 0.4;
    transform: scale(0.8);
  }
}

.streaming-code {
  margin: 0;
  padding: 10px 14px;
  background: var(--mf-surface);
  color: var(--mf-text-main);
  font-family: var(--mf-font-mono, monospace);
  font-size: 11px;
  line-height: 1.5;
  overflow-x: auto;
  max-height: 160px;
}

/* 面板引用紧凑胶囊 */
.panel-ref-pill {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 8px 14px;
  margin: 4px 0;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-primary-border);
  border-radius: 12px;
  cursor: pointer;
  box-shadow: 0 2px 8px rgba(0, 0, 0, 0.04);
  transition: all 0.2s cubic-bezier(0.4, 0, 0.2, 1);
}

.panel-ref-pill:hover {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary);
  transform: translateY(-1px);
  box-shadow: 0 4px 14px rgba(0, 212, 255, 0.12);
}

.ref-pill-left {
  display: flex;
  align-items: center;
  gap: 8px;
}

.ref-pill-icon {
  font-size: 16px;
  color: var(--mf-primary);
}

.ref-pill-label {
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.ref-pill-right {
  display: flex;
  align-items: center;
  gap: 4px;
  color: var(--mf-primary);
  font-size: 11.5px;
  font-weight: 500;
}

.ref-pill-arrow {
  font-size: 13px;
  transition: transform 0.15s;
}

.panel-ref-pill:hover .ref-pill-arrow {
  transform: translateX(3px);
}

/* 思考模式折叠卡片 */
.thinking-card {
  margin: 4px 0 12px 0;
  background: var(--mf-surface-muted, rgba(248, 250, 252, 0.6));
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  border-left: 3px solid var(--mf-primary);
  border-radius: var(--mf-radius-md, 8px);
  overflow: hidden;
  transition: all 0.25s cubic-bezier(0.4, 0, 0.2, 1);
}

.thinking-card.is-streaming {
  box-shadow: 0 0 16px rgba(99, 102, 241, 0.2);
  animation: thinking-card-glow 2s infinite ease-in-out;
}

@keyframes thinking-card-glow {
  0%,
  100% {
    border-color: var(--mf-border-subtle, #e2e8f0);
  }
  50% {
    border-color: rgba(99, 102, 241, 0.5);
  }
}

.thinking-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 12px;
  cursor: pointer;
  user-select: none;
  background: transparent;
  transition: background 0.15s ease;
}

.thinking-header:hover {
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.03));
}

.thinking-header-left {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12.5px;
  font-weight: 500;
  color: var(--mf-text-secondary);
}

.thinking-icon {
  font-size: 15px;
  color: var(--mf-primary);
  flex-shrink: 0;
}

.spinning-sparkle {
  animation: sparkle-rotate 2s linear infinite;
}

@keyframes sparkle-rotate {
  0% {
    transform: rotate(0deg) scale(0.9);
  }
  50% {
    transform: rotate(180deg) scale(1.1);
  }
  100% {
    transform: rotate(360deg) scale(0.9);
  }
}

.thinking-status {
  color: var(--mf-text-main);
  font-weight: 500;
}

.thinking-duration {
  font-size: 11.5px;
  color: var(--mf-text-muted);
}

.thinking-header-right {
  display: flex;
  align-items: center;
  gap: 6px;
  color: var(--mf-text-secondary);
}

.thinking-action-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 24px;
  height: 24px;
  padding: 0;
  border: none;
  background: transparent;
  color: var(--mf-text-secondary);
  border-radius: 4px;
  cursor: pointer;
  font-size: 13px;
  transition: all 0.15s ease;
}

.thinking-action-btn:hover {
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.05));
  color: var(--mf-primary);
}

.thinking-caret {
  font-size: 14px;
  color: var(--mf-text-secondary);
  transition: transform 0.2s ease;
}

.thinking-content-body {
  position: relative;
  padding: 10px 14px 12px 14px;
  border-top: 1px dashed var(--mf-border-subtle, #e2e8f0);
  font-size: 12.5px;
  line-height: 1.6;
  color: var(--mf-text-secondary);
  background: var(--mf-surface, #ffffff);
  max-height: 220px;
  overflow-y: auto;
  scrollbar-width: thin;
  scroll-behavior: smooth;
}

.thinking-content-body::-webkit-scrollbar {
  width: 4px;
}

.thinking-content-body::-webkit-scrollbar-track {
  background: transparent;
}

.thinking-content-body::-webkit-scrollbar-thumb {
  background: var(--mf-border-subtle, #cbd5e1);
  border-radius: 4px;
}

.thinking-text-inner {
  white-space: pre-wrap;
  word-break: break-word;
  font-family: var(--mf-font-family, inherit);
}

/* 工具调用折叠卡片 */
.tool-card {
  margin: 4px 0 12px 0;
  background: var(--mf-surface-muted, rgba(248, 250, 252, 0.6));
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  border-left: 3px solid var(--mf-success, #16a34a);
  border-radius: var(--mf-radius-md, 8px);
  overflow: hidden;
}

.tool-card-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 12px;
  cursor: pointer;
  user-select: none;
  transition: background 0.15s ease;
}

.tool-card-header:hover {
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.03));
}

.tool-card-left {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12.5px;
  font-weight: 500;
  color: var(--mf-text-secondary);
  flex-wrap: wrap;
  flex: 1;
}

.tool-card-icon {
  font-size: 15px;
  color: var(--mf-success, #16a34a);
  flex-shrink: 0;
}

.tool-card-status {
  color: var(--mf-text-main);
  font-weight: 500;
  flex-shrink: 0;
}

.tool-steps-preview {
  display: flex;
  align-items: center;
  gap: 5px;
  margin-left: 4px;
  flex-wrap: wrap;
}

.tool-step-pill {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 1px 7px;
  font-size: 11px;
  border-radius: 9999px;
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.04));
  color: var(--mf-text-secondary);
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  line-height: 1.4;
}

.tool-step-pill.pill-pending {
  color: var(--mf-primary);
  background: rgba(59, 130, 246, 0.08);
  border-color: rgba(59, 130, 246, 0.25);
}

.tool-step-pill.pill-done {
  color: var(--mf-success, #16a34a);
  background: rgba(22, 163, 74, 0.08);
  border-color: rgba(22, 163, 74, 0.2);
}

.pill-icon {
  font-size: 11px;
}

.tool-card-caret {
  font-size: 14px;
  color: var(--mf-text-secondary);
  flex-shrink: 0;
  margin-left: 8px;
}

.tool-card-body {
  padding: 10px 14px 12px;
  border-top: 1px dashed var(--mf-border-subtle, #e2e8f0);
  display: flex;
  flex-direction: column;
  gap: 8px;
  max-height: 400px;
  overflow-y: auto;
  scrollbar-width: thin;
  background: var(--mf-surface, #ffffff);
}

.tool-timeline-step {
  position: relative;
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  border-radius: 6px;
  background: var(--mf-surface-muted, rgba(248, 250, 252, 0.5));
  transition: all 0.15s ease;
  overflow: hidden;
}

.tool-timeline-step:hover {
  border-color: var(--mf-border, #cbd5e1);
}

.tool-timeline-step.step-expanded {
  background: var(--mf-surface, #ffffff);
  border-color: var(--mf-border, #cbd5e1);
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.03);
}

.tool-step-header {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 10px;
  cursor: pointer;
  user-select: none;
}

.tool-step-header:hover {
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.02));
}

.step-badge {
  display: flex;
  align-items: center;
  gap: 5px;
  flex-shrink: 0;
}

.step-num {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 17px;
  height: 17px;
  border-radius: 50%;
  background: var(--mf-surface-hover, rgba(0, 0, 0, 0.06));
  font-size: 10px;
  font-weight: 600;
  color: var(--mf-text-secondary);
}

.tool-item-icon {
  font-size: 13px;
  color: var(--mf-success, #16a34a);
}

.step-title-area {
  display: flex;
  align-items: baseline;
  gap: 6px;
  flex: 1;
  min-width: 0;
}

.tool-step-label {
  font-size: 12.5px;
  font-weight: 500;
  color: var(--mf-text-main);
  white-space: nowrap;
}

.tool-call-name {
  font-family: var(--font-mono, monospace);
  font-size: 11px;
  color: var(--mf-text-muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.step-status-area {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-left: auto;
  flex-shrink: 0;
}

.tool-item-pending {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  font-size: 11.5px;
  color: var(--mf-primary);
}

.tool-item-done {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  font-size: 11.5px;
  color: var(--mf-success, #16a34a);
}

.tool-step-toggle {
  display: inline-flex;
  align-items: center;
  gap: 2px;
  padding: 2px 6px;
  font-size: 11px;
  border: 1px solid var(--mf-border-subtle, #e2e8f0);
  border-radius: 4px;
  background: var(--mf-surface, #ffffff);
  color: var(--mf-text-secondary);
  cursor: pointer;
  transition: all 0.15s ease;
}

.tool-step-toggle:hover {
  color: var(--mf-primary);
  border-color: var(--mf-primary);
  background: rgba(59, 130, 246, 0.05);
}

.toggle-caret {
  font-size: 11px;
}

.tool-step-details {
  padding: 6px 10px 10px;
  border-top: 1px dashed var(--mf-border-subtle, #e2e8f0);
  background: var(--mf-surface-muted, rgba(248, 250, 252, 0.4));
}

.tool-detail-section {
  margin-top: 6px;
}

.tool-detail-section:first-child {
  margin-top: 2px;
}

.tool-detail-label {
  font-size: 11px;
  font-weight: 500;
  color: var(--mf-text-muted);
  margin-bottom: 2px;
}

.tool-call-args,
.tool-call-result {
  margin: 4px 0 0;
  padding: 8px;
  font-size: 11.5px;
  line-height: 1.5;
  font-family: var(--font-mono, monospace);
  white-space: pre-wrap;
  word-break: break-word;
  color: var(--mf-text-secondary);
  background: rgba(0, 0, 0, 0.03);
  border-radius: 4px;
  max-height: 160px;
  overflow-y: auto;
}

.tool-call-result {
  color: var(--mf-text-main);
}

:deep(.mf-entity-badge) {
  display: inline-flex;
  align-items: center;
  padding: 0 5px;
  margin: 0 2px;
  border-radius: 4px;
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  font-weight: 500;
  cursor: pointer;
  transition: all 0.15s ease;
  border: 1px solid var(--mf-primary-border);
  vertical-align: baseline;
  user-select: none;
}

:deep(.mf-entity-badge:hover) {
  background: var(--mf-primary);
  color: #ffffff;
}

:deep(.mf-amount-pill) {
  font-family: var(--mf-font-mono, monospace);
  font-weight: 600;
  letter-spacing: -0.2px;
}

:deep(.mf-copilot-link) {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 1px 7px;
  border-radius: 6px;
  background: var(--el-color-primary-light-9);
  color: var(--el-color-primary);
  font-weight: 500;
  cursor: pointer;
  border: 1px solid var(--el-color-primary-light-7);
  transition:
    background-color 0.15s ease,
    border-color 0.15s ease;
}

:deep(.mf-copilot-link:hover),
:deep(.mf-copilot-link:focus-visible) {
  background: var(--el-color-primary-light-8);
  border-color: var(--el-color-primary-light-5);
  outline: none;
}

.chat-message-content.is-compact {
  font-size: 13.5px;
  line-height: 1.55;
}

.memory-saved-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  margin-bottom: 10px;
}

.memory-saved-pill {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 5px 10px;
  border-radius: 999px;
  background: var(--el-color-primary-light-9);
  border: 1px solid var(--el-color-primary-light-7);
  color: var(--el-color-primary);
  font-size: 12px;
  width: fit-content;
  max-width: 100%;
}

.memory-saved-pill.is-undone {
  background: var(--mf-surface-muted);
  border-color: var(--mf-border);
  color: var(--mf-text-secondary);
}

.memory-pill-icon {
  font-size: 14px;
  flex-shrink: 0;
}

.memory-pill-text {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
</style>
