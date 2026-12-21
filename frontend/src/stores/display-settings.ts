/**
 * @file 全局显示设置 Pinia Store
 * @description 管理金额显示/隐藏、行情涨跌配色等全局 UI 偏好，状态持久化到 localStorage
 */

import { defineStore, getActivePinia } from 'pinia'
import { ref } from 'vue'
import { syncAmountDomMask } from '@/utils/amount-dom-mask'

const STORAGE_KEY = 'minefolio_display_settings'

/**
 * 行情涨跌配色习惯
 * - 'red-up': 红涨绿跌（A 股及中文用户习惯，默认值）
 * - 'green-up': 绿涨红跌（国际市场习惯）
 *
 * 注意：该偏好只影响「涨跌/盈亏」语义色（--mf-gain / --mf-loss），
 * 不影响「收入/支出」现金流语义色（--mf-income / --mf-expense）。
 */
export type PriceDirection = 'red-up' | 'green-up'

interface DisplaySettings {
  showAmount: boolean
  priceDirection: PriceDirection
}

function loadFromStorage(): DisplaySettings {
  try {
    const raw = localStorage.getItem(STORAGE_KEY)
    if (raw) {
      const parsed = JSON.parse(raw) as Partial<DisplaySettings>
      return {
        showAmount: parsed.showAmount !== false, // default: true
        priceDirection: parsed.priceDirection === 'green-up' ? 'green-up' : 'red-up',
      }
    }
  } catch {
    // ignore
  }
  return { showAmount: true, priceDirection: 'red-up' }
}

/**
 * 同步 <html> data-amount-masked / data-price-direction 属性
 * （CSS 选择器与 ECharts 调色板均依赖这两个属性）
 */
function syncDomAttributes(settings: DisplaySettings) {
  if (typeof document === 'undefined') return
  if (settings.showAmount) {
    document.documentElement.removeAttribute('data-amount-masked')
  } else {
    document.documentElement.setAttribute('data-amount-masked', 'true')
  }
  document.documentElement.setAttribute('data-price-direction', settings.priceDirection)
  syncAmountDomMask(!settings.showAmount)
}

export const useDisplaySettingsStore = defineStore('display-settings', () => {
  const initial = loadFromStorage()

  /** 是否显示金额（false 时全局隐藏/打码金额） */
  const showAmount = ref(initial.showAmount)
  /** 行情涨跌配色习惯，默认红涨绿跌 */
  const priceDirection = ref<PriceDirection>(initial.priceDirection)

  function persist() {
    try {
      localStorage.setItem(
        STORAGE_KEY,
        JSON.stringify({ showAmount: showAmount.value, priceDirection: priceDirection.value }),
      )
    } catch {
      // ignore
    }
  }

  function apply() {
    persist()
    syncDomAttributes({ showAmount: showAmount.value, priceDirection: priceDirection.value })
  }

  function toggle() {
    showAmount.value = !showAmount.value
    apply()
  }

  function set(val: boolean) {
    showAmount.value = val
    apply()
  }

  /** 设置行情涨跌配色，立即写入 DOM 属性与 localStorage */
  function setPriceDirection(val: PriceDirection) {
    priceDirection.value = val
    apply()
  }

  /** 在红涨绿跌 / 绿涨红跌之间切换 */
  function togglePriceDirection() {
    setPriceDirection(priceDirection.value === 'red-up' ? 'green-up' : 'red-up')
  }

  function maskText(text: string, placeholder = '****'): string {
    return showAmount.value ? text : placeholder
  }

  // 初始化时同步 DOM 属性（处理 SSR / 首次 mount 场景）
  syncDomAttributes(initial)

  return {
    showAmount,
    priceDirection,
    toggle,
    set,
    setPriceDirection,
    togglePriceDirection,
    maskText,
  }
})

/**
 * Pinia-safe reactive helper for masking formatted amount text in templates/computeds.
 * Falls back to unmasked text when rendered in isolated unit tests without an active Pinia instance.
 */
export function maskAmountText(text: string, placeholder = '****'): string {
  if (!getActivePinia()) return text
  return useDisplaySettingsStore().showAmount ? text : placeholder
}
