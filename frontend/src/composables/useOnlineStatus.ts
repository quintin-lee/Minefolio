import { onMounted, onUnmounted, ref } from 'vue'

/**
 * 响应式在线状态 composable，统一注册并自动清理 window online/offline 事件监听器。
 */
export function useOnlineStatus() {
  const isOnline = ref(typeof navigator !== 'undefined' ? navigator.onLine : true)

  function handleOnline() {
    isOnline.value = true
  }

  function handleOffline() {
    isOnline.value = false
  }

  onMounted(() => {
    if (typeof window === 'undefined') return
    isOnline.value = typeof navigator !== 'undefined' ? navigator.onLine : true
    window.addEventListener('online', handleOnline)
    window.addEventListener('offline', handleOffline)
  })

  onUnmounted(() => {
    if (typeof window === 'undefined') return
    window.removeEventListener('online', handleOnline)
    window.removeEventListener('offline', handleOffline)
  })

  return { isOnline }
}
