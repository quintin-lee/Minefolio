import { computed, onUnmounted, ref, watch } from 'vue'
import type { AiMessage } from '@/api/ai'

interface ScrollChatStore {
  messages: AiMessage[]
  loadingMoreMessages: boolean
  loadedMessagePage: number
  messageTotal?: number
  loadMoreMessages: () => unknown
}

export function useChatScrollController(options: {
  chat: ScrollChatStore
  closePopover: () => void
}) {
  const { chat, closePopover } = options

  const messagesRef = ref<HTMLElement | null>(null)
  const scrollBtnRef = ref<HTMLButtonElement | null>(null)
  const loadMoreTrigger = ref<HTMLElement | null>(null)
  const inputAreaRef = ref<HTMLElement | null>(null)

  const autoStickToBottom = ref(true)
  const showScrollBottomBtn = ref(false)
  let scrollTicking = false
  let scrollRafId: number | null = null
  let scrollFinishRafId: number | null = null
  let handleScrollRafId: number | null = null
  let forceScrollTimer: ReturnType<typeof setTimeout> | null = null
  let isUnmounted = false
  let isProgrammaticScroll = false
  let lastMsgEl: HTMLElement | null = null
  let lastMsgResizeObserver: ResizeObserver | null = null
  let containerResizeObserver: ResizeObserver | null = null
  let inputAreaObserver: ResizeObserver | null = null
  let scrollObserver: IntersectionObserver | null = null

  function scrollToBottom(smooth = false) {
    const el = messagesRef.value
    if (!el) return
    if (chat.messages.length === 0) {
      el.scrollTop = 0
      return
    }
    if (!autoStickToBottom.value) return
    if (scrollRafId !== null) return

    scrollRafId = requestAnimationFrame(() => {
      scrollRafId = null
      if (isUnmounted) return
      const targetEl = messagesRef.value
      if (!targetEl || !autoStickToBottom.value) return

      isProgrammaticScroll = true
      if (smooth && typeof targetEl.scrollTo === 'function') {
        targetEl.scrollTo({ top: targetEl.scrollHeight, behavior: 'smooth' })
      } else {
        targetEl.scrollTop = targetEl.scrollHeight
      }

      if (scrollFinishRafId !== null) cancelAnimationFrame(scrollFinishRafId)
      scrollFinishRafId = requestAnimationFrame(() => {
        scrollFinishRafId = null
        if (!isUnmounted) isProgrammaticScroll = false
      })
    })
  }

  function forceScrollToBottom() {
    const el = messagesRef.value
    if (!el) return
    autoStickToBottom.value = true
    showScrollBottomBtn.value = false
    if (scrollRafId !== null) {
      cancelAnimationFrame(scrollRafId)
      scrollRafId = null
    }
    if (forceScrollTimer !== null) {
      clearTimeout(forceScrollTimer)
      forceScrollTimer = null
    }
    isProgrammaticScroll = true
    if (typeof el.scrollTo === 'function') {
      el.scrollTo({ top: el.scrollHeight, behavior: 'smooth' })
    } else {
      el.scrollTop = el.scrollHeight
    }
    forceScrollTimer = setTimeout(() => {
      forceScrollTimer = null
      if (!isUnmounted) isProgrammaticScroll = false
    }, 400)
  }

  function handleScroll() {
    closePopover()
    if (scrollTicking || isUnmounted) return
    scrollTicking = true
    handleScrollRafId = requestAnimationFrame(() => {
      handleScrollRafId = null
      scrollTicking = false
      if (isUnmounted) return
      const el = messagesRef.value
      if (!el) return
      const distance = el.scrollHeight - el.scrollTop - el.clientHeight

      if (distance <= 40) {
        autoStickToBottom.value = true
        showScrollBottomBtn.value = false
        return
      }

      if (distance > 100) {
        showScrollBottomBtn.value = true
        if (!isProgrammaticScroll) {
          autoStickToBottom.value = false
        }
      }
    })
  }

  function handleWheel(e: WheelEvent) {
    if (e.deltaY < -2) {
      autoStickToBottom.value = false
      showScrollBottomBtn.value = true
    }
  }

  let touchStartY = 0
  function handleTouchStart(e: TouchEvent) {
    if (e.touches[0]) {
      touchStartY = e.touches[0].clientY
    }
  }
  function handleTouchMove(e: TouchEvent) {
    if (!e.touches[0]) return
    const deltaY = e.touches[0].clientY - touchStartY
    if (deltaY > 12) {
      autoStickToBottom.value = false
      showScrollBottomBtn.value = true
    }
  }

  function setupLastMsgObserver(el: HTMLElement | null) {
    if (lastMsgResizeObserver) {
      lastMsgResizeObserver.disconnect()
      lastMsgResizeObserver = null
    }
    lastMsgEl = el
    if (!el || typeof ResizeObserver === 'undefined') return
    lastMsgResizeObserver = new ResizeObserver(() => {
      if (autoStickToBottom.value) {
        scrollToBottom(false)
      }
    })
    lastMsgResizeObserver.observe(el)
  }

  function onLastMessageRef(el: HTMLElement | null) {
    if (el !== lastMsgEl) {
      setupLastMsgObserver(el)
    }
  }

  function updateMessagesBottomPadding() {
    if (autoStickToBottom.value && messagesRef.value) {
      scrollToBottom(false)
    }
  }

  function setupInputAreaObserver() {
    inputAreaObserver?.disconnect()
    inputAreaObserver = null
    const area = inputAreaRef.value
    if (!area || typeof ResizeObserver === 'undefined') return
    inputAreaObserver = new ResizeObserver(updateMessagesBottomPadding)
    inputAreaObserver.observe(area)
    updateMessagesBottomPadding()
  }

  function setupContainerResizeObserver() {
    containerResizeObserver?.disconnect()
    containerResizeObserver = null
    const el = messagesRef.value
    if (!el || typeof ResizeObserver === 'undefined') return
    containerResizeObserver = new ResizeObserver(() => {
      if (autoStickToBottom.value) {
        scrollToBottom(false)
      }
    })
    containerResizeObserver.observe(el)
  }

  function setupInfiniteScroll() {
    if (scrollObserver) {
      scrollObserver.disconnect()
    }
    if (!loadMoreTrigger.value || typeof IntersectionObserver === 'undefined') return
    scrollObserver = new IntersectionObserver(
      (entries) => {
        if (
          entries[0]?.isIntersecting &&
          !chat.loadingMoreMessages &&
          chat.loadedMessagePage * 50 < (chat.messageTotal ?? 0)
        ) {
          chat.loadMoreMessages()
        }
      },
      { root: messagesRef.value, threshold: 0.1 },
    )
    scrollObserver.observe(loadMoreTrigger.value)
  }

  const lastMsgStreamTrack = computed(() => {
    const msgs = chat.messages
    if (msgs.length === 0) return ''
    const m = msgs[msgs.length - 1]
    if (!m) return ''
    return [
      m.id,
      m.role,
      m.content || '',
      m.thinking_content || '',
      m.tool_calls?.length || 0,
      m.tool_calls?.[m.tool_calls.length - 1]?.result || '',
      m.workflowData?.status || '',
      m.workflowData?.progress || 0,
      m.workflowData?.steps?.length || 0,
      m.error || '',
      m.usage ? 1 : 0,
    ].join('|')
  })

  watch(lastMsgStreamTrack, () => {
    if (autoStickToBottom.value) {
      scrollToBottom(false)
    }
  })

  onUnmounted(() => {
    isUnmounted = true
    if (scrollRafId !== null) cancelAnimationFrame(scrollRafId)
    if (scrollFinishRafId !== null) cancelAnimationFrame(scrollFinishRafId)
    if (handleScrollRafId !== null) cancelAnimationFrame(handleScrollRafId)
    if (forceScrollTimer !== null) clearTimeout(forceScrollTimer)
    lastMsgResizeObserver?.disconnect()
    lastMsgResizeObserver = null
    containerResizeObserver?.disconnect()
    containerResizeObserver = null
    inputAreaObserver?.disconnect()
    inputAreaObserver = null
    scrollObserver?.disconnect()
    scrollObserver = null
  })

  return {
    messagesRef,
    scrollBtnRef,
    loadMoreTrigger,
    inputAreaRef,
    autoStickToBottom,
    showScrollBottomBtn,
    scrollToBottom,
    forceScrollToBottom,
    handleScroll,
    handleWheel,
    handleTouchStart,
    handleTouchMove,
    onLastMessageRef,
    updateMessagesBottomPadding,
    setupInputAreaObserver,
    setupContainerResizeObserver,
    setupInfiniteScroll,
  }
}
