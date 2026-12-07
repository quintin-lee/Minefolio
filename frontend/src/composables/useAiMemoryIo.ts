import { ref, type Ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import {
  aiMemoryApi,
  type AiMemoryConsolidateResult,
  type AiMemoryStaleResult,
} from '@/api/ai-memory'
import { useI18n } from '@/composables/useI18n'
import { emitDataUpdated } from '@/utils/data-events'
import { localToday } from '@/utils/format'

interface UseAiMemoryIoOptions {
  selectedIds: Ref<number[]>
  loadMemories: () => Promise<void>
  loadVectorStatus: () => Promise<void>
  isUnmounted: () => boolean
  onSelfDataEventGuard: (fn: () => void) => void
}

function downloadBlob(blob: Blob, filename: string): void {
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = filename
  a.click()
  URL.revokeObjectURL(url)
}

export function useAiMemoryIo(opts: UseAiMemoryIoOptions) {
  const { t } = useI18n()

  const reindexing = ref(false)
  const retryingFailed = ref(false)
  const resettingCollection = ref(false)
  const checkingStale = ref(false)
  const staleResult = ref<AiMemoryStaleResult | null>(null)
  const consolidating = ref(false)
  const consolidateResult = ref<AiMemoryConsolidateResult | null>(null)
  const batchRunning = ref(false)
  const importing = ref(false)
  const importFileRef = ref<HTMLInputElement | null>(null)

  async function handleReindex(): Promise<void> {
    if (reindexing.value) return
    reindexing.value = true
    try {
      const res = await aiMemoryApi.triggerVectorReindex()
      ElMessage.success(t('settingsAi.manager.reindexQueued', { count: res?.queued ?? 0 }))
      await opts.loadVectorStatus()
    } catch (err: unknown) {
      ElMessage.error(err instanceof Error ? err.message : t('settingsAi.manager.reindexFailed'))
    } finally {
      reindexing.value = false
    }
  }

  async function handleRetryFailed(): Promise<void> {
    if (retryingFailed.value) return
    retryingFailed.value = true
    try {
      const res = await aiMemoryApi.retryFailedVectorOutbox()
      ElMessage.success(t('settingsAi.manager.retryQueued', { count: res?.retried ?? 0 }))
      await opts.loadVectorStatus()
    } catch (err: unknown) {
      ElMessage.error(err instanceof Error ? err.message : t('settingsAi.manager.retryFailed'))
    } finally {
      retryingFailed.value = false
    }
  }

  async function handleResetCollection(): Promise<void> {
    if (resettingCollection.value) return
    try {
      await ElMessageBox.confirm(
        t('settingsAi.manager.resetConfirmMessage'),
        t('settingsAi.manager.resetConfirmTitle'),
        {
          type: 'warning',
          confirmButtonText: t('settingsAi.manager.resetConfirmBtn'),
          cancelButtonText: t('common.cancel'),
        },
      )
    } catch {
      return
    }
    resettingCollection.value = true
    try {
      const res = await aiMemoryApi.resetVectorCollection()
      ElMessage.success(t('settingsAi.manager.resetSuccess', { count: res?.queued ?? 0 }))
      await opts.loadVectorStatus()
    } catch (err: unknown) {
      ElMessage.error(err instanceof Error ? err.message : t('settingsAi.manager.resetFailed'))
    } finally {
      resettingCollection.value = false
    }
  }

  async function handleCheckStale(): Promise<void> {
    if (checkingStale.value || typeof aiMemoryApi.checkStaleMemories !== 'function') return
    checkingStale.value = true
    try {
      staleResult.value = await aiMemoryApi.checkStaleMemories()
      await opts.loadMemories()
    } catch {
      ElMessage.error(t('settingsAi.manager.healthCheckFailed'))
    } finally {
      checkingStale.value = false
    }
  }

  async function handleConsolidate(): Promise<void> {
    if (consolidating.value || typeof aiMemoryApi.consolidateMemories !== 'function') return
    consolidating.value = true
    try {
      const res = await aiMemoryApi.consolidateMemories(false)
      if (opts.isUnmounted()) return
      consolidateResult.value = res
      await Promise.allSettled([opts.loadMemories(), opts.loadVectorStatus()])
      opts.onSelfDataEventGuard(() => emitDataUpdated(['ai_memory'], 'system'))
    } catch {
      ElMessage.error(t('settingsAi.manager.consolidateFailed'))
    } finally {
      consolidating.value = false
    }
  }

  async function archiveColdFacts(): Promise<void> {
    if (!staleResult.value?.cold_memory_ids.length) return
    batchRunning.value = true
    try {
      await aiMemoryApi.batchMemories(staleResult.value.cold_memory_ids, 'archive')
      ElMessage.success(t('settingsAi.manager.archiveColdSuccess'))
      staleResult.value = null
      await opts.loadMemories()
    } catch {
      ElMessage.error(t('settingsAi.manager.archiveFailed'))
    } finally {
      batchRunning.value = false
    }
  }

  async function runBatch(
    action: 'approve' | 'restore' | 'archive' | 'delete' | 'enable' | 'disable',
  ): Promise<void> {
    if (!opts.selectedIds.value.length || typeof aiMemoryApi.batchMemories !== 'function') return
    if (action === 'delete') {
      try {
        await ElMessageBox.confirm(
          t('settingsAi.manager.batchDeleteConfirm', { count: opts.selectedIds.value.length }),
          t('settingsAi.manager.batchDeleteTitle'),
          { type: 'warning' },
        )
      } catch {
        return
      }
    }
    batchRunning.value = true
    try {
      const res = await aiMemoryApi.batchMemories(opts.selectedIds.value, action)
      ElMessage.success(
        res.failed
          ? t('settingsAi.manager.batchDoneWithFailed', {
              succeeded: res.succeeded,
              failed: res.failed,
            })
          : t('settingsAi.manager.batchDone', { succeeded: res.succeeded }),
      )
      opts.selectedIds.value = []
      await Promise.allSettled([opts.loadMemories(), opts.loadVectorStatus()])
      emitDataUpdated(['ai_memory'], 'system')
    } catch {
      ElMessage.error(t('settingsAi.manager.batchFailed'))
    } finally {
      batchRunning.value = false
    }
  }

  async function handleExportJson(): Promise<void> {
    try {
      const data = await aiMemoryApi.exportMemoriesJson()
      downloadBlob(
        new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' }),
        `minefolio-memories-${localToday()}.json`,
      )
      ElMessage.success(t('settingsAi.manager.exportJsonSuccess'))
    } catch {
      ElMessage.error(t('settingsAi.manager.exportFailed'))
    }
  }

  async function handleExportMarkdown(): Promise<void> {
    try {
      const blob = await aiMemoryApi.exportMemoriesMarkdown()
      downloadBlob(blob, `minefolio-memories-${localToday()}.md`)
      ElMessage.success(t('settingsAi.manager.exportMdSuccess'))
    } catch {
      ElMessage.error(t('settingsAi.manager.exportMdFailed'))
    }
  }

  function triggerImport(): void {
    importFileRef.value?.click()
  }

  async function handleImportFile(ev: Event): Promise<void> {
    const file = (ev.target as HTMLInputElement).files?.[0]
    if (!file) return
    importing.value = true
    try {
      const parsed = JSON.parse(await file.text())
      const arr = Array.isArray(parsed)
        ? parsed
        : Array.isArray(parsed?.memories)
          ? parsed.memories
          : []
      if (!arr.length) {
        ElMessage.warning(t('settingsAi.manager.importEmpty'))
        return
      }
      const res = await aiMemoryApi.importMemories(arr, 'overwrite')
      ElMessage.success(
        t('settingsAi.manager.importSuccess', {
          created: res.created,
          updated: res.updated,
          skipped: res.skipped,
        }),
      )
      await Promise.allSettled([opts.loadMemories(), opts.loadVectorStatus()])
    } catch {
      ElMessage.error(t('settingsAi.manager.importFailed'))
    } finally {
      importing.value = false
      if (importFileRef.value) importFileRef.value.value = ''
    }
  }

  return {
    reindexing,
    retryingFailed,
    resettingCollection,
    checkingStale,
    staleResult,
    consolidating,
    consolidateResult,
    batchRunning,
    importing,
    importFileRef,
    handleReindex,
    handleRetryFailed,
    handleResetCollection,
    handleCheckStale,
    handleConsolidate,
    archiveColdFacts,
    runBatch,
    handleExportJson,
    handleExportMarkdown,
    triggerImport,
    handleImportFile,
  }
}
