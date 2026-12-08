// frontend/tests/price-direction.spec.ts
import { beforeEach, describe, expect, it } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import { readGlobalCss } from './support/styles'

const STORAGE_KEY = 'minefolio_display_settings'

describe('price direction preference', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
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
})
