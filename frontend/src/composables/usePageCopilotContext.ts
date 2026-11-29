import { onBeforeUnmount, watchEffect } from 'vue'
import { useCopilotStore, type PageCopilotRegistration } from '@/stores/copilot'

let nextRegistrationToken = 1

/**
 * Declaratively register reactive page context and prompt suggestions
 * for the active desktop view, with race-safe unmount cleanup.
 */
export function usePageCopilotContext(
  source: () => PageCopilotRegistration | null,
): void {
  const copilot = useCopilotStore()
  const token = nextRegistrationToken++

  const stop = watchEffect(() => {
    const reg = source()
    copilot.setPageRegistration(token, reg)
  })

  onBeforeUnmount(() => {
    stop()
    copilot.clearPageRegistration(token)
  })
}
