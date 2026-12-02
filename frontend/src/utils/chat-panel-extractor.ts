import type { PanelItem, ExtractResult } from '@/types/chat-panel'
import type { WorkflowRunState, WorkflowConfigState } from '@/types'
import type { ProposedAction } from '@/components/ActionCard.vue'
import {
  ACTION_UI_META,
  PROPOSE_TOOL_ACTION_MAP,
  isSupportedActionType,
  normalizeActionCard,
} from '@/utils/normalize-action'
import { parseBatchActionPayload } from '@/utils/chat-segments'

/**
 * 扫描消息文本及工作流元数据，抽取可放入右侧分析面板的结构化卡片项
 */
export function extractPanelItems(
  messageId: number,
  content: string,
  workflowData?: WorkflowRunState,
  workflowConfig?: WorkflowConfigState,
  toolCalls?: { id?: string; name?: string; args?: string; result?: string }[],
): ExtractResult {
  const panelItems: PanelItem[] = []
  const extractedSegmentIds = new Set<string>()

  // 1. 工作流配置卡片
  if (workflowConfig) {
    const id = `msg-${messageId}-wf-config`
    panelItems.push({
      id,
      label: '工作流参数配置',
      icon: 'ph:sliders-horizontal-bold',
      type: 'workflow-config',
      content: '',
      workflowConfig,
      messageId,
      createdAt: Date.now(),
    })
    extractedSegmentIds.add(id)
  }

  // 2. 工作流执行进度卡片
  if (workflowData) {
    const id = `msg-${messageId}-wf-progress`
    panelItems.push({
      id,
      label: '工作流执行进度',
      icon: 'ph:git-fork-bold',
      type: 'workflow-progress',
      content: '',
      workflowData,
      messageId,
      createdAt: Date.now(),
    })
    extractedSegmentIds.add(id)
  }

  const text = content || ''
  if (!text) {
    return { panelItems, extractedSegmentIds }
  }

  const blockRegex = /```([\w\-+#.]+)?\s*\n([\s\S]*?)(?:```|$)/g
  let match: RegExpExecArray | null
  let lastIndex = 0
  let segIdx = 0
  let chartCount = 0
  let tableCount = 0

  while ((match = blockRegex.exec(text)) !== null) {
    const matchStart = match.index
    const fullMatch = match[0]
    const lang = (match[1] || '').trim().toLowerCase()
    const code = match[2] ?? ''

    // 检查此代码块之前的 Markdown 文本是否包含表格
    if (matchStart > lastIndex) {
      const textBefore = text.slice(lastIndex, matchStart).trim()
      checkAndExtractTable(textBefore, `md-${segIdx++}`)
    }

    // 检查是否为 batch-action / action 卡片
    let isAction = false
    let actionObj: ProposedAction | null = null
    const batchObj =
      lang === 'batch-action' ||
      ((lang === 'action' || lang === 'json') && code.includes('"actions"'))
        ? parseBatchActionPayload(code)
        : null
    if (!batchObj && lang === 'action') {
      try {
        actionObj = normalizeActionCard(JSON.parse(code))
        if (actionObj && isSupportedActionType(actionObj.action_type)) {
          isAction = true
        }
      } catch {
        /* ignore */
      }
    } else if (!batchObj && lang === 'json' && code.includes('"action_type"')) {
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

    if (batchObj) {
      const segId = `batch-act-${segIdx++}`
      panelItems.push({
        id: `msg-${messageId}-${segId}`,
        segmentId: segId,
        label: `批量交易确认 (${batchObj.actions.length})`,
        icon: 'ph:stack-bold',
        type: 'batch-action',
        content: code.trim(),
        batchActionData: batchObj,
        messageId,
        createdAt: Date.now(),
      })
      extractedSegmentIds.add(segId)
    } else if (isAction && actionObj) {
      const segId = `act-${segIdx++}`
      const meta = ACTION_UI_META[actionObj.action_type]
      const label =
        actionObj.action_type === 'daily_expense'
          ? '日常记账确认'
          : actionObj.action_type === 'transfer'
            ? '账户转账操作'
            : meta?.title || '待确认操作'
      panelItems.push({
        id: `msg-${messageId}-${segId}`,
        segmentId: segId,
        label,
        icon: meta?.icon || 'ph:lightning-bold',
        type: 'action',
        content: code.trim(),
        actionData: actionObj,
        messageId,
        createdAt: Date.now(),
      })
      extractedSegmentIds.add(segId)
    } else if (lang === 'mermaid') {
      chartCount++
      const segId = `mmd-${segIdx++}`
      panelItems.push({
        id: `msg-${messageId}-${segId}`,
        segmentId: segId,
        label: chartCount === 1 ? '财务分析图表' : `财务图表 #${chartCount}`,
        icon: 'ph:chart-pie-slice-bold',
        type: 'mermaid',
        content: code.trim(),
        messageId,
        createdAt: Date.now(),
      })
      extractedSegmentIds.add(segId)
    } else {
      // 普通代码块
      const segId = `code-${segIdx++}`
      panelItems.push({
        id: `msg-${messageId}-${segId}`,
        segmentId: segId,
        label: lang ? `${lang.toUpperCase()} 脚本` : '代码片段',
        icon: 'ph:code-bold',
        type: 'code',
        content: code.trim(),
        lang: lang || undefined,
        messageId,
        createdAt: Date.now(),
      })
      extractedSegmentIds.add(segId)
    }

    lastIndex = matchStart + fullMatch.length
  }

  // 检查尾部 Markdown 文本中是否包含表格
  if (lastIndex < text.length) {
    const trailingText = text.slice(lastIndex).trim()
    checkAndExtractTable(trailingText, `md-${segIdx}`)
  }

  // 兜底回退：如果正文中未包含 ```action / ```batch-action 代码块，但 toolCalls 中调用了 propose_* / propose_batch_actions 工具
  // 并且成功生成了草案（带 draft_token），自动抽取为分析面板中的操作卡片
  const hasActionInPanel = panelItems.some((i) => i.type === 'action' || i.type === 'batch-action')
  if (!hasActionInPanel && toolCalls && toolCalls.length > 0) {
    for (let i = 0; i < toolCalls.length; i++) {
      const tc = toolCalls[i]!
      const defaultActionType = tc.name ? PROPOSE_TOOL_ACTION_MAP[tc.name] : undefined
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
              const segId = `act-tool-${tc.id || i}`
              const meta = ACTION_UI_META[normalized.action_type]
              const label =
                normalized.action_type === 'daily_expense'
                  ? '日常记账确认'
                  : normalized.action_type === 'transfer'
                    ? '账户转账操作'
                    : meta?.title || '待确认操作'
              panelItems.push({
                id: `msg-${messageId}-${segId}`,
                segmentId: segId,
                label,
                icon: meta?.icon || 'ph:lightning-bold',
                type: 'action',
                content: typeof tc.result === 'string' ? tc.result : JSON.stringify(tc.result),
                actionData: normalized,
                messageId,
                createdAt: Date.now(),
              })
              extractedSegmentIds.add(segId)
            }
          }
        } catch {
          // ignore invalid tool result
        }
      } else if (tc.name === 'propose_batch_actions' && tc.result) {
        const batchObj = parseBatchActionPayload(tc.result)
        if (batchObj) {
          const segId = `batch-act-tool-${tc.id || i}`
          panelItems.push({
            id: `msg-${messageId}-${segId}`,
            segmentId: segId,
            label: `批量交易确认 (${batchObj.actions.length})`,
            icon: 'ph:stack-bold',
            type: 'batch-action',
            content: typeof tc.result === 'string' ? tc.result : JSON.stringify(tc.result),
            batchActionData: batchObj,
            messageId,
            createdAt: Date.now(),
          })
          extractedSegmentIds.add(segId)
        }
      }
    }
  }

  function checkAndExtractTable(markdownPart: string, segId: string) {
    if (!markdownPart) return
    // 表格识别规则：包含 | ... | 且下一行或附近包含 | --- | 分隔线
    const hasTablePattern = /\|[^\n\r]+\|[\r\n]+\|[\s\-:|]+\|/.test(markdownPart)
    if (hasTablePattern) {
      tableCount++
      panelItems.push({
        id: `msg-${messageId}-${segId}`,
        segmentId: segId,
        label: tableCount === 1 ? '财务数据表格' : `数据表格 #${tableCount}`,
        icon: 'ph:table-bold',
        type: 'markdown',
        content: markdownPart,
        messageId,
        createdAt: Date.now(),
      })
      extractedSegmentIds.add(segId)
    }
  }

  return { panelItems, extractedSegmentIds }
}
