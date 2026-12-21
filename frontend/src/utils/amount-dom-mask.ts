/**
 * @file Global DOM amount redactor
 * @description Replaces sensitive numeric text nodes inside marked amount elements with
 * `****`, sets screen-reader-safe `aria-label`, and scrubs `title` attributes when global
 * amount hiding is enabled. Restores original (or latest updated) values losslessly when
 * amount hiding is turned back off.
 */

import i18n from '@/composables/useI18n'

const MASK_PLACEHOLDER = '****'
const SENSITIVE_RE = /[0-9¥$€£₮]/
const IGNORED_TAGS = new Set(['SCRIPT', 'STYLE', 'SVG', 'NOSCRIPT'])

/**
 * Canonical CSS selector covering elements whose text nodes hold financial amounts.
 * Intentionally excludes broad non-amount classes (`.metric-value`, `.stat-value`,
 * `.mf-mono`, `.kpi-card b`, `.income`, `.expense`, `.plan-amount`, `.currency-symbol`).
 */
export const AMOUNT_MASK_SELECTOR = [
  '.mf-amount-mask',
  '.mf-amount-pill',
  '.amount-cell',
  '.amount-text',
  '.pnl-text',
  '.balance-text',
  '.mono-amount',
  '.hero-main-val',
  '.sub-val',
  '.group-subtotal',
  '.center-val',
  '.amount-tag',
].join(', ')

const originalTextMap = new WeakMap<Text, string>()
const originalAriaLabelMap = new WeakMap<Element, string | null>()
const originalTitleMap = new WeakMap<Element, string>()

const redactedNodes = new Set<Text>()
const redactedElements = new Set<Element>()

let observer: MutationObserver | null = null
let active = false
let isMutating = false
let domContentLoadedPending = false

function getHiddenAriaLabel(): string {
  const key = 'settings.amountHiddenAria'
  const translated = i18n.global.t(key)
  return translated && translated !== key ? translated : 'Amount hidden'
}

function isUnmaskedOrInsideUnmasked(el: Element): boolean {
  if (el.classList.contains('mf-amount-unmasked')) return true
  const unmaskedAncestor = el.closest('.mf-amount-unmasked')
  if (!unmaskedAncestor) return false
  const maskedAncestor = el.parentElement?.closest(AMOUNT_MASK_SELECTOR)
  // If an explicit `.mf-amount-unmasked` wraps `el` closer than any masked ancestor, skip.
  if (!maskedAncestor) return true
  return maskedAncestor.contains(unmaskedAncestor)
}

function isEligibleMaskedElement(el: Element): boolean {
  if (!el.matches(AMOUNT_MASK_SELECTOR)) return false
  if (el.getAttribute('data-amount-redacted') === 'vue') return false
  if (isUnmaskedOrInsideUnmasked(el)) return false
  return true
}

function findOwningMaskedElement(node: Node): Element | null {
  let current: Node | null = node.nodeType === 1 ? (node as Element) : node.parentElement
  while (current && current.nodeType === 1) {
    const el = current as Element
    if (el.classList.contains('mf-amount-unmasked')) return null
    if (el.getAttribute('data-amount-redacted') === 'vue') return null
    if (el.matches(AMOUNT_MASK_SELECTOR)) return el
    current = el.parentElement
  }
  return null
}

function collectOwnedTextNodes(container: Element): Text[] {
  const result: Text[] = []
  const stack: Node[] = []
  for (let i = container.childNodes.length - 1; i >= 0; i--) {
    stack.push(container.childNodes[i]!)
  }
  while (stack.length > 0) {
    const node = stack.pop()!
    if (node.nodeType === 3) {
      result.push(node as Text)
    } else if (node.nodeType === 1) {
      const el = node as Element
      if (IGNORED_TAGS.has(el.tagName.toUpperCase())) continue
      if (el.classList.contains('mf-amount-unmasked')) continue
      if (el.getAttribute('data-amount-redacted') === 'vue') continue
      if (el.matches(AMOUNT_MASK_SELECTOR)) continue
      for (let i = el.childNodes.length - 1; i >= 0; i--) {
        stack.push(el.childNodes[i]!)
      }
    }
  }
  return result
}

function withMutationGuard(fn: () => void): void {
  const prev = isMutating
  isMutating = true
  try {
    fn()
  } finally {
    // Discard mutations synchronously produced by our own redaction/restoration writes
    // before releasing the guard, since MutationObserver delivers records asynchronously.
    observer?.takeRecords()
    isMutating = prev
  }
}

function restoreElementAttrs(el: Element): void {
  if (!redactedElements.has(el)) return
  if (el.getAttribute('data-amount-redacted') !== 'vue') {
    el.removeAttribute('data-amount-redacted')
    const prevAria = originalAriaLabelMap.get(el)
    if (prevAria === null || prevAria === undefined) {
      el.removeAttribute('aria-label')
    } else {
      el.setAttribute('aria-label', prevAria)
    }
  }
  if (originalTitleMap.has(el)) {
    el.setAttribute('title', originalTitleMap.get(el)!)
  }
  originalAriaLabelMap.delete(el)
  originalTitleMap.delete(el)
  redactedElements.delete(el)
}

function restoreElement(el: Element): void {
  withMutationGuard(() => {
    const ownedNodes = collectOwnedTextNodes(el)
    for (const node of ownedNodes) {
      if (redactedNodes.has(node)) {
        if (originalTextMap.has(node)) {
          node.nodeValue = originalTextMap.get(node)!
          originalTextMap.delete(node)
        }
        redactedNodes.delete(node)
      }
    }
    restoreElementAttrs(el)
  })
}

function redactElement(el: Element): void {
  if (!isEligibleMaskedElement(el)) {
    if (redactedElements.has(el)) {
      restoreElement(el)
    }
    return
  }

  const ownedNodes = collectOwnedTextNodes(el)
  let combined = ''
  const logicalTexts: string[] = []
  for (const node of ownedNodes) {
    const logical = originalTextMap.has(node) ? originalTextMap.get(node)! : (node.nodeValue ?? '')
    logicalTexts.push(logical)
    combined += logical
  }

  if (!SENSITIVE_RE.test(combined)) {
    if (redactedElements.has(el)) {
      restoreElement(el)
    }
    return
  }

  withMutationGuard(() => {
    if (!redactedElements.has(el)) {
      originalAriaLabelMap.set(el, el.getAttribute('aria-label'))
      if (el.hasAttribute('title')) {
        originalTitleMap.set(el, el.getAttribute('title')!)
      }
      redactedElements.add(el)
    }

    if (el.getAttribute('data-amount-redacted') !== 'true') {
      el.setAttribute('data-amount-redacted', 'true')
    }
    const hiddenLabel = getHiddenAriaLabel()
    if (el.getAttribute('aria-label') !== hiddenLabel) {
      el.setAttribute('aria-label', hiddenLabel)
    }
    if (el.hasAttribute('title')) {
      el.removeAttribute('title')
    }

    let placedPlaceholder = false
    for (let i = 0; i < ownedNodes.length; i++) {
      const node = ownedNodes[i]!
      const logical = logicalTexts[i]!
      if (!originalTextMap.has(node)) {
        originalTextMap.set(node, logical)
      }
      redactedNodes.add(node)

      if (!placedPlaceholder && /\S/.test(logical)) {
        if (node.nodeValue !== MASK_PLACEHOLDER) {
          node.nodeValue = MASK_PLACEHOLDER
        }
        placedPlaceholder = true
      } else if (logical.length > 0 && node.nodeValue !== '') {
        node.nodeValue = ''
      }
    }
  })
}

function restoreAll(): void {
  withMutationGuard(() => {
    for (const node of redactedNodes) {
      if (originalTextMap.has(node)) {
        node.nodeValue = originalTextMap.get(node)!
        originalTextMap.delete(node)
      }
    }
    redactedNodes.clear()

    for (const el of Array.from(redactedElements)) {
      restoreElementAttrs(el)
    }
    redactedElements.clear()
  })
}

function pruneDisconnected(): void {
  for (const node of redactedNodes) {
    if (!node.isConnected) {
      originalTextMap.delete(node)
      redactedNodes.delete(node)
    }
  }
  for (const el of redactedElements) {
    if (!el.isConnected) {
      originalAriaLabelMap.delete(el)
      originalTitleMap.delete(el)
      redactedElements.delete(el)
    }
  }
}

function handleMutations(mutations: MutationRecord[]): void {
  if (!active || isMutating) return

  const toRedact = new Set<Element>()
  let hasRemovals = false

  for (const mutation of mutations) {
    if (mutation.type === 'characterData') {
      const textNode = mutation.target as Text
      const owner = findOwningMaskedElement(textNode)
      if (owner) {
        const nextVal = textNode.nodeValue ?? ''
        // Ignore our own placeholder writes if a record ever slipped through.
        if (redactedNodes.has(textNode) && (nextVal === MASK_PLACEHOLDER || nextVal === '')) {
          continue
        }
        originalTextMap.set(textNode, nextVal)
        toRedact.add(owner)
      }
    } else if (mutation.type === 'childList') {
      if (mutation.removedNodes.length > 0) {
        hasRemovals = true
      }
      for (const added of mutation.addedNodes) {
        if (added.nodeType === 3) {
          const owner = findOwningMaskedElement(added)
          if (owner) {
            originalTextMap.set(added as Text, added.nodeValue ?? '')
            toRedact.add(owner)
          }
        } else if (added.nodeType === 1) {
          const el = added as Element
          if (el.matches(AMOUNT_MASK_SELECTOR)) {
            toRedact.add(el)
          }
          const owner = el.parentElement ? findOwningMaskedElement(el.parentElement) : null
          if (owner) {
            toRedact.add(owner)
          }
          const nested = el.querySelectorAll(AMOUNT_MASK_SELECTOR)
          for (const child of nested) {
            toRedact.add(child)
          }
        }
      }
    } else if (mutation.type === 'attributes') {
      const el = mutation.target as Element
      if (mutation.attributeName === 'title') {
        if (redactedElements.has(el) && el.hasAttribute('title')) {
          originalTitleMap.set(el, el.getAttribute('title')!)
          withMutationGuard(() => {
            el.removeAttribute('title')
          })
        }
      } else if (
        mutation.attributeName === 'class' ||
        mutation.attributeName === 'data-amount-redacted'
      ) {
        if (isEligibleMaskedElement(el)) {
          toRedact.add(el)
        } else if (redactedElements.has(el)) {
          restoreElement(el)
        }
      }
    }
  }

  for (const el of toRedact) {
    if (el.isConnected) {
      redactElement(el)
    }
  }

  if (hasRemovals) {
    pruneDisconnected()
  }
}

function ensureObserver(): void {
  if (!observer) {
    observer = new MutationObserver(handleMutations)
  }
  observer.observe(document.body, {
    subtree: true,
    childList: true,
    characterData: true,
    attributes: true,
    attributeFilter: ['class', 'title', 'data-amount-redacted'],
  })
}

function disconnectObserver(): void {
  observer?.disconnect()
}

/**
 * Synchronizes global DOM amount redaction state with `displaySettings.showAmount`.
 * Safe to invoke repeatedly or before `document.body` exists.
 */
export function syncAmountDomMask(masked: boolean): void {
  if (typeof document === 'undefined') return

  if (masked) {
    if (!document.body) {
      if (!domContentLoadedPending) {
        domContentLoadedPending = true
        document.addEventListener(
          'DOMContentLoaded',
          () => {
            domContentLoadedPending = false
            if (active) syncAmountDomMask(true)
          },
          { once: true },
        )
      }
      active = true
      return
    }

    active = true
    const candidates = document.body.querySelectorAll(AMOUNT_MASK_SELECTOR)
    for (const el of candidates) {
      redactElement(el)
    }
    ensureObserver()
  } else {
    active = false
    disconnectObserver()
    restoreAll()
  }
}
