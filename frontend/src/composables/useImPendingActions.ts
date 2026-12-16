import { ref, onUnmounted } from 'vue'
import { ElMessage } from 'element-plus'
import { t } from '@/utils/locale'
import { imApi, type ImPendingActionItem, type ImPendingActionOverrides } from '@/api/im'
import { extractErrorMessage } from '@/utils/error-i18n'
import { emitDataUpdated, mapActionTypeToDomains } from '@/utils/data-events'

export function useImPendingActions() {
  const pendingActions = ref<ImPendingActionItem[]>([])
  const loading = ref(false)
  const loadedOnce = ref(false)
  const busyCode = ref<string | null>(null)
  const nowSec = ref(Math.floor(Date.now() / 1000))

  let isUnmounted = false
  let countdownTimer: ReturnType<typeof setInterval> | null = null

  function stopCountdownTimer() {
    if (countdownTimer) {
      clearInterval(countdownTimer)
      countdownTimer = null
    }
  }

  function syncCountdownTimer() {
    if (isUnmounted || pendingActions.value.length === 0) {
      stopCountdownTimer()
      return
    }
    if (!countdownTimer) {
      countdownTimer = setInterval(() => {
        if (isUnmounted) {
          stopCountdownTimer()
          return
        }
        nowSec.value = Math.floor(Date.now() / 1000)
      }, 1000)
    }
  }

  function getRemainingSeconds(item: ImPendingActionItem): number {
    return Math.max(0, Number(item.expires_at || 0) - nowSec.value)
  }

  function formatRemaining(seconds: number): string {
    if (seconds <= 0) {
      return t('settings.imPendingExpired')
    }
    const m = Math.floor(seconds / 60)
    const s = seconds % 60
    return `${m}:${s < 10 ? '0' : ''}${s}`
  }

  async function fetchPendingActions(): Promise<void> {
    if (isUnmounted || typeof imApi.listPendingActions !== 'function') {
      return
    }
    loading.value = true
    try {
      const res = await imApi.listPendingActions({ status: 'pending' })
      if (isUnmounted) return
      const list = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
      nowSec.value = Math.floor(Date.now() / 1000)
      pendingActions.value = list
      loadedOnce.value = true
      syncCountdownTimer()
    } catch (err) {
      if (!isUnmounted) {
        console.error('Failed to load IM pending actions:', err)
      }
    } finally {
      if (!isUnmounted) {
        loading.value = false
      }
    }
  }

  async function confirmAction(
    item: ImPendingActionItem,
    overrides?: ImPendingActionOverrides,
  ): Promise<boolean> {
    if (isUnmounted || !item?.code) return false
    busyCode.value = item.code
    try {
      const res = await imApi.confirmPendingAction(item.code, overrides)
      if (isUnmounted) return true
      ElMessage.success(res?.reply || t('settings.imPendingConfirmSuccess'))
      emitDataUpdated(mapActionTypeToDomains(item.action_type), 'system')
      pendingActions.value = pendingActions.value.filter((entry) => entry.code !== item.code)
      syncCountdownTimer()
      void fetchPendingActions()
      return true
    } catch (err: unknown) {
      if (!isUnmounted) {
        ElMessage.error(extractErrorMessage(err) || t('settings.imPendingConfirmFailed'))
      }
      return false
    } finally {
      if (!isUnmounted) {
        busyCode.value = null
      }
    }
  }

  async function cancelAction(item: ImPendingActionItem): Promise<boolean> {
    if (isUnmounted || !item?.code) return false
    busyCode.value = item.code
    try {
      await imApi.cancelPendingAction(item.code)
      if (isUnmounted) return true
      ElMessage.success(t('settings.imPendingCancelSuccess'))
      pendingActions.value = pendingActions.value.filter((entry) => entry.code !== item.code)
      syncCountdownTimer()
      void fetchPendingActions()
      return true
    } catch (err: unknown) {
      if (!isUnmounted) {
        ElMessage.error(extractErrorMessage(err) || t('settings.imPendingCancelFailed'))
      }
      return false
    } finally {
      if (!isUnmounted) {
        busyCode.value = null
      }
    }
  }

  onUnmounted(() => {
    isUnmounted = true
    stopCountdownTimer()
  })

  return {
    pendingActions,
    loading,
    loadedOnce,
    busyCode,
    getRemainingSeconds,
    formatRemaining,
    fetchPendingActions,
    confirmAction,
    cancelAction,
  }
}
