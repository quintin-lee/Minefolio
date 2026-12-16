import { ref, reactive, computed, watch, onMounted, onBeforeUnmount, type Ref } from 'vue'
import { ElMessage } from 'element-plus'
import { receiptsApi } from '@/api/receipts'
import { TaskCancelledError } from '@/api/tasks'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { assetsApi } from '@/api/assets'
import { getSettings } from '@/api/ai'
import { useCategoryStore } from '@/stores/category'
import { extractErrorMessage } from '@/utils/error-i18n'
import { localNow, normalizeDateTime } from '@/utils/format'
import { createImageCompressionSession } from '@/utils/image-compress'
import type { Category, Asset } from '@/types'
import type { FormInstance, FormRules, UploadFile } from 'element-plus'

export function useReceiptScanner(visible: Ref<boolean>, onCreated: () => void) {
  const categoryStore = useCategoryStore()
  const assets = ref<Asset[]>([])
  const allCategories = ref<Category[]>([])
  const aiProviders = ref<Array<{ id: string; name?: string; models?: string[] }>>([])
  const selectedModel = ref('')
  const selectedProvider = ref('')

  const scanning = ref(false)
  const saving = ref(false)
  const imagePreview = ref('')
  const confidence = ref<number | null>(null)
  const catPath = ref<number[]>([])
  const formRef = ref<FormInstance>()

  const form = reactive({
    expense_type: 'expense' as 'expense' | 'income',
    amount: 0,
    expense_date: localNow(),
    category_id: null as number | null,
    asset_id: null as number | null,
    counterparty: '',
    note: '',
  })

  const formRules: FormRules = {
    expense_type: [{ required: true, message: '请选择类型', trigger: 'change' }],
    amount: [
      { required: true, message: '请输入金额', trigger: 'blur' },
      {
        validator: (_rule: unknown, val: unknown, cb: (err?: Error) => void) => {
          if (typeof val !== 'number' || !Number.isFinite(val) || val <= 0) {
            cb(new Error('金额必须大于 0'))
          } else {
            cb()
          }
        },
        trigger: 'blur',
      },
    ],
    expense_date: [{ required: true, message: '请选择日期', trigger: 'change' }],
    category_id: [{ required: true, message: '请选择分类', trigger: 'change' }],
    asset_id: [{ required: true, message: '请选择资金账户', trigger: 'change' }],
  }

  watch(selectedModel, (modelName) => {
    if (!modelName) return
    const owner = aiProviders.value.find(
      (p) => Array.isArray(p.models) && p.models.includes(modelName),
    )
    if (owner?.id) {
      selectedProvider.value = owner.id
    }
  })

  const categoryTree = computed(() => {
    return allCategories.value.filter((c) => c.type === form.expense_type)
  })

  function findPathInTree(
    node: Category,
    targetId: number,
    currentPath: number[],
  ): number[] | null {
    const newPath = [...currentPath, node.id]
    if (node.id === targetId) return newPath
    if (node.children?.length) {
      for (const child of node.children) {
        const res = findPathInTree(child, targetId, newPath)
        if (res) return res
      }
    }
    return null
  }

  function updateCatPathFromId(catId: number | null) {
    if (!catId) {
      catPath.value = []
      return
    }
    for (const root of allCategories.value) {
      const found = findPathInTree(root, catId, [])
      if (found) {
        catPath.value = found
        return
      }
    }
    catPath.value = [catId]
  }

  function handleCatChange(val: unknown) {
    const arr = Array.isArray(val) ? val : []
    const last = arr[arr.length - 1]
    form.category_id = last != null ? Number(last) : null
  }

  let isUnmounted = false
  let scanSeq = 0
  let loadDataSeq = 0
  let activeScanAbortController: AbortController | null = null
  const compressionSession = createImageCompressionSession()

  function cancelPendingScan() {
    scanSeq++
    if (activeScanAbortController) {
      activeScanAbortController.abort()
      activeScanAbortController = null
    }
    compressionSession.abortActiveReader()
    scanning.value = false
  }

  function resetUpload() {
    cancelPendingScan()
    imagePreview.value = ''
    confidence.value = null
  }

  async function processImageBase64(base64: string, seq = ++scanSeq) {
    if (isUnmounted || seq !== scanSeq) return
    if (activeScanAbortController) {
      activeScanAbortController.abort()
    }
    const controller = new AbortController()
    activeScanAbortController = controller
    imagePreview.value = base64
    scanning.value = true

    try {
      const res = await receiptsApi.scan(
        {
          image: base64,
          model: selectedModel.value || undefined,
          provider: selectedProvider.value || undefined,
        },
        { signal: controller.signal },
      )
      if (isUnmounted || seq !== scanSeq) return
      if (res) {
        form.amount = Number(res.amount) || 0
        form.expense_date = normalizeDateTime(res.date, localNow())
        form.expense_type = res.type === 'income' ? 'income' : 'expense'
        form.counterparty = res.counterparty || ''
        form.note = [res.counterparty, res.description].filter(Boolean).join(' - ')
        confidence.value = res.confidence || 0.9

        if (res.category_id && res.category_id > 0) {
          form.category_id = Number(res.category_id)
          updateCatPathFromId(form.category_id)
        } else if (res.category_name) {
          const nodes = categoryStore.allNodes
          const matched =
            nodes.find((c) => c.name === res.category_name && c.type === form.expense_type) ||
            nodes.find((c) => c.name === res.category_name) ||
            allCategories.value.find((c) => c.name === res.category_name)
          if (matched) {
            form.category_id = matched.id
            updateCatPathFromId(matched.id)
          }
        }

        if (!form.asset_id && assets.value.length > 0 && assets.value[0]) {
          form.asset_id = assets.value[0].id
        }

        ElMessage.success('票据识别成功')
      }
    } catch (err: unknown) {
      const e = err as { name?: string; code?: string }
      if (
        isUnmounted ||
        seq !== scanSeq ||
        err instanceof TaskCancelledError ||
        e?.name === 'AbortError' ||
        e?.name === 'CanceledError' ||
        e?.code === 'ERR_CANCELED'
      ) {
        return
      }
      const msg = extractErrorMessage(err, 'AI 识别失败，请手动填写记账信息')
      ElMessage.warning(msg)
      if (!form.asset_id && assets.value.length > 0 && assets.value[0]) {
        form.asset_id = assets.value[0].id
      }
    } finally {
      if (activeScanAbortController === controller) {
        activeScanAbortController = null
      }
      if (!isUnmounted && seq === scanSeq) {
        scanning.value = false
      }
    }
  }

  async function compressAndProcess(file: File | Blob, errMsg: string) {
    const seq = ++scanSeq
    try {
      const b64 = await compressionSession.compressImageFile(file)
      if (isUnmounted || seq !== scanSeq || !b64) return
      await processImageBase64(b64, seq)
    } catch {
      if (!isUnmounted && seq === scanSeq) {
        ElMessage.error(errMsg)
      }
    }
  }

  async function handleFileChange(uploadFile: UploadFile) {
    const file = uploadFile.raw
    if (!file) return
    await compressAndProcess(file, '读取图片文件失败')
  }

  async function handleCameraCapture(event: Event) {
    const target = event.target as HTMLInputElement
    const file = target.files?.[0]
    if (!file) return
    try {
      await compressAndProcess(file, '读取相机拍摄图片失败')
    } finally {
      target.value = ''
    }
  }

  async function handlePaste(event: ClipboardEvent) {
    const items = event.clipboardData?.items
    if (!items) return
    for (let i = 0; i < items.length; i++) {
      const item = items[i]
      if (item && item.type.indexOf('image') !== -1) {
        const file = item.getAsFile()
        if (file) {
          await compressAndProcess(file, '读取剪贴板图片失败')
          break
        }
      }
    }
  }

  async function handleSave() {
    if (!formRef.value || saving.value) return
    await formRef.value.validate(async (valid: boolean) => {
      if (!valid || saving.value) return
      saving.value = true
      try {
        const cp = form.counterparty.trim()
        const baseNote = form.note.trim()
        const finalNote =
          cp && !baseNote.includes(cp) ? (baseNote ? `${cp} - ${baseNote}` : cp) : form.note
        const payload = {
          expense_type: form.expense_type,
          amount: Number(form.amount),
          expense_date: form.expense_date,
          category_id: form.category_id,
          asset_id: form.asset_id,
          note: finalNote,
          tags: [],
        }
        await dailyExpensesApi.create(payload)
        ElMessage.success('记账成功')
        visible.value = false
        resetUpload()
        onCreated()
      } catch {
        ElMessage.error('保存失败')
      } finally {
        saving.value = false
      }
    })
  }

  async function loadData() {
    const seq = ++loadDataSeq
    try {
      const [assetsRes, catsRes, aiRes] = await Promise.allSettled([
        assetsApi.list({ page_size: 500 }),
        categoryStore.loadCategories(),
        getSettings(),
      ])
      if (isUnmounted || seq !== loadDataSeq) return
      if (assetsRes.status === 'fulfilled') {
        assets.value = assetsRes.value.list || []
        if (!form.asset_id && assets.value.length > 0 && assets.value[0]) {
          form.asset_id = assets.value[0].id
        }
      }
      if (catsRes.status === 'fulfilled') {
        allCategories.value = categoryStore.buildTree(categoryStore.allNodes)
      }
      if (aiRes.status === 'fulfilled') {
        const settings = aiRes.value
        aiProviders.value = settings.providers || []
        if (!selectedModel.value) {
          selectedModel.value = settings.default_model || ''
        }
        if (!selectedProvider.value) {
          selectedProvider.value = settings.default_provider || ''
        }
      }
    } catch {
      /* ignore */
    }
  }

  function resetFormState() {
    form.expense_type = 'expense'
    form.amount = 0
    form.expense_date = localNow()
    form.category_id = null
    form.asset_id = null
    form.counterparty = ''
    form.note = ''
    catPath.value = []
  }

  watch(visible, (val) => {
    if (val) {
      resetFormState()
      resetUpload()
      loadData()
    } else {
      cancelPendingScan()
    }
  })

  onMounted(() => {
    if (visible.value) {
      loadData()
    }
  })

  onBeforeUnmount(() => {
    isUnmounted = true
    loadDataSeq++
    cancelPendingScan()
  })

  return {
    assets,
    aiProviders,
    selectedModel,
    scanning,
    saving,
    imagePreview,
    confidence,
    catPath,
    formRef,
    form,
    formRules,
    categoryTree,
    handleCatChange,
    resetUpload,
    handleFileChange,
    handleCameraCapture,
    handlePaste,
    handleSave,
  }
}
