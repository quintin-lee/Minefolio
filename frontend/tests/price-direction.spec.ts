// frontend/tests/price-direction.spec.ts
import { beforeEach, describe, expect, it, vi } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { defineComponent, h, nextTick } from 'vue'
import { mount } from '@vue/test-utils'
import { setActivePinia, createPinia, type Pinia } from 'pinia'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import { resolveChartPalette, useChartThemeSync } from '@/utils/echarts-theme'
import { readGlobalCss } from './support/styles'

const STORAGE_KEY = 'minefolio_display_settings'
const readSrc = (rel: string) => readFileSync(resolve(process.cwd(), rel), 'utf8')

describe('price direction preference', () => {
  let pinia: Pinia

  beforeEach(() => {
    pinia = createPinia()
    setActivePinia(pinia)
    localStorage.clear()
    document.documentElement.removeAttribute('data-price-direction')
  })

  it('defaults to red-up and syncs the html attribute', () => {
    const store = useDisplaySettingsStore()
    expect(store.priceDirection).toBe('red-up')
    expect(document.documentElement.getAttribute('data-price-direction')).toBe('red-up')
  })

  it('setPriceDirection persists and syncs green-up', () => {
    const store = useDisplaySettingsStore()
    store.setPriceDirection('green-up')
    expect(store.priceDirection).toBe('green-up')
    expect(document.documentElement.getAttribute('data-price-direction')).toBe('green-up')
    expect(JSON.parse(localStorage.getItem(STORAGE_KEY) ?? '{}')).toMatchObject({
      priceDirection: 'green-up',
    })
    store.togglePriceDirection()
    expect(store.priceDirection).toBe('red-up')
  })

  it('preserves existing showAmount setting when switching direction', () => {
    const store = useDisplaySettingsStore()
    store.set(false)
    store.setPriceDirection('green-up')
    expect(document.documentElement.getAttribute('data-amount-masked')).toBe('true')
    expect(JSON.parse(localStorage.getItem(STORAGE_KEY) ?? '{}')).toMatchObject({
      showAmount: false,
      priceDirection: 'green-up',
    })
  })

  it('falls back to red-up for legacy stored settings', () => {
    localStorage.setItem(STORAGE_KEY, JSON.stringify({ showAmount: true }))
    setActivePinia(createPinia())
    const store = useDisplaySettingsStore()
    expect(store.priceDirection).toBe('red-up')
  })

  it('flips only market gain/loss tokens in green-up mode', () => {
    const css = readGlobalCss()
    expect(css).toMatch(/\[data-price-direction=['"]green-up['"]\]/)
    expect(css).toMatch(/--mf-gain:\s*var\(--mf-income\)/)
    expect(css).toMatch(/--mf-loss:\s*var\(--mf-expense\)/)
    // cashflow tokens must not appear in the override block
    const override = css.match(/\[data-price-direction=['"]green-up['"]\]\s*\{([^}]*)\}/)?.[1] ?? ''
    expect(override).not.toMatch(/--mf-(income|expense):/)
  })

  it('market components use semantic gain/loss tokens instead of inverted status colors', () => {
    const marketFiles = [
      'src/components/market/IndexCard.vue',
      'src/components/market/IndexDetailDrawer.vue',
      'src/components/market/FxRateCards.vue',
      'src/components/market/FxTrendChart.vue',
      'src/components/market/FxHoldingsSummary.vue',
      'src/components/market/GlobalIndicesPlaceholder.vue',
    ]
    for (const file of marketFiles) {
      const src = readSrc(file)
      expect(src, file).not.toMatch(/var\(--el-color-(success|danger)/)
      expect(src, file).not.toMatch(/#[0-9a-f]{6}/i)
    }
    const indexCard = readSrc('src/components/market/IndexCard.vue')
    expect(indexCard).toMatch(/--mf-gain/)
    expect(indexCard).toMatch(/--mf-loss/)
    expect(indexCard).toMatch(/resolveChartPalette\(\)/)
  })

  it('category income/expense pills use cashflow tokens, not status colors', () => {
    const src = readSrc('src/views/Categories.vue')
    const expensePill = src.match(/\.pill-expense\s*\{([^}]*)\}/)?.[1] ?? ''
    const incomePill = src.match(/\.pill-income\s*\{([^}]*)\}/)?.[1] ?? ''
    expect(expensePill).toMatch(/--mf-expense/)
    expect(incomePill).toMatch(/--mf-income/)
  })

  it('exposes the direction toggle in desktop and mobile settings with i18n labels', () => {
    const desktop = readSrc('src/components/settings/AppearanceSettings.vue')
    expect(desktop).toMatch(/settings\.priceDirection/)
    expect(desktop).toMatch(/displaySettings\.setPriceDirection/)

    const mobile = readSrc('src/views-mobile/SettingsMobile.vue')
    expect(mobile).toMatch(/priceDirectionLabel/)
    expect(mobile).toMatch(/displaySettings\.setPriceDirection/)

    for (const locale of ['zh-CN', 'en-US']) {
      expect(readSrc(`src/locales/${locale}/settings.ts`)).toMatch(/priceDirectionRedUp:/)
      expect(readSrc(`src/locales/${locale}/viewsMobileCore.ts`)).toMatch(/priceDirectionLabel:/)
    }
  })

  it('chart palette reads live gain/loss tokens and re-renders on direction change', async () => {
    const root = document.documentElement
    root.style.setProperty('--mf-gain', '#111111')
    root.style.setProperty('--mf-loss', '#222222')
    expect(resolveChartPalette().gain).toBe('#111111')
    expect(resolveChartPalette().loss).toBe('#222222')

    const rerender = vi.fn()
    const wrapper = mount(
      defineComponent({
        setup() {
          useChartThemeSync(rerender)
          return () => h('div')
        },
      }),
      { global: { plugins: [pinia] } },
    )
    useDisplaySettingsStore().setPriceDirection('green-up')
    await nextTick()
    expect(rerender).toHaveBeenCalled()
    wrapper.unmount()
    root.style.removeProperty('--mf-gain')
    root.style.removeProperty('--mf-loss')
  })
})
