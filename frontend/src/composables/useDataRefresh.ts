import { onBeforeUnmount, onMounted } from 'vue'
import {
  DATA_UPDATED_EVENT,
  type DataDomain,
  type DataUpdatedDetail,
} from '@/utils/data-events'

/**
 * Subscribe the current view to typed post-write data update events with debouncing.
 */
export function useDataRefresh(
  domains: DataDomain[],
  onRefresh: () => void | Promise<void>,
  debounceMs = 150,
): void {
  let timer: ReturnType<typeof setTimeout> | null = null
  const subscribed = new Set<DataDomain>(domains)

  function handleEvent(e: Event) {
    const detail = (e as CustomEvent<DataUpdatedDetail | undefined>).detail
    if (detail?.domains && detail.domains.length > 0) {
      const hasMatch = detail.domains.some((d) => subscribed.has(d))
      if (!hasMatch) return
    }
    if (timer !== null) {
      clearTimeout(timer)
    }
    timer = setTimeout(() => {
      timer = null
      void onRefresh()
    }, debounceMs)
  }

  onMounted(() => {
    if (typeof window !== 'undefined') {
      window.addEventListener(DATA_UPDATED_EVENT, handleEvent)
    }
  })

  onBeforeUnmount(() => {
    if (timer !== null) {
      clearTimeout(timer)
      timer = null
    }
    if (typeof window !== 'undefined') {
      window.removeEventListener(DATA_UPDATED_EVENT, handleEvent)
    }
  })
}
