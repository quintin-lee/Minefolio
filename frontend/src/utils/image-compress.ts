export interface ImageCompressionSession {
  abortActiveReader: () => void
  compressImageFile: (file: File | Blob, maxDimension?: number, quality?: number) => Promise<string>
}

export function createImageCompressionSession(): ImageCompressionSession {
  let activeReader: FileReader | null = null

  function abortActiveReader() {
    if (activeReader && activeReader.readyState === 1) {
      try {
        activeReader.abort()
      } catch {
        /* ignore */
      }
    }
    activeReader = null
  }

  function compressImageFile(
    file: File | Blob,
    maxDimension = 1600,
    quality = 0.85,
  ): Promise<string> {
    return new Promise((resolve, reject) => {
      abortActiveReader()
      const reader = new FileReader()
      activeReader = reader
      reader.onload = (e) => {
        if (activeReader === reader) activeReader = null
        const img = new Image()
        img.onload = () => {
          let { width, height } = img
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
            resolve(e.target?.result as string)
            return
          }
          ctx.drawImage(img, 0, 0, width, height)
          resolve(canvas.toDataURL('image/jpeg', quality))
        }
        img.onerror = () => resolve(e.target?.result as string)
        img.src = e.target?.result as string
      }
      reader.onerror = (err) => {
        if (activeReader === reader) activeReader = null
        reject(err)
      }
      reader.onabort = () => {
        if (activeReader === reader) activeReader = null
        resolve('')
      }
      reader.readAsDataURL(file)
    })
  }

  return { abortActiveReader, compressImageFile }
}
