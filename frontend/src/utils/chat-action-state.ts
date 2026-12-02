import type { AiMessage } from '@/api/ai'
import type { PanelItem } from '@/types/chat-panel'

const FENCED_BLOCK_RE = /(```(?:action|json)\s*\n)([\s\S]*?)(\n?```)/g

/**
 * Marks matching draft_token action blocks in message content and tool_calls as executed
 * without mutating unrelated pending action cards in the same message.
 */
export function markMessageActionExecuted(
  msg: Pick<AiMessage, 'content' | 'tool_calls'> | null | undefined,
  draftToken: string,
): boolean {
  if (!msg || !draftToken) return false
  let mutated = false

  if (typeof msg.content === 'string' && msg.content.includes(draftToken)) {
    let fencedMatched = false
    const nextContent = msg.content.replace(
      FENCED_BLOCK_RE,
      (fullMatch, prefix: string, body: string, suffix: string) => {
        if (!body.includes(draftToken)) return fullMatch
        fencedMatched = true
        try {
          const parsed = JSON.parse(body) as Record<string, unknown>
          if (parsed && typeof parsed === 'object') {
            const inner =
              parsed.data && typeof parsed.data === 'object'
                ? (parsed.data as Record<string, unknown>)
                : null
            if (parsed.draft_token === draftToken || inner?.draft_token === draftToken) {
              parsed.status = 'executed'
              mutated = true
              return `${prefix}${JSON.stringify(parsed, null, 2)}${suffix}`
            }
            return fullMatch
          }
        } catch {
          // Fallback only within the single matched block containing this token
          const replacedBody = body
            .replace(/"status"\s*:\s*"pending"/g, '"status": "executed"')
            .replace(/"status"\s*:\s*"proposed"/g, '"status": "executed"')
          if (replacedBody !== body) {
            mutated = true
            return `${prefix}${replacedBody}${suffix}`
          }
        }
        return fullMatch
      },
    )
    if (fencedMatched) {
      if (nextContent !== msg.content) {
        msg.content = nextContent
      }
    } else {
      const replacedRaw = msg.content
        .replace(/"status"\s*:\s*"pending"/g, '"status": "executed"')
        .replace(/"status"\s*:\s*"proposed"/g, '"status": "executed"')
      if (replacedRaw !== msg.content) {
        msg.content = replacedRaw
        mutated = true
      }
    }
  }

  if (Array.isArray(msg.tool_calls)) {
    for (const tc of msg.tool_calls) {
      if (tc.result && typeof tc.result === 'string' && tc.result.includes(draftToken)) {
        try {
          const parsed = JSON.parse(tc.result) as Record<string, unknown>
          if (parsed && typeof parsed === 'object' && parsed.draft_token === draftToken) {
            parsed.status = 'executed'
            tc.result = JSON.stringify(parsed)
            mutated = true
          }
        } catch {
          /* ignore non-JSON tool result */
        }
      } else if (tc.result && typeof tc.result === 'object') {
        const obj = tc.result as Record<string, unknown>
        if (obj.draft_token === draftToken) {
          obj.status = 'executed'
          mutated = true
        }
      }
    }
  }

  return mutated
}

/**
 * Syncs executed status onto matching ActionCard items held inside the right-hand analysis panel.
 */
export function markPanelItemsActionExecuted(
  items: PanelItem[],
  draftToken: string,
  messageId?: number,
): boolean {
  if (!Array.isArray(items) || !draftToken) return false
  let mutated = false
  for (const item of items) {
    if (messageId !== undefined && item.messageId !== messageId) continue
    if (item.type === 'action' && item.actionData?.data?.draft_token === draftToken) {
      item.actionData.status = 'executed'
      mutated = true
    }
  }
  return mutated
}
