import {
  isSupportedActionType,
  normalizeActionCard,
  PROPOSE_TOOL_ACTION_MAP,
} from '@/utils/normalize-action'
import type { ProposedAction } from '@/components/ActionCard.vue'
import type { BatchProposedAction } from '@/components/BatchActionCard.vue'

export interface BatchActionPayload {
  draft_token: string
  draft_args_json?: string
  actions: BatchProposedAction[]
  status?: 'pending' | 'executing' | 'executed' | 'cancelled'
}

export interface ChatSegment {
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
  batchActionData?: BatchActionPayload
}

/**
 * 流式尾段轻量行内渲染：只处理粗体/斜体/行内代码/删除线，不跑完整 marked 解析。
 * 输出已 HTML 转义，天然免疫注入，无需 DOMPurify 二次过滤。
 */
export function renderInlineMarkdown(text: string): string {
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

function tryParseActionBlock(
  lang: string,
  code: string,
  executedTokens: Set<string>,
): ProposedAction | null {
  if (lang !== 'action' && !(lang === 'json' && code.includes('"action_type"'))) {
    return null
  }
  try {
    const parsed = normalizeActionCard(JSON.parse(code))
    if (parsed && isSupportedActionType(parsed.action_type)) {
      if (parsed.data?.draft_token && executedTokens.has(parsed.data.draft_token)) {
        parsed.status = 'executed'
      }
      return parsed
    }
  } catch {
    /* ignore */
  }
  return null
}

export function parseBatchActionPayload(
  raw: unknown,
  executedTokens?: Set<string>,
): BatchActionPayload | null {
  if (!raw) return null
  let rec: Record<string, unknown> | null = null
  if (typeof raw === 'string') {
    try {
      const parsed = JSON.parse(raw)
      if (parsed && typeof parsed === 'object') rec = parsed as Record<string, unknown>
    } catch {
      return null
    }
  } else if (typeof raw === 'object') {
    rec = raw as Record<string, unknown>
  }
  if (!rec) return null
  const rawActions = rec.actions
  if (!Array.isArray(rawActions) || rawActions.length === 0) return null
  const draftToken = typeof rec.draft_token === 'string' ? rec.draft_token : ''
  const draftArgsJson = typeof rec.draft_args_json === 'string' ? rec.draft_args_json : undefined
  const actions: BatchProposedAction[] = rawActions.map((item: unknown) => {
    const itemObj =
      item && typeof item === 'object'
        ? (item as Record<string, unknown>)
        : ({} as Record<string, unknown>)
    const actionType = itemObj.action_type === 'transfer' ? 'transfer' : 'daily_expense'
    const data =
      itemObj.data && typeof itemObj.data === 'object'
        ? (itemObj.data as Record<string, unknown>)
        : itemObj
    return {
      action_type: actionType,
      data: {
        type: data.type === 'expense' || data.type === 'income' ? data.type : undefined,
        amount: Number(data.amount) || 0,
        category_id: typeof data.category_id === 'number' ? data.category_id : undefined,
        category_name: typeof data.category_name === 'string' ? data.category_name : undefined,
        asset_id: typeof data.asset_id === 'number' ? data.asset_id : undefined,
        asset_name: typeof data.asset_name === 'string' ? data.asset_name : undefined,
        date: typeof data.date === 'string' ? data.date : undefined,
        note: typeof data.note === 'string' ? data.note : undefined,
        from_asset_id: typeof data.from_asset_id === 'number' ? data.from_asset_id : undefined,
        from_asset_name:
          typeof data.from_asset_name === 'string' ? data.from_asset_name : undefined,
        to_asset_id: typeof data.to_asset_id === 'number' ? data.to_asset_id : undefined,
        to_asset_name: typeof data.to_asset_name === 'string' ? data.to_asset_name : undefined,
        fee: typeof data.fee === 'number' ? data.fee : undefined,
      },
      raw: itemObj,
    }
  })
  const isExec = rec.status === 'executed' || Boolean(draftToken && executedTokens?.has(draftToken))
  return {
    draft_token: draftToken,
    ...(draftArgsJson ? { draft_args_json: draftArgsJson } : {}),
    actions,
    status: isExec ? 'executed' : 'pending',
  }
}

function appendToolFallbackActions(
  result: ChatSegment[],
  toolCalls: { id?: string; name: string; args?: string; result?: string }[],
  executedTokens: Set<string>,
) {
  for (let i = 0; i < toolCalls.length; i++) {
    const tc = toolCalls[i]!
    const toolKey = tc.id || String(i)
    const defaultActionType = PROPOSE_TOOL_ACTION_MAP[tc.name]
    if (defaultActionType && tc.result) {
      try {
        const resObj = typeof tc.result === 'string' ? JSON.parse(tc.result) : tc.result
        if (resObj && typeof resObj === 'object') {
          const rec = resObj as Record<string, unknown>
          if (rec.draft_token || rec.propose_success) {
            const normalized = normalizeActionCard({
              action_type: rec.action_type || defaultActionType,
              ...rec,
            })
            if (normalized.data?.draft_token && executedTokens.has(normalized.data.draft_token)) {
              normalized.status = 'executed'
            }
            result.push({
              id: `act-tool-${toolKey}`,
              type: 'action',
              content: typeof tc.result === 'string' ? tc.result : JSON.stringify(tc.result),
              actionData: normalized,
            })
          }
        }
      } catch {
        /* ignore invalid tool result JSON */
      }
    } else if (tc.name === 'propose_batch_actions' && tc.result) {
      const batchPayload = parseBatchActionPayload(tc.result, executedTokens)
      if (batchPayload) {
        result.push({
          id: `batch-act-tool-${toolKey}`,
          type: 'batch-action',
          content: typeof tc.result === 'string' ? tc.result : JSON.stringify(tc.result),
          batchActionData: batchPayload,
        })
      }
    }
  }
}

/**
 * 将 AI 回复正文拆分为 Markdown / 流式行内文本 / Action 卡片 / Mermaid / 代码块等渲染段
 */
export function buildChatSegments(
  text: string,
  options: {
    isStreaming: boolean
    useStreamingBuffer: boolean
    executedTokens: Set<string>
    toolCalls?: { id?: string; name: string; args?: string; result?: string }[]
    renderMarkdown: (md?: string) => string
  },
): ChatSegment[] {
  if (!text) return []

  const { isStreaming, useStreamingBuffer, executedTokens, toolCalls, renderMarkdown } = options
  const result: ChatSegment[] = []
  let segIdx = 0
  let lastIndex = 0
  const blockRegex = /```([\w\-+#.]+)?\s*\n([\s\S]*?)(?:```|$)/g
  let match: RegExpExecArray | null

  while ((match = blockRegex.exec(text)) !== null) {
    const matchStart = match.index
    const fullMatch = match[0]
    const lang = (match[1] || '').trim().toLowerCase()
    const code = match[2] ?? ''
    const hasClosed = fullMatch.endsWith('```')

    if (matchStart > lastIndex) {
      const before = text.slice(lastIndex, matchStart).trim()
      if (before) {
        result.push(
          useStreamingBuffer
            ? { id: `md-${segIdx++}`, type: 'streaming-text', content: before }
            : {
                id: `md-${segIdx++}`,
                type: 'markdown',
                content: before,
                renderedHtml: renderMarkdown(before),
              },
        )
      }
    }

    const batchObj =
      lang === 'batch-action' ||
      ((lang === 'action' || lang === 'json') && code.includes('"actions"'))
        ? parseBatchActionPayload(code, executedTokens)
        : null
    const actionObj = batchObj ? null : tryParseActionBlock(lang, code, executedTokens)
    if (batchObj) {
      result.push({
        id: `batch-act-${segIdx++}`,
        type: 'batch-action',
        content: code.trim(),
        batchActionData: batchObj,
      })
    } else if (actionObj) {
      result.push({
        id: `act-${segIdx++}`,
        type: 'action',
        content: code.trim(),
        actionData: actionObj,
      })
    } else if (lang === 'mermaid') {
      if (hasClosed || (!useStreamingBuffer && !isStreaming)) {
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
    if (useStreamingBuffer) {
      result.push({ id: 'stream-tail', type: 'streaming-text', content: trailing })
    } else if (trailing.trim()) {
      result.push({
        id: `md-${segIdx++}`,
        type: 'markdown',
        content: trailing.trim(),
        renderedHtml: renderMarkdown(trailing.trim()),
      })
    }
  }

  if (useStreamingBuffer) {
    if (result.length === 0) {
      result.push({ id: 'stream-tail', type: 'streaming-text', content: text })
    }
    return result
  }

  if (result.length === 0) {
    result.push({
      id: `md-${segIdx}`,
      type: 'markdown',
      content: text,
      renderedHtml: renderMarkdown(text),
    })
  }

  const hasActionInResult = result.some((s) => s.type === 'action' || s.type === 'batch-action')
  if (!hasActionInResult && toolCalls && toolCalls.length > 0) {
    appendToolFallbackActions(result, toolCalls, executedTokens)
  }

  return result.length > 0
    ? result
    : [{ id: 'md-0', type: 'markdown', content: text, renderedHtml: renderMarkdown(text) }]
}

export function getSegmentLabel(seg: ChatSegment): string {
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
  if (seg.type === 'batch-action') return '批量交易确认'
  if (seg.type === 'mermaid') return '财务分析图表'
  if (seg.type === 'code') return seg.lang ? `${seg.lang.toUpperCase()} 脚本` : '代码片段'
  if (seg.type === 'markdown') return '财务数据表格'
  return '查看分析'
}

export function getSegmentIcon(seg: ChatSegment): string {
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
  if (seg.type === 'batch-action') return 'ph:stack-bold'
  if (seg.type === 'mermaid') return 'ph:chart-pie-slice-bold'
  if (seg.type === 'code') return 'ph:code-bold'
  if (seg.type === 'markdown') return 'ph:table-bold'
  return 'ph:arrow-square-out-bold'
}
