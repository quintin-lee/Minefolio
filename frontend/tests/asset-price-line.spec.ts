import { describe, it, expect } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

describe('AssetPriceLine canvas palette', () => {
  it('uses concrete chart palette rather than CSS variables on canvas', () => {
    const src = readFileSync(resolve(process.cwd(), 'src/components/AssetPriceLine.vue'), 'utf8')
    expect(src).toContain('@/utils/echarts')
    expect(src).toContain('resolveChartPalette')
    expect(src).not.toContain('var(--mf-border)')
  })
})
