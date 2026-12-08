/**
 * @file ECharts theming helpers
 *
 * ECharts' canvas renderer cannot resolve CSS custom properties — colors like
 * `var(--mf-text-muted)` handed to `setOption` are silently dropped (the canvas
 * falls back to the previously painted color), so chart options must always
 * receive concrete color values.
 *
 * This module reads the active `--mf-*` design tokens from the DOM (which
 * reflect the current `data-theme` and `data-price-direction`) and exposes:
 *  - `resolveChartPalette()`  -> concrete color map for chart options
 *  - `withAlpha()`            -> rgba() variant of a palette color
 *  - `useChartThemeSync()`    -> re-render a chart when theme or price direction changes
 */
import { watch } from 'vue'
import { getActivePinia } from 'pinia'
import { useThemeStore } from '@/stores/theme'
import { useDisplaySettingsStore } from '@/stores/display-settings'

export interface MfChartPalette {
  isLight: boolean
  primary: string
  primaryHover: string
  primaryLight: string
  primaryBorder: string
  accent: string
  surfaceCard: string
  surfaceMuted: string
  surfaceHover: string
  textMain: string
  textRegular: string
  textMuted: string
  textPlaceholder: string
  border: string
  borderSubtle: string
  borderHover: string
  success: string
  danger: string
  warning: string
  income: string
  expense: string
  asset: string
  liability: string
  gain: string
  loss: string
  /** Grid / split-line color */
  grid: string
  /** Categorical series colors (pies, multi-series bars); index with `seriesColor()` */
  series: string[]
}

/** Last-resort fallbacks (dark Warm Charcoal + Champagne Gold palette) used when a token is missing. */
const DEFAULTS: Omit<MfChartPalette, 'isLight'> = {
  primary: '#c8a46b',
  primaryHover: '#d6b680',
  primaryLight: 'rgba(200, 164, 107, 0.12)',
  primaryBorder: 'rgba(200, 164, 107, 0.30)',
  accent: '#a68452',
  surfaceCard: '#181614',
  surfaceMuted: 'rgba(29, 27, 24, 0.78)',
  surfaceHover: '#211e1b',
  textMain: '#f5f2ec',
  textRegular: '#cfc9be',
  textMuted: '#8e877b',
  textPlaceholder: '#635e55',
  border: 'rgba(232, 223, 206, 0.10)',
  borderSubtle: 'rgba(232, 223, 206, 0.06)',
  borderHover: 'rgba(200, 164, 107, 0.36)',
  success: '#3fa37c',
  danger: '#e05a66',
  warning: '#d97b43',
  income: '#3fa37c',
  expense: '#e05a66',
  asset: '#5b9aa9',
  liability: '#d97b43',
  gain: '#e05a66',
  loss: '#3fa37c',
  grid: 'rgba(245, 242, 236, 0.06)',
  series: [
    '#c8a46b',
    '#3fa37c',
    '#5b9aa9',
    '#d97b43',
    '#9b86b8',
    '#e05a66',
    '#9ea35b',
    '#6e8fa8',
    '#b87d84',
    '#8e877b',
  ],
}

/**
 * Resolve the currently active Minefolio design tokens into concrete CSS
 * color strings usable by the ECharts canvas renderer.
 */
export function resolveChartPalette(): MfChartPalette {
  if (typeof document === 'undefined')
    return { ...DEFAULTS, series: [...DEFAULTS.series], isLight: false }
  const cs = getComputedStyle(document.documentElement)
  const get = (name: string, fallback: string): string => {
    const value = cs.getPropertyValue(`--mf-${name}`).trim()
    return value || fallback
  }
  return {
    isLight: document.documentElement.getAttribute('data-theme') === 'light',
    primary: get('primary', DEFAULTS.primary),
    primaryHover: get('primary-hover', DEFAULTS.primaryHover),
    primaryLight: get('primary-light', DEFAULTS.primaryLight),
    primaryBorder: get('primary-border', DEFAULTS.primaryBorder),
    accent: get('accent', DEFAULTS.accent),
    surfaceCard: get('surface-card', DEFAULTS.surfaceCard),
    surfaceMuted: get('surface-muted', DEFAULTS.surfaceMuted),
    surfaceHover: get('surface-hover', DEFAULTS.surfaceHover),
    textMain: get('text-main', DEFAULTS.textMain),
    textRegular: get('text-regular', DEFAULTS.textRegular),
    textMuted: get('text-muted', DEFAULTS.textMuted),
    textPlaceholder: get('text-placeholder', DEFAULTS.textPlaceholder),
    border: get('border', DEFAULTS.border),
    borderSubtle: get('border-subtle', DEFAULTS.borderSubtle),
    borderHover: get('border-hover', DEFAULTS.borderHover),
    success: get('success', DEFAULTS.success),
    danger: get('danger', DEFAULTS.danger),
    warning: get('warning', DEFAULTS.warning),
    income: get('income', DEFAULTS.income),
    expense: get('expense', DEFAULTS.expense),
    asset: get('asset', DEFAULTS.asset),
    liability: get('liability', DEFAULTS.liability),
    gain: get('gain', DEFAULTS.gain),
    loss: get('loss', DEFAULTS.loss),
    grid: get('chart-grid', DEFAULTS.grid),
    series: DEFAULTS.series.map((fallback, i) => get(`chart-${i + 1}`, fallback)),
  }
}

/** Categorical color for the i-th series/slice, cycling through the palette. */
export function seriesColor(palette: MfChartPalette, index: number): string {
  const list = palette.series
  return list[((index % list.length) + list.length) % list.length] ?? palette.primary
}

/**
 * Return `color` as an rgba() string with the given alpha. Accepts hex
 * (#rgb/#rrggbb) and rgb()/rgba() input; anything else is returned untouched.
 */
export function withAlpha(color: string, alpha: number): string {
  const trimmed = color.trim()
  const hex = trimmed.match(/^#([0-9a-fA-F]{3}|[0-9a-fA-F]{6})$/)
  if (hex) {
    let hexStr: string = hex[1] ?? ''
    if (hexStr.length === 3) {
      hexStr = hexStr
        .split('')
        .map((c) => c + c)
        .join('')
    }
    const r = parseInt(hexStr.slice(0, 2), 16)
    const g = parseInt(hexStr.slice(2, 4), 16)
    const b = parseInt(hexStr.slice(4, 6), 16)
    return `rgba(${r}, ${g}, ${b}, ${alpha})`
  }
  const rgb = trimmed.match(/^rgba?\(([^)]+)\)$/)
  if (rgb) {
    const body = rgb[1]
    if (!body) return color
    const parts = body
      .split(/[,\s]+/)
      .filter(Boolean)
      .map((p) => parseFloat(p))
    const r = parts[0]
    const g = parts[1]
    const b = parts[2]
    if (r !== undefined && g !== undefined && b !== undefined) {
      return `rgba(${r}, ${g}, ${b}, ${alpha})`
    }
  }
  return color
}

/**
 * Return `color` darkened toward black by `factor` (1 = unchanged, 0 = black).
 * Accepts hex (#rgb/#rrggbb) and rgb()/rgba() input; anything else is returned
 * untouched.
 */
export function shade(color: string, factor: number): string {
  const trimmed = color.trim()
  const hex = trimmed.match(/^#([0-9a-fA-F]{3}|[0-9a-fA-F]{6})$/) || null
  if (hex) {
    let hexStr: string = hex[1] ?? ''
    if (hexStr.length === 3) {
      hexStr = hexStr
        .split('')
        .map((c) => c + c)
        .join('')
    }
    const r = Math.round(parseInt(hexStr.slice(0, 2), 16) * factor)
    const g = Math.round(parseInt(hexStr.slice(2, 4), 16) * factor)
    const b = Math.round(parseInt(hexStr.slice(4, 6), 16) * factor)
    return `rgb(${r}, ${g}, ${b})`
  }
  const rgb = trimmed.match(/^rgba?\(([^)]+)\)$/)
  if (rgb) {
    const body = rgb[1]
    if (!body) return color
    const parts = body
      .split(/[,\s]+/)
      .filter(Boolean)
      .map((p) => parseFloat(p))
    const r = parts[0]
    const g = parts[1]
    const b = parts[2]
    if (r !== undefined && g !== undefined && b !== undefined) {
      return `rgb(${Math.round(r * factor)}, ${Math.round(g * factor)}, ${Math.round(b * factor)})`
    }
  }
  return color
}

/**
 * Register a watcher that re-renders the chart when the resolved theme
 * (dark/light) or the market price direction (red-up/green-up) changes.
 * Call once inside `<script setup>`.
 *
 * `resolveChartPalette()` itself is not reactive — it reads DOM tokens at call
 * time — so charts must re-run their option builders when either attribute flips.
 * Falls back to the default direction when no Pinia instance is active (isolated
 * unit tests).
 */
export function useChartThemeSync(rerender: () => void): void {
  const theme = useThemeStore()
  const display = getActivePinia() ? useDisplaySettingsStore() : null
  watch(
    [() => theme.resolvedTheme, () => display?.priceDirection ?? 'red-up'],
    () => rerender(),
  )
}

/**
 * Generate a vertical linear gradient area fill suitable for ECharts line charts.
 */
export function makeAreaGradient(colorRgbOrHex: string, topAlpha = 0.28, bottomAlpha = 0.0) {
  return {
    type: 'linear' as const,
    x: 0,
    y: 0,
    x2: 0,
    y2: 1,
    colorStops: [
      { offset: 0, color: withAlpha(colorRgbOrHex, topAlpha) },
      { offset: 1, color: withAlpha(colorRgbOrHex, bottomAlpha) },
    ],
  }
}

/**
 * Return a warm dark/light editorial Tooltip configuration for ECharts.
 */
export function modernTooltipConfig(palette: MfChartPalette) {
  return {
    trigger: 'axis' as const,
    backgroundColor: palette.isLight ? 'rgba(250, 248, 244, 0.98)' : 'rgba(24, 22, 20, 0.96)',
    borderColor: palette.border,
    borderWidth: 1,
    textStyle: {
      color: palette.textMain,
      fontSize: 13,
      fontFamily: "'Inter', 'PingFang SC', sans-serif",
    },
    padding: [10, 14],
    extraCssText: palette.isLight
      ? 'box-shadow: 0 10px 26px -4px rgba(26, 24, 21, 0.12); border-radius: 10px; font-variant-numeric: tabular-nums;'
      : 'box-shadow: 0 12px 32px rgba(0, 0, 0, 0.58); border-radius: 10px; font-variant-numeric: tabular-nums;',
  }
}
