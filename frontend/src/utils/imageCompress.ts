function readBlobAsDataUrl(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader()
    reader.onload = () => {
      if (typeof reader.result === 'string') {
        resolve(reader.result)
      } else {
        reject(new Error('读取图片失败'))
      }
    }
    reader.onerror = () => reject(reader.error || new Error('读取图片失败'))
    reader.readAsDataURL(blob)
  })
}

export async function compressImageToDataUrl(
  file: File | Blob,
  maxEdge = 2048,
  quality = 0.85,
): Promise<string> {
  const dataUrl = await readBlobAsDataUrl(file)
  if (typeof document === 'undefined' || typeof Image === 'undefined') {
    return dataUrl
  }

  return new Promise((resolve) => {
    const img = new Image()
    img.onload = () => {
      try {
        const w = img.naturalWidth || img.width
        const h = img.naturalHeight || img.height
        if (!w || !h) {
          resolve(dataUrl)
          return
        }
        const scale = Math.min(1, maxEdge / Math.max(w, h))
        const targetW = Math.max(1, Math.round(w * scale))
        const targetH = Math.max(1, Math.round(h * scale))

        const canvas = document.createElement('canvas')
        canvas.width = targetW
        canvas.height = targetH
        const ctx = canvas.getContext('2d')
        if (!ctx) {
          resolve(dataUrl)
          return
        }
        ctx.drawImage(img, 0, 0, targetW, targetH)
        const compressed = canvas.toDataURL('image/jpeg', quality)
        resolve(compressed && compressed.startsWith('data:image/') ? compressed : dataUrl)
      } catch {
        resolve(dataUrl)
      }
    }
    img.onerror = () => resolve(dataUrl)
    img.src = dataUrl
  })
}
