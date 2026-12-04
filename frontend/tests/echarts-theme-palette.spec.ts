import { describe, it, expect, afterEach } from 'vitest'
import { resolveChartPalette, seriesColor } from '@/utils/echarts-theme'
import { readGlobalCss } from './support/styles'

describe('chart palette tokens', () => {
  afterEach(() => {
    document.documentElement.removeAttribute('style')
  })

  it('defines chart series and grid tokens in both theme blocks', () => {
    const css = readGlobalCss()
    expect(css.match(/--mf-chart-1:/g)?.length).toBeGreaterThanOrEqual(2)
    expect(css.match(/--mf-chart-10:/g)?.length).toBeGreaterThanOrEqual(2)
    expect(css.match(/--mf-chart-grid:/g)?.length).toBeGreaterThanOrEqual(2)
  })

  it('resolves series colors from CSS tokens with fallbacks', () => {
    document.documentElement.style.setProperty('--mf-chart-1', '#123456')
    document.documentElement.style.setProperty('--mf-chart-grid', 'rgba(1, 2, 3, 0.1)')
    const p = resolveChartPalette()
    expect(p.series).toHaveLength(10)
    expect(p.series[0]).toBe('#123456')
    expect(p.series[1]).toBe('#10b981')
    expect(p.grid).toBe('rgba(1, 2, 3, 0.1)')
  })

  it('seriesColor cycles through the palette', () => {
    const p = resolveChartPalette()
    expect(seriesColor(p, 0)).toBe(p.series[0])
    expect(seriesColor(p, 10)).toBe(p.series[0])
    expect(seriesColor(p, 13)).toBe(p.series[3])
  })
})
