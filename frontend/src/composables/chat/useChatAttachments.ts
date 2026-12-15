import { getCurrentInstance, onUnmounted, ref } from 'vue'
import { ElMessage } from 'element-plus'

export interface AttachedImageInfo {
  file: File
  dataUrl: string
  name: string
  sizeText: string
}

export interface ReceiptScanPayload {
  amount?: number | string
  counterparty?: string
  date?: string
  currency?: string
  category_name?: string
  description?: string
  type?: string
}

export interface UseChatAttachmentsOptions {
  scanReceipt: (
    payload: { image: string },
    options?: { signal?: AbortSignal },
  ) => Promise<ReceiptScanPayload | null | undefined>
}

const ALLOWED_ATTACHMENT_MIME = new Set(['image/png', 'image/jpeg', 'image/webp', 'image/gif'])

export function formatAttachmentSize(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`
  return `${(bytes / (1024 * 1024)).toFixed(1)} MB`
}

function estimateDataUrlBytes(dataUrl: string): number {
  const comma = dataUrl.indexOf(',')
  if (comma < 0) return dataUrl.length
  return Math.floor(((dataUrl.length - comma - 1) * 3) / 4)
}

function compressOversizedImageDataUrl(
  dataUrl: string,
  maxDimension = 1600,
  quality = 0.85,
): Promise<string> {
  if (
    estimateDataUrlBytes(dataUrl) <= 1024 * 1024 ||
    typeof Image === 'undefined' ||
    typeof document === 'undefined'
  ) {
    return Promise.resolve(dataUrl)
  }
  return new Promise((resolve) => {
    let settled = false
    const done = (val: string) => {
      if (!settled) {
        settled = true
        clearTimeout(guardTimer)
        resolve(val)
      }
    }
    const guardTimer = setTimeout(() => done(dataUrl), 2000)
    try {
      const img = new Image()
      img.onload = () => {
        try {
          let { width, height } = img
          if (!width || !height) {
            done(dataUrl)
            return
          }
          if (width > maxDimension || height > maxDimension) {
            if (width > height) {
              height = Math.round((height * maxDimension) / width)
              width = maxDimension
            } else {
              width = Math.round((width * maxDimension) / height)
              height = maxDimension
            }
          }
          const canvas = document.createElement('canvas')
          canvas.width = width
          canvas.height = height
          const ctx = canvas.getContext('2d')
          if (!ctx) {
            done(dataUrl)
            return
          }
          ctx.drawImage(img, 0, 0, width, height)
          const compressed = canvas.toDataURL('image/jpeg', quality)
          done(compressed && compressed.length < dataUrl.length ? compressed : dataUrl)
        } catch {
          done(dataUrl)
        }
      }
      img.onerror = () => done(dataUrl)
      img.src = dataUrl
    } catch {
      done(dataUrl)
    }
  })
}

/**
 * Manages receipt screenshot attachments (paste/drop/file-select) and AI OCR prompt assembly.
 */
export function useChatAttachments(options: UseChatAttachmentsOptions) {
  const attachedImage = ref<AttachedImageInfo | null>(null)
  const isDragOver = ref(false)
  const isScanningReceipt = ref(false)
  let isUnmounted = false
  let activeScanAbortController: AbortController | null = null

  function abortPendingScan() {
    if (activeScanAbortController) {
      activeScanAbortController.abort()
      activeScanAbortController = null
    }
    isScanningReceipt.value = false
  }

  if (getCurrentInstance()) {
    onUnmounted(() => {
      isUnmounted = true
      abortPendingScan()
    })
  }

  function processImageFile(file: File) {
    if (!ALLOWED_ATTACHMENT_MIME.has(file.type)) {
      ElMessage.warning('仅支持 PNG、JPEG、WebP、GIF 格式图片')
      return
    }
    if (file.size > 10 * 1024 * 1024) {
      ElMessage.warning('图片大小不能超过 10MB')
      return
    }
    const reader = new FileReader()
    reader.onload = async (e) => {
      const rawDataUrl = e.target?.result as string
      if (rawDataUrl) {
        const dataUrl = await compressOversizedImageDataUrl(rawDataUrl)
        if (isUnmounted) return
        attachedImage.value = {
          file,
          dataUrl,
          name: file.name || `screenshot_${Date.now()}.png`,
          sizeText: formatAttachmentSize(estimateDataUrlBytes(dataUrl)),
        }
        ElMessage.success('已添加图片附件，发送时将由 AI 多模态视觉直接解析')
      }
    }
    reader.readAsDataURL(file)
  }

  function handlePaste(e: ClipboardEvent) {
    if (!e.clipboardData?.items) return
    for (let i = 0; i < e.clipboardData.items.length; i++) {
      const item = e.clipboardData.items[i]!
      if (item.type.startsWith('image/')) {
        const file = item.getAsFile()
        if (file) {
          e.preventDefault()
          processImageFile(file)
          return
        }
      }
    }
  }

  function handleDrop(e: DragEvent) {
    isDragOver.value = false
    if (!e.dataTransfer?.files?.length) return
    const file = e.dataTransfer.files[0]!
    if (file.type.startsWith('image/')) {
      processImageFile(file)
    } else {
      ElMessage.warning('仅支持 PNG、JPEG、WebP、GIF 格式图片')
    }
  }

  function handleFileSelect(e: Event) {
    const target = e.target as HTMLInputElement
    if (target.files && target.files.length > 0) {
      processImageFile(target.files[0]!)
      target.value = ''
    }
  }

  function removeAttachment() {
    abortPendingScan()
    attachedImage.value = null
  }

  async function scanReceiptAttachment(img: AttachedImageInfo, rawText: string): Promise<string> {
    abortPendingScan()
    const controller = new AbortController()
    activeScanAbortController = controller
    isScanningReceipt.value = true
    try {
      ElMessage.info('正在调用 AI 视觉识别发票与票据明细...')
      const res = await options.scanReceipt({ image: img.dataUrl }, { signal: controller.signal })
      if (isUnmounted || controller.signal.aborted) {
        return rawText
      }
      if (res && res.amount !== undefined) {
        ElMessage.success('票据识别成功，已组装智能记账分析')
        return `【消费票据识别结果】
- 商户/交易对手: ${res.counterparty || '未知'}
- 交易日期: ${res.date}
- 交易金额: ¥${res.amount} (${res.currency || 'CNY'})
- 推荐分类: ${res.category_name || '日常消费'}
- 消费摘要: ${res.description || '无'}
- 交易类型: ${res.type === 'income' ? '收入' : '支出'}

${rawText || '请核对上述识别结果，并生成记账确认卡片协助入账。'}`
      }
      return `[已上传消费票据截图: ${img.name}]\n${rawText || '请根据此消费票据协助记账。'}`
    } catch (err: unknown) {
      const e = err as { name?: string; code?: string }
      if (
        isUnmounted ||
        controller.signal.aborted ||
        e?.name === 'AbortError' ||
        e?.name === 'CanceledError' ||
        e?.code === 'ERR_CANCELED'
      ) {
        return rawText
      }
      console.warn('[chat] receipt scan fallback', err)
      return `[已上传消费票据截图: ${img.name}]\n${rawText || '请根据此消费票据协助记账。'}`
    } finally {
      if (activeScanAbortController === controller) {
        activeScanAbortController = null
      }
      if (!isUnmounted) {
        isScanningReceipt.value = false
      }
    }
  }

  function prepareMultimodalPayload(
    img: AttachedImageInfo,
    rawText: string,
  ): { content: string; images: string[] } {
    const trimmed = rawText.trim()
    return {
      content: trimmed || '请分析这张图片的内容，并结合我的财务情况给出建议。',
      images: [img.dataUrl],
    }
  }

  return {
    attachedImage,
    isDragOver,
    isScanningReceipt,
    processImageFile,
    handlePaste,
    handleDrop,
    handleFileSelect,
    removeAttachment,
    scanReceiptAttachment,
    prepareMultimodalPayload,
  }
}
