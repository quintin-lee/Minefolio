import { ref, computed, watch, onMounted, onUnmounted } from 'vue'
import { ElMessage } from 'element-plus'
import { t } from '@/utils/locale'
import { imApi, renderQrContentToImage, type ImBindingItem } from '@/api/im'
import { extractErrorMessage } from '@/utils/error-i18n'
import type { ImBotInstance, ImBotInstanceStatus, PageResult } from '@/types'

export function isLoginStage(status?: ImBotInstanceStatus): boolean {
  return (
    status === 'pending_login' ||
    status === 'qr_ready' ||
    status === 'scanned' ||
    status === 'need_verifycode'
  )
}

export function statusLabel(status: ImBotInstanceStatus): string {
  switch (status) {
    case 'pending_login':
      return t('settings.ilinkStatusPending')
    case 'qr_ready':
      return t('settings.ilinkStatusQrReady')
    case 'scanned':
      return t('settings.ilinkStatusScanned')
    case 'need_verifycode':
      return t('settings.ilinkStatusNeedVerify')
    case 'active':
      return t('settings.ilinkStatusActive')
    case 'session_expired':
      return t('settings.ilinkStatusSessionExpired')
    case 'expired':
      return t('settings.ilinkStatusExpired')
    case 'error':
      return t('settings.ilinkStatusError')
    case 'disabled':
      return t('settings.ilinkStatusDisabled')
    default:
      return status
  }
}

export function statusTagType(
  status: ImBotInstanceStatus,
): 'success' | 'warning' | 'danger' | 'info' {
  if (status === 'active') return 'success'
  if (status === 'error' || status === 'expired' || status === 'session_expired') return 'danger'
  if (status === 'disabled') return 'info'
  return 'warning'
}

export function formatTime(val: string): string {
  if (!val) return '-'
  try {
    return new Date(val).toLocaleString()
  } catch {
    return val
  }
}

export function useImBotSettings() {
  const loading = ref(false)
  const generating = ref(false)
  const bindings = ref<ImBindingItem[]>([])
  const bindingsPage = ref(1)
  const bindingsPageSize = ref(20)
  const bindingsTotal = ref(0)
  const bindToken = ref<string | null>(null)
  const remainingSeconds = ref<number>(0)
  const unbindingKey = ref<string | null>(null)
  const updatingBindingKey = ref<string | null>(null)
  let timerId: ReturnType<typeof setInterval> | null = null

  const instance = ref<ImBotInstance | null>(null)
  const instancePage = ref(1)
  const instancePageSize = ref(20)
  const instanceTotal = ref(0)
  const instanceBusy = ref(false)
  const gatewayNotConfigured = ref(false)
  const verifyCodeInput = ref('')
  const qrDataUrl = ref('')
  let pollTimer: ReturnType<typeof setInterval> | null = null
  let lastQrSource = ''
  let isUnmounted = false
  let pollInFlight = false

  const formattedRemainingTime = computed(() => {
    const m = Math.floor(remainingSeconds.value / 60)
    const s = remainingSeconds.value % 60
    return `${m}:${s < 10 ? '0' : ''}${s}`
  })

  const bookkeepingEnabled = computed(() => instance.value?.capability === 'query+confirm')

  function stopInstancePolling() {
    if (pollTimer) {
      clearInterval(pollTimer)
      pollTimer = null
    }
  }

  function syncInstancePolling() {
    if (isUnmounted) {
      stopInstancePolling()
      return
    }
    if (instance.value && isLoginStage(instance.value.status)) {
      if (!pollTimer) {
        pollTimer = setInterval(() => {
          if (isUnmounted) {
            stopInstancePolling()
            return
          }
          void pollCurrentInstance()
        }, 2000)
      }
    } else {
      stopInstancePolling()
    }
  }

  watch(
    () => instance.value?.qr_content,
    async (content) => {
      const val = content || ''
      if (!val) {
        lastQrSource = ''
        qrDataUrl.value = ''
        return
      }
      if (val === lastQrSource && qrDataUrl.value) return
      lastQrSource = val
      try {
        const dataUrl = await renderQrContentToImage(val)
        if (isUnmounted) return
        if (lastQrSource === val) {
          qrDataUrl.value = dataUrl
        }
      } catch (err) {
        if (isUnmounted) return
        console.error('Failed to render iLink QR code:', err)
        if (lastQrSource === val) {
          qrDataUrl.value = ''
        }
      }
    },
    { immediate: true },
  )

  async function pollCurrentInstance() {
    if (isUnmounted || !instance.value || pollInFlight) return
    pollInFlight = true
    try {
      const updated = await imApi.getInstance(instance.value.id)
      if (isUnmounted) return
      const prevStatus = instance.value.status
      instance.value = updated
      syncInstancePolling()
      if (prevStatus !== 'active' && updated.status === 'active') {
        await fetchBindings()
      }
    } catch {
      // Keep polling softly on transient errors
    } finally {
      pollInFlight = false
    }
  }

  async function fetchInstances() {
    try {
      const res: PageResult<ImBotInstance> | ImBotInstance[] = await imApi.listInstances({
        page: instancePage.value,
        page_size: instancePageSize.value,
      })
      if (isUnmounted) return
      const list: ImBotInstance[] = Array.isArray(res)
        ? res
        : Array.isArray(res?.list)
          ? res.list
          : []
      const srvTotal = Array.isArray(res)
        ? res.length
        : typeof res?.total === 'number'
          ? res.total
          : list.length
      instanceTotal.value = srvTotal
      instance.value = list.length > 0 ? (list[0] ?? null) : null
      syncInstancePolling()
    } catch (err) {
      console.error('Failed to load iLink instances:', err)
    }
  }

  async function fetchBindings() {
    loading.value = true
    try {
      const res: PageResult<ImBindingItem> | ImBindingItem[] = await imApi.getBindings({
        page: bindingsPage.value,
        page_size: bindingsPageSize.value,
      })
      if (isUnmounted) return
      const list: ImBindingItem[] = Array.isArray(res)
        ? res
        : Array.isArray(res?.list)
          ? res.list
          : []
      const srvTotal = Array.isArray(res)
        ? res.length
        : typeof res?.total === 'number'
          ? res.total
          : list.length
      bindings.value = list
      bindingsTotal.value = srvTotal
    } catch (err) {
      console.error('Failed to load IM bindings:', err)
    } finally {
      if (!isUnmounted) {
        loading.value = false
      }
    }
  }

  function handleBindingsSizeChange() {
    bindingsPage.value = 1
    fetchBindings()
  }

  async function refreshAll() {
    await Promise.all([fetchInstances(), fetchBindings()])
  }

  async function handleCapabilityChange(enabled: boolean) {
    if (!instance.value || isUnmounted) return
    instanceBusy.value = true
    try {
      await imApi.setInstanceCapability(instance.value.id, enabled ? 'query+confirm' : 'readonly')
      if (isUnmounted) return
      ElMessage.success(t('settings.ilinkCapabilityUpdated'))
      await fetchInstances()
    } catch (err) {
      if (isUnmounted) return
      console.error('Failed to update iLink capability:', err)
      ElMessage.error(t('settings.ilinkCapabilityFailed'))
    } finally {
      if (!isUnmounted) {
        instanceBusy.value = false
      }
    }
  }

  async function handleCreateInstance() {
    if (isUnmounted) return
    instanceBusy.value = true
    gatewayNotConfigured.value = false
    try {
      const created = await imApi.createInstance({ platform: 'wechat', adapter: 'ilink' })
      if (isUnmounted) return
      instance.value = created
      syncInstancePolling()
    } catch (err: unknown) {
      if (isUnmounted) return
      const msg = extractErrorMessage(err)
      if (msg.includes('not configured') || msg.includes('未配置')) {
        gatewayNotConfigured.value = true
      }
    } finally {
      if (!isUnmounted) {
        instanceBusy.value = false
      }
    }
  }

  async function handleReloginInstance() {
    if (!instance.value || isUnmounted) return
    instanceBusy.value = true
    try {
      await imApi.reloginInstance(instance.value.id)
      if (isUnmounted) return
      verifyCodeInput.value = ''
      await fetchInstances()
    } finally {
      if (!isUnmounted) {
        instanceBusy.value = false
      }
    }
  }

  async function handleSubmitVerifyCode() {
    if (!instance.value || isUnmounted) return
    const code = verifyCodeInput.value.trim()
    if (!/^\d{4,8}$/.test(code)) {
      ElMessage.warning(t('settings.ilinkVerifyInvalid'))
      return
    }
    instanceBusy.value = true
    try {
      await imApi.verifyInstanceCode(instance.value.id, code)
      if (isUnmounted) return
      verifyCodeInput.value = ''
      ElMessage.success(t('settings.ilinkVerifySubmitted'))
      await pollCurrentInstance()
    } finally {
      if (!isUnmounted) {
        instanceBusy.value = false
      }
    }
  }

  async function handleEnableInstance() {
    if (!instance.value || isUnmounted) return
    instanceBusy.value = true
    try {
      await imApi.enableInstance(instance.value.id)
      if (isUnmounted) return
      await fetchInstances()
    } finally {
      if (!isUnmounted) {
        instanceBusy.value = false
      }
    }
  }

  async function handleDisableInstance() {
    if (!instance.value || isUnmounted) return
    instanceBusy.value = true
    try {
      await imApi.disableInstance(instance.value.id)
      if (isUnmounted) return
      await fetchInstances()
    } finally {
      if (!isUnmounted) {
        instanceBusy.value = false
      }
    }
  }

  async function handleDeleteInstance() {
    if (!instance.value || isUnmounted) return
    instanceBusy.value = true
    try {
      await imApi.deleteInstance(instance.value.id)
      if (isUnmounted) return
      instance.value = null
      qrDataUrl.value = ''
      lastQrSource = ''
      stopInstancePolling()
      ElMessage.info(t('settings.ilinkGatewayOfflineDeleteHint'))
      await fetchBindings()
    } finally {
      if (!isUnmounted) {
        instanceBusy.value = false
      }
    }
  }

  async function handleGenerateToken() {
    generating.value = true
    try {
      const res = await imApi.generateBindToken()
      if (isUnmounted) return
      bindToken.value = res.bind_token
      remainingSeconds.value = res.ttl_sec || 300

      if (timerId) clearInterval(timerId)
      timerId = setInterval(() => {
        if (isUnmounted) {
          if (timerId) {
            clearInterval(timerId)
            timerId = null
          }
          return
        }
        if (remainingSeconds.value > 0) {
          remainingSeconds.value--
        } else {
          bindToken.value = null
          clearInterval(timerId!)
          timerId = null
        }
      }, 1000)
    } catch {
      if (isUnmounted) return
      ElMessage.error(t('settings.generateTokenFailed') || '生成绑定码失败')
    } finally {
      if (!isUnmounted) {
        generating.value = false
      }
    }
  }

  async function copyBindCommand() {
    if (!bindToken.value) return
    const cmd = `/bind ${bindToken.value}`
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) {
        await navigator.clipboard.writeText(cmd)
      } else {
        const ta = document.createElement('textarea')
        ta.value = cmd
        document.body.appendChild(ta)
        ta.select()
        document.execCommand('copy')
        document.body.removeChild(ta)
      }
      ElMessage.success(t('settings.commandCopied'))
    } catch {
      ElMessage.info(cmd)
    }
  }

  async function handleUnbind(platform: string, imUserId: string) {
    unbindingKey.value = `${platform}:${imUserId}`
    try {
      await imApi.unbind(platform, imUserId)
      if (isUnmounted) return
      ElMessage.success(t('settings.unbindSuccess'))
      await fetchBindings()
    } catch {
      if (isUnmounted) return
      ElMessage.error(t('settings.unbindFailed'))
    } finally {
      if (!isUnmounted) {
        unbindingKey.value = null
      }
    }
  }

  async function handleBindingCapabilityChange(
    platform: string,
    imUserId: string,
    enabled: boolean,
  ) {
    if (isUnmounted || typeof imApi.setBindingCapability !== 'function') return
    const key = `${platform}:${imUserId}`
    updatingBindingKey.value = key
    try {
      await imApi.setBindingCapability(platform, imUserId, enabled ? 'query+confirm' : 'readonly')
      if (isUnmounted) return
      ElMessage.success(t('settings.imBindingCapabilityUpdated'))
      await Promise.all([fetchBindings(), fetchInstances()])
    } catch (err: unknown) {
      if (isUnmounted) return
      console.error('Failed to update IM binding capability:', err)
      ElMessage.error(extractErrorMessage(err) || t('settings.imBindingCapabilityFailed'))
    } finally {
      if (!isUnmounted) {
        updatingBindingKey.value = null
      }
    }
  }

  onMounted(() => {
    void refreshAll()
  })

  onUnmounted(() => {
    isUnmounted = true
    if (timerId) {
      clearInterval(timerId)
      timerId = null
    }
    stopInstancePolling()
  })

  return {
    loading,
    generating,
    bindings,
    bindingsPage,
    bindingsPageSize,
    bindingsTotal,
    bindToken,
    remainingSeconds,
    unbindingKey,
    updatingBindingKey,
    instance,
    instancePage,
    instancePageSize,
    instanceTotal,
    instanceBusy,
    gatewayNotConfigured,
    verifyCodeInput,
    qrDataUrl,
    formattedRemainingTime,
    bookkeepingEnabled,
    fetchInstances,
    fetchBindings,
    handleBindingsSizeChange,
    refreshAll,
    handleCapabilityChange,
    handleCreateInstance,
    handleReloginInstance,
    handleSubmitVerifyCode,
    handleEnableInstance,
    handleDisableInstance,
    handleDeleteInstance,
    handleGenerateToken,
    copyBindCommand,
    handleUnbind,
    handleBindingCapabilityChange,
  }
}
